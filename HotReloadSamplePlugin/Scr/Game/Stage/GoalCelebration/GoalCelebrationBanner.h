#pragma once

// クリアバナー（文字・帯・スプライト）の生成と描画。

#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationCommon.h"

namespace GoalCelebrationRuntime
{

	// 字送りは CPU 側のフォント情報だけで測る（描くのは StringRender なので GPU のアトラスは要らない）。
	void MeasureTitle(Runtime& s);


	// 演出開始時に透明で作っておき、文字が出る前にフォントのアトラスへ載せておく。
	void CreateBannerEntities(ECS::World& world, Runtime& s);


	void DestroyBannerEntities(ECS::World& world, Runtime& s);


	// 毎フレーム、文字 Entity の位置・大きさ・色を動かす。
	void UpdateBannerEntities(ECS::World& world, const Runtime& s);


	void LoadBannerTextures();


	bool BannerDrawable(ECS::World& world);


	// 文字の後ろ: 暗い帯が中央から左右へ開き、上下に金の細線が走る。押した文字の後ろで光が弾ける。
	void DrawBannerBackdrop(const Runtime& s);


	// 文字の手前: 光が通り過ぎる文字の角にきらめき。
	void DrawBannerForeground(const Runtime& s);


	void EnsureFont(Runtime& s);

}
