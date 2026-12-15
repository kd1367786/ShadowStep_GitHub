#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

// ステージの開始演出。Stage（scn_Stage*-*.json）で、最初の周回カメラ（cmp_StageViewCamera）の間は
// 映画のような上下の黒帯・ステージ名のタイトルカード・スキップ案内と進み具合を重ね、
// アイリスが開いて操作できるようになった瞬間に「スタート！」を出す。
// リトライ（ゲームオーバーからの読み込み直し）は、暗転の中で時計の針を巻き戻して「リトライ」を見せ、
// 幕を上下に割ってから「スタート！」で動かし始める。演出の間はゲームを止めておく。
// 以前の白い「ステージ ○-○」の文字と周回カメラ側のスキップ表示は、この演出に置き換える。
namespace ECS
{
class sys_StageIntro final : public ECS::ISystem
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
using sys_StageIntro = ECS::sys_StageIntro;
