// RivePuppet: rive-runtime を使う唯一の翻訳単位。
// プリコンパイル済みヘッダー（Pch.h）は使わない（エンジンの d3d12.h と rive の DirectX-Headers を混ぜないため）。
// インクルードパスとマクロは vcxproj でこのファイルだけに設定している（rive のライブラリをビルドした時と同じもの）。
#include "rive/renderer/d3d12/render_context_d3d12_impl.hpp"
#include "rive/renderer/rive_renderer.hpp"
#include "rive/file.hpp"
#include "rive/artboard.hpp"
#include "rive/animation/state_machine_instance.hpp"
#include "rive/animation/state_machine_input_instance.hpp"

#include "Scr/Common/Puppet2D/RivePuppet.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>
#include <windows.h>

using namespace rive;
using namespace rive::gpu;
using Microsoft::WRL::ComPtr;

namespace
{
	std::filesystem::path Utf8ToPath(const std::string& utf8)
	{
		const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), nullptr, 0);
		std::wstring w(static_cast<size_t>(n), L'\0');
		if (n > 0) MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), w.data(), n);
		return std::filesystem::path(w);
	}

	// 同じファイルを同じ名前で引けるように、絶対パス・小文字にする
	std::wstring FileKey(const std::filesystem::path& path)
	{
		std::error_code ec;
		std::filesystem::path full = std::filesystem::weakly_canonical(path, ec);
		if (ec) full = std::filesystem::absolute(path, ec);
		std::wstring key = full.lexically_normal().wstring();
		for (wchar_t& ch : key) ch = static_cast<wchar_t>(std::towlower(ch));
		return key;
	}

	// ファイルが書き換わったかを見るための、大きさと更新日時
	struct FileStamp
	{
		uint64_t size = 0;
		int64_t time = 0;
		bool operator==(const FileStamp& o) const { return size == o.size && time == o.time; }
	};

	FileStamp StampOf(const std::filesystem::path& path)
	{
		FileStamp s;
		std::error_code ec;
		s.size = static_cast<uint64_t>(std::filesystem::file_size(path, ec));
		if (ec) s.size = 0;
		const auto t = std::filesystem::last_write_time(path, ec);
		s.time = ec ? 0 : static_cast<int64_t>(t.time_since_epoch().count());
		return s;
	}

	bool ReadRiveBytes(const std::filesystem::path& path, std::vector<uint8_t>& out)
	{
		std::ifstream in(path, std::ios::binary);
		if (!in) return false;
		out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
		return out.size() >= 4 && std::memcmp(out.data(), "RIVE", 4) == 0;
	}

	// アートボード全体を width x height へ収める行列（中央寄せ）
	Mat2D FitTransform(const ArtboardInstance& artboard, uint32_t width, uint32_t height)
	{
		const float W = (std::max)(artboard.width(), 1.0f), H = (std::max)(artboard.height(), 1.0f);
		const float k = (std::min)(static_cast<float>(width) / W, static_cast<float>(height) / H);
		return Mat2D(k, 0.0f, 0.0f, k, (static_cast<float>(width) - W * k) * 0.5f, (static_cast<float>(height) - H * k) * 0.5f);
	}

	// ---- 全パペットで共有する rive の描画 ----
	enum SharedState : int { kWarming = 0, kReady = 1, kFailed = 2 };

	struct Shared
	{
		std::atomic<int> state{ kWarming };
		std::atomic<bool> cancel{ false };
		std::string error;                       // kFailed の時の理由
		std::unique_ptr<RenderContext> context;  // rive の描画（Factory も兼ねる）

		// 取り込んだファイル（同じファイルを開くパペットで使い回す。画像も GPU へ送ってある）
		struct Cached { FileStamp stamp; rcp<File> file; };
		std::mutex filesMutex;
		std::unordered_map<std::wstring, Cached> files;

		rcp<File> FindFile(const std::wstring& key, const FileStamp& stamp)
		{
			std::lock_guard<std::mutex> lock(filesMutex);
			const auto it = files.find(key);
			return (it != files.end() && it->second.stamp == stamp) ? it->second.file : nullptr;
		}

		void StoreFile(const std::wstring& key, const FileStamp& stamp, rcp<File> file)
		{
			std::lock_guard<std::mutex> lock(filesMutex);
			files[key] = Cached{ stamp, std::move(file) };
		}

		~Shared()
		{
			// 描画に使う物を先に手放し、最後に描画（RenderContext）を手放す
			files.clear();
			if (context) context->releaseResources();
			context.reset();
		}
	};

	// プラグインの中の静的な物は、DLL を外す時の後片付け（ローダーロック中）で壊すと危ないので、
	// わざと new のまま持ち、ShutdownShared でだけ手放す。
	std::mutex g_sharedMutex;
	std::shared_ptr<Shared>* g_shared = nullptr;
	std::thread* g_worker = nullptr;

	std::shared_ptr<Shared> GetShared()
	{
		std::lock_guard<std::mutex> lock(g_sharedMutex);
		return g_shared ? *g_shared : nullptr;
	}

	// 別スレッド用の、自分だけのコマンドキュー・リスト。記録したら実行して終わるまで待つ。
	struct WorkerGpu
	{
		ComPtr<ID3D12CommandQueue> queue;
		ComPtr<ID3D12CommandAllocator> allocator;
		ComPtr<ID3D12GraphicsCommandList> list;
		ComPtr<ID3D12Fence> fence;
		HANDLE event = nullptr;
		uint64_t fenceValue = 0;

		~WorkerGpu() { if (event) CloseHandle(event); }

		bool Init(ID3D12Device* device)
		{
			D3D12_COMMAND_QUEUE_DESC qd{};
			qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
			if (FAILED(device->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue)))) return false;
			if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)))) return false;
			if (FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list)))) return false;
			if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) return false;
			event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
			return event != nullptr;
		}

		// 記録した分を実行して、GPU が終わるまで待つ。そのあと続けて記録できるようにする。
		bool Submit()
		{
			if (FAILED(list->Close())) return false;
			ID3D12CommandList* lists[] = { list.Get() };
			queue->ExecuteCommandLists(1, lists);
			++fenceValue;
			if (FAILED(queue->Signal(fence.Get(), fenceValue))) return false;
			if (fence->GetCompletedValue() < fenceValue)
			{
				if (FAILED(fence->SetEventOnCompletion(fenceValue, event))) return false;
				if (WaitForSingleObject(event, 10000) != WAIT_OBJECT_0) return false;
			}
			if (FAILED(allocator->Reset())) return false;
			return SUCCEEDED(list->Reset(allocator.Get(), nullptr));
		}
	};

	// 共有の描画を作り、warmFiles を1つずつ取り込んで1回描く（rive がシェーダーをコンパイルする）。
	// 終わるまで、メインのスレッドはこの描画に触らない（state が kReady になってから使う）。
	void WarmupThread(std::shared_ptr<Shared> sh, ComPtr<ID3D12Device> device, std::vector<std::filesystem::path> warmFiles)
	{
		auto fail = [&](const char* why)
			{
				sh->error = why;
				sh->state.store(kFailed);
			};

		WorkerGpu gpu;
		if (!gpu.Init(device.Get())) { fail("Rive: create worker command list failed"); return; }

		// 作る時に、グラデーション・分割・ぼかしのシェーダーをコンパイルし、最初のデータを送る記録をする
		D3DContextOptions options;
		sh->context = RenderContextD3D12Impl::MakeContext(device, gpu.list.Get(), options);
		if (!sh->context) { fail("Rive: MakeContext failed"); return; }
		if (!gpu.Submit()) { fail("Rive: warmup submit failed"); return; }

		// 描画先（パペットの描画先と同じ形式・同じ使い方）
		constexpr uint32_t kSize = 256;
		ComPtr<ID3D12Resource> texture;
		{
			D3D12_HEAP_PROPERTIES heap{};
			heap.Type = D3D12_HEAP_TYPE_DEFAULT;
			D3D12_RESOURCE_DESC desc{};
			desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
			desc.Width = kSize;
			desc.Height = kSize;
			desc.DepthOrArraySize = 1;
			desc.MipLevels = 1;
			desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
			desc.SampleDesc.Count = 1;
			desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
			if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&texture))))
			{
				fail("Rive: create warmup target failed");
				return;
			}
		}
		auto* impl = sh->context->static_impl_cast<RenderContextD3D12Impl>();
		rcp<RenderTargetD3D12> target = impl->makeRenderTarget(kSize, kSize);
		target->setTargetTexture(texture);

		// フレーム番号は 1 から（0 は rive にとって特別な意味がある）。1回ごとに GPU を待つので、前の番号はもう安全。
		uint64_t frame = 0;
		for (const std::filesystem::path& path : warmFiles)
		{
			if (sh->cancel.load()) break;
			std::vector<uint8_t> bytes;
			if (!ReadRiveBytes(path, bytes)) continue;
			ImportResult result = ImportResult::malformed;
			rcp<File> file = File::import(Span<const uint8_t>(bytes.data(), bytes.size()), sh->context.get(), &result);
			if (!file) continue;
			std::unique_ptr<ArtboardInstance> artboard = file->artboardDefault();
			if (!artboard) continue;
			std::unique_ptr<StateMachineInstance> machine = artboard->defaultStateMachine();
			if (!machine && artboard->stateMachineCount() > 0) machine = artboard->stateMachineAt(0);
			if (!machine) continue;
			machine->advanceAndApply(0.0f);

			RenderContext::FrameDescriptor fd;
			fd.renderTargetWidth = kSize;
			fd.renderTargetHeight = kSize;
			fd.loadAction = LoadAction::clear;
			fd.clearColor = 0x00000000;
			sh->context->beginFrame(fd);
			{
				RiveRenderer renderer(sh->context.get());
				renderer.save();
				renderer.transform(FitTransform(*artboard, kSize, kSize));
				artboard->draw(&renderer);
				renderer.restore();
			}
			++frame;
			RenderContextD3D12Impl::CommandLists lists{ nullptr, gpu.list.Get() };
			RenderContext::FlushResources flush;
			flush.renderTarget = target.get();
			flush.externalCommandBuffer = &lists;
			flush.currentFrameNumber = frame;
			flush.safeFrameNumber = frame - 1;
			sh->context->flush(flush);
			if (!gpu.Submit()) { fail("Rive: warmup submit failed"); return; }

			// 描いた物はここで手放し、ファイル（画像は GPU へ送り済み）だけ覚えておく
			machine.reset();
			artboard.reset();
			sh->StoreFile(FileKey(path), StampOf(path), std::move(file));
		}
		target.reset();
		sh->state.store(kReady);
	}
}

struct RivePuppet::Impl
{
	std::shared_ptr<Shared> shared;          // 取り込んだら持つ（描画を使い終わるまで手放さない）
	std::filesystem::path path;
	std::vector<uint8_t> bytes;              // 読んだファイル（先に取り込んだ物が無い時に、Prepare で取り込む）
	rcp<File> file;
	std::unique_ptr<ArtboardInstance> artboard;
	std::unique_ptr<StateMachineInstance> machine;
	rcp<RenderTargetD3D12> target;
	ID3D12Resource* targetResource = nullptr;
	uint32_t targetWidth = 0, targetHeight = 0;
	bool failed = false;
	std::string failReason;

	// 取り込み前に来た入力（取り込んだ時にまとめて入れる）
	std::unordered_map<std::string, float> pendingNumbers;
	std::unordered_map<std::string, bool> pendingBools;
	std::vector<std::string> pendingTriggers;

	bool Ready() const { return machine != nullptr; }

	bool Fail(std::string why, std::string& outError)
	{
		failed = true;
		failReason = std::move(why);
		outError = failReason;
		return false;
	}

	bool Import(std::string& outError)
	{
		std::shared_ptr<Shared> sh = GetShared();
		if (!sh) return false;
		const int state = sh->state.load();
		if (state == kWarming) return false;
		if (state == kFailed) return Fail(sh->error, outError);

		// 先に取り込んだ物があり、ファイルが変わっていなければそれを使う（すぐ終わる）
		const std::wstring key = FileKey(path);
		const FileStamp stamp = StampOf(path);
		rcp<File> f = sh->FindFile(key, stamp);
		if (!f)
		{
			if (bytes.empty()) return Fail("Rive: file is not loaded", outError);
			ImportResult result = ImportResult::malformed;
			f = File::import(Span<const uint8_t>(bytes.data(), bytes.size()), sh->context.get(), &result);
			if (!f) return Fail("Rive: import failed (result " + std::to_string(static_cast<int>(result)) + ")", outError);
			sh->StoreFile(key, stamp, f);
		}
		std::unique_ptr<ArtboardInstance> ab = f->artboardDefault();
		if (!ab) return Fail("Rive: no artboard", outError);
		std::unique_ptr<StateMachineInstance> sm = ab->defaultStateMachine();
		if (!sm && ab->stateMachineCount() > 0) sm = ab->stateMachineAt(0);
		if (!sm) return Fail("Rive: no state machine", outError);

		shared = std::move(sh);
		file = std::move(f);
		artboard = std::move(ab);
		machine = std::move(sm);

		for (const auto& [name, v] : pendingNumbers) if (auto* n = machine->getNumber(name)) n->value(v);
		for (const auto& [name, v] : pendingBools) if (auto* b = machine->getBool(name)) b->value(v);
		for (const auto& name : pendingTriggers) if (auto* t = machine->getTrigger(name)) t->fire();
		pendingNumbers.clear();
		pendingBools.clear();
		pendingTriggers.clear();
		machine->advanceAndApply(0.0f);
		bytes.clear();
		bytes.shrink_to_fit();
		return true;
	}
};

void RivePuppet::StartSharedWarmup(ID3D12Device* device, const std::string& warmDirUtf8)
{
	if (!device) return;
	std::lock_guard<std::mutex> lock(g_sharedMutex);
	if (g_shared) return;

	// 先に取り込んでおくファイル（warmDir の下の *.riv 全部）
	std::vector<std::filesystem::path> files;
	std::error_code ec;
	for (auto it = std::filesystem::recursive_directory_iterator(Utf8ToPath(warmDirUtf8), ec);
		!ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec))
	{
		if (!it->is_regular_file(ec)) continue;
		std::wstring ext = it->path().extension().wstring();
		for (wchar_t& ch : ext) ch = static_cast<wchar_t>(std::towlower(ch));
		if (ext == L".riv") files.push_back(it->path());
	}

	auto sh = std::make_shared<Shared>();
	g_shared = new std::shared_ptr<Shared>(sh);
	g_worker = new std::thread(WarmupThread, sh, ComPtr<ID3D12Device>(device), std::move(files));
}

bool RivePuppet::IsSharedReady()
{
	std::shared_ptr<Shared> sh = GetShared();
	return sh && sh->state.load() == kReady;
}

void RivePuppet::ShutdownShared()
{
	std::shared_ptr<Shared>* holder = nullptr;
	std::thread* worker = nullptr;
	{
		std::lock_guard<std::mutex> lock(g_sharedMutex);
		holder = g_shared;
		worker = g_worker;
		g_shared = nullptr;
		g_worker = nullptr;
	}
	if (holder && *holder) (*holder)->cancel.store(true);
	if (worker)
	{
		if (worker->joinable()) worker->join();
		delete worker;
	}
	// まだ生きているパペットが持っていれば、最後のパペットを手放した時に描画も手放される
	delete holder;
}

RivePuppet::RivePuppet() : m_impl(std::make_unique<Impl>()) {}

RivePuppet::~RivePuppet()
{
	// 描画に使う物を先に手放す。共有の描画は、最後に持っていた物が手放した時に消える。
	if (m_impl)
	{
		m_impl->machine.reset();
		m_impl->artboard.reset();
		m_impl->file.reset();
		m_impl->target.reset();
		m_impl->shared.reset();
	}
}

bool RivePuppet::LoadFile(const std::string& pathUtf8, std::string& outError)
{
	m_impl->path = Utf8ToPath(pathUtf8);
	if (!std::filesystem::exists(m_impl->path)) { outError = "rive file not found: " + pathUtf8; return false; }
	if (!ReadRiveBytes(m_impl->path, m_impl->bytes))
	{
		outError = "not a rive file: " + pathUtf8;
		m_impl->bytes.clear();
		return false;
	}
	return true;
}

bool RivePuppet::IsLoaded() const { return m_impl->Ready() || !m_impl->bytes.empty(); }

bool RivePuppet::Prepare(std::string& outError)
{
	if (m_impl->Ready()) return true;
	if (m_impl->failed) { outError = m_impl->failReason; return false; }
	return m_impl->Import(outError);
}

bool RivePuppet::IsReady() const { return m_impl->Ready(); }

bool RivePuppet::HasNumber(const char* name) const { return m_impl->machine && m_impl->machine->getNumber(name); }
bool RivePuppet::HasBool(const char* name) const { return m_impl->machine && m_impl->machine->getBool(name); }
bool RivePuppet::HasTrigger(const char* name) const { return m_impl->machine && m_impl->machine->getTrigger(name); }

bool RivePuppet::SetNumber(const char* name, float value)
{
	if (!m_impl->machine) { m_impl->pendingNumbers[name] = value; return true; }
	if (auto* n = m_impl->machine->getNumber(name)) { n->value(value); return true; }
	return false;
}

bool RivePuppet::SetBool(const char* name, bool value)
{
	if (!m_impl->machine) { m_impl->pendingBools[name] = value; return true; }
	if (auto* b = m_impl->machine->getBool(name)) { b->value(value); return true; }
	return false;
}

bool RivePuppet::FireTrigger(const char* name)
{
	if (!m_impl->machine) { m_impl->pendingTriggers.emplace_back(name); return true; }
	if (auto* t = m_impl->machine->getTrigger(name)) { t->fire(); return true; }
	return false;
}

void RivePuppet::Advance(float seconds)
{
	if (!m_impl->machine) return;
	m_impl->machine->advanceAndApply(seconds);
}

// 描画先へ、アートボード（左上原点・+Y 下）を写して描く。Render / RenderFit の共通部分。
// xf6 があればその行列（Mat2D の 6 要素）で、無ければ (centerX, centerY, viewSize) の範囲を正方形の描画先へ写す。
bool RivePuppet::DrawArtboard(ID3D12GraphicsCommandList* cmd, ID3D12Resource* target,
	uint32_t width, uint32_t height, const float* xf6, float centerX, float centerY, float viewSize,
	uint64_t frameNumber, uint64_t safeFrameNumber, std::string& outError)
{
	Impl& s = *m_impl;
	if (s.failed || !cmd || !target || width == 0 || height == 0) return false;
	if (!s.Ready() && !s.Import(outError)) return false;
	RenderContext* context = s.shared->context.get();

	auto* impl = context->static_impl_cast<RenderContextD3D12Impl>();
	if (!s.target || s.targetResource != target || s.targetWidth != width || s.targetHeight != height)
	{
		s.target = impl->makeRenderTarget(width, height);
		s.target->setTargetTexture(ComPtr<ID3D12Resource>(target));
		s.targetResource = target;
		s.targetWidth = width;
		s.targetHeight = height;
	}

	const float W = s.artboard->width(), H = s.artboard->height();
	Mat2D xf;
	if (xf6)
	{
		xf = Mat2D(xf6[0], xf6[1], xf6[2], xf6[3], xf6[4], xf6[5]);
	}
	else
	{
		// アートボード（左上原点・+Y 下）→ 描画先。(centerX, centerY) は中心原点・+Y 上。
		const float k = static_cast<float>(width) / (viewSize > 1.0f ? viewSize : 1.0f);
		const float tx = static_cast<float>(width) * 0.5f - k * (W * 0.5f + centerX);
		const float ty = static_cast<float>(height) * 0.5f - k * (H * 0.5f - centerY);
		xf = Mat2D(k, 0.0f, 0.0f, k, tx, ty);
	}

	RenderContext::FrameDescriptor frame;
	frame.renderTargetWidth = width;
	frame.renderTargetHeight = height;
	frame.loadAction = LoadAction::clear;
	frame.clearColor = 0x00000000;
	context->beginFrame(frame);
	{
		RiveRenderer renderer(context);
		renderer.save();
		renderer.transform(xf);
		s.artboard->draw(&renderer);
		renderer.restore();
	}

	// コピーも描画もエンジンのコマンドリスト1本へ積む（copyComandList = nullptr）。
	RenderContextD3D12Impl::CommandLists lists{ nullptr, cmd };
	RenderContext::FlushResources flush;
	flush.renderTarget = s.target.get();
	flush.externalCommandBuffer = &lists;
	flush.currentFrameNumber = (std::max)(frameNumber, uint64_t(1));
	flush.safeFrameNumber = (std::min)(safeFrameNumber, flush.currentFrameNumber - 1);
	context->flush(flush);
	return true;
}

bool RivePuppet::Render(ID3D12Device* device, ID3D12GraphicsCommandList* cmd, ID3D12Resource* target, uint32_t size,
	float centerX, float centerY, float viewSize, uint64_t frameNumber, uint64_t safeFrameNumber, std::string& outError)
{
	(void)device;
	return DrawArtboard(cmd, target, size, size, nullptr, centerX, centerY, viewSize, frameNumber, safeFrameNumber, outError);
}

bool RivePuppet::RenderFit(ID3D12Device* device, ID3D12GraphicsCommandList* cmd, ID3D12Resource* target, uint32_t width, uint32_t height,
	uint64_t frameNumber, uint64_t safeFrameNumber, std::string& outError)
{
	(void)device;
	Impl& s = *m_impl;
	if (s.failed || !cmd || !target || width == 0 || height == 0) return false;
	// 取り込まないとアートボードの大きさが分からないので、先に取り込む
	if (!s.Ready() && !s.Import(outError)) return false;
	const Mat2D m = FitTransform(*s.artboard, width, height);
	const float xf[6] = { m[0], m[1], m[2], m[3], m[4], m[5] };
	return DrawArtboard(cmd, target, width, height, xf, 0.0f, 0.0f, 0.0f, frameNumber, safeFrameNumber, outError);
}

float RivePuppet::ArtboardWidth() const { return m_impl->artboard ? m_impl->artboard->width() : 0.0f; }
float RivePuppet::ArtboardHeight() const { return m_impl->artboard ? m_impl->artboard->height() : 0.0f; }
