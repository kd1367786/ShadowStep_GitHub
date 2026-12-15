#pragma once

#include <d3d12.h>

#include <wrl.h>

#include <cstdint>
#include <vector>
#include <string>

// タイムスタンプクエリを使った最小構成の GPU プロファイラ。
//
// 目的:
// - 体感ではなく、Shadow/Bloom/Main などを実測値で確認できるようにする。
// - 毎フレームの余計な待機を増やさず、フレームリング再利用時に結果を読む。
//
// 使用例:
//   // 同じ frameIndex が再利用されるタイミングで prof.Collect(frameIndex) を呼ぶ。

class ENGINECORE_API GpuProfiler
{
public:
	struct SectionMs
	{
		std::string name;
		double ms = 0.0;
	};

	// maxTimestampsPerFrame はフレームインデックスごとに使えるタイムスタンプ数。
	// 1つの計測区間につき、開始・終了の2タイムスタンプを使う。
	bool Init(ID3D12Device* dev, ID3D12CommandQueue* queue, uint32_t frameCount, uint32_t maxTimestampsPerFrame = 128);
	void Term();

	void SetEnabled(bool enabled) { m_enabled = enabled; if (!enabled) m_lastResults.clear(); }
	bool IsEnabled() const { return m_enabled; }

	void BeginFrame(ID3D12GraphicsCommandList* cmd, uint32_t frameIndex);

	// 計測区間を開始・終了する。End に渡す id を返す。
	uint32_t Begin(ID3D12GraphicsCommandList* cmd, const char* name);
	void End(ID3D12GraphicsCommandList* cmd, uint32_t sectionId);

	// クエリ結果をフレームごとのリードバックバッファへ解決する。
	void EndFrame(ID3D12GraphicsCommandList* cmd, uint32_t frameIndex);

	// 指定フレームの結果を読み戻す。この frameIndex の WaitForFrame 後に呼ぶと安全。
	void Collect(uint32_t frameIndex);

	// パイプライン統計（AS / MS / IA の起動数など）を 1 区間だけ取る。PROJECT1_GPU_PROFILE_LOG=1 かつ
	// GPU が Mesh Shader の統計に対応している時だけ動き、それ以外は何もしない。
	// Begin と End は同じコマンドリスト内で呼ぶこと（D3D12 の制約）。
	void BeginPipelineStats(ID3D12GraphicsCommandList* cmd);
	void EndPipelineStats(ID3D12GraphicsCommandList* cmd);

	// 最後に収集した結果。
	const std::vector<SectionMs>& GetLastResults() const { return m_lastResults; }

	// 最後の結果を短い1行の文字列へ整形する補助関数。
	std::string GetLastResultsSummary() const;
	// 後方互換用の別名。Application がこの名前を使う。
	std::string GetLastSummaryText() const { return GetLastResultsSummary(); }

private:
	struct Section
	{
		std::string name;
		uint32_t beginQuery = 0;
		uint32_t endQuery = 0;
	};

	struct FrameData
	{
		Microsoft::WRL::ComPtr<ID3D12Resource> readback;
		uint32_t baseQuery = 0;
		uint32_t usedQueries = 0;
		std::vector<Section> sections;
	};

private:
	ID3D12Device* m_device = nullptr;
	ID3D12CommandQueue* m_queue = nullptr;

	Microsoft::WRL::ComPtr<ID3D12QueryHeap> m_queryHeap;

	uint64_t m_timestampFrequency = 0;
	uint32_t m_frameCount = 0;
	uint32_t m_maxTimestampsPerFrame = 0;

	uint32_t m_activeFrameIndex = 0;
	bool m_enabled = false;

	std::vector<FrameData> m_frames;
	std::vector<SectionMs> m_lastResults;

	// 環境変数 PROJECT1_GPU_PROFILE_LOG=1 の時だけ、計測を有効にして区間ごとの平均値を定期的にログへ出す
	// （自動計測・Mesh Shader 有無の比較用。通常実行では何もしない）。
	void AccumulateForLog();
	bool m_logToFile = false;
	uint32_t m_logFrameCount = 0;
	std::vector<SectionMs> m_logSums;

	// パイプライン統計（ログ用）。フレームインデックスごとに 1 クエリ。
	struct PipelineStats
	{
		uint64_t iaPrimitives = 0;
		uint64_t asInvocations = 0;
		uint64_t msInvocations = 0;
		uint64_t msPrimitives = 0;
		uint64_t psInvocations = 0;
	};
	bool InitPipelineStats();
	void CollectPipelineStats(uint32_t frameIndex);
	Microsoft::WRL::ComPtr<ID3D12QueryHeap> m_pipeStatsHeap;
	std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> m_pipeStatsReadback;
	std::vector<bool> m_pipeStatsWritten;
	bool m_pipeStatsActive = false;
	PipelineStats m_pipeStatsSum{};
	uint32_t m_pipeStatsSamples = 0;
};

// スコープ単位で GPU 時間を測る小さな RAII ヘルパー。
class GpuScopedSection
{
public:
	GpuScopedSection(GpuProfiler& prof, ID3D12GraphicsCommandList* cmd, const char* name)
		: m_prof(prof), m_cmd(cmd)
	{
		m_id = m_prof.Begin(m_cmd, name);
		// GPU が止まった時の調査（PROJECT1_D3D12_DRED=1）用に、区間の名前をコマンドリストへ残す。
		static const bool s_markers = [] { wchar_t v[8]{}; return ::GetEnvironmentVariableW(L"PROJECT1_D3D12_DRED", v, 8) > 0 && v[0] == L'1'; }();
		if (s_markers && m_cmd && name)
		{
			wchar_t wide[96]{};
			int i = 0;
			for (; name[i] && i < 95; ++i) wide[i] = static_cast<wchar_t>(static_cast<unsigned char>(name[i]));
			m_cmd->SetMarker(0, wide, static_cast<UINT>((i + 1) * sizeof(wchar_t)));
		}
	}

	~GpuScopedSection()
	{
		if (m_id != UINT32_MAX)
			m_prof.End(m_cmd, m_id);
	}

private:
	GpuProfiler& m_prof;
	ID3D12GraphicsCommandList* m_cmd = nullptr;
	uint32_t m_id = UINT32_MAX;
};
