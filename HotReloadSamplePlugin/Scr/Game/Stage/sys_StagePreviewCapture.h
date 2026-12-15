#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

// ステージ画像の自動撮影。ステージ選択の水晶（ドーム）と、水晶からステージへ入る開始演出に貼る
// Asset/Texture/MyGame/Stageview/Stage<W>-<N>.png を、今のステージの見た目で撮り直すための道具。
//
// 起動引数に --capture-stage-previews を付けた時だけ動く（普段のゲームには一切影響しない）。
//   1. Data/Stage/scn_Stage<W>-<N>.json を順番に読み込む
//   2. 島全体を斜め上から見下ろす撮影用カメラに切り替え、2D UI / ImGui を隠す
//   3. 読み込みと自動露出が落ち着くまで待ってから、画面を AssetCache/StagePreviewCapture/ へ PNG で保存する
//   4. 全ステージを撮り終えたらアプリを終了する
namespace ECS
{
class sys_StagePreviewCapture final : public ECS::ISystem
{
public:
	ECS::SystemPhaseMask GetPhaseMask() const override
	{
		return ECS::PhaseBit(ECS::SystemPhase::PreDraw);
	}
	bool RunsDuringTimePause() const override { return true; }
	bool RunsDuringTimeRewind() const override { return true; }

	void PreDraw(ECS::World& world) override;
};
} // namespace ECS

using sys_StagePreviewCapture = ECS::sys_StagePreviewCapture;
