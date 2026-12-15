#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

// ポーズメニュー。World（scn_World*.json）と Stage（scn_Stage*-*.json）で、Esc / パッドの START で開く。
// 開いている間はゲームの時間・物理・Entity の更新を止め、マウスカーソルを解放する。
// 項目: ゲームに戻る / ステージをやり直す / ステージセレクトへ戻る / 設定 / タイトルへ戻る（World では Stage 専用の項目を出さない）。
// 「設定」は cmp_SettingsMenu をオーバーレイ表示で重ねて開き、閉じるとポーズへ戻る。
namespace ECS
{
class sys_PauseMenu final : public ECS::ISystem
{
public:
	ECS::SystemPhaseMask GetPhaseMask() const override
	{
		return ECS::PhaseBit(ECS::SystemPhase::Update) | ECS::PhaseBit(ECS::SystemPhase::Sprite2D);
	}
	bool RunsDuringTimePause() const override { return true; }
	bool RunsDuringTimeRewind() const override { return true; }

	void Update(ECS::World& world, float dt) override;
	void DrawSprite2D(ECS::World& world) override;
};
} // namespace ECS

// 既存の System 参照と HotReload の登録キーを維持するための互換名。
using sys_PauseMenu = ECS::sys_PauseMenu;
