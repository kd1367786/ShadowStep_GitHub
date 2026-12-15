#include "SceneManager.h"
#include "Framework/Core/ExceptionDiagnostics.h"
#include "Framework/Scene/Loading/SceneAssetWarmup.h"
#include "Framework/Scene/Loading/SceneTransitionIris.h"

using namespace SceneLoading;

#include <cstdarg>
#include <cstring>
#include <deque>

#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Debug/CpuScopeProfiler.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/Core/Logger.h"
#include "Framework/Core/JobSystem.h"
#include "Framework/Runtime/RuntimePlainFogSettings.h"
#include "Framework/Runtime/RuntimeShadowQuery.h"
#include "Framework/Asset/AssetMeta.h"
#include "Framework/Core/ProjectSettingsBridge.h"
#include "Framework/Runtime/UserSettings.h"
#include "Framework/Runtime/RuntimeDisplaySettings.h"

// シーン切り替えの記録。AssetCache/SceneChangeLog.txt へ1行ずつ追記する（起動ごとに作り直す）。
// 「ゲームオーバー後にタイトルへ戻った」のような、まれにしか起きない切り替えの原因を後から追うため、
// ログ設定に関係なく常に残す。切り替え1回につき数行なので重さは無い。
namespace
{
	void AppendSceneChangeLog(const char* format, ...)
	{
		static std::mutex s_mutex;
		static FILE* s_file = []() -> FILE*
		{
			std::error_code ec;
			std::filesystem::create_directories("AssetCache", ec);
			FILE* f = nullptr;
			if (fopen_s(&f, "AssetCache/SceneChangeLog.txt", "wb") != 0) return nullptr;
			return f;
		}();
		if (!s_file) return;

		char message[1024];
		va_list args;
		va_start(args, format);
		vsnprintf(message, sizeof(message), format, args);
		va_end(args);

		static const auto s_start = std::chrono::steady_clock::now();
		const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - s_start).count();
		std::lock_guard<std::mutex> lock(s_mutex);
		std::fprintf(s_file, "%9.3f  %s\n", t, message);
		std::fflush(s_file);
	}

	// 切り替えの段が進むたびに、前の段にかかった時間とそこで読んだ画像の量を残す。
	// 「ロードが長い」と感じた時、どの段が長いかをこの記録だけで切り分けられるようにする。
	void LogTransitionStep(const char* step)
	{
		static const char* s_step = "none";
		static auto s_begin = std::chrono::steady_clock::now();
		static Texture::LoadStats s_stats;
		if (std::strcmp(s_step, step) == 0) return;

		const auto now = std::chrono::steady_clock::now();
		const Texture::LoadStats stats = Texture::GetLoadStats();
		if (std::strcmp(s_step, "none") != 0)
		{
			AppendSceneChangeLog("  %-12s %6.2f s  textures=%u (%.0f MB, %.2f s, rebuilt=%u)", s_step,
				std::chrono::duration<double>(now - s_begin).count(), stats.files - s_stats.files,
				static_cast<double>(stats.bytes - s_stats.bytes) / (1024.0 * 1024.0),
				(stats.milliseconds - s_stats.milliseconds) / 1000.0, stats.cacheBuilds - s_stats.cacheBuilds);
		}
		s_step = step;
		s_begin = now;
		s_stats = stats;
	}
}

SceneManager& SceneManager::Instance()
{
	static SceneManager instance;
	return instance;
}


namespace
{
	constexpr uint64_t kSceneGpuSafeTimeoutMs = 15000ull;
	constexpr float kTransitionSignalTimeoutSeconds = 10.0f;
	constexpr float kAsyncSceneLoadTimeoutSeconds = 60.0f;


#if USE_BULLET_PHYSICS
	struct ColliderWarmupQueueState
	{
		std::mutex mutex;
		std::deque<std::shared_ptr<ModelData>> queue;
		std::unordered_set<const ModelData*> queued;
		// キューを処理するバックグラウンドジョブが動いているか。空になったらジョブは終わる。
		bool workerActive = false;
	};

	void RunStaticColliderWarmupJob();

	ColliderWarmupQueueState& GetColliderWarmupQueueState()
	{
		// Process-lifetime cache worker. ModelData/AssetsDX12 are also process-lifetime caches.
		static ColliderWarmupQueueState* state = new ColliderWarmupQueueState();
		return *state;
	}

	void EnqueueStaticColliderWarmup(const std::shared_ptr<ModelData>& modelData, bool highPriority = false)
	{
		if (!modelData) return;
		auto& state = GetColliderWarmupQueueState();
		bool startWorker = false;
		{
			std::lock_guard<std::mutex> lock(state.mutex);
			if (!state.queued.emplace(modelData.get()).second)
			{
				// Runtime側からGround等の優先要求が来たら、既にStartup queueにある項目も前へ移す。
				if (highPriority)
				{
					const auto found = std::find_if(state.queue.begin(), state.queue.end(),
						[&](const std::shared_ptr<ModelData>& queued) { return queued.get() == modelData.get(); });
					if (found != state.queue.end())
					{
						std::shared_ptr<ModelData> promoted = std::move(*found);
						state.queue.erase(found);
						state.queue.push_front(std::move(promoted));
					}
				}
				return;
			}
			if (highPriority) state.queue.push_front(modelData);
			else state.queue.push_back(modelData);
			if (!state.workerActive)
			{
				state.workerActive = true;
				startWorker = true;
			}
		}
		if (!startWorker) return;

		// Bullet の BVH 構築は重く、やっておくと速くなるだけの先読みなので Low（バックグラウンドモード）で動かす。
		// CPU 優先度だけでなく I/O・メモリ優先度も下がるので、Iris アニメーションのカクつきを防げる。
		(void)JobSystem::Instance().RunBackground("StaticColliderWarmup", BackgroundPriority::Low, &RunStaticColliderWarmupJob);
	}

	void RunStaticColliderWarmupJob()
	{
		auto& q = GetColliderWarmupQueueState();
		auto& jobs = JobSystem::Instance();
		for (;;)
		{
			std::shared_ptr<ModelData> data;
			{
				std::lock_guard<std::mutex> lock(q.mutex);
				if (q.queue.empty() || jobs.IsBackgroundStopRequested())
				{
					// 次の Enqueue でジョブを立て直せるよう、終わる前にフラグを戻す。
					q.workerActive = false;
					return;
				}
				data = std::move(q.queue.front());
				q.queue.pop_front();
			}
			// Never START a large Bullet BVH while Iris Out/In is moving. Once a build has
			// started Bullet cannot be safely pre-empted, so avoiding the start is much more
			// effective than trying to throttle it after the fact. The player transition uses
			// a safe temporary ground until these background colliders become ready.
			while (g_pauseAssetWarmupForVisibleTransition.load(std::memory_order_relaxed)
				&& !jobs.IsBackgroundStopRequested())
			{
				::Sleep(2);
			}
			if (!data || jobs.IsBackgroundStopRequested()) continue;
			try
			{
				// The function keeps the expensive immutable triangle/BVH base in EngineCore's
				// process cache. The returned scaled wrapper is disposable.
				btCollisionShape* wrapper = Physics::BuildCachedStaticTriangleMeshShapeFromModelData(data, true);
				delete wrapper;
			}
			catch (...) { Debug::LogCaughtExceptionNoThrow("SceneManager", "物理メッシュの先読み"); }
		}
	}
#endif
	double CpuNowMsForSceneManager()
	{
		static LARGE_INTEGER freq = []()
		{
			LARGE_INTEGER f{};
			QueryPerformanceFrequency(&f);
			return f;
		}();

		LARGE_INTEGER now{};
		QueryPerformanceCounter(&now);
		return (static_cast<double>(now.QuadPart) * 1000.0) / static_cast<double>(freq.QuadPart);
	}

	bool DrainDx12ForImmediateSceneMutation(uint32_t timeoutMs)
	{
		auto& dev = Dx12Device::Instance();
		const uint64_t start = static_cast<uint64_t>(::GetTickCount64());
		auto elapsedMs = [&]() -> uint64_t
		{
			return static_cast<uint64_t>(::GetTickCount64()) - start;
		};

		for (int guard = 0; guard < 8 && dev.IsUploadBatchActive(); ++guard)
		{
			const UINT64 uploadFence = dev.EndUploadBatch();
			if (uploadFence != 0)
			{
				while (dev.GetCompletedUploadFenceValue() < uploadFence)
				{
					if (elapsedMs() > timeoutMs)
						return false;
					::Sleep(1);
				}
			}
		}

		if (dev.GetUploadCmdListIfOpen())
		{
			const UINT64 uploadFence = dev.EndUploadCommands();
			if (uploadFence != 0)
			{
				while (dev.GetCompletedUploadFenceValue() < uploadFence)
				{
					if (elapsedMs() > timeoutMs)
						return false;
					::Sleep(1);
				}
			}
		}

		const uint64_t elapsed = elapsedMs();
		const uint32_t remaining = (elapsed < timeoutMs)
			? static_cast<uint32_t>(timeoutMs - elapsed)
			: 1u;

		return dev.WaitForGpu(remaining);
	}


	bool HasTransitionRuntimeSceneContent(BaseScene* scene)
	{
		if (!scene) return false;
		return !scene->GetGameObjects().empty() || !scene->GetECSGameObjects().empty();
	}

	float Clamp01ForSceneTransition(float v)
	{
		return (std::max)(0.0f, (std::min)(1.0f, v));
	}

	ScenePtr CreateFallbackEmptyScene(SceneId requestedId, const char* reason)
	{
		Debug::Logger::Instance().Warn(
			"SceneManager",
			"SceneFactory could not create requested scene. id=%u reason=%s. Empty fallback scene was created so the editor stays usable.",
			static_cast<unsigned int>(requestedId),
			reason ? reason : "unknown");

		auto scene = SceneFactory::MakeScenePtr(new BaseScene());
		if (scene)
		{
			scene->SetSceneRegistrationInfo(
				requestedId,
				0ull,
				"fallback_empty",
				"Fallback Empty Scene",
				"BuiltIn");
		}
		return scene;
	}

	void ClearSharedSceneLighting()
	{
		auto& standard = ShaderManager::Instance().Standard();
		standard.ClearAdditionalLights();
		standard.ClearLocalEnvironmentZones();

		// PointFogはStandardShaderとは別のRuntimePlainFogSettings共有配列を使う。
		// Scene切替時にここを消さないと、旧StageのFogが新Worldの最初の描画へ
		// 1～数フレーム持ち越される。
		RuntimePlainFogSettings::ClearPointFogs();
	}
}

void SceneManager::RequestStaticColliderWarmup(const std::shared_ptr<ModelData>& modelData, bool highPriority)
{
#if USE_BULLET_PHYSICS
	EnqueueStaticColliderWarmup(modelData, highPriority);
#else
	(void)modelData;
	(void)highPriority;
#endif
}

void SceneManager::StartColdStartupAssetWarmup()
{
	// Explicit first destinations have priority over the previous-process hint. Running two cold
	// warmup workers at once made HDD/SSD reads and model-cache mutexes compete exactly while the
	// title was trying to become interactive. The recent manifest is only used immediately when
	// there is no explicit startup destination.
	std::vector<std::string> scenePaths = LoadStartupPrefetchScenePaths();
	for (const std::string& configured : scenePaths) RegisterStartupPrefetchScenePath(configured);
	if (scenePaths.empty()) StartAssetPathFileCacheWarmup(LoadRecentSceneAssetManifest());

	const std::string recentScenePath = LoadRecentSceneRuntimePath();
	if (!recentScenePath.empty())
	{
		const std::string recentKey = NormalizeSceneWarmupPath(recentScenePath);
		bool duplicate = false;
		for (const std::string& configured : scenePaths)
		{
			if (NormalizeSceneWarmupPath(configured) == recentKey) { duplicate = true; break; }
		}
		if (!duplicate) scenePaths.push_back(recentScenePath);
	}
	if (scenePaths.empty()) return;

	// Cold-cache import is opportunistic background work. Low priority runs in Windows background
	// mode so both CPU and storage I/O yield to the title/transition render path on a cold process.
	(void)JobSystem::Instance().RunBackground("StartupScenePrefetch", BackgroundPriority::Low,
		[scenePaths = std::move(scenePaths)]()
	{
		std::unordered_set<std::string> seen;
		for (const std::string& scenePath : scenePaths)
		{
			if (JobSystem::Instance().IsBackgroundStopRequested()) return;
			if (scenePath.empty() || !seen.emplace(scenePath).second) continue;

			// The scene .json.meta is intentionally tiny and already records direct asset
			// dependencies. Use it first so cold startup can begin model/texture cache priming
			// without parsing the multi-MB source JSON.
			const auto metaDeps = AssetMeta::GetRecordedDependencies(Win32PathUtils::Utf8ToFsPath(scenePath));
			if (!metaDeps.empty())
			{
				std::vector<std::string> metaPaths;
				metaPaths.reserve(metaDeps.size());
				for (const auto& dep : metaDeps) metaPaths.push_back(Win32PathUtils::FsPathToUtf8Generic(dep));
				metaPaths = PrioritizeSceneWarmupPaths(std::move(metaPaths));
				EnqueueSceneGpuWarmupModels(scenePath, metaPaths);
				WarmAssetPathsBlocking(metaPaths);
			}

			if (!SaveLoad::PrimeSceneRuntimeCache(scenePath)) continue;
			if (const auto compiled = SaveLoad::LoadSceneRuntimeCacheShared(scenePath))
			{
				auto prioritized = PrioritizeCompiledSceneWarmupPaths(*compiled);
				EnqueueSceneGpuWarmupModels(scenePath, prioritized);
				WarmAssetPathsBlocking(prioritized);
			}
		}
	});
}


void SceneManager::ProcessColdStartupGpuWarmup()
{
	// Persistent CPU/meta caches are prepared on workers. GPU resource creation itself stays on
	// the render/main thread, but is spread across title frames and submitted without a fence wait.
	// This keeps the title responsive and makes the first gameplay scene switch reuse AssetsDX12 entries.
	if (!Dx12Device::Instance().GetDevice() || !Dx12Device::Instance().GetCommandQueue()) return;
	if (m_coldGpuWarmupDelayFrames > 0u) { --m_coldGpuWarmupDelayFrames; return; }

	// A ChangeScene request is normally issued from the current Scene near the end of the frame.
	// m_transitionPhase therefore stays None until the next SceneManager::Update(). Without this
	// guard, the cold GPU warmer could start one more first-use model upload on that exact next
	// frame before UpdateTransition() enters FadeOut, producing a visible hitch at IrisOut start.
	if (m_hasSceneRequest) return;
	if (m_switchState != AsyncSwitchState::None) return;
	if (Dx12Device::Instance().IsUploadBatchActive()) return;
	// Never create a new GPU model while Iris Out/In is visibly animating. A single first-use
	// resource creation can take longer than the nominal per-frame budget and would look like the
	// transition animation froze. Warm while the title is idle, or while the iris is fully closed.
	const bool titleIdleWarmup = (m_transitionPhase == TransitionPhase::None && m_currentSceneId == m_startupSceneId);
	const bool coveredLoadingWarmup = (m_transitionPhase == TransitionPhase::Loading);
	if (!titleIdleWarmup && !coveredLoadingWarmup) return;

	const auto begin = std::chrono::steady_clock::now();
	constexpr double kBudgetMs = 4.0;
	constexpr int kMaxModelsPerFrame = 1;
	int loadedThisFrame = 0;

	while (loadedThisFrame < kMaxModelsPerFrame)
	{
		std::string key;
		ColdGpuWarmupEntry entry;
		{
			std::lock_guard<std::mutex> lock(g_coldGpuWarmupMutex);
			if (g_coldGpuWarmupQueue.empty()) break;
			const size_t scanCount = g_coldGpuWarmupQueue.size();
			bool foundReady = false;
			for (size_t i = 0; i < scanCount; ++i)
			{
				std::string candidate = std::move(g_coldGpuWarmupQueue.front());
				g_coldGpuWarmupQueue.pop_front();
				auto it = g_coldGpuWarmupEntries.find(candidate);
				if (it == g_coldGpuWarmupEntries.end()) continue;
				if (IsAssetCpuWarmReadyNonBlocking(it->second.path))
				{
					key = candidate;
					entry = it->second;
					foundReady = true;
					break;
				}
				g_coldGpuWarmupQueue.push_back(std::move(candidate));
			}
			if (!foundReady) break;
		}

		std::string resolved = Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(entry.path.c_str());
		if (resolved.empty()) resolved = entry.path;
		std::error_code ec;
		const bool exists = std::filesystem::is_regular_file(Win32PathUtils::Utf8ToFsPath(resolved), ec) && !ec;
		UINT64 fence = 0;
		bool success = !exists;
		if (exists)
		{
			try
			{
				auto& dev = Dx12Device::Instance();
				dev.BeginUploadBatch();
				auto model = AssetsDX12::Instance().LoadModel(Win32PathUtils::Utf8ToFsPath(resolved));
				fence = dev.EndUploadBatch();
				success = static_cast<bool>(model);
#if USE_BULLET_PHYSICS
				// GPU/model warmup is safe during Title idle, but a Bullet BVH build is not
				// pre-emptible. Let sys_PhysicsCollider request it only after the destination
				// Scene owns runtime physics; the transition-safe ground fallback avoids waiting.
				(void)model;
#endif
			}
			catch (...)
			{
				if (Dx12Device::Instance().IsUploadBatchActive()) fence = Dx12Device::Instance().EndUploadBatch();
				success = false;
			}
		}

		{
			std::lock_guard<std::mutex> lock(g_coldGpuWarmupMutex);
			g_coldGpuWarmupEntries.erase(key);
			g_coldGpuWarmupLoaded.insert(key);
			for (const std::string& scene : entry.scenes)
			{
				auto pending = g_coldGpuWarmupScenePending.find(scene);
				if (pending != g_coldGpuWarmupScenePending.end() && pending->second > 0u) --pending->second;
				if (fence != 0) g_coldGpuWarmupSceneFence[scene] = (std::max)(g_coldGpuWarmupSceneFence[scene], fence);
			}
		}

		++loadedThisFrame;
		const double elapsedMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
		if (elapsedMs >= kBudgetMs) break;
		(void)success;
	}
}

void SceneManager::RequestChangeScene(SceneId id)
{
	SceneTransitionDesc desc;
	RequestChangeSceneWithJson(id, std::string(), desc);
}

void SceneManager::RequestChangeScene(SceneId id, const SceneTransitionDesc& desc)
{
	RequestChangeSceneWithJson(id, std::string(), desc);
}

void SceneManager::RequestChangeSceneWithJson(SceneId id, const std::string& sceneJsonPath)
{
	SceneTransitionDesc desc;
	RequestChangeSceneWithJson(id, sceneJsonPath, desc);
}

void SceneManager::RequestChangeSceneWithJson(SceneId id, const std::string& sceneJsonPath, const SceneTransitionDesc& desc)
{
	// 右クリック入力などで同一フレームに何度も呼ばれても、切替中に多重予約しない。
	if (IsSwitching() || m_hasSceneRequest)
	{
		AppendSceneChangeLog("request IGNORED (switching=%d pending=%d) id=%u json=%s  current id=%u json=%s",
			IsSwitching() ? 1 : 0, m_hasSceneRequest ? 1 : 0, static_cast<unsigned>(id), sceneJsonPath.c_str(),
			static_cast<unsigned>(m_currentSceneId), m_currentSceneJsonPath.c_str());
		return;
	}
	AppendSceneChangeLog("request id=%u json=%s flow=%s  current id=%u json=%s",
		static_cast<unsigned>(id), sceneJsonPath.c_str(), desc.flowSceneJsonPath.c_str(),
		static_cast<unsigned>(m_currentSceneId), m_currentSceneJsonPath.c_str());

	// シーン切替でMouseCursor管理Entityが破棄される前に、OS側の固定/非表示を戻す。
	// 次シーンで必要なら、次シーン側のcmp_MouseCursor Cueが再度HideAndLockする。
	MOUSE.ForceReleaseCursorCapture(true);
	m_inputSuppressFrames = (std::max)(m_inputSuppressFrames, 2u);

	m_nextSceneId = id;
	m_nextSceneJsonPath = sceneJsonPath;
	m_transitionDesc = desc;
	const bool hasMovingTransitionVisual =
		desc.type != SceneTransitionType::Cut ||
		!desc.flowSceneJsonPath.empty() ||
		!desc.transitionSceneJsonPath.empty() ||
		!desc.loadingSceneJsonPath.empty();
	if (hasMovingTransitionVisual)
	{
		g_pauseAssetWarmupForVisibleTransition.store(true, std::memory_order_relaxed);
	}
	// A completed Cut keeps m_asyncLoadConsumed=true because it has no FadeIn cleanup phase.
	// A newly accepted request always starts a fresh one-shot preload lifecycle.
	m_asyncLoadConsumed = false;
	m_fadeOutAdvanceSignaled = false;
	m_loadingAdvanceSignaled = false;
	m_finishSignaled = false;
	m_hasSceneRequest = true;

	// Start CPU JSON I/O/parse as soon as the request is issued instead of waiting for the next
	// transition phase. This gives FadeOut/custom presentation time to hide the disk work and also
	// lets Cut transitions stay responsive while their JSON is prepared in the background.
	if (m_transitionDesc.asyncCpuLoad && !m_asyncLoadStarted && !m_asyncLoadConsumed)
	{
		StartAsyncSceneLoad(m_nextSceneId, m_nextSceneJsonPath);
	}
}

void SceneManager::RequestChangeSceneCut(SceneId id)
{
	RequestChangeSceneCutWithJson(id, std::string());
}

void SceneManager::RequestChangeSceneCutWithJson(SceneId id, const std::string& sceneJsonPath)
{
	SceneTransitionDesc desc;
	desc.type = SceneTransitionType::Cut;
	desc.asyncCpuLoad = true;
	desc.showLoadingBar = false;
	RequestChangeSceneWithJson(id, sceneJsonPath, desc);
}

void SceneManager::SignalTransitionFadeOutAdvance()
{
	if (m_transitionPhase == TransitionPhase::FadeOut)
	{
		m_fadeOutAdvanceSignaled = true;
	}
}

void SceneManager::SignalTransitionLoadingAdvance()
{
	// IrisOut完了と同じフレームで FadeOutAdvance -> LoadingAdvance が連続実行されても、
	// 次フレームのLoadingへ確実に引き継げるようFadeOut中の先行シグナルもラッチする。
	// これによりノード側で固定秒数待つ必要がなくなり、遷移の無駄な停止感をなくす。
	if (m_transitionPhase == TransitionPhase::FadeOut ||
		m_transitionPhase == TransitionPhase::Loading ||
		m_transitionPhase == TransitionPhase::Switching)
	{
		m_loadingAdvanceSignaled = true;
	}
}

bool SceneManager::IsTransitionWaitingForFadeOutSignal() const
{
	if (m_transitionPhase == TransitionPhase::FadeOut && m_transitionDesc.waitForFadeOutSignal)
	{
		return m_transitionAlpha >= 1.0f && !m_fadeOutAdvanceSignaled;
	}
	return false;
}

bool SceneManager::IsTransitionWaitingForLoadingSignal() const
{
	if (m_transitionPhase == TransitionPhase::Loading && m_transitionDesc.waitForLoadingSignal)
	{
		const bool minTimeElapsed = m_transitionTimer >= (std::max)(0.0f, m_transitionDesc.minLoadingSeconds);
		return minTimeElapsed && !m_loadingAdvanceSignaled;
	}
	return false;
}

bool SceneManager::IsTransitionWaitingForSignal() const
{
	return IsTransitionWaitingForFadeOutSignal() || IsTransitionWaitingForLoadingSignal();
}

void SceneManager::SignalTransitionFinish()
{
	m_finishWaitStartTick = 0;
	m_finishWaitWarned = false;
	// Finishは「演出Worldをもう消してよい」という許可信号。
	// Scene生成・アップロード待ちでFadeInへ入る前にノードが実行されても無視すると、
	// その後 FadeIn完了待ちで止まり続けるため、Loading/Switching/FadeIn中はラッチしておく。
	if (m_transitionPhase == TransitionPhase::Loading ||
		m_transitionPhase == TransitionPhase::Switching ||
		m_transitionPhase == TransitionPhase::FadeIn)
	{
		m_finishSignaled = true;
	}
}

bool SceneManager::IsTransitionWaitingForFinishSignal() const
{
	if (m_transitionPhase != TransitionPhase::FadeIn || !m_transitionDesc.waitForFinishSignal)
	{
		return false;
	}
	const float duration = (std::max)(0.001f, m_transitionDesc.fadeInSeconds);
	const float t = (std::min)(1.0f, m_transitionTimer / duration);
	return t >= 1.0f && !m_finishSignaled;
}

bool SceneManager::IsTransitionFadeInVisualReady() const
{
	// sys_RenderTransformが存在する通常Sceneは、TerrainのMesh + Base/Normal Atlas +
	// Weight Mapまで揃った時点で明示的にReadyを報告する。Pluginを持たない空Scene等では
	// 6回のcovered PreDrawをフォールバックにして黒画面へ閉じ込めない。
	const bool rendererResourcesReady = m_currentSceneVisualResourcesReported
		? m_currentSceneVisualResourcesReady
		: (m_fadeInPreparedDrawFrames >= 6u);
	// 壊れたAssetが永久にReadyにならない場合でも入力不能へ閉じ込めない最終保険。
	const bool rendererReadyOrSafetyTimeout = rendererResourcesReady || m_fadeInPreparedDrawFrames >= 180u;

	return m_transitionPhase == TransitionPhase::FadeIn
		&& m_switchState == AsyncSwitchState::None
		&& m_currentScene != nullptr
		&& m_fadeInVisualWarmupFrames == 0u
		&& m_currentScene->IsTransitionVisualContentReady()
		&& rendererReadyOrSafetyTimeout
		&& !IsCurrentScenePresentationHeld()
		&& m_fadeInPreparedDrawFrames >= 2u;
}

namespace
{
	// HoldCurrentScenePresentation で待てる上限。初回起動（キャッシュ無し・Debugビルド）で
	// 地形コライダーと草の配置を作る時間を十分に覆い、それでも終わらない時は諦めて見せる。
	constexpr uint64_t kPresentationHoldMaxMs = 45000ull;
}

void SceneManager::HoldCurrentScenePresentation(const ECS::World* world, float holdSeconds)
{
	if (!world || !m_currentScene || world != &m_currentScene->GetECS()) return;
	if (!std::isfinite(holdSeconds) || holdSeconds <= 0.0f) return;
	const uint64_t now = static_cast<uint64_t>(::GetTickCount64());
	if (m_presentationHoldStartTick == 0)
	{
		m_presentationHoldStartTick = now;
		Debug::Logger::Instance().Info("SceneManager", "Presentation held: scene content is still being prepared.");
	}
	const uint64_t until = now + static_cast<uint64_t>(holdSeconds * 1000.0f);
	if (until > m_presentationHoldUntilTick) m_presentationHoldUntilTick = until;
}

void SceneManager::HoldCurrentScenePresentation(const ECS::World* world, float holdSeconds, float progress01)
{
	if (!world || !m_currentScene || world != &m_currentScene->GetECS()) return;
	HoldCurrentScenePresentation(world, holdSeconds);
	if (std::isfinite(progress01))
		m_presentationHoldProgress = (std::max)(m_presentationHoldProgress, (std::clamp)(progress01, 0.0f, 1.0f));
}

bool SceneManager::IsCurrentScenePresentationHeld() const
{
	if (m_presentationHoldUntilTick == 0) return false;
	const uint64_t now = static_cast<uint64_t>(::GetTickCount64());
	if (now >= m_presentationHoldUntilTick) return false;
	return now - m_presentationHoldStartTick < kPresentationHoldMaxMs;
}

bool SceneManager::IsTransitionFadeInHolding() const
{
	// FadeIn の時計（m_transitionTimer）は、本編を見せられるようになるまで 0 のまま進まない。
	return m_transitionPhase == TransitionPhase::FadeIn && m_transitionTimer <= 0.0f;
}

void SceneManager::ReportCurrentSceneVisualResourcesReady(const ECS::World* world, bool ready)
{
	if (!world || !m_currentScene || world != &m_currentScene->GetECS()) return;
	m_currentSceneVisualResourcesReported = true;
	m_currentSceneVisualResourcesReady = ready;
}

bool SceneManager::IsCurrentScenePresentationReady(const ECS::World* world) const
{
	if (!world || !m_currentScene || world != &m_currentScene->GetECS()) return false;
	if (!m_currentScene->IsTransitionVisualContentReady()) return false;

	// Scene切替中の新Sceneは、covered PreDrawとTerrain/GPU準備を終えた瞬間まで
	// StageStartを発火させない。これで開始カメラだけ先に進むことがない。
	if (m_transitionPhase == TransitionPhase::FadeIn)
	{
		return IsTransitionFadeInVisualReady();
	}
	if (m_transitionPhase == TransitionPhase::Loading ||
		m_transitionPhase == TransitionPhase::Switching)
	{
		return false;
	}

	// F5で現在Stageを直接開始する場合も、最初のPostUpdateでRendererからReadyが
	// 報告されるまでは1フレーム待つ。Terrainが無いSceneはRenderTransformがtrueを報告する。
	return m_currentSceneVisualResourcesReported && m_currentSceneVisualResourcesReady
		&& !IsCurrentScenePresentationHeld();
}

void SceneManager::SetTransitionMainSceneSuppressed(bool suppressed)
{
	if (m_transitionPhase == TransitionPhase::None)
	{
		m_transitionMainSceneSuppressed = false;
		return;
	}
	m_transitionMainSceneSuppressed = suppressed;
}

bool SceneManager::ShouldBlockInputForWorld(const ECS::World* world) const
{
	if (!world || !m_currentScene)
	{
		return false;
	}
	if (world != &m_currentScene->GetECS())
	{
		// 遷移演出World自体はSlide/Timerなどを進める必要があるため、現在Sceneだけを止める。
		return false;
	}
	if (m_inputSuppressFrames > 0)
	{
		return true;
	}
	// F5直後やStage切替直後、Terrain等がまだ描画不能な間は入力も受け付けない。
	// StageStart Signalも同じReady条件で待つため、画面と操作開始が同じ瞬間に揃う。
	if (!IsCurrentScenePresentationReady(world))
	{
		return true;
	}

	switch (m_transitionPhase)
	{
	case TransitionPhase::FadeOut:
	case TransitionPhase::Loading:
	case TransitionPhase::Switching:
		return true;
	case TransitionPhase::FadeIn:
		// FadeIn中、またはFinish待ち中は見た目だけ遷移先が出ていても内部的には切替中。
		// この状態で遷移先ボタンを押すと RequestChangeScene が IsSwitching() で捨てられるため、
		// Mouse/Collision2D入力そのものを止めて誤反応・無反応に見える状態を防ぐ。
		return m_transitionAlpha > 0.001f || (m_transitionDesc.waitForFinishSignal && !m_finishSignaled);
	case TransitionPhase::None:
	default:
		return false;
	}
}

bool SceneManager::IsSceneResourceMutationInProgress() const
{
	if (IsSwitching() || m_hasSceneRequest || m_pendingScene != nullptr || m_pendingUploadFence != 0)
	{
		return true;
	}

	for (const PendingDestroy& pending : m_pendingDestroys)
	{
		// fenceValue==0 の PendingDestroy はGPU待ち対象ではないので、
		// ImGuiのFontAtlas更新を永久に止めない。
		if (pending.fenceValue != 0)
		{
			return true;
		}
	}

	return false;
}

bool SceneManager::Init()
{
	Physics::PhysicsWorld::Instance().ClearAll();

	RequestChangeSceneCut(ResolveAvailableSceneId(m_startupSceneId));
	ApplySceneRequest();

	return true;
}

SceneId SceneManager::ResolveAvailableSceneId(SceneId preferred) const
{
	auto& factory = SceneFactory::Instance();
	if (factory.Find(preferred))
	{
		return preferred;
	}

	if (factory.Find(kDefaultSceneId))
	{
		return kDefaultSceneId;
	}

	const auto entries = factory.List();
	if (!entries.empty())
	{
		return entries.front().id;
	}

	return preferred;
}

void SceneManager::NotifyCurrentSceneContentReloaded(const BaseScene* scene)
{
	if (!scene || !m_currentScene || m_currentScene.get() != scene)
	{
		return;
	}

	BumpSceneChangeSerial();
	// 同一Sceneインスタンスへ別Stage JSONを読み直した場合も、前StageのTerrain Readyを
	// 引き継がない。次のPostUpdateで新しいTerrainがReadyを報告するまで開始演出を待つ。
	m_currentSceneVisualResourcesReported = false;
	m_currentSceneVisualResourcesReady = false;
	m_presentationHoldUntilTick = 0;
	m_presentationHoldStartTick = 0;
	m_presentationHoldProgress = -1.0f;
	m_inputSuppressFrames = (std::max)(m_inputSuppressFrames, 1u);
	Camera::ClearActiveCamera();
}

void SceneManager::BumpSceneChangeSerial()
{
	++m_sceneChangeSerial;

	// 日向判定の結果はワールド座標を持たず、Pushした順番の添字だけで受け渡す。
	// Scene切替後の最初のフレームがそのまま前Sceneの結果を読むと、
	// 影の中で開始したのに日向と判定され、日向判定に依存するゲーム側の処理が開始直後から進んでしまう。
	RuntimeShadowQuery::InvalidateResults();
}

void SceneManager::Update()
{
	CpuProfile profile{};
	const double updateStartMs = CpuNowMsForSceneManager();

	// 切り替え中のカクつきをどの段で起きたか追えるよう、段ごとに計測する（計測OFFなら何もしない）。
	{ Debug::CpuScope s("SceneManager/ProcessPendingDestroys"); ProcessPendingDestroys(); }
	{ Debug::CpuScope s("SceneManager/GarbageCollectUploadResources"); Dx12Device::Instance().GarbageCollectUploadResources(); }
	{ Debug::CpuScope s("SceneManager/ColdStartupGpuWarmup"); ProcessColdStartupGpuWarmup(); }

	{ Debug::CpuScope s("SceneManager/UpdateTransition"); UpdateTransition(DELTA_TIME); }
	{ Debug::CpuScope s("SceneManager/ApplySceneRequest"); ApplySceneRequest(); }
	switch (m_transitionPhase)
	{
	case TransitionPhase::FadeOut: LogTransitionStep("fade-out"); break;
	case TransitionPhase::Loading: LogTransitionStep("loading"); break;
	case TransitionPhase::Switching: LogTransitionStep("build-scene"); break;
	case TransitionPhase::FadeIn: LogTransitionStep(IsTransitionFadeInHolding() ? "prepare-draw" : "fade-in"); break;
	default: LogTransitionStep("none"); break;
	}
	PublishTransitionRuntimeState();
	{ Debug::CpuScope s("SceneManager/UpdateTransitionRuntimeScene"); UpdateTransitionRuntimeScene(DELTA_TIME); }

	const bool runSimulation = EditorRuntimeState::ShouldRunGameSimulation();
	const bool pauseByTransition = m_transitionDesc.pauseSimulation
		&& (m_transitionPhase == TransitionPhase::Loading || m_transitionPhase == TransitionPhase::Switching);
	// Loading/Switching中はアイリス等で画面が完全に閉じている。
	// この間に旧SceneのPreUpdate/EditorPreviewまで進めると、旧Scene側の遅延生成・
	// 物理/描画リソース更新が新Scene構築と競合し、切替時の引っ掛かりや旧Sceneの再公開を招く。
	// FadeOut中は閉じ切るまで旧Sceneを動かし、FadeInでは差し替え済みの新Sceneだけを動かす。
	const bool mainSceneFullyCovered =
		m_transitionPhase == TransitionPhase::Loading ||
		m_transitionPhase == TransitionPhase::Switching ||
		m_switchState != AsyncSwitchState::None;

	// 更新処理。
	// Edit中は、オブジェクト/ECSの本格的なゲームUpdateと物理Stepを止める。
	// ただし通常時のPreUpdateは通し、Deferred追加・削除反映・最低限の管理処理を進める。
	if (m_currentScene && !mainSceneFullyCovered)
	{
		double stageStartMs = CpuNowMsForSceneManager();
		m_currentScene->PreUpdate();
		profile.preUpdateMs = CpuNowMsForSceneManager() - stageStartMs;

		// 一括停止中もScene Update自体は通す。各Object/Entityの更新マスクで、
		// 個別に再開した対象だけを動かせるようにする。
		if (runSimulation && !pauseByTransition)
		{
			stageStartMs = CpuNowMsForSceneManager();
			m_currentScene->Update();
			profile.updateMs = CpuNowMsForSceneManager() - stageStartMs;

			stageStartMs = CpuNowMsForSceneManager();
			m_currentScene->PostUpdate();
			profile.postUpdateMs = CpuNowMsForSceneManager() - stageStartMs;
		}
		else if (!runSimulation)
		{
			// Edit中はゲーム本編Update/物理は止めるが、
			// ModelRendererのテストモーションなど、見た目の確認用プレビューだけは進める。
			stageStartMs = CpuNowMsForSceneManager();
			m_currentScene->EditorPreview();
			profile.updateMs = CpuNowMsForSceneManager() - stageStartMs;
		}
	}

	// Play中だけ物理を進める。Edit中は配置したプレイヤー/物理オブジェクトが勝手に動かない。
	const float gameplayDeltaTime = GamePauseState::ScaleGameplayDelta(DELTA_TIME);
	if (runSimulation && !pauseByTransition && m_switchState == AsyncSwitchState::None && m_transitionPhase != TransitionPhase::Loading && m_currentScene && !m_currentScene->IsGameplaySimulationStopped() && !GamePauseState::IsGameplayStopped() && gameplayDeltaTime > 0.0f)
	{
		const double physicsStartMs = CpuNowMsForSceneManager();
		Physics::PhysicsWorld::Instance().Step(gameplayDeltaTime);
		profile.physicsStepMs = CpuNowMsForSceneManager() - physicsStartMs;
	}

	if (m_inputSuppressFrames > 0)
	{
		--m_inputSuppressFrames;
	}

	profile.totalUpdateMs = CpuNowMsForSceneManager() - updateStartMs;
	m_lastCpuProfile = profile;
}

void SceneManager::CancelStuckSceneSwitch(const char* reason)
{
	AppendSceneChangeLog("WATCHDOG cancel reason=%s  current id=%u json=%s hasScene=%d",
		reason ? reason : "unknown", static_cast<unsigned>(m_currentSceneId), m_currentSceneJsonPath.c_str(),
		m_currentScene ? 1 : 0);
	Debug::Logger::Instance().Error(
		"SceneManager",
		"Scene switch was canceled because it stopped for too long. reason=%s",
		reason ? reason : "unknown");

	BaseScene::ClearNextSceneJsonLoadFile();

	// GPUアップロードがまだ完了していない可能性があるSceneは即破棄せず、
	// fence完了後に遅延破棄する。これで復帰時に旧Sceneを操作可能に戻す。
	if (m_pendingScene)
	{
		m_pendingScene->CancelIncrementalRuntimeLoad();
		if (m_pendingUploadFence != 0)
		{
			// Upload fence は通常のFrame fenceとは別なので、専用キューで待つ。
			m_pendingUploadDestroys.push_back(PendingDestroy{ std::move(m_pendingScene), m_pendingUploadFence });
		}
		else
		{
			m_pendingDestroys.push_back(PendingDestroy{ std::move(m_pendingScene), Dx12Device::Instance().GetLastSignaledFenceValue() });
		}
	}

	m_pendingUploadFence = 0;
	m_switchSafeFence = 0;
	ResetSwitchWaitTracking();
	m_switchState = AsyncSwitchState::None;
	m_deferredPhysicsResetForPendingScene = false;
	m_hasSceneRequest = false;
	m_pendingSceneJsonPath.clear();
	m_nextSceneJsonPath.clear();
	m_asyncLoadConsumed = false;
	m_fadeOutAdvanceSignaled = false;
	m_loadingAdvanceSignaled = false;
	m_finishSignaled = false;
	m_finishWaitStartTick = 0;
	m_finishWaitWarned = false;

	RestorePhysicsDebugAfterSwitch();

	// 起動直後に失敗して現在Sceneが無い場合でも、Editorを操作可能な空Sceneへ戻す。
	if (!m_currentScene)
	{
		auto fallback = CreateFallbackEmptyScene(kDefaultSceneId, "scene switch watchdog fallback");
		if (fallback)
		{
			PublishCurrentScene(std::move(fallback), kDefaultSceneId, std::string());
		}
	}

	Camera::ClearActiveCamera();
	Camera::EnsureFallbackCameraActive();
	MOUSE.ClearButtonStates();
	m_inputSuppressFrames = (std::max)(m_inputSuppressFrames, 2u);

	if (m_transitionPhase != TransitionPhase::None)
	{
		m_transitionPhase = TransitionPhase::FadeIn;
		m_fadeInVisualWarmupFrames = 2u;
		m_fadeInPreparedDrawFrames = 0u;
		m_fadeInHoldSeconds = 0.0f;
		m_transitionTimer = 0.0f;
		m_transitionAlpha = 1.0f;
		m_loadingProgress = 1.0f;
	}
	else
	{
		m_transitionTimer = 0.0f;
		m_transitionAlpha = 0.0f;
		m_loadingProgress = 0.0f;
	}
}

// Scene 切替の状態機械を1フレーム分進める。
// WaitGpuSafe → (BuildScene) → WaitUpload → 差し替え の順で、終わった段階は同じフレームのうちに次へ進む。
void SceneManager::ApplySceneRequest()
{
	if (m_switchState == AsyncSwitchState::WaitGpuSafe && !StepSwitchWaitGpuSafe()) return;
	if (m_switchState == AsyncSwitchState::BuildScene && !StepSwitchBuildScene()) return;
	if (m_switchState == AsyncSwitchState::WaitUpload)
	{
		StepSwitchWaitUpload();
		return;
	}

	if (!m_hasSceneRequest || m_switchState != AsyncSwitchState::None)
		return;
	if (!IsReadyToStartSceneSwitch())
		return;
	StartSceneSwitch();
}

void SceneManager::RestorePhysicsDebugAfterSwitch()
{
	if (!m_forcePhysicsDebugOff) return;
	// Scene切替中だけ古いPhysicsWorldのワイヤーを隠す。
	// 切替完了後はScene種類に関係なく、切替前のDebug表示状態へ必ず戻す。
	// ここを特定Scene名で判定すると、別のSceneや生成Sceneへ移った後に
	// Collider PreviewがOFFのまま残り、実行しないと見えない状態に戻ってしまう。
	Physics::PhysicsWorld::Instance().SetDebugDrawEnabled(m_prevPhysicsDebug);
	m_forcePhysicsDebugOff = false;
}

void SceneManager::ResetSwitchWaitTracking()
{
	m_switchWaitGpuSafeStartTick = 0;
	m_switchWaitUploadStartTick = 0;
	m_switchWaitGpuSafeWarned = false;
	m_switchWaitUploadWarned = false;
}

void SceneManager::BeginSwitchWaitUpload()
{
	m_switchWaitUploadStartTick = static_cast<uint64_t>(::GetTickCount64());
	m_switchWaitUploadWarned = false;
	m_switchState = AsyncSwitchState::WaitUpload;
}

// 切替が終わった (または諦めた) ので、幕を開け始める。
void SceneManager::EnterFadeInAfterSwitch()
{
	if (m_transitionPhase != TransitionPhase::Switching) return;
	m_transitionPhase = TransitionPhase::FadeIn;
	m_fadeInVisualWarmupFrames = 2u;
	m_fadeInPreparedDrawFrames = 0u;
	m_fadeInHoldSeconds = 0.0f;
	m_transitionTimer = 0.0f;
	m_transitionAlpha = 1.0f;
	m_finishWaitStartTick = 0;
	m_finishWaitWarned = false;
}

// 次の Scene を作れなかった。旧 Scene のまま幕を開ける。
void SceneManager::AbortSceneSwitch()
{
	m_deferredPhysicsResetForPendingScene = false;
	m_switchState = AsyncSwitchState::None;
	RestorePhysicsDebugAfterSwitch();
	EnterFadeInAfterSwitch();
}

void SceneManager::PublishCurrentScene(ScenePtr scene, SceneId id, const std::string& sceneJsonPath)
{
	ClearSharedSceneLighting();
	m_currentScene = std::move(scene);
	m_currentSceneVisualResourcesReported = false;
	m_currentSceneVisualResourcesReady = false;
	m_presentationHoldUntilTick = 0;
	m_presentationHoldStartTick = 0;
	m_presentationHoldProgress = -1.0f;
	m_currentScene->GetECS().SetGlobalRenderStatePublishingEnabled(true);
	m_currentScene->PublishPendingSceneJsonExternalState();
	m_currentSceneId = id;
	m_currentSceneJsonPath = MakeSceneJsonPath(id, sceneJsonPath);
	BumpSceneChangeSerial();
}

// 前フレームの GPU 処理が終わるのを待ってから、次の Scene を作って Init する。次の段階へ進んだら true。
bool SceneManager::StepSwitchWaitGpuSafe()
{
	auto& dev = Dx12Device::Instance();
	if (m_switchWaitGpuSafeStartTick == 0)
	{
		m_switchWaitGpuSafeStartTick = static_cast<uint64_t>(::GetTickCount64());
	}
	if (dev.GetCompletedFenceValue() < m_switchSafeFence)
	{
		const uint64_t elapsed = static_cast<uint64_t>(::GetTickCount64()) - m_switchWaitGpuSafeStartTick;
		if (elapsed > 3000ull && !m_switchWaitGpuSafeWarned)
		{
			m_switchWaitGpuSafeWarned = true;
			Debug::Logger::Instance().Warn(
				"SceneManager",
				"Scene switch is waiting for the previous frame GPU fence. fence=%llu completed=%llu",
				static_cast<unsigned long long>(m_switchSafeFence),
				static_cast<unsigned long long>(dev.GetCompletedFenceValue()));
		}
		if (elapsed > kSceneGpuSafeTimeoutMs)
		{
			CancelStuckSceneSwitch("previous frame GPU fence timeout");
		}
		return false;
	}
	m_switchWaitGpuSafeStartTick = 0;
	m_switchWaitGpuSafeWarned = false;

	const SceneId resolvedSceneId = ResolveAvailableSceneId(m_pendingSceneId);
	ScenePtr next;
	{ Debug::CpuScope s("SceneManager/Switch/SceneFactoryCreate"); next = SceneFactory::Instance().Create(resolvedSceneId); }
	if (!next)
	{
		next = CreateFallbackEmptyScene(resolvedSceneId, "Create() returned null. " PROJECT_PLUGIN_NAME " may be missing, stale, or failed to load.");
		if (!next)
		{
			AbortSceneSwitch();
			Camera::EnsureFallbackCameraActive();
			return false;
		}
	}
	m_pendingSceneId = resolvedSceneId;
	return InitPendingScene(std::move(next));
}

bool SceneManager::InitPendingScene(ScenePtr next)
{
	auto& dev = Dx12Device::Instance();
	next->GetECS().SetGlobalRenderStatePublishingEnabled(false);
	// PhysicsWorldは全Scene共有。Loading/Switching中は旧SceneのPreUpdate自体を止めているため、
	// ここで安全に一度だけClearし、その後に新SceneのColliderを構築する。
	// 従来はswap直前にClearしていたため、せっかく構築した新Scene Colliderまで消え、
	// FadeIn直前に再構築が走って接地遅延・操作不能・フレーム停止の原因になっていた。
	m_deferredPhysicsResetForPendingScene = false;
	{ Debug::CpuScope s("SceneManager/Switch/PhysicsClearAll"); Physics::PhysicsWorld::Instance().ClearAll(); }

	if (!m_pendingSceneJsonPath.empty())
		BaseScene::SetNextSceneJsonLoadFile(m_pendingSceneJsonPath);
	else
		BaseScene::ClearNextSceneJsonLoadFile();

	dev.BeginUploadBatch();
	BaseScene::SetIncrementalSceneLoadRequested(true);
	bool nextInitOk = false;
	{ Debug::CpuScope s("SceneManager/Switch/NextSceneInit"); nextInitOk = next->Init(); }
	BaseScene::SetIncrementalSceneLoadRequested(false);
	BaseScene::ClearNextSceneJsonLoadFile();
	if (!nextInitOk)
	{
		dev.EndUploadBatchAndWait();
		AbortSceneSwitch();
		return false;
	}

	if (next->IsIncrementalRuntimeLoadActive())
	{
		// LoadJson() consumed a valid .scene.bin and intentionally returned before
		// constructing all ECS components. Close the empty/initial upload batch now;
		// subsequent BuildScene frames open short batches of their own.
		m_pendingUploadFence = dev.EndUploadBatch();
		m_loadingProgress = 0.88f;
		m_pendingScene = std::move(next);
		m_switchState = AsyncSwitchState::BuildScene;
		return false;
	}

	// BaseScene constructor already installs the current auto pipeline. Keep this
	// fallback only for legacy/non-compiled loads that may have rebuilt their World.
	next->GetECS().InstallAllAuto();
	next->ResolvePendingECSComponents();

	// 新SceneのCameraはPreDrawで登録される。ここで旧SceneのCameraポインタを残すと、
	// Cameraが無いSceneやHotReload破棄時に古いCameraを参照して画面が不安定になる。
	Camera::ClearActiveCamera();

	// 起動直後 (旧 Scene が無い) は描く物が無いので、その場でアップロード完了を待つ。
	if (!m_currentScene)
	{
		dev.EndUploadBatchAndWait();
		m_pendingUploadFence = 0;
	}
	else
	{
		m_pendingUploadFence = dev.EndUploadBatch();
	}

	m_loadingProgress = 0.92f;
	m_pendingScene = std::move(next);
	BeginSwitchWaitUpload();
	return true;
}

// .scene.bin からの分割構築を少しずつ進める。終わったら true。
bool SceneManager::StepSwitchBuildScene()
{
	if (!m_pendingScene)
	{
		CancelStuckSceneSwitch("incremental scene build lost pending scene");
		return false;
	}

	// Keep this slice below a normal 60/120 Hz frame budget. Even when one first-use
	// component is expensive, only that component can consume the frame instead of the
	// entire scene. The transition World continues updating/drawing every frame.
	bool buildDone = false;
	{ Debug::CpuScope s("SceneManager/Switch/StepIncrementalRuntimeLoad"); buildDone = m_pendingScene->StepIncrementalRuntimeLoad(4.0); }
	const float buildProgress = m_pendingScene->GetIncrementalRuntimeLoadProgress();
	m_loadingProgress = (std::max)(m_loadingProgress, 0.88f + 0.07f * buildProgress);

	if (!buildDone)
	{
		if (!m_pendingScene->IsIncrementalRuntimeLoadActive())
		{
			CancelStuckSceneSwitch("incremental scene build failed");
		}
		return false;
	}

	m_pendingUploadFence = (std::max)(m_pendingUploadFence, m_pendingScene->GetIncrementalRuntimeLoadUploadFence());
	m_pendingScene->CancelIncrementalRuntimeLoad();
	Camera::ClearActiveCamera();
	BeginSwitchWaitUpload();
	return true;
}

// 新 Scene のアップロードが終わるのを待つ。通常フレームではブロックしない。
bool SceneManager::IsPendingUploadComplete()
{
	auto& dev = Dx12Device::Instance();
	if (m_pendingUploadFence == 0 || dev.GetCompletedUploadFenceValue() >= m_pendingUploadFence)
		return true;

	if (m_switchWaitUploadStartTick == 0)
	{
		m_switchWaitUploadStartTick = static_cast<uint64_t>(::GetTickCount64());
	}
	const uint64_t elapsed = static_cast<uint64_t>(::GetTickCount64()) - m_switchWaitUploadStartTick;
	if (elapsed > 2000ull && !m_switchWaitUploadWarned)
	{
		m_switchWaitUploadWarned = true;
		Debug::Logger::Instance().Warn(
			"SceneManager",
			"Scene switch is waiting for upload fence. fence=%llu completed=%llu",
			static_cast<unsigned long long>(m_pendingUploadFence),
			static_cast<unsigned long long>(dev.GetCompletedUploadFenceValue()));
	}

	// 数秒以上待っている場合だけ短時間の同期待ちを入れる。95%付近の永久待ちだけを救済する。
	if (elapsed > 5000ull && dev.WaitForUploadFence(m_pendingUploadFence, 16))
		return true;
	if (elapsed > 15000ull)
	{
		CancelStuckSceneSwitch("upload fence timeout");
	}
	return false;
}

void SceneManager::StepSwitchWaitUpload()
{
	if (!IsPendingUploadComplete()) return;

	Debug::CpuScope swapScope("SceneManager/Switch/SwapToNewScene");
	const UINT64 retireFence = Dx12Device::Instance().GetLastSignaledFenceValue();

	if (m_deferredPhysicsResetForPendingScene)
	{
		// この後は旧SceneをUpdateしないので、ここなら旧Colliderが再生成されない。
		Physics::PhysicsWorld::Instance().ClearAll();
		m_deferredPhysicsResetForPendingScene = false;
	}

	// Iris/FadeOut is fully closed here. Stop the outgoing Scene audio before
	// the destination Scene is published, so two looping BGMs never overlap.
	MyAudio::Instance().StopAll();
	MyAudio::Instance().SetSceneTransitionVolume(0.0f);

	if (m_currentScene)
	{
		// 遅延破棄待ちに入った旧Sceneは、Component destructorを含め
		// 共有描画状態へ二度と触れない所有権にする。
		m_currentScene->GetECS().SetGlobalRenderStatePublishingEnabled(false);
		m_pendingDestroys.push_back(PendingDestroy{ std::move(m_currentScene), retireFence });
		ShaderManager::Instance().Standard().ClearBrightMaskTargets();
		ShaderManager::Instance().Standard().ResetMaterialTables();
	}

	PublishCurrentScene(std::move(m_pendingScene), m_pendingSceneId, m_pendingSceneJsonPath);
	m_pendingSceneJsonPath.clear();
	m_inputSuppressFrames = (std::max)(m_inputSuppressFrames, 2u);
	MOUSE.ClearButtonStates();
	Camera::ClearActiveCamera();
	RestorePhysicsDebugAfterSwitch();

	m_pendingUploadFence = 0;
	m_switchState = AsyncSwitchState::None;
	m_switchSafeFence = 0;
	ResetSwitchWaitTracking();
	m_loadingProgress = 1.0f;
	EnterFadeInAfterSwitch();
}

// 切替要求を受けて、幕が閉じきる (または Cut の非同期読込が終わる) まで待つ。切替を始めてよければ true。
bool SceneManager::IsReadyToStartSceneSwitch()
{
	// SceneManager標準Fadeを切っていても、flw/tra/lod が指定されている場合は
	// 遷移フェーズを進める。Cut扱いだけで即時切替するとカスタム演出Worldが生成されない。
	const bool runTransitionSequence = (m_transitionDesc.type != SceneTransitionType::Cut) || IsTransitionVisualSceneRequested();
	if (runTransitionSequence)
	{
		if (m_transitionPhase == TransitionPhase::None)
		{
			StartFadeOut();
			return false;
		}
		return m_transitionPhase == TransitionPhase::Switching;
	}

	ReleaseTransitionRuntimeScenes();
	// A Cut must not turn asyncCpuLoad back into a synchronous BaseScene::LoadJsonFile call.
	// Keep drawing/updating the old scene until the CPU-only JSON future is ready; then move the
	// parsed object into BaseScene's one-shot preload slot and start the actual scene swap.
	if (!m_transitionDesc.asyncCpuLoad) return true;
	if (!m_asyncLoadStarted && !m_asyncLoadConsumed)
	{
		StartAsyncSceneLoad(m_nextSceneId, m_nextSceneJsonPath);
	}
	if (!m_asyncLoadStarted || !m_asyncLoadFuture.valid()) return true;

	if (m_asyncLoadFuture.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
	{
		m_loadingProgress = (std::max)(m_loadingProgress, m_asyncLoadProgress ? m_asyncLoadProgress->load() : 0.05f);
		const uint64_t elapsedMs = m_asyncLoadStartTick == 0
			? 0ull
			: static_cast<uint64_t>(::GetTickCount64()) - m_asyncLoadStartTick;
		if (elapsedMs >= static_cast<uint64_t>(kAsyncSceneLoadTimeoutSeconds * 1000.0f))
		{
			Debug::Logger::Instance().Error(
				"SceneLoad",
				"Async Cut/Editor scene load timed out. Keeping the current scene instead of waiting forever.");
			CancelAsyncSceneLoad(false);
			CancelStuckSceneSwitch("async Cut/Editor scene load timeout");
		}
		return false;
	}
	FinishAsyncSceneLoadIfNeeded();
	return true;
}

void SceneManager::StartFadeOut()
{
	m_transitionPhase = TransitionPhase::FadeOut;
	m_transitionMainSceneSuppressed = false;
	m_transitionTimer = 0.0f;
	m_transitionAlpha = 0.0f;
	m_loadingProgress = 0.0f;
	m_loadingBarFloor = 0.0f;
	m_fadeOutAdvanceSignaled = false;
	m_loadingAdvanceSignaled = false;
	m_finishSignaled = false;
	m_finishWaitStartTick = 0;
	m_finishWaitWarned = false;
	{ Debug::CpuScope s("SceneManager/FadeOutStart/LoadTransitionRuntimeScenes"); LoadTransitionRuntimeScenes(); }
	// RequestChangeSceneWithJson already starts prefetch immediately. Do not cancel that
	// worker here; doing so used to throw away useful FadeOut overlap and parse twice.
	if (m_transitionDesc.asyncCpuLoad && !m_asyncLoadStarted && !m_asyncLoadConsumed)
	{
		Debug::CpuScope s("SceneManager/FadeOutStart/StartAsyncSceneLoad");
		StartAsyncSceneLoad(m_nextSceneId, m_nextSceneJsonPath);
	}
}

// 要求を受け取って切替を始める。次のフレームから WaitGpuSafe で前フレームの GPU 完了を待つ。
void SceneManager::StartSceneSwitch()
{
	m_pendingSceneId = m_nextSceneId;
	m_pendingSceneJsonPath = m_nextSceneJsonPath;
	m_nextSceneJsonPath.clear();
	m_hasSceneRequest = false;

	// 切替中は旧 PhysicsWorld のワイヤーを隠す。完了時に RestorePhysicsDebugAfterSwitch で戻す。
	if (!m_forcePhysicsDebugOff)
	{
		m_prevPhysicsDebug = Physics::PhysicsWorld::Instance().IsDebugDrawEnabled();
		Physics::PhysicsWorld::Instance().SetDebugDrawEnabled(false);
		m_forcePhysicsDebugOff = true;
	}

	m_loadingProgress = (m_transitionDesc.type == SceneTransitionType::Cut) ? 0.0f : 0.86f;
	m_switchSafeFence = Dx12Device::Instance().GetLastSignaledFenceValue();
	ResetSwitchWaitTracking();
	m_switchWaitGpuSafeStartTick = static_cast<uint64_t>(::GetTickCount64());
	m_deferredPhysicsResetForPendingScene = false;
	m_switchState = AsyncSwitchState::WaitGpuSafe;
}

void SceneManager::UpdateTransition(float dt)
{
	if (dt < 0.0f) dt = 0.0f;

	// CPU cache warmup is useful while idle and while the screen is completely covered, but it
	// should never compete with the frames that visibly animate Fade/Iris. RequestChangeScene sets
	// the flag immediately to also cover the one-frame gap before FadeOut becomes the active phase.
	// FadeIn でも、本編の準備を待って画面を覆ったままの間（IsTransitionFadeInHolding）は止めない。
	// 草は床のコライダーがそろうのを待って幕を閉じ続け、そのコライダーを作るのはこの先読みなので、
	// ここで止めると互いに待ち合い、草の待ち時間の上限（30秒）までロード画面が開かなくなる。
	if (m_transitionPhase == TransitionPhase::FadeOut ||
		(m_transitionPhase == TransitionPhase::FadeIn && !IsTransitionFadeInHolding()))
		g_pauseAssetWarmupForVisibleTransition.store(true, std::memory_order_relaxed);
	else if (m_transitionPhase != TransitionPhase::None || !m_hasSceneRequest)
		g_pauseAssetWarmupForVisibleTransition.store(false, std::memory_order_relaxed);

	switch (m_transitionPhase)
	{
	case TransitionPhase::None:
		m_transitionAlpha = 0.0f;
		m_fadeInVisualWarmupFrames = 0u;
		m_fadeInPreparedDrawFrames = 0u;
		m_fadeInHoldSeconds = 0.0f;
		m_transitionMainSceneSuppressed = false;
		break;
	case TransitionPhase::FadeOut:
		UpdateTransitionFadeOut(dt);
		break;
	case TransitionPhase::Loading:
		// 読み込みが固まって遷移を取り消した時は、ここで終わる (音量も触らない)。
		if (!UpdateTransitionLoading(dt)) return;
		break;
	case TransitionPhase::Switching:
		m_transitionAlpha = 1.0f;
		m_loadingProgress = (std::max)(m_loadingProgress, 0.86f);
		break;
	case TransitionPhase::FadeIn:
		UpdateTransitionFadeIn(dt);
		break;
	}

	// Drive audio with the same cover progress as the visual transition.
	// FadeOut: 1 -> 0, Loading/Switching: keep silent, FadeIn: 0 -> 1.
	// This is a mix multiplier, so user/category volume settings are preserved.
	float sceneAudioGain = 1.0f;
	switch (m_transitionPhase)
	{
	case TransitionPhase::FadeOut:
	case TransitionPhase::FadeIn:
		sceneAudioGain = 1.0f - (std::clamp)(m_transitionAlpha, 0.0f, 1.0f);
		break;
	case TransitionPhase::Loading:
	case TransitionPhase::Switching:
		sceneAudioGain = 0.0f;
		break;
	default:
		break;
	}
	MyAudio::Instance().SetSceneTransitionVolume(sceneAudioGain);
}

// 画面を覆っていく。覆い切ったら (必要なら FadeOut Signal を待って) Loading へ進む。
void SceneManager::UpdateTransitionFadeOut(float dt)
{
	const float duration = (std::max)(0.001f, m_transitionDesc.fadeOutSeconds);
	m_transitionTimer += dt;
	m_transitionAlpha = (std::min)(1.0f, m_transitionTimer / duration);
	m_loadingProgress = (std::max)(m_loadingProgress, m_transitionAlpha * 0.20f);
	if (m_transitionAlpha < 1.0f) return;

	m_transitionAlpha = 1.0f;
	if (m_transitionDesc.waitForFadeOutSignal && !m_fadeOutAdvanceSignaled &&
		m_transitionTimer >= duration + kTransitionSignalTimeoutSeconds)
	{
		Debug::Logger::Instance().Warn("SceneManager", "Scene transition FadeOut signal timed out. Auto-advancing to Loading.");
		m_fadeOutAdvanceSignaled = true;
	}
	if (m_transitionDesc.waitForFadeOutSignal && !m_fadeOutAdvanceSignaled) return;

	m_fadeOutAdvanceSignaled = false;
	m_transitionTimer = 0.0f;
	m_transitionPhase = TransitionPhase::Loading;
	g_pauseAssetWarmupForVisibleTransition.store(false, std::memory_order_relaxed);
	m_loadingProgress = (std::max)(m_loadingProgress, 0.20f);
	if (m_transitionDesc.asyncCpuLoad && !m_asyncLoadStarted && !m_asyncLoadConsumed)
		StartAsyncSceneLoad(m_nextSceneId, m_nextSceneJsonPath);
}

// 覆っている間に次の Scene を読む。読み終わり・最短時間・Loading Signal が揃ったら Switching へ。
// 非同期読み込みがタイムアウトして遷移を取り消した時は false。
bool SceneManager::UpdateTransitionLoading(float dt)
{
	m_transitionTimer += dt;
	m_transitionAlpha = 1.0f;
	if (m_transitionDesc.asyncCpuLoad)
		m_loadingProgress = (std::max)(m_loadingProgress, m_asyncLoadProgress ? m_asyncLoadProgress->load() : 0.0f);
	else
		m_loadingProgress = (std::max)(m_loadingProgress, 0.80f);

	const float minLoadingSeconds = (std::max)(0.0f, m_transitionDesc.minLoadingSeconds);
	const bool minTimeElapsed = m_transitionTimer >= minLoadingSeconds;
	bool loadReady = !m_transitionDesc.asyncCpuLoad;
	if (m_transitionDesc.asyncCpuLoad && m_asyncLoadStarted && m_asyncLoadFuture.valid())
	{
		loadReady = m_asyncLoadFuture.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready;
		if (!loadReady && m_transitionTimer >= kAsyncSceneLoadTimeoutSeconds)
		{
			Debug::Logger::Instance().Error("SceneLoad",
				"Async scene JSON load timed out. Canceling the transition instead of remaining on Loading.");
			CancelAsyncSceneLoad(false);
			CancelStuckSceneSwitch("async scene JSON load timeout");
			return false;
		}
	}

	if (loadReady)
	{
		const std::string targetPath = MakeSceneJsonPath(m_nextSceneId, m_nextSceneJsonPath);
		if (IsStartupPrefetchScenePath(targetPath))
		{
			const float gpuProgress = GetSceneGpuWarmupProgress(targetPath);
			m_loadingProgress = (std::max)(m_loadingProgress, 0.60f + gpuProgress * 0.20f);
			// The compiled Scene is now assembled incrementally after the iris is closed, so
			// do not hold the transition for the entire optional GPU warmup queue. A tiny grace
			// period lets already-running uploads finish without adding a visible loading wall.
			if (!IsSceneGpuWarmupReady(targetPath) && m_transitionTimer < 0.12f) loadReady = false;
		}
	}

	if (minTimeElapsed && loadReady && m_transitionDesc.waitForLoadingSignal && !m_loadingAdvanceSignaled &&
		m_transitionTimer >= minLoadingSeconds + kTransitionSignalTimeoutSeconds)
	{
		Debug::Logger::Instance().Warn("SceneManager", "Scene transition Loading signal timed out. Auto-advancing to scene switch.");
		m_loadingAdvanceSignaled = true;
	}

	const bool canAdvance = !m_transitionDesc.waitForLoadingSignal || m_loadingAdvanceSignaled;
	if (!minTimeElapsed || !loadReady || !canAdvance) return true;
	FinishAsyncSceneLoadIfNeeded();
	m_loadingAdvanceSignaled = false;
	m_loadingProgress = (std::max)(m_loadingProgress, 0.82f);
	m_transitionPhase = TransitionPhase::Switching;
	m_transitionTimer = 0.0f;
	m_transitionAlpha = 1.0f;
	return true;
}

// 新しい Scene を見せていく。開き切ったら (必要なら Finish Signal を待って) 遷移を終える。
void SceneManager::UpdateTransitionFadeIn(float dt)
{
	// Scene交換直後の1～2フレームは、JSON初期値のFog/Light/Transformと
	// StageProgress復元がまだ同一フレームへ揃っていない。ここで画面を
	// 完全遮蔽したまま更新だけ進め、初期状態のちらつきを見せない。
	// Do not advance the visible FadeIn clock until the destination Scene is actually
	// drawable. Previously the timer could reach zero while the main layer was still
	// hidden, then TransitionPhase became None and exposed a camera/sky-only frame.
	if (m_fadeInVisualWarmupFrames > 0u || !IsTransitionFadeInVisualReady())
	{
		if (m_fadeInVisualWarmupFrames > 0u) --m_fadeInVisualWarmupFrames;
		m_fadeInHoldSeconds += (std::max)(0.0f, (std::min)(dt, 0.25f));
		m_transitionAlpha = 1.0f;
		m_loadingProgress = 1.0f;
		return;
	}

	const float duration = (std::max)(0.001f, m_transitionDesc.fadeInSeconds);
	m_transitionTimer += dt;
	const float t = (std::min)(1.0f, m_transitionTimer / duration);
	m_transitionAlpha = 1.0f - t;
	m_loadingProgress = 1.0f;
	if (t < 1.0f) return;

	m_transitionAlpha = 0.0f;
	if (m_transitionDesc.waitForFinishSignal && !m_finishSignaled)
	{
		if (m_finishWaitStartTick == 0) m_finishWaitStartTick = static_cast<uint64_t>(::GetTickCount64());
		const uint64_t elapsed = static_cast<uint64_t>(::GetTickCount64()) - m_finishWaitStartTick;
		if (elapsed > 3000ull && !m_finishWaitWarned)
		{
			m_finishWaitWarned = true;
			Debug::Logger::Instance().Warn("SceneManager",
				"Scene transition is waiting for Finish signal. It will auto-finish if the signal never arrives.");
		}
		// Finishノードが繋がっていない/発火しない場合でも、入力不能状態に閉じ込めない。
		if (elapsed <= 10000ull) return;
		Debug::Logger::Instance().Warn("SceneManager", "Scene transition Finish signal timed out. Auto-finishing transition.");
		m_finishSignaled = true;
	}
	FinishTransition();
}

void SceneManager::FinishTransition()
{
	m_inputSuppressFrames = (std::max)(m_inputSuppressFrames, 2u);
	MOUSE.ClearButtonStates();
	m_transitionPhase = TransitionPhase::None;
	m_transitionMainSceneSuppressed = false;
	g_pauseAssetWarmupForVisibleTransition.store(false, std::memory_order_relaxed);
	m_transitionTimer = 0.0f;
	m_transitionAlpha = 0.0f;
	m_loadingProgress = 0.0f;
	m_fadeInPreparedDrawFrames = 0u;
	m_fadeInHoldSeconds = 0.0f;
	m_asyncLoadConsumed = false;
	m_fadeOutAdvanceSignaled = false;
	m_loadingAdvanceSignaled = false;
	m_finishSignaled = false;
	m_finishWaitStartTick = 0;
	m_finishWaitWarned = false;
	ReleaseTransitionRuntimeScenes();
	SceneTransitionRuntimeState::Clear();
}


void SceneManager::LoadTransitionRuntimeScenes()
{
	ReleaseTransitionRuntimeScenes();
	m_transitionRuntimeScenesLoaded = true;

	if (!m_transitionDesc.flowSceneJsonPath.empty())
	{
		LoadRuntimeSceneJson(m_flowRuntimeScene, m_transitionDesc.flowSceneJsonPath, "FlowTransitionScene");
	}
	if (!m_transitionDesc.transitionSceneJsonPath.empty())
	{
		LoadRuntimeSceneJson(m_transitionRuntimeScene, m_transitionDesc.transitionSceneJsonPath, "TransitionScene");
	}
	if (!m_transitionDesc.loadingSceneJsonPath.empty())
	{
		LoadRuntimeSceneJson(m_loadingRuntimeScene, m_transitionDesc.loadingSceneJsonPath, "LoadingScene");
	}
}

void SceneManager::ReleaseTransitionRuntimeScenes()
{
	if (m_flowRuntimeScene)
	{
		m_flowRuntimeScene->Term();
		m_flowRuntimeScene.reset();
	}
	if (m_transitionRuntimeScene)
	{
		m_transitionRuntimeScene->Term();
		m_transitionRuntimeScene.reset();
	}
	if (m_loadingRuntimeScene)
	{
		m_loadingRuntimeScene->Term();
		m_loadingRuntimeScene.reset();
	}
	m_transitionRuntimeScenesLoaded = false;
}

bool SceneManager::LoadRuntimeSceneJson(ScenePtr& outScene, const std::string& jsonPath, const char* logTag)
{
	outScene.reset();
	if (jsonPath.empty()) return false;

	try
	{
		ScenePtr scene = SceneFactory::MakeScenePtr(new BaseScene());
		if (scene)
		{
			scene->GetECS().SetGlobalRenderStatePublishingEnabled(false);
		}
		// 通常Sceneと並行して使う一時Worldなので、PhysicsWorldはクリアしない。
		if (!scene->LoadJsonFile(jsonPath, false))
		{
			Debug::Logger::Instance().Info("SceneTransition", "%s load failed: %s", logTag ? logTag : "TransitionRuntime", jsonPath.c_str());
			return false;
		}
		scene->ResolvePendingECSComponents();
		outScene = std::move(scene);
		Debug::Logger::Instance().Info("SceneTransition", "%s loaded: %s", logTag ? logTag : "TransitionRuntime", jsonPath.c_str());
		return true;
	}
	catch (const std::exception& e)
	{
		Debug::Logger::Instance().Info("SceneTransition", "%s exception: %s", logTag ? logTag : "TransitionRuntime", e.what());
	}
	catch (...)
	{
		Debug::Logger::Instance().Info("SceneTransition", "%s unknown exception", logTag ? logTag : "TransitionRuntime");
	}
	outScene.reset();
	return false;
}

BaseScene* SceneManager::GetActiveTransitionRuntimeScene()
{
	// flw_*.json は遷移 + ロードを包括する演出用。
	// 指定されている場合は全フェーズで同じWorldを使い続ける。
	if (HasTransitionRuntimeSceneContent(m_flowRuntimeScene.get()))
	{
		return m_flowRuntimeScene.get();
	}

	switch (m_transitionPhase)
	{
	case TransitionPhase::FadeOut:
		return m_transitionRuntimeScene ? m_transitionRuntimeScene.get() : nullptr;
	case TransitionPhase::Loading:
	case TransitionPhase::Switching:
		// lod_*.json が空の場合に tra_*.json の演出が途中で途切れないよう、
		// 実体があるLoadingWorldだけを優先する。
		if (HasTransitionRuntimeSceneContent(m_loadingRuntimeScene.get()))
		{
			return m_loadingRuntimeScene.get();
		}
		return m_transitionRuntimeScene ? m_transitionRuntimeScene.get() : nullptr;
	case TransitionPhase::FadeIn:
		// 以前はFadeInでTransitionWorldへ戻していたため、LoadingWorld側で
		// 「ロード画面から本編へ抜ける演出」を作れなかった。既定ではLoadingWorldをFadeInまで継続する。
		if (m_transitionDesc.keepLoadingSceneThroughFadeIn && HasTransitionRuntimeSceneContent(m_loadingRuntimeScene.get()))
		{
			return m_loadingRuntimeScene.get();
		}
		return m_transitionRuntimeScene ? m_transitionRuntimeScene.get() : nullptr;
	default:
		return nullptr;
	}
}

const BaseScene* SceneManager::GetActiveTransitionRuntimeScene() const
{
	return const_cast<SceneManager*>(this)->GetActiveTransitionRuntimeScene();
}

void SceneManager::UpdateTransitionRuntimeScene(float dt)
{
	(void)dt;
	BaseScene* scene = GetActiveTransitionRuntimeScene();
	if (!scene) return;

	// TransitionWorldは本編Sceneの実行/停止状態に依存させない。
	// Physicsは進めず、Object/ECS/NodeのPre/Update/Postだけを演出用に進める。
	scene->PreUpdate();
	scene->Update();
	scene->PostUpdate();
}

void SceneManager::DrawTransitionScene3D()
{
	if (!m_transitionDesc.transitionSceneDraw3D) return;
	BaseScene* scene = GetActiveTransitionRuntimeScene();
	if (!scene) return;

	// A Flow Scene may exist only to run NodeGraph/ExportToEditor (for example Iris).
	// Calling PreDraw on such an empty 3D world runs sys_Camera with no candidate, which
	// activates the fallback camera after the main Scene has already queued its batches.
	// StandardShader flushes those batches later, so the destination Scene can appear as
	// an empty sky. Never enter the 3D path when the transition world has no 3D content.
	if (!scene->Has3DRenderableContent()) return;

	// 本編Sceneも描くFadeOut/FadeInでは、通常SceneのCameraを先に使わせた後、
	// TransitionWorld側のCamera/描画状態をDraw直前に反映する。
	// Loading/Switchingなど本編を完全に隠すフレームはSceneManager::PreDraw()で
	// すでに遷移WorldをPreDraw済みなので二重実行しない。
	if (ShouldDrawMainSceneLayer())
	{
		scene->PreDraw();
	}
	scene->Draw();
}

void SceneManager::DrawTransitionSceneSprite()
{
	if (!m_transitionDesc.transitionSceneDraw2D) return;
	BaseScene* scene = GetActiveTransitionRuntimeScene();
	if (!scene) return;
	scene->DrawSprite();
}

void SceneManager::ExportTransitionSceneToEditor()
{
	BaseScene* scene = GetActiveTransitionRuntimeScene();
	if (!scene) return;

	// flw_IrisOutIn is rendered authoritatively by SceneManager::DrawTransitionOverlayImGui().
	// The Flow World still Updates so Iris Finished / FadeOutAdvance / LoadingAdvance / Finish
	// signals keep working, but drawing the plugin iris a second time can produce a one-frame
	// mismatch around the destination-ready boundary.
	if (IsIrisOutInFlowPath(m_transitionDesc.flowSceneJsonPath)) return;

	// Other custom transition worlds may still export debug/overlay visuals here.
	scene->GetECS().RunSystemPhase(ECS::SystemPhase::ExportToEditor, 0.0f);
}


bool SceneManager::IsTransitionVisualSceneRequested() const
{
	return !m_transitionDesc.flowSceneJsonPath.empty() || !m_transitionDesc.transitionSceneJsonPath.empty() || !m_transitionDesc.loadingSceneJsonPath.empty();
}

bool SceneManager::IsTransitionVisualSceneActive() const
{
	return m_transitionPhase != TransitionPhase::None && IsTransitionVisualSceneRequested();
}

bool SceneManager::ShouldDrawMainSceneLayer() const
{
	if (m_transitionPhase == TransitionPhase::None)
	{
		return true;
	}

	// FadeInへ入った時点ではScene生成・GPU upload・差し替えまで完了しているが、
	// Camera/Fog/Light/StageProgress等の描画直前状態はまだ1～2フレーム揃っていない。
	// 実PreDrawを2回完了するまでは新Scene自体も描かず、閉じた遷移画面を維持する。
	if (m_transitionPhase == TransitionPhase::FadeIn)
	{
		return IsTransitionFadeInVisualReady();
	}

	// Loading/Switchingは遷移演出が完全に画面を覆っている区間。
	// isolateTransitionScene=false のIrisでも旧Sceneを描き続ける必要はなく、
	// むしろScene差し替え直前の旧フレームが漏れる原因になるため常に隠す。
	if (m_transitionPhase == TransitionPhase::Loading ||
		m_transitionPhase == TransitionPhase::Switching)
	{
		return false;
	}

	// WorldTravelは最初のIrisOutまでは元Worldを見せ、閉じ切った後だけ
	// 海+船のTransitionWorldへ切り替える。複合演出中だけ動的に元Sceneを隠せるようにする。
	if (m_transitionPhase == TransitionPhase::FadeOut && m_transitionMainSceneSuppressed)
	{
		return false;
	}

	// FadeOutで完全分離を要求する特殊TransitionWorldだけ本編Sceneを隠す。
	// 通常のIrisは閉じ切るまでは旧Sceneを背景として使う。
	if (m_transitionDesc.isolateTransitionScene && IsTransitionVisualSceneRequested())
	{
		return false;
	}

	return true;
}

bool SceneManager::AdoptCurrentSceneJsonPath(const BaseScene* scene, const std::string& sceneJsonPath)
{
	if (!scene || !m_currentScene || m_currentScene.get() != scene || sceneJsonPath.empty())
	{
		return false;
	}
	m_currentSceneJsonPath = sceneJsonPath;
	return true;
}

std::string SceneManager::GetDefaultSceneJsonPath(SceneId id) const
{
	return MakeSceneJsonPath(id);
}

std::string SceneManager::MakeSceneJsonPath(SceneId id, const std::string& sceneJsonPath) const
{
	if (!sceneJsonPath.empty())
	{
		return sceneJsonPath;
	}

	const SceneEntry* entry = SceneFactory::Instance().Find(ResolveAvailableSceneId(id));
	std::string key;
	if (entry)
	{
		key = !entry->key.empty() ? entry->key : entry->label;
	}
	if (key.empty())
	{
		key = FactoryRegistration::EnumName(id);
	}
	if (key.empty())
	{
		key = "scene";
	}
	return std::string("Data/Scene/") + key + ".json";
}

void SceneManager::StartAsyncSceneLoad(SceneId id, const std::string& sceneJsonPath)
{
	// 前のJSON読込がOS I/O等で止まっていても、新しいScene遷移のMain Threadを待たせない。
	CancelAsyncSceneLoad(false);

	m_asyncLoadStarted = true;
	m_asyncLoadConsumed = false;
	m_asyncLoadStartTick = static_cast<uint64_t>(::GetTickCount64());
	auto progress = std::make_shared<std::atomic<float>>(0.05f);
	m_asyncLoadProgress = progress;
	const SceneId resolvedId = ResolveAvailableSceneId(id);
	const std::string jsonPath = MakeSceneJsonPath(resolvedId, sceneJsonPath);

	// ロード画面が結果を待っているので High。遷移中に止まる先読み（Low）にスレッドを塞がれない。
	m_asyncLoadFuture = JobSystem::Instance().RunBackgroundTask("AsyncSceneJsonLoad", BackgroundPriority::High,
		[resolvedId, jsonPath, progress]()
	{
		// Scene parsing/cache validation is background work. Lower its CPU/I/O priority so a cold
		// cache build cannot starve the render/editor thread even on large Stage JSON files.
		ScopedBackgroundThreadMode backgroundMode;
		AsyncLoadResult result;
		result.sceneId = resolvedId;
		result.jsonPath = jsonPath;
		result.json.reset();
		try
		{
			progress->store(0.18f);
			if (!std::filesystem::exists(jsonPath))
			{
				// 新規Sceneなど、まだData/Scene/*.jsonが無い場合も空Sceneとして進める。
				progress->store(1.0f);
				result.success = true;
				return result;
			}

			progress->store(0.30f);
			// v6: processをまたぐ .scene.bin を最優先でworker threadへ展開する。
			// Main ThreadがSceneを生成する頃には unique Component payloadまでJson化済みなので、
			// 巨大root JSON parse / Entity構成走査を待たない。
			if (SaveLoad::PrimeSceneRuntimeCache(jsonPath))
			{
				if (const auto compiled = SaveLoad::LoadSceneRuntimeCacheShared(jsonPath))
				{
					std::unordered_set<std::string> manifest(compiled->assetPaths.begin(), compiled->assetPaths.end());
					StoreRecentSceneAssetManifest(manifest);
					auto prioritized = PrioritizeCompiledSceneWarmupPaths(*compiled);
					EnqueueSceneGpuWarmupModels(jsonPath, prioritized);
					progress->store(0.72f);
					if (!IsStartupPrefetchScenePath(jsonPath))
					{
						// Asset import/cache warmup is useful but must not hold the scene JSON future open.
						// Run it as independent background work; actual GPU model creation stays on main.
						StartAssetPathFileCacheWarmup(prioritized);
					}
					progress->store(0.96f);
				}
				progress->store(1.0f);
				result.success = true;
				return result;
			}

			progress->store(0.45f);
			// Cache miss/stale only: authoritative JSONをbackground parseする。
			// SaveLoad側で同時に .json.meta/.scene.bin を再生成し、次processから上の経路へ入る。
			result.json = LoadSceneJsonFast(jsonPath);
			if (result.json)
			{
				std::unordered_set<std::string> uniquePaths;
				CollectSceneAssetPaths(*result.json, uniquePaths);
				StoreRecentSceneAssetManifest(uniquePaths);
				auto prioritized = PrioritizeSceneWarmupPaths(std::vector<std::string>(uniquePaths.begin(), uniquePaths.end()));
				EnqueueSceneGpuWarmupModels(jsonPath, prioritized);
				progress->store(0.62f);
				if (!IsStartupPrefetchScenePath(jsonPath))
					StartAssetPathFileCacheWarmup(prioritized);
			}
			progress->store(0.96f);
			result.success = true;
			progress->store(1.0f);
		}
		catch (const std::exception& e)
		{
			result.success = false;
			result.errorMessage = e.what();
			result.json = std::make_shared<const Json>(Json::object());
			progress->store(1.0f);
		}
		catch (...)
		{
			result.success = false;
			result.errorMessage = "unknown scene json load error";
			result.json = std::make_shared<const Json>(Json::object());
			progress->store(1.0f);
		}
		return result;
	});
}

void SceneManager::FinishAsyncSceneLoadIfNeeded()
{
	if (m_asyncLoadConsumed) return;
	m_asyncLoadConsumed = true;

	if (!m_transitionDesc.asyncCpuLoad || !m_asyncLoadStarted || !m_asyncLoadFuture.valid())
	{
		return;
	}

	AsyncLoadResult result;
	try
	{
		result = m_asyncLoadFuture.get();
	}
	catch (const std::future_error&)
	{
		// 終了処理中に JobSystem がジョブを捨てた（broken_promise）。読み込みは無かったことにする。
		m_asyncLoadStarted = false;
		m_asyncLoadStartTick = 0;
		return;
	}
	m_asyncLoadStarted = false;
	m_asyncLoadStartTick = 0;
	if (result.success)
	{
		if (result.json) BaseScene::SetPreloadedJsonFileShared(result.jsonPath, std::move(result.json));
		else BaseScene::ClearPreloadedJsonFile(result.jsonPath);
	}
	else
	{
		BaseScene::ClearPreloadedJsonFile(result.jsonPath);
		if (!result.errorMessage.empty())
		{
			Debug::Logger::Instance().Info("SceneLoad", "Async scene json load failed: %s", result.errorMessage.c_str());
		}
	}
}

void SceneManager::CancelAsyncSceneLoad(bool waitForFinish)
{
	if (m_asyncLoadFuture.valid())
	{
		bool ready = m_asyncLoadFuture.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready;
		if (!ready && waitForFinish)
		{
			ready = m_asyncLoadFuture.wait_for(std::chrono::milliseconds(2000)) == std::future_status::ready;
		}

		if (ready)
		{
			try { (void)m_asyncLoadFuture.get(); } catch (...) { Debug::LogCaughtExceptionNoThrow("SceneManager", "非同期シーンロード結果の取得"); }
		}
		else
		{
			// JobSystem の future は破棄しても実行中のジョブを待たない。
			// TaskはSceneManagerを参照せず、共有progressだけを保持するため安全に完了できる。
			Debug::Logger::Instance().Warn(
				"SceneLoad",
				"Previous async scene JSON load was detached instead of blocking the main thread.");
			m_asyncLoadFuture = std::future<AsyncLoadResult>{};
		}
	}
	m_asyncLoadStarted = false;
	m_asyncLoadConsumed = false;
	m_asyncLoadStartTick = 0;
	m_asyncLoadProgress = std::make_shared<std::atomic<float>>(0.0f);
}

namespace
{
	// ロードバーの配分。読み込み本体（JSON・Scene構築・GPUアップロード）を 0..60%、
	// FadeIn でロード画面のまま待つ「見せる前の準備」（草の配置など）を 60..100% に割り当てる。
	// 以前は FadeIn に入った瞬間に 100% になり、初回起動で一番長い準備の間ずっと満タンのまま止まっていた。
	constexpr float kLoadingBarPrepareStart = 0.60f;

	// 内部の節目の値（FadeOut 0..0.2、非同期読み込み 0.2..0.86、Scene構築 0.86..0.95、アップロード 0.95..1）を、
	// かかる時間に近い割合へ置き直す。Scene構築は小さい幅なのに時間がかかるので広げる。
	float RemapLoadProgressForBar(float raw)
	{
		struct Key { float raw; float bar; };
		static constexpr Key kKeys[] =
		{
			{ 0.00f, 0.00f },
			{ 0.20f, 0.06f },
			{ 0.86f, 0.30f },
			{ 0.95f, 0.54f },
			{ 1.00f, kLoadingBarPrepareStart },
		};
		raw = (std::clamp)(raw, 0.0f, 1.0f);
		for (size_t i = 1; i < std::size(kKeys); ++i)
		{
			if (raw <= kKeys[i].raw)
			{
				const float span = (std::max)(1e-4f, kKeys[i].raw - kKeys[i - 1].raw);
				const float t = (raw - kKeys[i - 1].raw) / span;
				return kKeys[i - 1].bar + (kKeys[i].bar - kKeys[i - 1].bar) * t;
			}
		}
		return kLoadingBarPrepareStart;
	}
}

float SceneManager::GetSceneLoadingProgress() const
{
	const float raw = GetRawSceneLoadingProgress();
	if (m_transitionPhase == TransitionPhase::None)
	{
		m_loadingBarFloor = 0.0f;
		return raw;
	}

	float bar = 0.0f;
	if (m_transitionPhase == TransitionPhase::FadeIn)
	{
		if (!IsTransitionFadeInHolding())
		{
			bar = 1.0f;
		}
		else
		{
			// 準備の進み具合が報告されていればそれを使い、無ければ待ち時間からゆっくり進める（止まって見せない）。
			float prepare = 1.0f - std::exp(-m_fadeInHoldSeconds / 6.0f);
			if (m_presentationHoldProgress >= 0.0f) prepare = m_presentationHoldProgress;
			// 待ちが終わるまでは満タンにしない。
			prepare = (std::clamp)(prepare, 0.0f, 0.97f);
			bar = kLoadingBarPrepareStart + (1.0f - kLoadingBarPrepareStart) * prepare;
		}
	}
	else
	{
		bar = RemapLoadProgressForBar(raw);
	}
	bar = (std::max)(bar, m_loadingBarFloor);
	m_loadingBarFloor = bar;
	return bar;
}

float SceneManager::GetRawSceneLoadingProgress() const
{
	float p = m_loadingProgress;
	if (m_asyncLoadStarted)
	{
		p = (std::max)(p, m_asyncLoadProgress ? m_asyncLoadProgress->load() : 0.0f);
	}
	if (m_switchState == AsyncSwitchState::WaitGpuSafe)
	{
		p = (std::max)(p, 0.88f);
	}
	else if (m_switchState == AsyncSwitchState::BuildScene)
	{
		const float build = m_pendingScene ? m_pendingScene->GetIncrementalRuntimeLoadProgress() : 0.0f;
		p = (std::max)(p, 0.88f + 0.07f * build);
	}
	else if (m_switchState == AsyncSwitchState::WaitUpload)
	{
		p = (std::max)(p, 0.95f);
	}
	return (std::max)(0.0f, (std::min)(1.0f, p));
}


void SceneManager::PublishTransitionRuntimeState() const
{
	SceneTransitionRuntimeSnapshot snapshot{};
	snapshot.active = (m_transitionPhase != TransitionPhase::None);
	snapshot.coverAlpha = Clamp01ForSceneTransition(m_transitionAlpha);
	snapshot.loadingProgress = GetSceneLoadingProgress();
	snapshot.isolatedStage = m_transitionDesc.isolateTransitionScene && IsTransitionVisualSceneRequested();
	snapshot.usingFlowScene = HasTransitionRuntimeSceneContent(m_flowRuntimeScene.get());
	snapshot.awaitingFadeOutSignal = (m_transitionPhase == TransitionPhase::FadeOut) && m_transitionDesc.waitForFadeOutSignal && m_transitionAlpha >= 1.0f && !m_fadeOutAdvanceSignaled;
	snapshot.awaitingLoadingSignal = (m_transitionPhase == TransitionPhase::Loading) && m_transitionDesc.waitForLoadingSignal && !m_loadingAdvanceSignaled;
	snapshot.awaitingFinishSignal = IsTransitionWaitingForFinishSignal();
	snapshot.fadeInHolding = IsTransitionFadeInHolding();

	switch (m_transitionPhase)
	{
	case TransitionPhase::FadeOut:
		snapshot.phase = SceneTransitionRuntimePhase::FadeOut;
		snapshot.phaseT = Clamp01ForSceneTransition(m_transitionAlpha);
		snapshot.usingTransitionScene = true;
		break;
	case TransitionPhase::Loading:
		snapshot.phase = SceneTransitionRuntimePhase::Loading;
		snapshot.phaseT = 1.0f;
		snapshot.usingLoadingScene = HasTransitionRuntimeSceneContent(m_loadingRuntimeScene.get());
		snapshot.usingTransitionScene = !snapshot.usingLoadingScene && (m_transitionRuntimeScene != nullptr);
		break;
	case TransitionPhase::Switching:
		snapshot.phase = SceneTransitionRuntimePhase::Switching;
		snapshot.phaseT = 1.0f;
		snapshot.usingLoadingScene = HasTransitionRuntimeSceneContent(m_loadingRuntimeScene.get());
		snapshot.usingTransitionScene = !snapshot.usingLoadingScene && (m_transitionRuntimeScene != nullptr);
		break;
	case TransitionPhase::FadeIn:
		snapshot.phase = SceneTransitionRuntimePhase::FadeIn;
		snapshot.phaseT = Clamp01ForSceneTransition(1.0f - m_transitionAlpha);
		snapshot.usingTransitionScene = true;
		break;
	case TransitionPhase::None:
	default:
		snapshot.phase = SceneTransitionRuntimePhase::None;
		snapshot.phaseT = 0.0f;
		snapshot.active = false;
		break;
	}

	if (snapshot.usingFlowScene)
	{
		snapshot.usingTransitionScene = false;
		snapshot.usingLoadingScene = false;
	}

	if (snapshot.active)
	{
		SceneTransitionRuntimeState::Set(snapshot);
	}
	else
	{
		SceneTransitionRuntimeState::Clear();
	}
}

namespace
{
	// 読み込み中の覆いの上に出す FPS。
	// 普段の FPS（sys_FpsOverlay）はシーンの中の文字なので、読み込みで本編を隠すと一緒に消えていた。
	// 覆い（このImGuiの四角）は全部の Sprite2D より上に描かれるため、覆いの上に同じ位置・同じ書式で出す。
	// coverAlpha は覆いの濃さ。シーン側の文字が覆いに隠れていく割合で出すと、2枚が重なって見えない。
	void DrawTransitionFpsReadout(ImDrawList* drawList, const ImVec2& pos, const ImVec2& size, float coverAlpha)
	{
		bool show = false;
		try { show = UserSettings::Get().showFps; }
		catch (...) { show = false; }
		if (!show || coverAlpha <= 0.01f || !drawList) return;

		// 表示は 0.25 秒ごとに更新する（sys_FpsOverlay と同じ）。
		static char s_text[64] = "";
		static auto s_lastUpdate = std::chrono::steady_clock::time_point{};
		const auto now = std::chrono::steady_clock::now();
		if (s_text[0] == '\0' || now - s_lastUpdate >= std::chrono::milliseconds(250))
		{
			s_lastUpdate = now;
			double fps = 0.0;
			try { fps = FpsCounter::Instance().GetSmoothFps(); }
			catch (...) { fps = 0.0; }
			if (RuntimeDisplaySettings::IsFrameGenerationActive())
				snprintf(s_text, sizeof(s_text), "%d FPS  (描画 %d)", static_cast<int>(std::lround(fps * 2.0)), static_cast<int>(std::lround(fps)));
			else
				snprintf(s_text, sizeof(s_text), "%d FPS", static_cast<int>(std::lround(fps)));
		}

		ImFont* font = ImGui::GetFont();
		if (!font) return;
		const float scale = size.y / 1080.0f;
		const float fontSize = 26.0f * scale;
		const ImVec2 textSize = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, s_text);
		const ImVec2 at(pos.x + size.x - 20.0f * scale - textSize.x, pos.y + 14.0f * scale);
		const int a = static_cast<int>((std::min)(1.0f, coverAlpha) * 255.0f);
		drawList->AddText(font, fontSize, ImVec2(at.x + 2.0f * scale, at.y + 2.0f * scale), IM_COL32(0, 0, 0, a * 3 / 4), s_text);
		drawList->AddText(font, fontSize, at, IM_COL32(217, 255, 224, a), s_text);
	}
}

void SceneManager::DrawTransitionOverlayImGui()
{
	// Cut遷移や起動直後のScene生成中は TransitionPhase::None のまま
	// m_switchState だけが進むことがある。その場合も灰色画面だけにせず、
	// ロードバーと%表記を出し続ける。
	const bool finishWaitOverlay = m_transitionPhase == TransitionPhase::FadeIn
		&& m_transitionDesc.waitForFinishSignal
		&& !m_finishSignaled;
	const bool forceLoadingOverlay = m_transitionDesc.showLoadingBar
		&& (finishWaitOverlay || m_hasSceneRequest || m_switchState != AsyncSwitchState::None || m_pendingScene != nullptr || m_pendingUploadFence != 0);

	// Non-isolated custom transitions (Iris etc.) normally use the current Scene as their
	// background. During Loading/Switching and the destination warmup, that Scene is
	// intentionally hidden. Draw an unconditional full cover in those frames so the
	// cleared render target / fallback sky can never leak through even if the custom
	// overlay updates one frame later than the SceneManager state.
	const bool builtInIris =
		m_transitionPhase != TransitionPhase::None && IsIrisOutInFlowPath(m_transitionDesc.flowSceneJsonPath);

	// Generic custom worlds need an opaque safety cover while the destination is hidden.
	// flw_IrisOutIn does not: its manager-owned iris is itself the cover. Keeping a second
	// opaque rectangle underneath the iris would make the transparent hole unable to reveal
	// the new Scene and would look like a sudden cut when that rectangle disappears.
	// A lod_*.json world that keeps the screen until it signals Finish (for example the
	// stage-select dome dive, which lays the stage image full screen) draws its own 2D
	// cover. This ImGui rectangle is drawn above every Sprite2D, so it would hide that
	// loading screen entirely; skip it while such a loading world is the active one.
	const BaseScene* activeTransitionScene = GetActiveTransitionRuntimeScene();
	const bool loadingWorldOwnsScreen =
		activeTransitionScene != nullptr
		&& activeTransitionScene == m_loadingRuntimeScene.get()
		&& m_transitionDesc.transitionSceneDraw2D
		&& m_transitionDesc.keepLoadingSceneThroughFadeIn
		&& m_transitionDesc.waitForFinishSignal;
	const bool forceClosedCustomCover =
		!builtInIris
		&& !loadingWorldOwnsScreen
		&& m_transitionPhase != TransitionPhase::None
		&& IsTransitionVisualSceneRequested()
		&& !m_transitionDesc.isolateTransitionScene
		&& !ShouldDrawMainSceneLayer();

	if (m_transitionPhase == TransitionPhase::None && m_transitionAlpha <= 0.0f && !forceLoadingOverlay && !forceClosedCustomCover && !builtInIris)
	{
		return;
	}

	ImGuiViewport* viewport = ImGui::GetMainViewport();
	if (!viewport) return;
	ImDrawList* drawList = ImGui::GetForegroundDrawList(viewport);
	if (!drawList) return;

	const ImVec2 pos = viewport->Pos;
	const ImVec2 size = viewport->Size;
	const ImVec2 end(pos.x + size.x, pos.y + size.y);

	const float alpha = (std::max)(0.0f, (std::min)(1.0f, m_transitionAlpha));
	const bool white = m_transitionDesc.type == SceneTransitionType::FadeWhite;

	// SceneManager標準Fadeは、flw/tra/lod のカスタム演出とは別設定。
	// 「標準暗転を使わない」でもカスタム遷移Worldは更新・描画される。
	const bool customVisual = IsTransitionVisualSceneRequested();
	const bool drawFadeOverlay = m_transitionDesc.drawStandardFadeOverlay && m_transitionDesc.type != SceneTransitionType::Cut;
	if (drawFadeOverlay)
	{
		const int a = static_cast<int>(alpha * 255.0f);
		const ImU32 overlayColor = white ? IM_COL32(255, 255, 255, a) : IM_COL32(0, 0, 0, a);
		drawList->AddRectFilled(pos, end, overlayColor);
	}

	if (forceClosedCustomCover)
	{
		const ImU32 closedColor = white ? IM_COL32(255, 255, 255, 255) : IM_COL32(0, 0, 0, 255);
		drawList->AddRectFilled(pos, end, closedColor);
	}

	if (builtInIris)
	{
		// m_transitionAlpha is 0->1 during FadeOut, held at 1 while loading, then 1->0
		// during FadeIn. Therefore 1-alpha is exactly the iris open amount for every phase.
		// While the destination is not visually ready FadeIn keeps alpha at 1, so this remains
		// fully closed instead of exposing an empty/fallback-camera frame.
		DrawSceneTransitionIris(1.0f - Clamp01ForSceneTransition(m_transitionAlpha));

		// 新Sceneの準備待ち（初回起動のキャッシュ作りなど）で閉じたまま長引く時は、
		// 真っ暗なまま固まって見えないよう、右下に「NOW LOADING」を点滅させる。
		if (IsTransitionFadeInHolding() && m_fadeInHoldSeconds > 0.6f)
		{
			const float appear = (std::min)(1.0f, (m_fadeInHoldSeconds - 0.6f) / 0.4f);
			const float pulse = 0.65f + 0.35f * std::sin(static_cast<float>(ImGui::GetTime()) * 2.6f);
			const int a = static_cast<int>(255.0f * appear * pulse);
			const float scale = (std::min)(size.x / 1920.0f, size.y / 1080.0f);
			const float fontSize = (std::max)(12.0f, 24.0f * scale);
			const char* label = "N O W   L O A D I N G";
			ImFont* font = ImGui::GetFont();
			const ImVec2 textSize = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, label);
			const ImVec2 textPos(end.x - textSize.x - 80.0f * scale, end.y - textSize.y - 70.0f * scale);
			drawList->AddText(font, fontSize, textPos, IM_COL32(255, 255, 255, a), label);
		}
	}

	{
		// 本編が隠れている間は覆いが全面。暗転・アイリスの途中は、その濃さぶんだけ。
		float coverAlpha = 0.0f;
		if (forceClosedCustomCover || !ShouldDrawMainSceneLayer()) coverAlpha = 1.0f;
		else if (drawFadeOverlay || builtInIris) coverAlpha = alpha;
		DrawTransitionFpsReadout(drawList, pos, size, coverAlpha);
	}

	const bool showLoading = m_transitionDesc.showLoadingBar
		&& (m_transitionPhase == TransitionPhase::Loading || m_transitionPhase == TransitionPhase::Switching || forceLoadingOverlay);
	if (!showLoading || (!forceLoadingOverlay && !customVisual && alpha < 0.60f))
	{
		return;
	}

	const float progress = GetSceneLoadingProgress();
	const float barW = (std::min)(size.x * 0.55f, 520.0f);
	const float barH = 18.0f;
	const float barX = pos.x + (size.x - barW) * 0.5f;
	const float barY = pos.y + size.y * 0.62f;
	const ImVec2 barMin(barX, barY);
	const ImVec2 barMax(barX + barW, barY + barH);
	const ImVec2 fillMax(barX + barW * progress, barY + barH);

	const ImU32 bg = white ? IM_COL32(20, 20, 20, 120) : IM_COL32(255, 255, 255, 80);
	const ImU32 border = white ? IM_COL32(20, 20, 20, 220) : IM_COL32(255, 255, 255, 210);
	const ImU32 fill = white ? IM_COL32(20, 20, 20, 220) : IM_COL32(255, 255, 255, 230);
	const ImU32 text = white ? IM_COL32(20, 20, 20, 255) : IM_COL32(255, 255, 255, 255);

	drawList->AddRectFilled(barMin, barMax, bg, 4.0f);
	drawList->AddRectFilled(barMin, fillMax, fill, 4.0f);
	drawList->AddRect(barMin, barMax, border, 4.0f, 0, 1.5f);

	std::string label = m_transitionDesc.loadingText.empty() ? std::string("Loading...") : m_transitionDesc.loadingText;
	char percent[32]{};
	snprintf(percent, sizeof(percent), "  %3d%%", static_cast<int>(progress * 100.0f + 0.5f));
	label += percent;
	const ImVec2 textSize = ImGui::CalcTextSize(label.c_str());
	drawList->AddText(ImVec2(pos.x + (size.x - textSize.x) * 0.5f, barY - 34.0f), text, label.c_str());
}

void SceneManager::ProcessPendingDestroys()
{
	const UINT64 completedFrameFence = Dx12Device::Instance().GetCompletedFenceValue();
	if (!m_pendingDestroys.empty())
	{
		m_pendingDestroys.erase(
			std::remove_if(m_pendingDestroys.begin(), m_pendingDestroys.end(),
				[completedFrameFence](const PendingDestroy& p)
				{
					// fenceValue==0 はGPU待ち不要の遅延破棄。次のProcessで必ず解放する。
					return p.fenceValue == 0 || p.fenceValue <= completedFrameFence;
				}),
			m_pendingDestroys.end());
	}

	if (!m_pendingUploadDestroys.empty())
	{
		const UINT64 completedUploadFence = Dx12Device::Instance().GetCompletedUploadFenceValue();
		m_pendingUploadDestroys.erase(
			std::remove_if(m_pendingUploadDestroys.begin(), m_pendingUploadDestroys.end(),
				[completedUploadFence](const PendingDestroy& p)
				{
					return p.fenceValue == 0 || p.fenceValue <= completedUploadFence;
				}),
			m_pendingUploadDestroys.end());
	}
}


void SceneManager::PreDraw()
{
	const bool drawMainSceneBeforePrepare = ShouldDrawMainSceneLayer();
	const bool prepareNewSceneBehindCover =
		m_transitionPhase == TransitionPhase::FadeIn &&
		m_switchState == AsyncSwitchState::None &&
		m_currentScene != nullptr;

	// FadeIn直後はまだ本編を画面へ出さないが、閉じた遷移画面の裏でPreDrawだけは進める。
	// これでCamera/Fog/Light/StageProgress/RenderTransformを実描画前に確定できる。
	if (m_currentScene && (drawMainSceneBeforePrepare || prepareNewSceneBehindCover))
	{
		m_currentScene->GetECS().SetGlobalRenderStatePublishingEnabled(true);
		m_currentScene->PublishPendingSceneJsonExternalState();
		m_currentScene->PreDraw();

		if (prepareNewSceneBehindCover)
		{
			if (m_fadeInPreparedDrawFrames < 0xFFFFFFFFu)
			{
				++m_fadeInPreparedDrawFrames;
			}
		}
	}

	// PreDrawによってこのフレームでVisual Readyへ到達することがあるため再判定する。
	// Readyになったフレームは新Scene Cameraを維持し、TransitionWorld側のPreDrawは
	// DrawTransitionScene3D()直前へ回す。まだ覆っているフレームだけ遷移Cameraを先に確定する。
	const bool drawMainSceneAfterPrepare = ShouldDrawMainSceneLayer();
	if (!drawMainSceneAfterPrepare && m_transitionDesc.transitionSceneDraw3D)
	{
		if (BaseScene* transitionScene = GetActiveTransitionRuntimeScene())
		{
			if (transitionScene->Has3DRenderableContent())
			{
				transitionScene->PreDraw();
			}
		}
	}

	// Scene内にCamera GameObject/ECS Cameraが1つも無い場合でも、
	// StandardShader の CameraCB を毎フレーム安定したフォールバック値で更新する。
	Camera::EnsureFallbackCameraActive();
}

void SceneManager::Draw()
{
	if (m_currentScene)
	{
		m_currentScene->Draw();
	}
}

void SceneManager::DrawMotionVectors()
{
	if (m_currentScene)
		m_currentScene->DrawMotionVectors();
}

void SceneManager::DrawSprite()
{
	if (m_currentScene)
	{
		m_currentScene->DrawSprite();
	}
}


bool SceneManager::ChangeSceneImmediate(SceneId id)
{
	return ChangeSceneImmediateImpl(id, std::string());
}

bool SceneManager::ChangeSceneImmediateWithJson(SceneId id, const std::string& sceneJsonPath)
{
	return ChangeSceneImmediateImpl(id, sceneJsonPath);
}

bool SceneManager::ChangeSceneImmediateImpl(SceneId id, const std::string& sceneJsonPath)
{
	AppendSceneChangeLog("immediate id=%u json=%s  current id=%u json=%s",
		static_cast<unsigned>(id), sceneJsonPath.c_str(),
		static_cast<unsigned>(m_currentSceneId), m_currentSceneJsonPath.c_str());
	// 即時切替では現在シーンのPostUpdateが走らない場合があるため、ここでも確実に戻す。
	MOUSE.ForceReleaseCursorCapture(true);

	const SceneId resolvedId = ResolveAvailableSceneId(id);
	auto next = SceneFactory::Instance().Create(resolvedId);
	if (!next)
	{
		next = CreateFallbackEmptyScene(resolvedId, "ChangeSceneImmediate Create() returned null. " PROJECT_PLUGIN_NAME " may be missing, stale, or failed to load.");
		if (!next)
		{
			Camera::EnsureFallbackCameraActive();
			return false;
		}
	}

	// HotReload/即時Scene破棄では無制限Waitを使わない。
	// GPUやUploadQueueが詰まった場合でも、メインループを永久停止させない。
	if (!DrainDx12ForImmediateSceneMutation(2000))
	{
		return false;
	}

	CancelAsyncSceneLoad(true);
	ReleaseTransitionRuntimeScenes();
	SceneTransitionRuntimeState::Clear();
	m_transitionPhase = TransitionPhase::None;
	m_transitionTimer = 0.0f;
	m_transitionAlpha = 0.0f;
	m_loadingProgress = 0.0f;
	m_fadeOutAdvanceSignaled = false;
	m_loadingAdvanceSignaled = false;
	m_finishSignaled = false;
	m_finishWaitStartTick = 0;
	m_finishWaitWarned = false;
	m_pendingScene.reset();
	m_pendingDestroys.clear();
	m_pendingUploadDestroys.clear();
	m_switchState = AsyncSwitchState::None;
	m_pendingUploadFence = 0;
	m_hasSceneRequest = false;
	m_nextSceneJsonPath.clear();
	m_pendingSceneJsonPath.clear();

	ShaderManager::Instance().Standard().ClearBrightMaskTargets();
	ShaderManager::Instance().Standard().ResetMaterialTables();
	Physics::PhysicsWorld::Instance().ClearAll();
	ClearSharedSceneLighting();
	if (m_currentScene)
	{
		m_currentScene->GetECS().SetGlobalRenderStatePublishingEnabled(false);
	}
	m_currentScene.reset();

	{
		auto& dev = Dx12Device::Instance();
		dev.BeginUploadBatch();
		struct UploadScope
		{
			Dx12Device& device;
			~UploadScope() { device.EndUploadBatchAndWait(); }
		} scope{ dev };

		if (!sceneJsonPath.empty())
		{
			BaseScene::SetNextSceneJsonLoadFile(sceneJsonPath);
		}
		else
		{
			BaseScene::ClearNextSceneJsonLoadFile();
		}

		next->GetECS().SetGlobalRenderStatePublishingEnabled(false);

		if (!next->Init())
		{
			BaseScene::ClearNextSceneJsonLoadFile();
			Physics::PhysicsWorld::Instance().ClearAll();
			return false;
		}

		BaseScene::ClearNextSceneJsonLoadFile();

		next->GetECS().InstallAllAuto();
		next->ResolvePendingECSComponents();
	}

	ClearSharedSceneLighting();
	m_currentScene = std::move(next);
	m_currentSceneVisualResourcesReported = false;
	m_currentSceneVisualResourcesReady = false;
	m_presentationHoldUntilTick = 0;
	m_presentationHoldStartTick = 0;
	m_presentationHoldProgress = -1.0f;
	m_currentScene->GetECS().SetGlobalRenderStatePublishingEnabled(true);
	m_currentScene->PublishPendingSceneJsonExternalState();
	m_currentSceneId = resolvedId;
	m_currentSceneJsonPath = MakeSceneJsonPath(resolvedId, sceneJsonPath);
	BumpSceneChangeSerial();
	m_inputSuppressFrames = (std::max)(m_inputSuppressFrames, 2u);
	MOUSE.ClearButtonStates();
	m_pendingSceneId = resolvedId;
	m_nextSceneId = resolvedId;
	m_pendingSceneJsonPath.clear();
	m_nextSceneJsonPath.clear();

	Camera::ClearActiveCamera();
	return true;
}

void SceneManager::PreparePendingScenesForHotReloadUnload()
{
	// ここで無制限にGPU待ちすると、ImGuiの再読込ボタンから戻らず固まる。
	// 失敗時もゲームループへ戻すため、待機は短時間で打ち切る。
	(void)DrainDx12ForImmediateSceneMutation(2000);

	// currentSceneは呼び出し側(DllManager)がSave/Termする。
	// ここでは、後から破棄される可能性があるSceneだけを先に潰す。
	CancelAsyncSceneLoad(true);
	ReleaseTransitionRuntimeScenes();
	SceneTransitionRuntimeState::Clear();
	m_transitionPhase = TransitionPhase::None;
	m_transitionTimer = 0.0f;
	m_transitionAlpha = 0.0f;
	m_loadingProgress = 0.0f;
	m_fadeOutAdvanceSignaled = false;
	m_loadingAdvanceSignaled = false;
	m_pendingDestroys.clear();
	m_pendingUploadDestroys.clear();
	m_pendingScene.reset();
	m_pendingUploadFence = 0;
	m_switchState = AsyncSwitchState::None;
	m_hasSceneRequest = false;
	m_nextSceneJsonPath.clear();
	m_pendingSceneJsonPath.clear();
	m_forcePhysicsDebugOff = false;
}


bool SceneManager::ReleaseScenesOwnedBy(uint64_t ownerId, SceneId fallbackId, bool createFallbackScene)
{
	AppendSceneChangeLog("release scenes owned by plugin (hot reload) fallback id=%u createFallback=%d  current id=%u json=%s",
		static_cast<unsigned>(fallbackId), createFallbackScene ? 1 : 0,
		static_cast<unsigned>(m_currentSceneId), m_currentSceneJsonPath.c_str());
	if (ownerId == 0)
		return false;

	bool released = false;
	bool releasedCurrent = false;

	// DLL所有Sceneの破棄でも無制限GPU待ちは避ける。
	if (!DrainDx12ForImmediateSceneMutation(2000))
	{
		return false;
	}

	for (auto it = m_pendingDestroys.begin(); it != m_pendingDestroys.end();)
	{
		if (it->scene && it->scene->GetSceneOwnerId() == ownerId)
		{
			it = m_pendingDestroys.erase(it);
			released = true;
		}
		else
		{
			++it;
		}
	}

	for (auto it = m_pendingUploadDestroys.begin(); it != m_pendingUploadDestroys.end();)
	{
		if (it->scene && it->scene->GetSceneOwnerId() == ownerId)
		{
			it = m_pendingUploadDestroys.erase(it);
			released = true;
		}
		else
		{
			++it;
		}
	}

	if (m_pendingScene && m_pendingScene->GetSceneOwnerId() == ownerId)
	{
		m_pendingScene.reset();
		m_pendingSceneJsonPath.clear();
		m_switchState = AsyncSwitchState::None;
		m_pendingUploadFence = 0;
		released = true;
	}

	if (m_currentScene && m_currentScene->GetSceneOwnerId() == ownerId)
	{
		// 重要:
		// DLL所有Sceneを解放するとき、DLL登録を解除する前に fallback Scene を Init すると、
		// fallback側のECSへDLL所有Systemが再Installされる。
		// そのまま FreeLibrary すると、解放済みDLL内の vtable / std::function / type_info を
		// 次フレームで参照してアクセス違反になる。
		// ここではまず現在Sceneを完全に破棄するだけにし、必要なら呼び出し側が
		// DLL登録解除後に安全な fallback Scene を作る。
		ShaderManager::Instance().Standard().ClearBrightMaskTargets();
		ShaderManager::Instance().Standard().ResetMaterialTables();
		Physics::PhysicsWorld::Instance().ClearAll();

		m_currentScene->GetECS().SetGlobalRenderStatePublishingEnabled(false);
		ClearSharedSceneLighting();
		m_currentScene.reset();
		m_currentSceneJsonPath.clear();
		BumpSceneChangeSerial();
		Camera::ClearActiveCamera();
		Camera::EnsureFallbackCameraActive();
		m_currentSceneId = fallbackId;
		m_currentSceneJsonPath.clear();
		m_pendingSceneId = fallbackId;
		m_nextSceneId = fallbackId;
		m_pendingSceneJsonPath.clear();
		m_nextSceneJsonPath.clear();
		m_pendingScene.reset();
		m_pendingUploadFence = 0;
		m_switchState = AsyncSwitchState::None;
		m_hasSceneRequest = false;
		m_transitionPhase = TransitionPhase::None;
		m_transitionTimer = 0.0f;
		m_transitionAlpha = 0.0f;
		m_loadingProgress = 0.0f;
		m_forcePhysicsDebugOff = false;

		released = true;
		releasedCurrent = true;
	}

	if (releasedCurrent && createFallbackScene)
	{
		// 呼び出し側でDLL所有レジストリを解除済みのタイミングでのみ使うこと。
		ChangeSceneImmediate(fallbackId);
	}

	return released;
}


void SceneManager::ChangeScene(SceneId id)
{
	RequestChangeScene(id);
}

void SceneManager::ChangeSceneWithJson(SceneId id, const std::string& sceneJsonPath)
{
	RequestChangeSceneWithJson(id, sceneJsonPath);
}

void SceneManager::ChangeScene(std::unique_ptr<BaseScene> newScene)
{
	ChangeScene(SceneFactory::MakeScenePtr(newScene.release()));
}

void SceneManager::ChangeScene(ScenePtr newScene)
{
	{
		auto& dev = Dx12Device::Instance();
		dev.EndUploadBatchAndWait();
		dev.EndUploadCommandsAndWait();
	}

	CancelAsyncSceneLoad(true);
	ReleaseTransitionRuntimeScenes();
	SceneTransitionRuntimeState::Clear();
	m_transitionPhase = TransitionPhase::None;
	m_transitionTimer = 0.0f;
	m_transitionAlpha = 0.0f;
	m_loadingProgress = 0.0f;
	m_fadeOutAdvanceSignaled = false;
	m_loadingAdvanceSignaled = false;
	m_hasSceneRequest = false;
	m_nextSceneJsonPath.clear();
	m_pendingSceneJsonPath.clear();
	m_switchState = AsyncSwitchState::None;
	m_pendingScene.reset();
	m_pendingUploadFence = 0;

	const UINT64 retireFence = Dx12Device::Instance().GetLastSignaledFenceValue();

	MyAudio::Instance().StopAll();
	MyAudio::Instance().SetSceneTransitionVolume(1.0f);

	if (m_currentScene)
	{
		m_currentScene->GetECS().SetGlobalRenderStatePublishingEnabled(false);
		m_pendingDestroys.push_back(PendingDestroy{ std::move(m_currentScene), retireFence });
		ShaderManager::Instance().Standard().ClearBrightMaskTargets();
		ShaderManager::Instance().Standard().ResetMaterialTables();
	}

	if (!newScene)
	{
		Physics::PhysicsWorld::Instance().ClearAll();
		ClearSharedSceneLighting();
		m_currentScene.reset();
		m_currentSceneJsonPath.clear();
		BumpSceneChangeSerial();
		Camera::ClearActiveCamera();
		Camera::EnsureFallbackCameraActive();
		return;
	}

	{
		// 即時シーン切り替えでも、前シーンの物理Runtimeを先に破棄する。
		Physics::PhysicsWorld::Instance().ClearAll();

		auto& dev = Dx12Device::Instance();
		dev.BeginUploadBatch();
		struct _Scope { Dx12Device& d; ~_Scope() { d.EndUploadBatchAndWait(); } } scope{ dev };
		newScene->GetECS().SetGlobalRenderStatePublishingEnabled(false);
		if (!newScene->Init())
		{
			Camera::ClearActiveCamera();
			Camera::EnsureFallbackCameraActive();
			return;
		}

		// HotReload側のECS system/componentを、新しいシーンのWorldへ反映する。
		newScene->GetECS().InstallAllAuto();
		newScene->ResolvePendingECSComponents();
	}

	ClearSharedSceneLighting();
	m_currentScene = std::move(newScene);
	m_currentSceneVisualResourcesReported = false;
	m_currentSceneVisualResourcesReady = false;
	m_presentationHoldUntilTick = 0;
	m_presentationHoldStartTick = 0;
	m_presentationHoldProgress = -1.0f;
	m_currentScene->GetECS().SetGlobalRenderStatePublishingEnabled(true);
	m_currentScene->PublishPendingSceneJsonExternalState();
	BumpSceneChangeSerial();
	Camera::ClearActiveCamera();
	if (m_currentScene)
	{
		m_currentSceneId = m_currentScene->GetSceneRuntimeId();
		m_currentSceneJsonPath = MakeSceneJsonPath(m_currentSceneId);
	}
}


void SceneManager::Term()
{
	auto& dev = Dx12Device::Instance();
	dev.EndUploadBatchAndWait();
	dev.EndUploadCommandsAndWait();
	dev.WaitForGpu();

	CancelAsyncSceneLoad(true);
	ReleaseTransitionRuntimeScenes();
	SceneTransitionRuntimeState::Clear();
	m_transitionPhase = TransitionPhase::None;
	m_transitionTimer = 0.0f;
	m_transitionAlpha = 0.0f;
	m_loadingProgress = 0.0f;
	m_fadeOutAdvanceSignaled = false;
	m_loadingAdvanceSignaled = false;
	m_pendingDestroys.clear();
	m_pendingUploadDestroys.clear();
	if (m_currentScene)
	{
		m_currentScene->GetECS().SetGlobalRenderStatePublishingEnabled(false);
	}
	ClearSharedSceneLighting();
	m_currentScene.reset();
	m_currentSceneJsonPath.clear();
	m_pendingSceneJsonPath.clear();
	m_nextSceneJsonPath.clear();
	Camera::ClearActiveCamera();

	ShaderManager::Instance().Standard().ClearBrightMaskTargets();

	Physics::PhysicsWorld::Instance().ClearAll();
}
