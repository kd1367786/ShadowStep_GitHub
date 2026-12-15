#pragma once

// 棺（ゴール）の蓋の開閉とプレイヤー姿勢、演出状態のリセット。

#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationCommon.h"

namespace GoalCelebrationRuntime
{

	// Coffin_LidOpen.gltf の 2 本のクリップを、ゴールのモデル（この Entity 用の複製）へ取り込む。
	// ふたのノード（CoffinT）が無いモデルや、取り込めなかった時は false（棺桶に入る区間を省く）。
	bool PrepareCoffinLid(ECS::World& world, Runtime& s);

	// PrepareCoffinLid のうち、クリップの取り込みだけを先に済ませる（ステージ開始前のロード画面の裏で呼ぶ）。
	// ゴールに触った瞬間に gltf を読んで固まらないように。取り込めた・取り込む必要が無いなら true、
	// モデルの準備がまだなら false（次のフレームでやり直す）。
	enum class CoffinLidPrewarm { Done, NotReady, NoLid };
	CoffinLidPrewarm PrewarmCoffinLid(ECS::World& world, ECS::Entity goal);


	// ふたの開き具合（0 = 閉じている、1 = 開ききった）。クリップの時間を直接指定して、その場で姿勢を作る。
	// ゲーム時間が止まっていて sys_ModelAnimator が動かない時も、この呼び出しだけでふたが動く。
	void SetLidOpen(ECS::World& world, const Runtime& s, float open01);


	// 閉じきったらクリップを止め、モデル本来の（閉じた）姿勢へ戻す。止めないと非ループの時計が進んでまた開く。
	void CloseLid(ECS::World& world, Runtime& s);


	// squash は SquashScale の倍率、roll は体の左右の傾き（ラジアン）。
	void WritePlayerPose(ECS::World& world, Runtime& s, ECS::TransformComponent& tr, const Vec3& pos, float yaw, float scale,
		const Vec3& squash = Vec3(1.0f, 1.0f, 1.0f), float roll = 0.0f);


	void ResetState(bool touchEntities);

}
