#include "Pch.h"
#include "Framework/HotReload/HotReloadDllManager.h"
#include "Framework/Core/Logger.h"

#include "Framework/ECS/ECSAutoRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/NodeGraph/NodeGraphTargetRegistry.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/Core/EngineEvents.h"

namespace fs = std::filesystem;

namespace
{
	std::atomic<uint64_t> g_hotReloadOwnerSeed{ 1 };
	std::atomic<uint64_t> g_hotReloadCopySeed{ 1 };
	thread_local uint32_t g_tlsPluginOwnerId = 0;
	thread_local HotReload::DllManager* g_tlsActiveDllManager = nullptr;
	thread_local bool g_tlsPluginOnLoad = false;

	struct ScopedActiveDllManager
	{
		HotReload::DllManager* prev = nullptr;
		explicit ScopedActiveDllManager(HotReload::DllManager* cur)
		{
			prev = g_tlsActiveDllManager;
			g_tlsActiveDllManager = cur;
		}
		~ScopedActiveDllManager()
		{
			g_tlsActiveDllManager = prev;
		}
	};

	struct ScopedPluginOnLoad
	{
		bool prev = false;
		ScopedPluginOnLoad()
		{
			prev = g_tlsPluginOnLoad;
			g_tlsPluginOnLoad = true;
		}
		~ScopedPluginOnLoad()
		{
			g_tlsPluginOnLoad = prev;
		}
	};

	struct DeferredSpawnRequest
	{
		std::string key;
		bool deferredInit = true;
	};

	thread_local std::vector<DeferredSpawnRequest>* g_tlsDeferredSpawnQueue = nullptr;

	struct PluginTickRegistration
	{
		uint64_t ownerId = 0;
		std::string name;
		int order = 0;
		HotReload::TickCallbackFn fn = nullptr;
	};

	struct PluginCommandRegistration
	{
		uint64_t ownerId = 0;
		std::string label;
		HotReload::CommandCallbackFn fn = nullptr;
	};

	std::vector<PluginTickRegistration>& PluginTicks()
	{
		static std::vector<PluginTickRegistration> v;
		return v;
	}

	std::vector<PluginCommandRegistration>& PluginCommands()
	{
		static std::vector<PluginCommandRegistration> v;
		return v;
	}

	size_t UnregisterPluginCallbacksByOwner(uint64_t ownerId, size_t* outTicks = nullptr, size_t* outCommands = nullptr)
	{
		if (outTicks) *outTicks = 0;
		if (outCommands) *outCommands = 0;
		if (ownerId == 0)
			return 0;

		auto& ticks = PluginTicks();
		const size_t ticksBefore = ticks.size();
		ticks.erase(std::remove_if(ticks.begin(), ticks.end(), [ownerId](const PluginTickRegistration& t) { return t.ownerId == ownerId; }), ticks.end());
		const size_t tickRemoved = ticksBefore - ticks.size();

		auto& cmds = PluginCommands();
		const size_t cmdsBefore = cmds.size();
		cmds.erase(std::remove_if(cmds.begin(), cmds.end(), [ownerId](const PluginCommandRegistration& c) { return c.ownerId == ownerId; }), cmds.end());
		const size_t cmdRemoved = cmdsBefore - cmds.size();

		if (outTicks) *outTicks = tickRemoved;
		if (outCommands) *outCommands = cmdRemoved;
		return tickRemoved + cmdRemoved;
	}

	std::string Narrow(const std::wstring& ws)
	{
		if (ws.empty()) return {};
		const int needed = ::WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), -1, nullptr, 0, nullptr, nullptr);
		if (needed <= 1) return {};
		std::string out(static_cast<size_t>(needed - 1), '\0');
		::WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), -1, out.data(), needed, nullptr, nullptr);
		return out;
	}

	void DebugLog(const char* text)
	{
		if (!text) return;
		Debug::Logger::Instance().Info("HotReload", "%s", text);
	}

	using GetPluginApiFn = const HotReload::PluginApi* (__cdecl*)();

	uint64_t FileWriteStamp(const std::wstring& path)
	{
		std::error_code ec;
		const fs::path p(path);
		if (!fs::exists(p, ec) || ec)
			return 0;

		const auto ft = fs::last_write_time(p, ec);
		if (ec)
			return 0;

		using rep_t = decltype(ft.time_since_epoch().count());
		const rep_t v = ft.time_since_epoch().count();
		return static_cast<uint64_t>(v);
	}

	uint64_t NowTickMs()
	{
		return static_cast<uint64_t>(::GetTickCount64());
	}

	BaseScene* ToScene(const HotReload::SceneContext& ctx)
	{
		return static_cast<BaseScene*>(ctx.opaque);
	}

	void HostLog(const char* text)
	{
		const char* msg = text ? text : "(null)";
		DebugLog(msg);
		if (g_tlsActiveDllManager)
		{
			g_tlsActiveDllManager->AddLogLine(msg);
		}
	}

	uint32_t HostAllocateOwnerId()
	{
		if (g_tlsPluginOwnerId != 0)
			return g_tlsPluginOwnerId;
		return static_cast<uint32_t>(g_hotReloadOwnerSeed.fetch_add(1));
	}

	bool HostRegisterFixedSceneType(SceneId sceneId,
		const char* key,
		const char* label,
		const char* category,
		const std::type_info* typeInfo,
		HotReload::CreateRawSceneFn createFn,
		HotReload::DestroyRawSceneFn destroyFn)
	{
		if (!key || !*key || !createFn)
			return false;

		const uint64_t ownerId = (g_tlsPluginOwnerId != 0)
			? static_cast<uint64_t>(g_tlsPluginOwnerId)
			: 0ull;
		if (ownerId == 0)
			return false;

		const std::string sceneKey = key;
		const std::string sceneLabel = (label && *label) ? label : key;
		const std::string sceneCategory = (category && *category) ? category : "HotReload";

		(void)typeInfo;

		// SceneFactoryにはstd::function/lambdaを保持しない。
		// DLL側Sceneはcreate/destroyの生関数ポインタだけを登録し、
		// SceneFactory::Create() 側で ScenePtr に包む。
		SceneFactory::Instance().RegisterOwned(
			sceneId,
			sceneKey,
			sceneLabel,
			sceneCategory,
			ownerId,
			createFn,
			destroyFn);

		return true;
	}

	bool HostRegisterSceneType(const char* key,
		const char* label,
		const char* category,
		const std::type_info* typeInfo,
		HotReload::CreateRawSceneFn createFn,
		HotReload::DestroyRawSceneFn destroyFn)
	{
		if (!key || !*key)
			return false;
		return HostRegisterFixedSceneType(
			SceneFactory::MakeDynamicSceneId(key),
			key,
			label,
			category,
			typeInfo,
			createFn,
			destroyFn);
	}

	bool HostRequestChangeScene(SceneId id)
	{
		if (!SceneFactory::Instance().Find(id))
			return false;

		SceneManager::Instance().RequestChangeScene(id);
		return true;
	}

	bool HostRequestChangeSceneByKey(const char* key)
	{
		if (!key || !*key)
			return false;

		SceneId id{};
		if (!SceneFactory::Instance().TryFindIdByKey(key, id))
			return false;

		SceneManager::Instance().RequestChangeScene(id);
		return true;
	}

	bool HostRegisterGameObjectType(const char* key,
		const char* category,
		const std::type_info* typeInfo,
		HotReload::CreateRawGameObjectFn createFn,
		HotReload::DestroyRawGameObjectFn destroyFn)
	{
		if (!key || !*key || !createFn)
			return false;

		const uint64_t ownerId = (g_tlsPluginOwnerId != 0)
			? static_cast<uint64_t>(g_tlsPluginOwnerId)
			: 0ull;

		// GameObjectFactoryにはstd::function/lambdaを保持しない。
		// DLL側GameObjectはcreate/destroyの生関数ポインタだけを登録する。
		GameObjectFactory::Get().RegisterOwnedDynamic(
			key,
			(category && *category) ? category : "HotReload",
			createFn,
			destroyFn,
			ownerId,
			typeInfo);

		return true;
	}

	bool HostSpawnGameObjectByKey(HotReload::SceneContext& sceneCtx, const char* key, bool deferredInit)
	{
		BaseScene* scene = ToScene(sceneCtx);
		if (!scene || !key || !*key)
			return false;

		auto obj = GameObjectFactory::Get().Create(key);
		if (!obj)
			return false;

		if (deferredInit)
		{
			scene->AddObjectDeferred(obj);
		}
		else
		{
			obj->Init();
			scene->AddObject(obj);
		}
		return true;
	}

	bool HostQueueSpawnGameObjectByKey(HotReload::SceneContext& sceneCtx, const char* key, bool deferredInit)
	{
		(void)sceneCtx;

		if (!key || !*key)
			return false;

		if (g_tlsDeferredSpawnQueue)
		{
			constexpr size_t kMaxQueuedSpawnsPerOnLoad = 256;
			if (g_tlsDeferredSpawnQueue->size() >= kMaxQueuedSpawnsPerOnLoad)
			{
				std::ostringstream oss;
				oss << "Deferred spawn queue limit reached (" << kMaxQueuedSpawnsPerOnLoad
					<< "). Ignored key=" << key;
				DebugLog(oss.str().c_str());
				return false;
			}

			g_tlsDeferredSpawnQueue->push_back(DeferredSpawnRequest{ std::string(key), deferredInit });
			return true;
		}

		return HostSpawnGameObjectByKey(sceneCtx, key, deferredInit);
	}

	void FlushDeferredSpawns(BaseScene* scene, std::vector<DeferredSpawnRequest>& pending)
	{
		if (!scene)
		{
			pending.clear();
			return;
		}

		HotReload::SceneContext ctx{};
		ctx.opaque = scene;

		for (const auto& req : pending)
		{
			const bool ok = HostSpawnGameObjectByKey(ctx, req.key.c_str(), req.deferredInit);
			if (!ok)
			{
				std::ostringstream oss;
				oss << "Deferred spawn failed: key=" << req.key;
				DebugLog(oss.str().c_str());
			}
		}
		pending.clear();
	}

	bool HostRegisterEcsInstaller(const char* group,
		const char* name,
		int order,
		void(*installFn)(ECS::World&))
	{
		if (!group || !*group || !name || !*name || !installFn)
			return false;

		const uint64_t ownerId = (g_tlsPluginOwnerId != 0)
			? static_cast<uint64_t>(g_tlsPluginOwnerId)
			: 0ull;

		ECS::AutoRegistry::RegisterInstallerEx(group, name, order, ownerId, installFn);
		return true;
	}

	void HostRebuildScenePipelines(HotReload::SceneContext& sceneCtx)
	{
		// Plugin_OnLoad中のRegister_sys_*から何十回も呼ばれることがある。
		// その場でClearPipelineすると、同じOnLoad中に追加されたDLL由来Systemを
		// 破棄しながら再登録することになり、Debug STLのunordered_set/list内部が
		// 壊れて _Pnext=0xFFFFFFFFFFFFFFFF で落ちる原因になる。
		// OnLoad完了後、DllManager::LoadInternal側で1回だけ再構築する。
		if (g_tlsPluginOnLoad)
		{
			HostLog("RebuildScenePipelines deferred while Plugin_OnLoad");
			return;
		}

		if (BaseScene* scene = ToScene(sceneCtx))
		{
			scene->GetECS().ClearPipeline();
			scene->GetECS().InstallAllAuto();
			scene->ResolvePendingECSComponents();
		}
	}

	ECS::World* HostGetEcsWorld(HotReload::SceneContext& sceneCtx)
	{
		if (BaseScene* scene = ToScene(sceneCtx))
			return &scene->GetECS();
		return nullptr;
	}

	bool HostRegisterTickCallback(const char* name, int order, HotReload::TickCallbackFn fn)
	{
		if (!fn)
			return false;

		const uint64_t ownerId = (g_tlsPluginOwnerId != 0) ? static_cast<uint64_t>(g_tlsPluginOwnerId) : 0ull;
		if (ownerId == 0)
			return false;

		PluginTickRegistration e{};
		e.ownerId = ownerId;
		e.name = (name && *name) ? name : "PluginTick";
		e.order = order;
		e.fn = fn;

		auto& v = PluginTicks();
		auto it = std::find_if(v.begin(), v.end(), [&](const PluginTickRegistration& x)
			{
				return x.ownerId == e.ownerId && x.name == e.name;
			});
		if (it != v.end()) *it = e;
		else v.push_back(std::move(e));

		std::stable_sort(v.begin(), v.end(), [](const PluginTickRegistration& a, const PluginTickRegistration& b)
			{
				if (a.ownerId != b.ownerId) return a.ownerId < b.ownerId;
				if (a.order != b.order) return a.order < b.order;
				return a.name < b.name;
			});
		return true;
	}

	bool HostRegisterCommand(const char* label, HotReload::CommandCallbackFn fn)
	{
		if (!fn)
			return false;

		const uint64_t ownerId = (g_tlsPluginOwnerId != 0) ? static_cast<uint64_t>(g_tlsPluginOwnerId) : 0ull;
		if (ownerId == 0)
			return false;

		PluginCommandRegistration e{};
		e.ownerId = ownerId;
		e.label = (label && *label) ? label : "PluginCommand";
		e.fn = fn;

		auto& v = PluginCommands();
		auto it = std::find_if(v.begin(), v.end(), [&](const PluginCommandRegistration& x)
			{
				return x.ownerId == e.ownerId && x.label == e.label;
			});
		if (it != v.end()) *it = e;
		else v.push_back(std::move(e));
		return true;
	}

	bool HostRegisterEcsEditorComponentWithCategory(const char* displayName,
		ECS::Editor::ComponentCategory category,
		int order,
		HotReload::EcsHasFn hasFn,
		HotReload::EcsAddFn addFn,
		HotReload::EcsRemoveFn removeFn,
		HotReload::EcsDrawFn drawFn)
	{
		if (!displayName || !*displayName || !hasFn || !addFn || !removeFn || !drawFn)
			return false;

		const uint64_t ownerId = (g_tlsPluginOwnerId != 0)
			? static_cast<uint64_t>(g_tlsPluginOwnerId)
			: 0ull;

		if (ownerId == 0)
			return false;

		ECS::Editor::RegisterRawEx(
			displayName,
			category,
			order,
			ownerId,
			hasFn,
			addFn,
			removeFn,
			drawFn);

		return true;
	}

	bool HostRegisterEcsEditorComponent(const char* displayName,
		int order,
		HotReload::EcsHasFn hasFn,
		HotReload::EcsAddFn addFn,
		HotReload::EcsRemoveFn removeFn,
		HotReload::EcsDrawFn drawFn)
	{
		return HostRegisterEcsEditorComponentWithCategory(
			displayName,
			ECS::Editor::ComponentCategory::Other,
			order,
			hasFn,
			addFn,
			removeFn,
			drawFn);
	}
}

namespace HotReload
{
	DllManager& DllManager::Instance()
	{
		static DllManager* s_instance = new DllManager();
		return *s_instance;
	}

	DllManager::~DllManager()
	{
		Unload(nullptr);
	}

	void DllManager::AddLogLine(const char* utf8Line)
	{
		if (!utf8Line) return;
		AddLogLine(std::string(utf8Line));
	}

	void DllManager::TrimLogLocked()
	{
		constexpr size_t kMaxLogBytes = 96u * 1024u;
		constexpr size_t kKeepLogBytes = 64u * 1024u;
		if (m_logText.size() <= kMaxLogBytes)
			return;

		size_t eraseCount = m_logText.size() - kKeepLogBytes;
		const size_t lineBreak = m_logText.find('\n', eraseCount);
		if (lineBreak != std::string::npos && lineBreak + 1 < m_logText.size())
		{
			eraseCount = lineBreak + 1;
		}
		m_logText.erase(0, eraseCount);

		constexpr const char* kTrimMarker = "[HotReload] log truncated; showing recent output only.\n";
		if (m_logText.rfind(kTrimMarker, 0) != 0)
		{
			m_logText.insert(0, kTrimMarker);
		}
	}

	void DllManager::AddLogLine(const std::string& utf8Line)
	{
		std::lock_guard<std::mutex> lock(m_logMutex);

		SYSTEMTIME st{};
		::GetLocalTime(&st);
		char timeBuf[64] = {};
		std::snprintf(timeBuf, sizeof(timeBuf), "[%02u:%02u:%02u] ", st.wHour, st.wMinute, st.wSecond);

		m_logText.append(timeBuf);
		m_logText.append(utf8Line);
		if (m_logText.empty() || m_logText.back() != '\n')
			m_logText.push_back('\n');
		TrimLogLocked();
		m_logVersion.fetch_add(1, std::memory_order_relaxed);
	}

	void DllManager::AddLogRaw(const char* utf8Text, size_t len)
	{
		if (!utf8Text) return;
		if (len == 0) len = std::strlen(utf8Text);
		if (len == 0) return;

		std::lock_guard<std::mutex> lock(m_logMutex);
		m_logText.append(utf8Text, utf8Text + len);
		TrimLogLocked();
		m_logVersion.fetch_add(1, std::memory_order_relaxed);
	}

	void DllManager::ClearLog()
	{
		std::lock_guard<std::mutex> lock(m_logMutex);
		m_logText.clear();
		m_logVersion.fetch_add(1, std::memory_order_relaxed);
	}

	std::string DllManager::GetLogTextCopy() const
	{
		std::lock_guard<std::mutex> lock(m_logMutex);
		return m_logText;
	}

	uint64_t DllManager::GetLogVersion() const
	{
		return m_logVersion.load(std::memory_order_relaxed);
	}

	bool DllManager::PrepareSceneForReload(BaseScene* scene)
	{
		if (!scene) return false;

		bool hadSnapshot = false;
		if (m_preserveSceneSnapshotOnReload)
		{
			AddLogLine("Reload step: scene SaveJson begin");
			scene->SaveJson();
			hadSnapshot = true;
		}
		else
		{
			// スナップショットOFFでも、DLL所有のGameObject/System/Componentは
			// FreeLibrary前に必ず破棄する。ここで何もしないと古いDLLのvtable/関数ポインタが
			// sceneに残り、反映後のdefault_deleteやTickで落ちる。
			AddLogLine("Reload step: scene snapshot skipped, but scene destruction is required");
		}

		// DLL内で生成されたGameObject/ECS/描画リソースを破棄する前に、
		// Editor選択・ActiveCamera・GPU参照を先に切る。
		// これをしないと、FreeLibrary後にInspector/Camera/GPU側が古いポインタを触り、
		// std::default_delete や nvwgf2umx.dll のアクセス違反につながる。
		AddLogLine("Reload step: clear editor selection / active camera");
		EngineEvents::Notify(EngineEvents::Event::PluginUnloading);
		Camera::ClearActiveCamera();

		AddLogLine("Reload step: GPU drain before scene destruction");
		auto& dev = Dx12Device::Instance();
		if (dev.IsUploadBatchActive())
		{
			const UINT64 uploadFence = dev.EndUploadBatch();
			const uint64_t start = static_cast<uint64_t>(::GetTickCount64());
			while (uploadFence != 0 && dev.GetCompletedUploadFenceValue() < uploadFence)
			{
				if (static_cast<uint64_t>(::GetTickCount64()) - start > 2000ull)
				{
					AddLogLine("Reload warning: upload batch wait timeout before scene destruction");
					break;
				}
				::Sleep(1);
			}
		}
		else if (dev.GetUploadCmdListIfOpen())
		{
			const UINT64 uploadFence = dev.EndUploadCommands();
			const uint64_t start = static_cast<uint64_t>(::GetTickCount64());
			while (uploadFence != 0 && dev.GetCompletedUploadFenceValue() < uploadFence)
			{
				if (static_cast<uint64_t>(::GetTickCount64()) - start > 2000ull)
				{
					AddLogLine("Reload warning: upload command wait timeout before scene destruction");
					break;
				}
				::Sleep(1);
			}
		}
		if (!dev.WaitForGpu(2000))
		{
			AddLogLine("Reload warning: WaitForGpu timeout. Continue scene destruction, but driver may still be busy.");
		}

		ShaderManager::Instance().Standard().ClearBrightMaskTargets();
		ShaderManager::Instance().Standard().ResetMaterialTables();
		Physics::PhysicsWorld::Instance().ClearAll();

		AddLogLine("Reload step: scene Term / ECS ClearPipeline begin");
		scene->Term();
		scene->GetECS().ClearPipeline();
		AddLogLine("Reload step: scene prepared");
		return hadSnapshot;
	}

	void DllManager::RestoreSceneAfterReload(BaseScene* scene, bool hadSnapshot)
	{
		if (!scene || !hadSnapshot) return;

		AddLogLine("Reload step: ECS InstallAllAuto before LoadJson");
		scene->GetECS().InstallAllAuto();
		AddLogLine("Reload step: scene LoadJson begin");
		scene->LoadJson();
		AddLogLine("Reload step: ResolvePendingECSComponents begin");
		scene->ResolvePendingECSComponents();
		AddLogLine("Reload step: scene restored");
	}

	void DllManager::RebuildScenePipelines(BaseScene* scene)
	{
		if (!scene) return;
		AddLogLine("Reload step: ECS pipeline rebuild begin");
		scene->GetECS().ClearPipeline();
		scene->GetECS().InstallAllAuto();
		scene->ResolvePendingECSComponents();
		AddLogLine("Reload step: ECS pipeline rebuild finished");
	}

	bool DllManager::UpdateSourceTimestamp()
	{
		if (m_sourcePath.empty())
			return false;
		m_sourceWriteStamp = FileWriteStamp(m_sourcePath);
		ResetAutoReloadWatch();
		return (m_sourceWriteStamp != 0);
	}

	void DllManager::ResetAutoReloadWatch()
	{
		m_pendingSourceWriteStamp = 0;
		m_pendingChangeDetectedTickMs = 0;
		m_lastAutoReloadAttemptTickMs = 0;
	}

	void DllManager::UnregisterOwner()
	{
		if (m_ownerId == 0)
			return;

		const size_t removedScenes = SceneFactory::Instance().UnregisterByOwner(m_ownerId);
		const size_t removedGameObjects = GameObjectFactory::Get().UnregisterByOwner(m_ownerId);
		const size_t removedEcsInstallers = ECS::AutoRegistry::UnregisterByOwner(m_ownerId);
		const size_t removedEcsFactory = ECS::ECSComponentFactory::Instance().UnregisterByOwner(m_ownerId);
		const size_t removedEditorEntries = ECS::Editor::UnregisterByOwner(m_ownerId);
		const size_t removedNodeGraphTargets = Debug::NodeGraph::NodeGraphTargetRegistry::Instance().UnregisterByOwner(m_ownerId);
		const size_t removedNodeGraphFunctions = Debug::NodeGraph::NodeGraphFunctionRegistry::Instance().UnregisterByOwner(m_ownerId);
		size_t removedTicks = 0;
		size_t removedCommands = 0;
		UnregisterPluginCallbacksByOwner(m_ownerId, &removedTicks, &removedCommands);

		if (removedScenes || removedGameObjects || removedEcsInstallers || removedEcsFactory || removedEditorEntries || removedNodeGraphTargets || removedNodeGraphFunctions || removedTicks || removedCommands)
		{
			std::ostringstream oss;
			oss << "UnregisterByOwner(" << m_ownerId << ") Scene=" << removedScenes
				<< " GO=" << removedGameObjects
				<< " ECSInstaller=" << removedEcsInstallers
				<< " ECSFactory=" << removedEcsFactory
				<< " ECSEditor=" << removedEditorEntries
				<< " NodeGraph=" << removedNodeGraphTargets
				<< " NodeGraphFn=" << removedNodeGraphFunctions
				<< " Tick=" << removedTicks
				<< " Cmd=" << removedCommands;
			DebugLog(oss.str().c_str());
		}
	}

	void DllManager::UnloadInternal(bool willReload, BaseScene* sceneForStateReload)
	{
		bool releasedOwnedScene = false;
		bool needFallbackAfterFinalUnload = false;

		EngineEvents::Notify(EngineEvents::Event::PluginUnloading);
		Camera::ClearActiveCamera();

		if (m_ownerId != 0)
		{
			BaseScene* currentScene = SceneManager::Instance().GetCurrentScene();
			if (currentScene && currentScene->GetSceneOwnerId() == m_ownerId)
			{
				m_restoreOwnedSceneAfterReload = willReload;
				m_restoreOwnedSceneJsonAfterReload = willReload && m_preserveSceneSnapshotOnReload;
				m_restoreOwnedSceneId = SceneManager::Instance().GetCurrentSceneId();
				m_restoreOwnedSceneJsonPath = currentScene->GetSceneJsonFilename();

				if (m_restoreOwnedSceneJsonAfterReload)
				{
					currentScene->SaveJson();
				}

				// fallback Scene をここで作ると、DLL所有installerがまだAutoRegistryに残っているため、
				// fallback側WorldにDLL所有SystemがInstallされてしまう。
				// その状態で FreeLibrary すると次フレームで落ちるので、まずはSceneを空にするだけにする。
				releasedOwnedScene = SceneManager::Instance().ReleaseScenesOwnedBy(m_ownerId, kDefaultSceneId, false);
				needFallbackAfterFinalUnload = !willReload && releasedOwnedScene;
				sceneForStateReload = SceneManager::Instance().GetCurrentScene();
			}
			else
			{
				releasedOwnedScene = SceneManager::Instance().ReleaseScenesOwnedBy(m_ownerId, kDefaultSceneId, false);
			}
		}

		const bool hadSnapshot = releasedOwnedScene ? false : PrepareSceneForReload(sceneForStateReload);
		if (willReload)
		{
			m_hasPreparedReloadSnapshot = hadSnapshot;
			m_preparedReloadScene = sceneForStateReload;
		}
		else
		{
			m_hasPreparedReloadSnapshot = false;
			m_preparedReloadScene = nullptr;
			m_restoreOwnedSceneAfterReload = false;
			m_restoreOwnedSceneJsonAfterReload = false;
			m_restoreOwnedSceneId = kDefaultSceneId; m_restoreOwnedSceneJsonPath.clear();
		}

		if (m_pluginApi && m_pluginApi->onUnload)
		{
			try
			{
				SceneContext sceneCtx{};
				sceneCtx.opaque = sceneForStateReload;

				g_tlsPluginOwnerId = static_cast<uint32_t>(m_ownerId);
				ScopedActiveDllManager activeScope(this);
				m_pluginApi->onUnload(m_hostContext, sceneCtx);
				g_tlsPluginOwnerId = 0;
			}
			catch (...)
			{
				g_tlsPluginOwnerId = 0;
				DebugLog("Plugin onUnload caused an exception (ignored)");
			}
		}

		// 現在Scene/WorldからDLL型を消してから、DLL所有レジストリを解除する。
		// ECSComponentFactory は関数ポインタ保持にしているため、ここでの登録解除も
		// std::function のDLL内 _Func_impl破棄に依存しない。
		UnregisterOwner();

		if (m_module)
		{
			::FreeLibrary(reinterpret_cast<HMODULE>(m_module));
			m_module = nullptr;
		}

		m_pluginApi = nullptr;
		m_hostContext = {};
		m_pluginName.clear();

		if (!m_loadedCopyPath.empty())
		{
			std::error_code ec;
			fs::remove(m_loadedCopyPath, ec);
			m_loadedCopyPath.clear();
		}

		if (!willReload)
		{
			if (hadSnapshot)
			{
				RestoreSceneAfterReload(sceneForStateReload, hadSnapshot);
			}
			else if (sceneForStateReload)
			{
				RebuildScenePipelines(sceneForStateReload);
			}
			else if (needFallbackAfterFinalUnload)
			{
				SceneManager::Instance().ChangeSceneImmediate(kDefaultSceneId);
			}
			m_hasPreparedReloadSnapshot = false;
			m_preparedReloadScene = nullptr;
		}
	}


	void DllManager::ClearOwnedSceneRestore()
	{
		m_restoreOwnedSceneAfterReload = false;
		m_restoreOwnedSceneJsonAfterReload = false;
		m_restoreOwnedSceneId = kDefaultSceneId;
		m_restoreOwnedSceneJsonPath.clear();
	}

	void DllManager::BuildHostContext()
	{
		m_hostContext = {};
		m_hostContext.Log = &HostLog;
		m_hostContext.AllocateOwnerId = &HostAllocateOwnerId;
		m_hostContext.RegisterSceneType = &HostRegisterSceneType;
		m_hostContext.RegisterFixedSceneType = &HostRegisterFixedSceneType;
		m_hostContext.RequestChangeScene = &HostRequestChangeScene;
		m_hostContext.RequestChangeSceneByKey = &HostRequestChangeSceneByKey;
		m_hostContext.RegisterGameObjectType = &HostRegisterGameObjectType;
		m_hostContext.SpawnGameObjectByKey = &HostSpawnGameObjectByKey;
		m_hostContext.QueueSpawnGameObjectByKey = &HostQueueSpawnGameObjectByKey;
		m_hostContext.RegisterEcsInstaller = &HostRegisterEcsInstaller;
		m_hostContext.RebuildScenePipelines = &HostRebuildScenePipelines;
		m_hostContext.GetEcsWorld = &HostGetEcsWorld;
		m_hostContext.RegisterTickCallback = &HostRegisterTickCallback;
		m_hostContext.RegisterCommand = &HostRegisterCommand;
		m_hostContext.RegisterEcsEditorComponent = &HostRegisterEcsEditorComponent;
		m_hostContext.RegisterEcsEditorComponentWithCategory = &HostRegisterEcsEditorComponentWithCategory;
	}

	// DLL を別名コピーして読み込み、Plugin API を検証する。失敗時はコピーを消して false (エラーは SetError 済み)。
	bool DllManager::LoadPluginModuleCopy(const std::wstring& srcPath, std::wstring& outCopyPathW, void*& outModule, const PluginApi*& outApi)
	{
		std::error_code ec;
		const fs::path src(srcPath);
		const uint64_t copyId = g_hotReloadCopySeed.fetch_add(1);
		const fs::path outCopyPath = src.parent_path() / (src.stem().wstring() + L".hotreload." + std::to_wstring(copyId) + src.extension().wstring());
		AddLogLine("DLL load step: copy dll to hotreload copy");
		fs::copy_file(src, outCopyPath, fs::copy_options::overwrite_existing, ec);
		if (ec)
		{
			SetError("DLL copy failed: " + ec.message());
			return false;
		}

		AddLogLine("DLL load step: LoadLibraryExW begin");
		HMODULE mod = ::LoadLibraryExW(outCopyPath.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
		// 古い環境や検索フラグ非対応環境では従来方式へフォールバックする。
		if (!mod && ::GetLastError() == ERROR_INVALID_PARAMETER) mod = ::LoadLibraryW(outCopyPath.c_str());
		if (!mod)
		{
			std::ostringstream oss;
			oss << "LoadLibraryExW failed. Win32Error=" << ::GetLastError();
			SetError(oss.str());
			fs::remove(outCopyPath, ec);
			return false;
		}
		const auto fail = [&](const std::string& message)
		{
			SetError(message);
			::FreeLibrary(mod);
			fs::remove(outCopyPath, ec);
			return false;
		};

		AddLogLine("DLL load step: GetProcAddress HotReload_GetPluginApi");
		auto* getApi = reinterpret_cast<GetPluginApiFn>(::GetProcAddress(mod, "HotReload_GetPluginApi"));
		if (!getApi) return fail("HotReload_GetPluginApi export not found");

		const PluginApi* api = nullptr;
		AddLogLine("DLL load step: get plugin API");
		try
		{
			api = getApi();
		}
		catch (...)
		{
			api = nullptr;
		}
		if (!api || !api->onLoad) return fail("Plugin API is invalid (null or missing onLoad)");
		if (api->apiVersion != kPluginApiVersion)
		{
			std::ostringstream oss;
			oss << "Plugin API version mismatch. plugin=" << api->apiVersion << " host=" << kPluginApiVersion;
			return fail(oss.str());
		}
		outCopyPathW = outCopyPath.wstring();
		outModule = mod;
		outApi = api;
		return true;
	}

	// 読み込み成功後に Scene を戻す。Plugin 所有の Scene は開いていた JSON ごと開き直す。
	// 遅延 Spawn を流し込む先の Scene を返す。
	BaseScene* DllManager::RestoreSceneAfterSuccessfulLoad(BaseScene* sceneForStateReload, bool hadSnapshot)
	{
		if (!m_restoreOwnedSceneAfterReload)
		{
			if (hadSnapshot) RestoreSceneAfterReload(sceneForStateReload, hadSnapshot);
			else if (sceneForStateReload) RebuildScenePipelines(sceneForStateReload);
			return sceneForStateReload;
		}

		const SceneId restoreId = m_restoreOwnedSceneId;
		const bool shouldLoadJson = m_restoreOwnedSceneJsonAfterReload;
		const std::string restoreJsonPath = m_restoreOwnedSceneJsonPath;
		ClearOwnedSceneRestore();

		auto& sceneManager = SceneManager::Instance();
		// 開いていたJSON（ステージなど）を指定して戻す。SceneIdだけだと既定のJSONが読まれ、
		// パスもステージでなくなる（開始演出・HUDが出なくなる）。
		const bool changed = restoreJsonPath.empty()
			? sceneManager.ChangeSceneImmediate(restoreId)
			: sceneManager.ChangeSceneImmediateWithJson(restoreId, restoreJsonPath);
		if (!changed)
		{
			sceneManager.ChangeSceneImmediate(kDefaultSceneId);
			return sceneManager.GetCurrentScene();
		}
		BaseScene* scene = sceneManager.GetCurrentScene();
		if (scene && shouldLoadJson)
		{
			scene->LoadJson();
			scene->GetECS().InstallAllAuto();
			scene->ResolvePendingECSComponents();
		}
		return scene;
	}

	bool DllManager::LoadInternal(const std::wstring& dllPath, BaseScene* sceneForStateReload)
	{
		m_lastError.clear();
		const bool hadSnapshot = m_hasPreparedReloadSnapshot && m_preparedReloadScene == sceneForStateReload;
		const auto finishReload = [&]()
		{
			m_hasPreparedReloadSnapshot = false;
			m_preparedReloadScene = nullptr;
		};
		// 失敗時は、Plugin 所有の Scene なら既定 Scene へ、そうでなければ読み込み前の状態へ戻す。
		const auto restoreAfterFailedLoad = [&]()
		{
			if (m_restoreOwnedSceneAfterReload)
			{
				SceneManager::Instance().ChangeSceneImmediate(kDefaultSceneId);
				ClearOwnedSceneRestore();
			}
			else if (hadSnapshot)
			{
				RestoreSceneAfterReload(sceneForStateReload, hadSnapshot);
			}
			else if (sceneForStateReload)
			{
				RebuildScenePipelines(sceneForStateReload);
			}
			finishReload();
			return false;
		};

		std::error_code ec;
		const fs::path src(dllPath);
		AddLogLine("DLL load step: check source file");
		if (!fs::exists(src, ec))
		{
			SetError("DLL file not found: " + Narrow(dllPath));
			return restoreAfterFailedLoad();
		}

		std::wstring dst;
		void* moduleHandle = nullptr;
		const PluginApi* api = nullptr;
		if (!LoadPluginModuleCopy(dllPath, dst, moduleHandle, api)) return restoreAfterFailedLoad();
		HMODULE mod = static_cast<HMODULE>(moduleHandle);

		if (m_ownerId == 0) m_ownerId = g_hotReloadOwnerSeed.fetch_add(1);
		BuildHostContext();

		std::vector<DeferredSpawnRequest> deferredSpawns;
		AddLogLine("DLL load step: plugin onLoad begin");
		try
		{
			SceneContext sceneCtx{};
			sceneCtx.opaque = sceneForStateReload;
			g_tlsPluginOwnerId = static_cast<uint32_t>(m_ownerId);
			g_tlsDeferredSpawnQueue = &deferredSpawns;
			ScopedActiveDllManager activeScope(this);
			ScopedPluginOnLoad onLoadScope;
			api->onLoad(m_hostContext, sceneCtx);
			g_tlsDeferredSpawnQueue = nullptr;
			g_tlsPluginOwnerId = 0;
			AddLogLine("DLL load step: plugin onLoad finished");
		}
		catch (...)
		{
			g_tlsDeferredSpawnQueue = nullptr;
			g_tlsPluginOwnerId = 0;
			SetError("Plugin onLoad caused an exception");
			UnregisterOwner();
			::FreeLibrary(mod);
			fs::remove(dst, ec);
			return restoreAfterFailedLoad();
		}

		m_module = mod;
		m_pluginApi = api;
		m_sourcePath = dllPath;
		m_loadedCopyPath = dst;
		m_pluginName = Narrow(src.stem().wstring());
		UpdateSourceTimestamp();

		FlushDeferredSpawns(RestoreSceneAfterSuccessfulLoad(sceneForStateReload, hadSnapshot), deferredSpawns);
		finishReload();
		return true;
	}

	bool DllManager::Load(const std::wstring& dllPath, BaseScene* sceneForStateReload)
	{
		if (m_operationInProgress.exchange(true, std::memory_order_acq_rel))
		{
			SetError("Load skipped: another hot reload operation is already running");
			AddLogLine("Load skipped: another hot reload operation is already running");
			return false;
		}
		struct OperationScope
		{
			std::atomic<bool>& flag;
			~OperationScope() { flag.store(false, std::memory_order_release); }
		} scope{ m_operationInProgress };

		ResetAutoReloadWatch();
		AddLogLine("DLL load begin");
		if (IsLoaded())
		{
			AddLogLine("DLL load: unload current copy first");
			UnloadInternal(true, sceneForStateReload);
		}
		const bool ok = LoadInternal(dllPath, sceneForStateReload);
		AddLogLine(ok ? "DLL load finished" : (std::string("DLL load failed: ") + m_lastError));
		return ok;
	}

	bool DllManager::Reload(BaseScene* sceneForStateReload)
	{
		if (m_operationInProgress.exchange(true, std::memory_order_acq_rel))
		{
			SetError("Reload skipped: another hot reload operation is already running");
			AddLogLine("Reload skipped: another hot reload operation is already running");
			return false;
		}
		struct OperationScope
		{
			std::atomic<bool>& flag;
			~OperationScope() { flag.store(false, std::memory_order_release); }
		} scope{ m_operationInProgress };

		ResetAutoReloadWatch();
		if (m_sourcePath.empty())
		{
			SetError("Reload failed: source path is empty (call Load once first)");
			AddLogLine("Reload failed: source path is empty (call Load once first)");
			return false;
		}

		AddLogLine("DLL reload begin");
		if (IsLoaded())
		{
			AddLogLine("DLL reload: unload current copy");
			UnloadInternal(true, sceneForStateReload);
		}

		AddLogLine("DLL reload: load rebuilt dll");
		const bool ok = LoadInternal(m_sourcePath, sceneForStateReload);
		AddLogLine(ok ? "DLL reload finished" : (std::string("DLL reload failed: ") + m_lastError));
		return ok;
	}

	bool DllManager::AcknowledgeSourceTimestamp()
	{
		if (m_sourcePath.empty())
			return false;

		const uint64_t stamp = FileWriteStamp(m_sourcePath);
		if (stamp == 0)
			return false;

		m_sourceWriteStamp = stamp;
		ResetAutoReloadWatch();
		AddLogLine("AutoReload watch: rebuilt DLL timestamp acknowledged; manual apply is required");
		return true;
	}

	bool DllManager::ReloadIfChanged(BaseScene* sceneForStateReload)
	{
		if (!IsLoaded() || m_sourcePath.empty())
			return false;

		const uint64_t nowStamp = FileWriteStamp(m_sourcePath);
		if (nowStamp == 0)
			return false;

		if (m_sourceWriteStamp == 0)
		{
			m_sourceWriteStamp = nowStamp;
			ResetAutoReloadWatch();
			return false;
		}

		if (nowStamp == m_sourceWriteStamp)
		{
			ResetAutoReloadWatch();
			return false;
		}

		const uint64_t nowMs = NowTickMs();

		if (m_pendingSourceWriteStamp != nowStamp)
		{
			m_pendingSourceWriteStamp = nowStamp;
			m_pendingChangeDetectedTickMs = nowMs;
			m_lastAutoReloadAttemptTickMs = 0;
			return false;
		}

		if (nowMs - m_pendingChangeDetectedTickMs < static_cast<uint64_t>(m_autoReloadDebounceMs))
			return false;

		if (m_lastAutoReloadAttemptTickMs != 0 &&
			nowMs - m_lastAutoReloadAttemptTickMs < static_cast<uint64_t>(m_autoReloadRetryIntervalMs))
		{
			return false;
		}

		m_lastAutoReloadAttemptTickMs = nowMs;

		if (Reload(sceneForStateReload))
		{
			return true;
		}

		m_pendingSourceWriteStamp = nowStamp;
		m_pendingChangeDetectedTickMs = nowMs;
		return false;
	}

	void DllManager::Unload(BaseScene* sceneForStateReload)
	{
		if (m_operationInProgress.exchange(true, std::memory_order_acq_rel))
		{
			AddLogLine("Unload skipped: another hot reload operation is already running");
			return;
		}
		struct OperationScope
		{
			std::atomic<bool>& flag;
			~OperationScope() { flag.store(false, std::memory_order_release); }
		} scope{ m_operationInProgress };

		ResetAutoReloadWatch();
		if (!IsLoaded())
		{
			UnregisterOwner();
			return;
		}
		AddLogLine("DLL unload begin");
		UnloadInternal(false, sceneForStateReload);
		AddLogLine("DLL unload finished");
	}

	bool DllManager::UnloadForBuild(BaseScene* sceneForStateReload)
	{
		if (m_operationInProgress.exchange(true, std::memory_order_acq_rel))
		{
			AddLogLine("UnloadForBuild skipped: another hot reload operation is already running");
			return false;
		}
		struct OperationScope
		{
			std::atomic<bool>& flag;
			~OperationScope() { flag.store(false, std::memory_order_release); }
		} scope{ m_operationInProgress };

		ResetAutoReloadWatch();

		if (!IsLoaded())
		{
			UnregisterOwner();
			return false;
		}

		const bool prevPreserve = m_preserveSceneSnapshotOnReload;
		m_preserveSceneSnapshotOnReload = true;
		AddLogLine("UnloadForBuild begin");
		UnloadInternal(true, sceneForStateReload);
		AddLogLine("UnloadForBuild finished");
		m_preserveSceneSnapshotOnReload = prevPreserve;

		return m_hasPreparedReloadSnapshot || m_restoreOwnedSceneAfterReload;
	}

	void DllManager::Tick(BaseScene* scene, float dt)
	{
		if (m_operationInProgress.load(std::memory_order_acquire))
			return;
		if (!IsLoaded() || m_ownerId == 0)
			return;

		std::vector<PluginTickRegistration> local;
		for (const auto& e : PluginTicks())
		{
			if (e.ownerId == m_ownerId && e.fn)
				local.push_back(e);
		}
		if (local.empty())
			return;

		SceneContext sceneCtx{};
		sceneCtx.opaque = scene;

		for (const auto& e : local)
		{
			try
			{
				ScopedActiveDllManager activeScope(this);
				e.fn(m_hostContext, sceneCtx, dt);
			}
			catch (...)
			{
				std::ostringstream oss;
				oss << "Plugin tick callback exception: " << e.name;
				DebugLog(oss.str().c_str());
			}
		}
	}

	size_t DllManager::GetCommandCount() const
	{
		if (m_ownerId == 0) return 0;
		size_t count = 0;
		for (const auto& c : PluginCommands())
		{
			if (c.ownerId == m_ownerId && c.fn)
				++count;
		}
		return count;
	}

	std::string DllManager::GetCommandLabel(size_t filteredIndex) const
	{
		if (m_ownerId == 0) return {};
		size_t i = 0;
		for (const auto& c : PluginCommands())
		{
			if (c.ownerId != m_ownerId || !c.fn)
				continue;
			if (i == filteredIndex)
				return c.label;
			++i;
		}
		return {};
	}

	bool DllManager::RunCommand(size_t filteredIndex, BaseScene* scene)
	{
		if (!IsLoaded() || m_ownerId == 0)
			return false;

		HotReload::CommandCallbackFn fn = nullptr;
		std::string label;
		size_t i = 0;
		for (const auto& c : PluginCommands())
		{
			if (c.ownerId != m_ownerId || !c.fn)
				continue;
			if (i == filteredIndex)
			{
				fn = c.fn;
				label = c.label;
				break;
			}
			++i;
		}
		if (!fn)
			return false;

		SceneContext sceneCtx{};
		sceneCtx.opaque = scene;
		try
		{
			ScopedActiveDllManager activeScope(this);
			fn(m_hostContext, sceneCtx);
			return true;
		}
		catch (...)
		{
			std::ostringstream oss;
			oss << "Plugin command exception: " << label;
			DebugLog(oss.str().c_str());
			SetError(std::string("Plugin command exception: ") + label);
			return false;
		}
	}

	size_t DllManager::GetTickCallbackCount() const
	{
		if (m_ownerId == 0) return 0;
		size_t count = 0;
		for (const auto& t : PluginTicks())
		{
			if (t.ownerId == m_ownerId && t.fn)
				++count;
		}
		return count;
	}

}
