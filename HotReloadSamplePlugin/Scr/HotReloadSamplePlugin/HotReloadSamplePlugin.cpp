#include "Pch.h"
#include "Framework/HotReload/HotReloadRegistrationHelpers.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Scr/Game/Integration/GameCommonIntegration.h"
#include "Scr/Common/Puppet2D/sys_Puppet2D.h"
#include "Scr/Common/Shader/FullscreenShader2D/HotReloadFullscreenShader2D.h"

#include "Scr/Generated/GeneratedDeclarations.inl"

namespace SampleHotReload
{
	static HotReload::LogFn g_log = nullptr;
	static uint32_t g_ownerId = 0;
	static uint64_t g_tickCounter = 0;

	static constexpr const char* kTickName = "Sample.TickRuntime";
	static constexpr const char* kInstallerName = HOTRELOAD_TYPE_KEY(SampleHotReloadInstaller);

	static void Log(const char* msg)
	{
		if (g_log) g_log(msg);
	}

	// サンプルプラグインは軽量かつ安定した構成に保つ。
	// このサンプルは次の用途に絞る。
	//   - 読み込み / 解放
	//   - ECS installer callback の登録（現状no-op）
	//   - ランタイムtick callback（host拡張）
	//   - host側で描画するコマンドボタン
	//   - ランタイム生成された obj_*/cmp_*/sys_*/ecs_*/scn_*.h/.cpp の登録
	// 組み込みエンジンオブジェクトを自動生成しないよう、意図的に制限している。

	static void InstallSampleSystems_NoOp(ECS::World& world)
	{
		(void)world;
		Log("SampleHotReload: ECS installer callback invoked (no-op)");
	}

	static void Cmd_RebuildPipelines(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		if (host.RebuildScenePipelines)
		{
			host.RebuildScenePipelines(scene);
			Log("Command: RebuildScenePipelines requested");
		}
		else
		{
			Log("Command: RebuildScenePipelines is not available");
		}
	}

	static void Cmd_LogState(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		(void)host; (void)scene;
		std::ostringstream oss;
		oss << "State owner=" << g_ownerId
			<< " tickCounter=" << g_tickCounter;
		Log(oss.str().c_str());
	}

	static void Tick_Runtime(HotReload::HostContext& host, HotReload::SceneContext& scene, float dt)
	{
		(void)host;
		(void)scene;
		++g_tickCounter;

		if (dt < 0.0f) dt = 0.0f;
		if (dt > 0.25f) dt = 0.25f;

		if ((g_tickCounter % 180ull) == 0ull)
		{
			std::ostringstream oss;
			oss << "Tick_Runtime frame=" << g_tickCounter << " dt=" << dt;
			Log(oss.str().c_str());
		}
	}

	static void Plugin_OnLoad(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		g_log = host.Log;
		g_ownerId = host.AllocateOwnerId ? host.AllocateOwnerId() : 0;

		{
			std::ostringstream oss;
			oss << "SampleHotReload(safe): OnLoad begin / ownerId=" << g_ownerId;
			Log(oss.str().c_str());
		}

		g_tickCounter = 0;

		if (host.RegisterTickCallback)
		{
			const bool ok = host.RegisterTickCallback(kTickName, 100, &Tick_Runtime);
			if (ok)
			{
				const std::string message = HotReload::MakePrefixedLabel("Registered TickCallback: ", kTickName);
				Log(message.c_str());
			}
			else
			{
				const std::string message = HotReload::MakePrefixedLabel("Failed to register TickCallback: ", kTickName);
				Log(message.c_str());
			}
		}
		else
		{
			Log("RegisterTickCallback is not available on host");
		}

		if (host.RegisterCommand)
		{
			HotReload::RegisterCommandLabel(host, "Rebuild Scene Pipelines", &Cmd_RebuildPipelines);
			HotReload::RegisterCommandLabel(host, "Log Plugin State", &Cmd_LogState);
			Log("Registered host commands (2)");
		}
		else
		{
			Log("RegisterCommand is not available on host");
		}

		if (host.RegisterEcsInstaller)
		{
			const bool ok = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(
				host,
				"Default",
				SampleHotReloadInstaller,
				9000,
				&InstallSampleSystems_NoOp);

			if (ok)
			{
				const std::string message = HotReload::MakePrefixedLabel("Registered ECS installer: ", kInstallerName);
				const std::string detail = message + " (no-op)";
				Log(detail.c_str());
			}
			else
			{
				const std::string message = HotReload::MakePrefixedLabel("Failed to register ECS installer: ", kInstallerName);
				Log(message.c_str());
			}
		}
		else
		{
			Log("RegisterEcsInstaller callback is not available on host");
		}

		// Game → Common の接続（ゲーム固有のカメラ・演出・進行条件・ノードを Common の拡張フックへ登録）。
		// Common の各ノード登録（Camera.Control の対象Component一覧など）が Provider を参照するため、
		// 生成モジュールの登録より前に行う。
		GameCommonIntegration::Install(Debug::NodeGraph::NodeGraphFunctionRegistry::Instance(), g_ownerId);
		Log("Installed GameCommonIntegration");

		// ランタイム生成された obj_/cmp_/sys_/ecs_/scn_*.h/.cpp プラグインモジュールがあれば登録する。
		{
#include "Scr/Generated/GeneratedRegisterCalls.inl"
		}


		// Scene/ECS の再構築は host 側(DllManager)がロード完了後に1回だけ行う。
		// 各 Register_* のたびに RebuildScenePipelines を呼ぶと、反映処理が何十回も
		// pipeline rebuild して固まったように見えるため、ここでは登録だけにする。
		(void)scene;

		// ゲーム側の全画面2Dシェーダーを裏で先にコンパイルしておく。ビルド直後の初回は
		// キャッシュが無く、例えばステージ決定の瞬間に PersonaGhostFx を初めて描いて約0.9秒固まっていた。
		HRShader::FullscreenShader2D::PrewarmKnownShadersAsync();

		Log("SampleHotReload(safe): OnLoad end");
	}

	static void Plugin_OnUnload(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		(void)host;
		(void)scene;
		Log("SampleHotReload(safe): OnUnload");
		// 古いDLLの関数ポインタが Common 側のフックに残らないよう、必ず外す。
		GameCommonIntegration::Uninstall(g_ownerId);
		// Rive の共有の描画（別スレッドで先に作った物）を、DLL を外す前に手放す。
		Puppet2D_ShutdownRive();
		g_log = nullptr;
	}
}

extern "C" __declspec(dllexport)
const HotReload::PluginApi* HotReload_GetPluginApi()
{
	static HotReload::PluginApi api = {};
	api.apiVersion = HotReload::kPluginApiVersion;
	api.onLoad = &SampleHotReload::Plugin_OnLoad;
	api.onUnload = &SampleHotReload::Plugin_OnUnload;
	return &api;
}
