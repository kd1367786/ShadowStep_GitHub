#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

// 設定画面（cmp_SettingsMenu を持つ Entity があるシーンで動く）。
//
// 画面・グラフィック・サウンド・操作・ゲームの5つのタブに分け、左に項目の一覧、右に選んだ項目の説明を出す。
// 値は UserSettings（EngineCore）に書き、少し間をおいて Data/Save/UserSettings.json へ保存する。
// 反映は各担当（Application・sys_SoundEmitter・カメラ・GameFeel）が UserSettings を読んで行う。
//
// 描き方: 板や線などの画像は Sprite2D パスで直接描き（文字より先）、文字は cmp_StringRender の Entity を使う。
// 操作: マウス（ホバー・クリック・ドラッグ）/ キーボード（↑↓←→・Enter・Q/E・Esc）/ パッド（十字・A/B・LB/RB）。
namespace ECS
{
class sys_SettingsMenu final : public ECS::ISystem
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

// 旧コードとの互換名。HotReload の登録キーと公開APIを維持します。
using sys_SettingsMenu = ECS::sys_SettingsMenu;

// 設定の「FPS表示」。どのシーンでも画面の右上にフレームレートを出す。
namespace ECS
{
class sys_FpsOverlay final : public ECS::ISystem
{
public:
	ECS::SystemPhaseMask GetPhaseMask() const override { return ECS::PhaseBit(ECS::SystemPhase::Update); }
	bool RunsDuringTimePause() const override { return true; }
	bool RunsDuringTimeRewind() const override { return true; }

	void Update(ECS::World& world, float dt) override;
};
} // namespace ECS

// 旧コードとの互換名。HotReload の登録キーと公開APIを維持します。
using sys_FpsOverlay = ECS::sys_FpsOverlay;

// 設定画面に出る文字をすべて返す（先読み用）。headingsOnly なら大きく出る見出し（タブ名・項目名）だけ。
#include <string>
std::string SettingsMenuWarmupCharacters(bool headingsOnly);

void Register_sys_SettingsMenu(HotReload::HostContext& host, HotReload::SceneContext& scene);
