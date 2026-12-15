#pragma once

// ゲーム固有の共有状態（アプリ Project1 とゲームプラグインの両方から使う）。
//
// 以前は EngineCore の GamePauseState にあった「時間操作」「デバッグ用のプレイヤー操作」を、
// ゲーム側へ移したもの。エンジンには意味を持たない汎用の仕組みだけを使う:
//   - GamePauseState      : 時刻の外部制御・ゲームプレイ入力の専有・時間制御入力の許可（汎用）
//   - RuntimeBlackboard   : 名前付きの共有値（アプリとプラグインの受け渡し用）
//
// ヘッダーだけで完結させ、プラグインにもアプリにもリンク依存を作らない。

#include <cstdint>

#include "Framework/Runtime/GamePauseState.h"
#include "Framework/Runtime/RuntimeBlackboard.h"

namespace GameSharedState
{
	namespace Keys
	{
		inline constexpr const char* kDebugInvincible = "Game.Debug.PlayerInvincible";
		inline constexpr const char* kDebugGameOverRequested = "Game.Debug.PlayerGameOverRequested";
		inline constexpr const char* kDebugTeleportRequested = "Game.Debug.PlayerTeleportRequested";
		inline constexpr const char* kDebugTeleportPosition = "Game.Debug.PlayerTeleportPosition";
		inline constexpr const char* kDebugAutopilotActive = "Game.Debug.AutopilotActive";
		inline constexpr const char* kDebugAutopilotMove = "Game.Debug.AutopilotMove";
		inline constexpr const char* kDebugJumpRequested = "Game.Debug.PlayerJumpRequested";
		inline constexpr const char* kDebugPlayerState = "Game.Debug.PlayerState";
		inline constexpr const char* kDebugPlayerStateFrame = "Game.Debug.PlayerStateFrame";
	}

	// ---------------------------------------------------------------------
	// 時間操作（ゲームの能力）。実際の時刻制御・入力専有はエンジンの汎用状態で行う。
	// ---------------------------------------------------------------------

	// つまみ式時間操作UIが時刻を制御している間 true。false で入力専有も解く。
	inline void SetTimeManipulationActive(bool active) noexcept
	{
		GamePauseState::SetTimeOfDayOverrideActive(active);
		if (!active) GamePauseState::SetGameplayInputCaptured(false);
	}

	inline bool IsTimeManipulationActive() noexcept
	{
		return GamePauseState::IsTimeOfDayOverrideActive();
	}

	// 時間選択UIが入力を専有しているか。時間操作が有効な時だけ専有できる。
	// 自動巻き戻し/加速中は Active のまま false へ戻し、Player・カメラ・マウス入力だけを再開する。
	inline void SetTimeManipulationInputCaptured(bool captured) noexcept
	{
		GamePauseState::SetGameplayInputCaptured(GamePauseState::IsTimeOfDayOverrideActive() && captured);
	}

	inline bool IsTimeManipulationInputCaptured() noexcept
	{
		return GamePauseState::IsGameplayInputCaptured();
	}

	// ステージ演出などから時間操作「入力」だけを遮断する独立ゲート。
	inline void SetTimeManipulationInputAllowed(bool allowed) noexcept
	{
		GamePauseState::SetTimeControlInputAllowed(allowed);
		if (!allowed) GamePauseState::SetGameplayInputCaptured(false);
	}

	inline bool IsTimeManipulationInputAllowed() noexcept
	{
		return GamePauseState::IsTimeControlInputAllowed();
	}

	// ---------------------------------------------------------------------
	// デバッグ / 自動計測用のプレイヤー操作
	// ---------------------------------------------------------------------

	// デバッグ用プレイヤー無敵。日向/夜/危険光ダメージと外部ダメージを共通で遮断する。
	inline void SetDebugPlayerInvincible(bool enabled) noexcept { RuntimeBlackboard::SetBool(Keys::kDebugInvincible, enabled); }
	inline bool IsDebugPlayerInvincible() noexcept { return RuntimeBlackboard::GetBool(Keys::kDebugInvincible, false); }

	// 次のPlayer更新で、日向で消えた時と同じ入口からゲームオーバーにする。
	inline void RequestDebugPlayerGameOver() noexcept { RuntimeBlackboard::SetBool(Keys::kDebugGameOverRequested, true); }
	inline bool ConsumeDebugPlayerGameOverRequest() noexcept { return RuntimeBlackboard::ExchangeBool(Keys::kDebugGameOverRequested, false); }

	// 次のPlayer更新で、Playerを指定のワールド位置へ移す。
	inline void RequestDebugPlayerTeleport(float x, float y, float z) noexcept
	{
		const float p[3] = { x, y, z };
		RuntimeBlackboard::SetFloats(Keys::kDebugTeleportPosition, p, 3);
		RuntimeBlackboard::SetBool(Keys::kDebugTeleportRequested, true);
	}

	inline bool ConsumeDebugPlayerTeleport(float& x, float& y, float& z) noexcept
	{
		if (!RuntimeBlackboard::ExchangeBool(Keys::kDebugTeleportRequested, false)) return false;
		float p[3] = { 0.0f, 0.0f, 0.0f };
		RuntimeBlackboard::GetFloats(Keys::kDebugTeleportPosition, p, 3);
		x = p[0]; y = p[1]; z = p[2];
		return true;
	}

	// 自動操縦。有効な間、Playerの移動入力をワールド座標の向き(x, z)で置き換える。長さ0なら止まる。
	inline void SetDebugAutopilotMove(bool active, float x, float z) noexcept
	{
		const float m[2] = { x, z };
		RuntimeBlackboard::SetFloats(Keys::kDebugAutopilotMove, m, 2);
		RuntimeBlackboard::SetBool(Keys::kDebugAutopilotActive, active);
	}

	inline bool GetDebugAutopilotMove(float& x, float& z) noexcept
	{
		if (!RuntimeBlackboard::GetBool(Keys::kDebugAutopilotActive, false)) return false;
		float m[2] = { 0.0f, 0.0f };
		RuntimeBlackboard::GetFloats(Keys::kDebugAutopilotMove, m, 2);
		x = m[0]; z = m[1];
		return true;
	}

	// 次のPlayer更新でジャンプを1回押したことにする。
	inline void RequestDebugPlayerJump() noexcept { RuntimeBlackboard::SetBool(Keys::kDebugJumpRequested, true); }
	inline bool ConsumeDebugPlayerJump() noexcept { return RuntimeBlackboard::ExchangeBool(Keys::kDebugJumpRequested, false); }

	// Playerの今の様子（sys_Player が毎フレーム書く）。自動操縦が読む。
	struct DebugPlayerState
	{
		bool valid = false;
		float x = 0.0f, y = 0.0f, z = 0.0f;
		bool grounded = false, gameOver = false, goal = false, shadow = false;
		float gauge = 0.0f;
		uint64_t frame = 0;
	};

	inline void PublishDebugPlayerState(const DebugPlayerState& state) noexcept
	{
		const float packed[9] = {
			state.valid ? 1.0f : 0.0f, state.x, state.y, state.z,
			state.grounded ? 1.0f : 0.0f, state.gameOver ? 1.0f : 0.0f, state.goal ? 1.0f : 0.0f, state.shadow ? 1.0f : 0.0f,
			state.gauge };
		RuntimeBlackboard::SetFloats(Keys::kDebugPlayerState, packed, 9);
		RuntimeBlackboard::SetInt(Keys::kDebugPlayerStateFrame, RuntimeBlackboard::GetInt(Keys::kDebugPlayerStateFrame, 0) + 1);
	}

	inline DebugPlayerState GetDebugPlayerState() noexcept
	{
		DebugPlayerState state{};
		float p[9] = {};
		if (RuntimeBlackboard::GetFloats(Keys::kDebugPlayerState, p, 9) < 9) return state;
		state.valid = p[0] > 0.5f;
		state.x = p[1]; state.y = p[2]; state.z = p[3];
		state.grounded = p[4] > 0.5f; state.gameOver = p[5] > 0.5f; state.goal = p[6] > 0.5f; state.shadow = p[7] > 0.5f;
		state.gauge = p[8];
		state.frame = static_cast<uint64_t>(RuntimeBlackboard::GetInt(Keys::kDebugPlayerStateFrame, 0));
		return state;
	}
}
