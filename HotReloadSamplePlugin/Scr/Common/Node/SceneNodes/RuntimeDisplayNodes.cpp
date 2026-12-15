#include "Pch.h"
#include "Scr/Common/Node/SceneNodes/RuntimeDisplayNodes.h"
#include "Scr/Common/Node/SceneNodes/SceneNodeShared.h"

namespace SceneNodes
{
	enum class RuntimeWindowSizeAction : int
	{
		CustomWindow = 0,
		Window1280x640 = 1,
		Window1280x720 = 2,
		Window1600x900 = 3,
		Fullscreen = 4,
	};

	static void RefreshRuntimeWindowSizeTitle(Debug::NodeGraph::NodeGraphNode& node)
	{
		const auto action = static_cast<RuntimeWindowSizeAction>(std::clamp(node.updateControlAction, 0, 4));
		switch (action)
		{
		case RuntimeWindowSizeAction::Window1280x640: node.title = "Window 1280 x 640"; break;
		case RuntimeWindowSizeAction::Window1280x720: node.title = "Window 1280 x 720"; break;
		case RuntimeWindowSizeAction::Window1600x900: node.title = "Window 1600 x 900"; break;
		case RuntimeWindowSizeAction::Fullscreen:     node.title = "Window Fullscreen"; break;
		default:
		{
			const int w = node.GetParam<int>("width", 1280);
			const int h = node.GetParam<int>("height", 720);
			node.title = "Window " + std::to_string(w) + " x " + std::to_string(h);
			break;
		}
		}
	}

	static void ConfigureRuntimeWindowSize(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.updateControlAction = static_cast<int>(RuntimeWindowSizeAction::CustomWindow);
		node.SetParam("width", 1280);
		node.SetParam("height", 720);
		node.cooldownSeconds = 0.0f;
		RefreshRuntimeWindowSizeTitle(node);
	}

	static void DrawRuntimeWindowSizeInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		node.updateControlAction = std::clamp(node.updateControlAction, 0, 4);

		static const char* kActions[] = {
			"ウィンドウサイズを指定",
			"ウィンドウ1280×640",
			"ウィンドウ1280×720",
			"ウィンドウ1600×900",
			"枠なしフルスクリーン"
		};
		if (ImGui::Combo("操作###Action", &node.updateControlAction, kActions, IM_ARRAYSIZE(kActions)))
		{
			node.updateControlAction = std::clamp(node.updateControlAction, 0, 4);
		}

		if (static_cast<RuntimeWindowSizeAction>(node.updateControlAction) == RuntimeWindowSizeAction::CustomWindow)
		{
			int size[2] = {
				node.GetParam<int>("width", 1280),
				node.GetParam<int>("height", 720)
			};
			if (ImGui::InputInt2("Client サイズ###Client Size", size))
			{
				size[0] = std::clamp(size[0], 320, 1600);
				size[1] = std::clamp(size[1], 240, 900);
				node.SetParam("width", size[0]);
				node.SetParam("height", size[1]);
			}
			ImGui::TextDisabled("WindowedはApplication側と同じく 320x240〜1600x900 に丸めます。大きい出力はFullscreenを使います。");
		}
		else if (static_cast<RuntimeWindowSizeAction>(node.updateControlAction) == RuntimeWindowSizeAction::Fullscreen)
		{
			ImGui::TextDisabled("現在のメインモニターに合わせたBorderless Fullscreenへ切り替えます。");
		}

		RefreshRuntimeWindowSizeTitle(node);
		ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
		ImGui::TextWrapped("実行時に安全なフレーム境界でウィンドウサイズを変更します。実際のResizeは次のApplicationループ先頭で反映されます。");
	}

	static void ExecuteRuntimeWindowSize(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		const auto action = static_cast<RuntimeWindowSizeAction>(std::clamp(context.node->updateControlAction, 0, 4));

		uint32_t width = 1280;
		uint32_t height = 720;
		bool fullScreen = false;
		switch (action)
		{
		case RuntimeWindowSizeAction::Window1280x640:
			width = 1280;
			height = 640;
			break;
		case RuntimeWindowSizeAction::Window1280x720:
			width = 1280;
			height = 720;
			break;
		case RuntimeWindowSizeAction::Window1600x900:
			width = 1600;
			height = 900;
			break;
		case RuntimeWindowSizeAction::Fullscreen:
			width = 0;
			height = 0;
			fullScreen = true;
			break;
		default:
			width = static_cast<uint32_t>(std::clamp(context.node->GetParam<int>("width", 1280), 320, 1600));
			height = static_cast<uint32_t>(std::clamp(context.node->GetParam<int>("height", 720), 240, 900));
			break;
		}

		RuntimeDisplaySettings::RequestWindowSize(width, height, fullScreen);
	}

	static void RefreshRuntimeFramePacingTitle(Debug::NodeGraph::NodeGraphNode& node)
	{
		const auto mode = static_cast<RuntimeDisplaySettings::FramePacingMode>(std::clamp(node.GetParam<int>("framePacingMode", 2), 0, 6));
		node.title = std::string("FPS ") + RuntimeDisplaySettings::FramePacingModeLabel(mode);
	}

	static void ConfigureRuntimeFramePacing(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.SetParam("framePacingMode", static_cast<int>(RuntimeDisplaySettings::FramePacingMode::Fixed60));
		node.SetParam("latencyPreset", static_cast<int>(RuntimeDisplaySettings::DxgiLatencyPreset::Balanced));
		node.cooldownSeconds = 0.0f;
		RefreshRuntimeFramePacingTitle(node);
	}

	static void DrawRuntimeFramePacingInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;

		int mode = std::clamp(node.GetParam<int>("framePacingMode", 2), 0, 6);
		static const char* kModes[] = {
			"Unlimited / FPS制限なし",
			"固定30fps",
			"固定60fps",
			"固定120fps",
			"固定144fps",
			"VSync",
			"低遅延"
		};
		if (ImGui::Combo("フレーム Pacing / FPS###Frame Pacing / FPS", &mode, kModes, IM_ARRAYSIZE(kModes)))
		{
			node.SetParam("framePacingMode", mode);
		}

		int latency = std::clamp(node.GetParam<int>("latencyPreset", 1), 0, 2);
		static const char* kLatency[] = {
			"低遅延: 最大フレーム遅延1",
			"バランス: 最大フレーム遅延2",
			"速度優先: 最大フレーム遅延3"
		};
		if (ImGui::Combo("DXGI Latency プリセット###DXGI Latency Preset", &latency, kLatency, IM_ARRAYSIZE(kLatency)))
		{
			node.SetParam("latencyPreset", latency);
		}

		RefreshRuntimeFramePacingTitle(node);
		ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
		ImGui::TextWrapped("FPS制限/待機方式を変更します。Fixed系はFrameLimiter、VSyncはPresent待機、LowLatencyはDXGI waitを使います。");
	}

	static void ExecuteRuntimeFramePacing(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		const auto mode = static_cast<RuntimeDisplaySettings::FramePacingMode>(std::clamp(context.node->GetParam<int>("framePacingMode", 2), 0, 6));
		const auto latency = static_cast<RuntimeDisplaySettings::DxgiLatencyPreset>(std::clamp(context.node->GetParam<int>("latencyPreset", 1), 0, 2));
		RuntimeDisplaySettings::RequestFramePacing(mode, latency);
	}


	static void RefreshRuntimeApplicationExitTitle(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Quit Game / App";
	}

	static void ConfigureRuntimeApplicationExit(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.cooldownSeconds = 0.0f;
		RefreshRuntimeApplicationExitTitle(node);
	}

	static void DrawRuntimeApplicationExitInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		RefreshRuntimeApplicationExitTitle(node);
		ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
		ImGui::TextWrapped("ゲーム/アプリケーション終了をApplicationメインループへ予約します。NodeGraph実行中に直接終了せず、Scene更新後の安全なフレーム境界で閉じます。");
		ImGui::TextDisabled("ESC終了を無効化していても、このノードからの終了要求は有効です。");
	}

	static void ExecuteRuntimeApplicationExit(Debug::NodeGraph::FunctionContext& context)
	{
		(void)context;
		RuntimeDisplaySettings::RequestApplicationExit();
	}

	enum class RuntimeEscExitAction : int
	{
		Disable = 0,
		Enable = 1,
		Toggle = 2,
	};

	static void RefreshRuntimeEscExitTitle(Debug::NodeGraph::NodeGraphNode& node)
	{
		const auto action = static_cast<RuntimeEscExitAction>(std::clamp(node.updateControlAction, 0, 2));
		switch (action)
		{
		case RuntimeEscExitAction::Enable: node.title = "ESC Exit Enable"; break;
		case RuntimeEscExitAction::Toggle: node.title = "ESC Exit Toggle"; break;
		default:                           node.title = "ESC Exit Disable"; break;
		}
	}

	static void ConfigureRuntimeEscExitControl(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.updateControlAction = static_cast<int>(RuntimeEscExitAction::Disable);
		node.cooldownSeconds = 0.0f;
		RefreshRuntimeEscExitTitle(node);
	}

	static void DrawRuntimeEscExitControlInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		node.updateControlAction = std::clamp(node.updateControlAction, 0, 2);

		static const char* kActions[] =
		{
			"Disable: ESCで終了しない",
			"Enable: ESCで終了する",
			"Toggle: ON/OFF反転",
		};
		if (ImGui::Combo("操作###Action", &node.updateControlAction, kActions, IM_ARRAYSIZE(kActions)))
		{
			node.updateControlAction = std::clamp(node.updateControlAction, 0, 2);
		}

		RefreshRuntimeEscExitTitle(node);
		ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
		ImGui::TextWrapped("Application側のESC終了だけをON/OFFします。キー入力ノードのEsc判定は無効化しないため、EscをUIキャンセルやポーズに使えます。");
		ImGui::TextDisabled("現在: %s", RuntimeDisplaySettings::IsEscExitEnabled() ? "ESCで終了する" : "ESCで終了しない");
	}

	static void ExecuteRuntimeEscExitControl(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		const auto action = static_cast<RuntimeEscExitAction>(std::clamp(context.node->updateControlAction, 0, 2));
		switch (action)
		{
		case RuntimeEscExitAction::Enable:
			RuntimeDisplaySettings::SetEscExitEnabled(true);
			break;
		case RuntimeEscExitAction::Toggle:
			RuntimeDisplaySettings::SetEscExitEnabled(!RuntimeDisplaySettings::IsEscExitEnabled());
			break;
		default:
			RuntimeDisplaySettings::SetEscExitEnabled(false);
			break;
		}
	}

	void RuntimeDisplayNodes::Register(Debug::NodeGraph::NodeGraphFunctionRegistry& registry, uint64_t ownerId)
	{
		registry.RegisterRaw(
			"Display.WindowSize",
			"Window Size",
			"Display",
			"NodeGraphからウィンドウサイズ/Borderless Fullscreenを安全なフレーム境界で変更します。",
			100,
			ownerId,
			&ConfigureRuntimeWindowSize,
			&DrawRuntimeWindowSizeInspector,
			&ExecuteRuntimeWindowSize,
			nullptr,
			std::string_view{});

		registry.RegisterRaw(
			"Display.FramePacing",
			"FPS / Frame Pacing",
			"Display",
			"NodeGraphからFPS制限/VSync/LowLatencyを変更します。",
			101,
			ownerId,
			&ConfigureRuntimeFramePacing,
			&DrawRuntimeFramePacingInspector,
			&ExecuteRuntimeFramePacing,
			nullptr,
			std::string_view{});

		registry.RegisterRaw(
			"Runtime.EscExitControl",
			"ESC Exit Control",
			"Runtime",
			"ESCキーでアプリケーションを終了する既定動作をON/OFF/Toggleします。",
			102,
			ownerId,
			&ConfigureRuntimeEscExitControl,
			&DrawRuntimeEscExitControlInspector,
			&ExecuteRuntimeEscExitControl,
			nullptr,
			std::string_view{});

		registry.RegisterRaw(
			"Runtime.ApplicationExit",
			"Quit Game / App",
			"Runtime",
			"NodeGraphからゲーム/アプリケーション終了を安全なフレーム境界へ予約します。ESC終了無効化中でも使えます。",
			103,
			ownerId,
			&ConfigureRuntimeApplicationExit,
			&DrawRuntimeApplicationExitInspector,
			&ExecuteRuntimeApplicationExit,
			nullptr,
			std::string_view{});
	}
}
