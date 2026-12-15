#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

// タイトル画面（cmp_TitleMenu を持つ Entity があるシーンで動く）。
//
// 流れ: ロゴが浮かび上がる → 「ボタンを押してください」→ メニュー（はじめる / 設定 / ゲーム終了）。
// 「はじめる」で水晶ドームのステージセレクト（scn_StageSelect + Data/Scene/scn_StageSelect.json）へ、「設定」で scn_Setting へ進む。
// 描き方・色・操作は設定画面（sys_SettingsMenu）と揃えている。
namespace ECS
{
class sys_TitleMenu final : public ECS::ISystem
{
public:
	ECS::SystemPhaseMask GetPhaseMask() const override
	{
		return ECS::PhaseBit(ECS::SystemPhase::Update) | ECS::PhaseBit(ECS::SystemPhase::Sprite2D);
	}
	bool RunsDuringTimePause() const override { return true; }

	void Update(ECS::World& world, float dt) override;
	void DrawSprite2D(ECS::World& world) override;
};
} // namespace ECS

// 既存の System 参照と HotReload の登録キーを維持するための互換名。
using sys_TitleMenu = ECS::sys_TitleMenu;
