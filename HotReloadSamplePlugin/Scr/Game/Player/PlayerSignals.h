#pragma once

// cmp_Player が発火するノードグラフ用プログラムイベント。
// ハンドルはヘッダで定義し、自動登録は PlayerSignals.cpp で一度だけ行う。

#include "Framework/NodeGraph/NodeGraphSignalRegistry.h"

namespace PlayerSignals
{
	inline constexpr ::Debug::NodeGraph::ProgramSignalHandle playerStateWait{ "Player.State.Wait.Enter", "Waitに入った", "Player State", "cmp_Playerの行動ステートがWaitへ切り替わった瞬間に発火します。", "cmp_Player", __FILE__, __LINE__ };
	inline constexpr ::Debug::NodeGraph::ProgramSignalHandle playerStateWalk{ "Player.State.Walk.Enter", "Walkに入った", "Player State", "cmp_Playerの行動ステートがWalkへ切り替わった瞬間に発火します。", "cmp_Player", __FILE__, __LINE__ };
	inline constexpr ::Debug::NodeGraph::ProgramSignalHandle playerStateJump{ "Player.State.Jump.Enter", "Jumpに入った", "Player State", "cmp_Playerの行動ステートがJumpへ切り替わった瞬間に発火します。", "cmp_Player", __FILE__, __LINE__ };
	// Jump（空中）から地面へ戻った瞬間。着地の光・衝撃波を NodeGraph から出すために使う。
	inline constexpr ::Debug::NodeGraph::ProgramSignalHandle playerLand{ "Player.State.Land.Enter", "着地した", "Player State", "cmp_Playerの行動ステートがJump（空中）から地面のステートへ戻った瞬間に発火します。", "cmp_Player", __FILE__, __LINE__ };
	inline constexpr ::Debug::NodeGraph::ProgramSignalHandle GameOver{ "Player State.Over.Enter", "ゲームオーバー", "Player State", "ゲームオーバー時に発火します。", "cmp_Player", __FILE__, __LINE__ };
	inline constexpr ::Debug::NodeGraph::ProgramSignalHandle GameClear{ "Player State.Clear.Enter", "ゲームクリア", "Player State", "ゲームクリア時に発火します。", "cmp_Player", __FILE__, __LINE__ };
	inline constexpr ::Debug::NodeGraph::ProgramSignalHandle PlayerSafeZoneEnter{ "Player.SafeZone.Enter", "セーフゾーンに入った", "Player Lighting Zone", "Shadow Zoneなどのセーフ判定が有効になった瞬間に発火します。", "cmp_Player", __FILE__, __LINE__ };
	inline constexpr ::Debug::NodeGraph::ProgramSignalHandle PlayerDangerZoneEnter{ "Player.DangerZone.Enter", "デンジャーゾーンに入った", "Player Lighting Zone", "Game Lightの光が届き、デンジャー判定が有効になった瞬間に発火します。", "cmp_Player", __FILE__, __LINE__ };
	// 実際にジャンプした瞬間（足場から落ちただけの時は出ない。そちらは Player.State.Jump.Enter）。
	inline constexpr ::Debug::NodeGraph::ProgramSignalHandle PlayerJumped{ "Player.Jumped", "ジャンプした", "Player Action", "ジャンプの入力で跳び上がった瞬間に発火します（足場から落ちただけの時は発火しません）。", "cmp_Player", __FILE__, __LINE__ };
	// 勢いよく着地した瞬間（小さな段差では出ない。どんな着地でも出るのは Player.State.Land.Enter）。
	inline constexpr ::Debug::NodeGraph::ProgramSignalHandle PlayerLanded{ "Player.Landed", "勢いよく着地した", "Player Action", "落ちる速さが 3m/秒 を超える着地をした瞬間に発火します（小さな段差では発火しません）。", "cmp_Player", __FILE__, __LINE__ };
	// 開始演出の幕が開いて、プレイヤーが現れ始めた瞬間（リトライ時も含む）。
	inline constexpr ::Debug::NodeGraph::ProgramSignalHandle PlayerAppear{ "Player.Appear", "現れた", "Player State", "開始演出の幕が開いてプレイヤーが現れ始めた瞬間に発火します。", "cmp_Player", __FILE__, __LINE__ };
	// 影から日なたへ出て、焼け始めた瞬間（HUD の赤い縁が出る時）。
	inline constexpr ::Debug::NodeGraph::ProgramSignalHandle PlayerSunlightEnter{ "Player.Sunlight.Enter", "日なたに出た", "Player Lighting Zone", "影から日なたへ出て焼け始めた瞬間に発火します（ゲームオーバー中・開始演出中・無敵中は除く）。", "cmp_Player", __FILE__, __LINE__ };
	inline constexpr ::Debug::NodeGraph::ProgramSignalHandle PlayerLightingZoneExit{ "Player.LightingZone.Exit", "ライトゾーンから出た", "Player Lighting Zone", "セーフ／デンジャーの明示Zone判定が無くなった瞬間に発火します。", "cmp_Player", __FILE__, __LINE__ };
}
