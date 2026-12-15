#pragma once

// 時間操作で共有する型エイリアスと、自動時間操作（ショートカット）の速度計算。

#include "framework.h"
#include "Scr/Game/TimeControl/sys_TimeControl.h"
#include "Scr/Game/TimeControl/cmp_TimeController.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>
#include "Framework/Runtime/GamePauseState.h"
#include "Framework/Core/AssetsDX12.h"
#include "Framework/Graphics/Resources/Texture.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Input/Key.h"
#include "Framework/Input/Mouse.h"
#include "Framework/Scene/SceneManager.h"
#include "Scr/Game/Gimmick/cmp_Checkpoint.h"
#include "Framework/Debug/FPSCounter.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Framework/NodeGraph/NodeGraphSignalRegistry.h"
#include "Framework/Physics/PhysicsWorld.h"
#include "Framework/Shader/ShaderManager.h"
#include "Scr/Common/Render/cmp_SpriteRenderer.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Physics/cmp_Collider.h"
#include "Scr/Game/Gimmick/cmp_MovingWall.h"
#include "Scr/Common/Physics/sys_PhysicsCollider.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"
#include "Scr/Game/Shader/TimeWarpOverlayShader/TimeWarpOverlayShader.h"
#include "Scr/Game/Ui/GameHudTimeUi.h"
#include "Scr/Game/Stage/StageProgressContext.h"
#include "Framework/Audio/MyAudio.h"
#include "Framework/Runtime/UserSettings.h"
#include "Scr/Game/Presentation/GameSe.h"
#include <vector>

namespace TimeControlRuntime
{
	using TimeMode = GamePauseState::TimeFlowMode;

	using FunctionContext = Debug::NodeGraph::FunctionContext;

	using Node = Debug::NodeGraph::NodeGraphNode;


	const char* TimeModeName(TimeMode mode);


	constexpr int kAutomaticModeNone = 0;

	constexpr int kAutomaticModeRewind = 1;

	constexpr int kAutomaticModeFastForward = 2;

	constexpr float kAutomaticInputBufferSeconds = 0.75f;


	// パッド: LT / LB で巻き戻し、RT / RB で早送り（キーボードの Q / E と同じ扱い）。
	constexpr int kPadRewindButtons = C_Key::PadLeftTrigger | XINPUT_GAMEPAD_LEFT_SHOULDER;
	constexpr int kPadFastForwardButtons = C_Key::PadRightTrigger | XINPUT_GAMEPAD_RIGHT_SHOULDER;

	struct AutomaticShortcutState
	{
		bool pressed = false;
		bool down = false;
	};


	AutomaticShortcutState PollAutomaticShortcut(int virtualKey, int numpadKey, bool& wasDown, int padButtons = 0);


	// 溜め再生の速度倍率。予算の進捗 progress(0..1) に対する速度カーブ。
	//
	// 離した瞬間(progress=0)が最高速で、そこから徐々に落ちて等速(1倍)で止まる。
	// 立ち上がりを入れると「溜めたのに出だしが遅い」と感じるため、頭から最高速で出す。
	float AutomaticBurstScale(const ECS::cmp_TimeController& controller, float progress);


	float AutomaticDrainRate(const ECS::cmp_TimeController& controller, int automaticMode);


	bool AutomaticModeCanStart(const ECS::cmp_TimeController& controller, int automaticMode);


	float AutomaticPlaybackScale(const ECS::cmp_TimeController& controller, int automaticMode);


	float AutomaticSunRate(const ECS::cmp_TimeController& controller, int automaticMode);

}
