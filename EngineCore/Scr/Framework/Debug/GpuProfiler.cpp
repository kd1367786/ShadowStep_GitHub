#include "GpuProfiler.h"
#include "Framework/Core/Logger.h"
#include "Framework/Graphics/Device/D3D12MeshShaderSupport.h"

using Microsoft::WRL::ComPtr;

namespace
{
	// 平均を出すフレーム数。60fps で約 2 秒ごとに 1 行。
	constexpr uint32_t kGpuProfileLogIntervalFrames = 120;
}

void GpuProfiler::AccumulateForLog()
{
	if (!m_logToFile || m_lastResults.empty()) return;

	// 区間は名前で突き合わせる（フレームごとに出現順や個数が変わっても崩れないように）。
	for (const SectionMs& r : m_lastResults)
	{
		auto it = std::find_if(m_logSums.begin(), m_logSums.end(), [&](const SectionMs& s) { return s.name == r.name; });
		if (it == m_logSums.end()) m_logSums.push_back({ r.name, r.ms });
		else it->ms += r.ms;
	}

	if (++m_logFrameCount < kGpuProfileLogIntervalFrames) return;

	std::ostringstream oss;
	oss << std::fixed << std::setprecision(3) << "avg over " << m_logFrameCount << " frames:";
	for (const SectionMs& s : m_logSums)
		oss << " " << s.name << "=" << (s.ms / static_cast<double>(m_logFrameCount)) << "ms";
	Debug::Logger::Instance().Info("GpuProfile", "%s", oss.str().c_str());

	if (m_pipeStatsSamples > 0)
	{
		const double n = static_cast<double>(m_pipeStatsSamples);
		Debug::Logger::Instance().Info("GpuProfile",
			"pipeline stats (scene geometry, avg per frame over %u frames): IAPrimitives=%.0f ASInvocations=%.0f MSInvocations=%.0f MSPrimitives=%.0f PSInvocations=%.0f",
			m_pipeStatsSamples,
			static_cast<double>(m_pipeStatsSum.iaPrimitives) / n,
			static_cast<double>(m_pipeStatsSum.asInvocations) / n,
			static_cast<double>(m_pipeStatsSum.msInvocations) / n,
			static_cast<double>(m_pipeStatsSum.msPrimitives) / n,
			static_cast<double>(m_pipeStatsSum.psInvocations) / n);
		m_pipeStatsSum = PipelineStats{};
		m_pipeStatsSamples = 0;
	}

	m_logSums.clear();
	m_logFrameCount = 0;
}

bool GpuProfiler::Init(ID3D12Device* dev, ID3D12CommandQueue* queue, uint32_t frameCount, uint32_t maxTimestampsPerFrame)
{
	Term();

	if (!dev || !queue) return false;
	if (frameCount == 0) return false;
	if (maxTimestampsPerFrame < 8) maxTimestampsPerFrame = 8;

	m_device = dev;
	m_queue = queue;
	m_frameCount = frameCount;
	m_maxTimestampsPerFrame = maxTimestampsPerFrame;

	// タイムスタンプ周波数。
	UINT64 freq = 0;
	if (FAILED(m_queue->GetTimestampFrequency(&freq)))
		return false;
	m_timestampFrequency = static_cast<uint64_t>(freq);

	// クエリヒープ。
	D3D12_QUERY_HEAP_DESC qh{};
	// 実行中フレーム間で重ならないように、各フレームインデックスごとにクエリ範囲を分ける。
	qh.Count = m_maxTimestampsPerFrame * m_frameCount;
	qh.NodeMask = 0;
	qh.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
	if (FAILED(m_device->CreateQueryHeap(&qh, IID_PPV_ARGS(m_queryHeap.ReleaseAndGetAddressOf()))))
		return false;

	// フレームごとのリードバックバッファ。このフレームの範囲だけを保存する。
	m_frames.resize(m_frameCount);
	for (uint32_t i = 0; i < m_frameCount; ++i)
	{
		D3D12_HEAP_PROPERTIES hp{};
		hp.Type = D3D12_HEAP_TYPE_READBACK;
		hp.CreationNodeMask = 1;
		hp.VisibleNodeMask = 1;

		D3D12_RESOURCE_DESC rd{};
		rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		rd.Width = static_cast<UINT64>(sizeof(uint64_t) * m_maxTimestampsPerFrame);
		rd.Height = 1;
		rd.DepthOrArraySize = 1;
		rd.MipLevels = 1;
		rd.Format = DXGI_FORMAT_UNKNOWN;
		rd.SampleDesc.Count = 1;
		rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

		if (FAILED(m_device->CreateCommittedResource(
			&hp,
			D3D12_HEAP_FLAG_NONE,
			&rd,
			D3D12_RESOURCE_STATE_COPY_DEST,
			nullptr,
			IID_PPV_ARGS(m_frames[i].readback.ReleaseAndGetAddressOf()))))
		{
			Term();
			return false;
		}

		m_frames[i].baseQuery = i * m_maxTimestampsPerFrame;
	}

	{
		wchar_t v[8]{};
		m_logToFile = ::GetEnvironmentVariableW(L"PROJECT1_GPU_PROFILE_LOG", v, 8) > 0 && v[0] == L'1';
		if (m_logToFile)
		{
			m_enabled = true;
			Debug::Logger::Instance().Info("GpuProfile", "PROJECT1_GPU_PROFILE_LOG=1: GPU timestamp profiling enabled, logging %u-frame averages.", kGpuProfileLogIntervalFrames);
			InitPipelineStats();
		}
	}

	return true;
}

bool GpuProfiler::InitPipelineStats()
{
#if ENGINECORE_HAS_MESH_SHADER_API
	// AS / MS の起動数は D3D12_QUERY_TYPE_PIPELINE_STATISTICS1 でしか取れず、OPTIONS9 で対応を確認する必要がある。
	D3D12_FEATURE_DATA_D3D12_OPTIONS9 o9{};
	if (FAILED(m_device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS9, &o9, sizeof(o9))) || !o9.MeshShaderPipelineStatsSupported)
	{
		Debug::Logger::Instance().Info("GpuProfile", "Mesh shader pipeline statistics are not supported on this GPU/driver.");
		return false;
	}

	D3D12_QUERY_HEAP_DESC qh{};
	qh.Type = D3D12_QUERY_HEAP_TYPE_PIPELINE_STATISTICS1;
	qh.Count = m_frameCount;
	if (FAILED(m_device->CreateQueryHeap(&qh, IID_PPV_ARGS(m_pipeStatsHeap.ReleaseAndGetAddressOf()))))
		return false;

	m_pipeStatsReadback.resize(m_frameCount);
	m_pipeStatsWritten.assign(m_frameCount, false);
	for (uint32_t i = 0; i < m_frameCount; ++i)
	{
		D3D12_HEAP_PROPERTIES hp{};
		hp.Type = D3D12_HEAP_TYPE_READBACK;
		D3D12_RESOURCE_DESC rd{};
		rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		rd.Width = sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS1);
		rd.Height = 1;
		rd.DepthOrArraySize = 1;
		rd.MipLevels = 1;
		rd.SampleDesc.Count = 1;
		rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		if (FAILED(m_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
			IID_PPV_ARGS(m_pipeStatsReadback[i].ReleaseAndGetAddressOf()))))
		{
			m_pipeStatsHeap.Reset();
			m_pipeStatsReadback.clear();
			return false;
		}
	}
	Debug::Logger::Instance().Info("GpuProfile", "Pipeline statistics (AS/MS invocations) enabled for the scene geometry pass.");
	return true;
#else
	return false;
#endif
}

void GpuProfiler::BeginPipelineStats(ID3D12GraphicsCommandList* cmd)
{
#if ENGINECORE_HAS_MESH_SHADER_API
	if (!m_enabled || !cmd || !m_pipeStatsHeap || m_activeFrameIndex >= m_pipeStatsReadback.size()) return;
	cmd->BeginQuery(m_pipeStatsHeap.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS1, m_activeFrameIndex);
	m_pipeStatsActive = true;
#else
	(void)cmd;
#endif
}

void GpuProfiler::EndPipelineStats(ID3D12GraphicsCommandList* cmd)
{
#if ENGINECORE_HAS_MESH_SHADER_API
	if (!m_pipeStatsActive || !cmd || !m_pipeStatsHeap) return;
	m_pipeStatsActive = false;
	cmd->EndQuery(m_pipeStatsHeap.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS1, m_activeFrameIndex);
	cmd->ResolveQueryData(m_pipeStatsHeap.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS1, m_activeFrameIndex, 1,
		m_pipeStatsReadback[m_activeFrameIndex].Get(), 0);
	m_pipeStatsWritten[m_activeFrameIndex] = true;
#else
	(void)cmd;
#endif
}

void GpuProfiler::CollectPipelineStats(uint32_t frameIndex)
{
#if ENGINECORE_HAS_MESH_SHADER_API
	if (!m_pipeStatsHeap || frameIndex >= m_pipeStatsReadback.size() || !m_pipeStatsWritten[frameIndex]) return;
	void* mapped = nullptr;
	D3D12_RANGE r{ 0, sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS1) };
	if (FAILED(m_pipeStatsReadback[frameIndex]->Map(0, &r, &mapped)) || !mapped) return;
	const auto* s = static_cast<const D3D12_QUERY_DATA_PIPELINE_STATISTICS1*>(mapped);
	m_pipeStatsSum.iaPrimitives += s->IAPrimitives;
	m_pipeStatsSum.asInvocations += s->ASInvocations;
	m_pipeStatsSum.msInvocations += s->MSInvocations;
	m_pipeStatsSum.msPrimitives += s->MSPrimitives;
	m_pipeStatsSum.psInvocations += s->PSInvocations;
	++m_pipeStatsSamples;
	D3D12_RANGE w{ 0, 0 };
	m_pipeStatsReadback[frameIndex]->Unmap(0, &w);
	m_pipeStatsWritten[frameIndex] = false;
#else
	(void)frameIndex;
#endif
}

void GpuProfiler::Term()
{
	m_pipeStatsHeap.Reset();
	m_pipeStatsReadback.clear();
	m_pipeStatsWritten.clear();
	m_pipeStatsActive = false;
	m_lastResults.clear();
	m_frames.clear();
	m_queryHeap.Reset();
	m_device = nullptr;
	m_queue = nullptr;
	m_timestampFrequency = 0;
	m_frameCount = 0;
	m_maxTimestampsPerFrame = 0;
	m_activeFrameIndex = 0;
}

void GpuProfiler::BeginFrame(ID3D12GraphicsCommandList* cmd, uint32_t frameIndex)
{
	if (!m_enabled) return;
	if (!cmd || !m_queryHeap) return;
	if (frameIndex >= m_frames.size()) return;

	m_activeFrameIndex = frameIndex;
	auto& f = m_frames[frameIndex];
	f.usedQueries = 0;
	f.sections.clear();
}

uint32_t GpuProfiler::Begin(ID3D12GraphicsCommandList* cmd, const char* name)
{
	// GPU が止まった時の調査（PROJECT1_D3D12_DRED=1）では、計測が無効でも区間名を目印として残す。
	// DRED のパンくずにこの名前が付くので、どの描画区間で止まったかが分かる。
	static const bool s_dredMarkers = []()
	{
		wchar_t buf[8]{};
		const DWORD len = ::GetEnvironmentVariableW(L"PROJECT1_D3D12_DRED", buf, 8);
		return len > 0 && buf[0] != L'0';
	}();
	if (s_dredMarkers && cmd && name)
	{
		std::wstring wide;
		for (const char* c = name; *c; ++c) wide.push_back(static_cast<unsigned char>(*c) < 128 ? static_cast<wchar_t>(*c) : L'?');
		cmd->SetMarker(0, wide.c_str(), static_cast<UINT>((wide.size() + 1) * sizeof(wchar_t)));
	}
	if (!m_enabled) return UINT32_MAX;
	if (!cmd || !m_queryHeap) return UINT32_MAX;
	if (!name) name = "(null)";
	if (m_activeFrameIndex >= m_frames.size()) return UINT32_MAX;

	auto& f = m_frames[m_activeFrameIndex];
	if (f.usedQueries + 2 > m_maxTimestampsPerFrame)
		return UINT32_MAX;

	const uint32_t beginLocal = f.usedQueries++;
	const uint32_t beginQ = f.baseQuery + beginLocal;
	cmd->EndQuery(m_queryHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, beginQ);

	Section s;
	s.name = name;
	s.beginQuery = beginLocal;
	s.endQuery = UINT32_MAX;
	f.sections.push_back(std::move(s));
	return static_cast<uint32_t>(f.sections.size() - 1);
}

void GpuProfiler::End(ID3D12GraphicsCommandList* cmd, uint32_t sectionId)
{
	if (!m_enabled) return;
	if (!cmd || !m_queryHeap) return;
	if (m_activeFrameIndex >= m_frames.size()) return;

	auto& f = m_frames[m_activeFrameIndex];
	if (sectionId >= f.sections.size()) return;
	if (f.usedQueries + 1 > m_maxTimestampsPerFrame) return;

	auto& s = f.sections[sectionId];
	if (s.endQuery != UINT32_MAX)
		return; // 既に終了済み。

	const uint32_t endLocal = f.usedQueries++;
	const uint32_t endQ = f.baseQuery + endLocal;
	cmd->EndQuery(m_queryHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, endQ);
	s.endQuery = endLocal;
}

void GpuProfiler::EndFrame(ID3D12GraphicsCommandList* cmd, uint32_t frameIndex)
{
	if (!m_enabled) return;
	if (!cmd || !m_queryHeap) return;
	if (frameIndex >= m_frames.size()) return;

	auto& f = m_frames[frameIndex];
	if (!f.readback) return;

	// このフレームで書き込んだ全タイムスタンプを解決する。
	if (f.usedQueries > 0)
	{
		cmd->ResolveQueryData(
			m_queryHeap.Get(),
			D3D12_QUERY_TYPE_TIMESTAMP,
			f.baseQuery,
			f.usedQueries,
			f.readback.Get(),
			0);
	}
}

void GpuProfiler::Collect(uint32_t frameIndex)
{
	if (!m_enabled) return;
	CollectPipelineStats(frameIndex);
	if (frameIndex >= m_frames.size()) return;
	auto& f = m_frames[frameIndex];
	if (!f.readback || f.usedQueries == 0 || m_timestampFrequency == 0) return;

	void* mapped = nullptr;
	D3D12_RANGE r{ 0, static_cast<SIZE_T>(sizeof(uint64_t) * f.usedQueries) };
	if (FAILED(f.readback->Map(0, &r, &mapped)))
		return;

	const uint64_t* ts = reinterpret_cast<const uint64_t*>(mapped);

	m_lastResults.clear();
	m_lastResults.reserve(f.sections.size());

	constexpr double kMillisecondsPerSecond = 1000.0;
	const double toMs = kMillisecondsPerSecond / static_cast<double>(m_timestampFrequency);

	for (const auto& s : f.sections)
	{
		if (s.beginQuery >= f.usedQueries || s.endQuery == UINT32_MAX || s.endQuery >= f.usedQueries)
			continue;

		const uint64_t a = ts[s.beginQuery];
		const uint64_t b = ts[s.endQuery];
		const double ms = (b > a) ? (static_cast<double>(b - a) * toMs) : 0.0;

		m_lastResults.push_back({ s.name, ms });
	}

	D3D12_RANGE w{ 0, 0 };
	f.readback->Unmap(0, &w);

	AccumulateForLog();
}

std::string GpuProfiler::GetLastResultsSummary() const
{
	if (m_lastResults.empty())
		return std::string();

	std::ostringstream oss;
	oss << std::fixed << std::setprecision(2);
	for (size_t i = 0; i < m_lastResults.size(); ++i)
	{
		if (i != 0) oss << " | ";
		oss << m_lastResults[i].name << ": " << m_lastResults[i].ms << "ms";
	}
	return oss.str();
}
