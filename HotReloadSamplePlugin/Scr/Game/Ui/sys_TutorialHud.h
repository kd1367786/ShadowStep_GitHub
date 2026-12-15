#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

// ステージセレクト（水晶ドームのカルーセル）の画面。見出し・ワールドの切り替え表示・選んでいるステージの情報
// （クリア済み / 未クリア / ロック中、ワールドの進み具合）・操作説明を出し、ワールド切り替えの演出と
// 背景の配色替え、操作音、Esc でタイトルへ戻る処理を受け持つ。切り替え自体は sys_StageSelectCarousel が行う。
// チュートリアル（Data/Stage/scn_Tutorial.json）。操作を順番に教え、終わったらタイトルへ戻る。
namespace ECS
{
class sys_TutorialHud final : public ECS::ISystem
{
public:
	ECS::SystemPhaseMask GetPhaseMask() const override
	{
		return ECS::PhaseBit(ECS::SystemPhase::Update) | ECS::PhaseBit(ECS::SystemPhase::Sprite2D);
	}
	bool RunsDuringTimePause() const override { return true; }
	// 巻き戻しの間も動かす（「巻き戻そう」の段階で、時刻が戻ったことを数えるため）
	bool RunsDuringTimeRewind() const override { return true; }

	void Update(ECS::World& world, float dt) override;
	void DrawSprite2D(ECS::World& world) override;
};
} // namespace ECS

// 既存の System 参照と HotReload の登録キーを維持するための互換名。
using sys_TutorialHud = ECS::sys_TutorialHud;
