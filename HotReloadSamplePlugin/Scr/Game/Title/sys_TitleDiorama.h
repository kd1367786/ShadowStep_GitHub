#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

// タイトル画面の背景（宇宙に浮かぶ夕暮れの遺跡の島）を、ゆったり動かす。
// 置き物は Docs/tools/build_title_diorama.py が scn_Title.json に並べる。ここは動きとカメラを付ける。
//
//   一周の流れ（どちらの場面も動きを終えてから、3D の景色だけをゆっくり暗くして切り替える）:
//     1. 見つめる : 本島の奥の宙に浮かぶ「見晴らしの小島」。ゴーストは島の縁で折れた柱の影の中に立ち、宙の向こうの
//                   棺桶（光の柱）をじっと見つめる。カメラは背中ごしのアップで止まったまま、ゆっくり寄るだけ（静かな時間）
//     2. 歩く     : 本島の「影の道」の始まりの影から現れ、柱と壁の影の中だけを通って棺桶まで歩く
//     3. 消える   : 棺桶へ吸い込まれるように崩れて消え、立ちのぼる光をしばらく見上げてから 1 へ戻る
//   カメラ     : 歩く場面ではゴーストに寄って追い、ゴーストを画面の左下、棺桶を右奥に置ける向きを選ぶ（柱や壁ごしに映さない）
//   魂の光     : 棺桶から細く高い光の柱が立ち、紫の光の玉と光の筋がゆっくり立ちのぼる（遠くからでも分かるゴールの目印）
//   影の灯 / 跡: 影の道の上を小さな光が流れ、歩いた跡に光の粒が残る
//   色         : 3D の景色だけ、色を少し抜いて周辺を落とす（UI の色は変えない）
//   浮き岩     : 「浮き岩_」で始まる物が、ゆっくり上下しながら回る
//
// タイトル（cmp_TitleMenu がある World）の Play 中だけ動く。Edit へ戻ると、動かした物を置いた位置へ戻し、
// 作った光を消して色を戻す（Edit のシーンに残さない）。
namespace ECS
{
class sys_TitleDiorama final : public ECS::ISystem
{
public:
	ECS::SystemPhaseMask GetPhaseMask() const override
	{
		return ECS::PhaseBit(ECS::SystemPhase::Update) | ECS::PhaseBit(ECS::SystemPhase::EditorPreview);
	}
	bool RunsDuringTimePause() const override { return true; }
	bool RunsDuringTimeRewind() const override { return true; }

	void Update(ECS::World& world, float dt) override;
	void EditorPreview(ECS::World& world, float dt) override;
};
} // namespace ECS

// 旧コードとの互換名。HotReload の登録キーと公開APIを維持します。
using sys_TitleDiorama = ECS::sys_TitleDiorama;

void Register_sys_TitleDiorama(HotReload::HostContext& host, HotReload::SceneContext& scene);
