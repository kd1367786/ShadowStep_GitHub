#pragma once

// ワールド/ステージの検出、クリア状況とアンロック演出。

#include "Scr/Game/StageSelect/Carousel/StageSelectCommon.h"

namespace StageSelectRuntime
{
	int CarouselWorldIndex(const cmp_StageSelectCarousel& carousel);



	// =================================================================
	// ワールド切り替え
	// =================================================================
	// 最後に選んでいたワールド（シーンをまたいで覚えておく）。
	inline int g_lastCarouselWorld = 0;


	int DetectWorldCount();


	// ワールドの中身（ラベル・進行・開放条件・行き先・ドームの絵）を差し替える。
	void ApplyWorld(ECS::World& world, ECS::Entity self, cmp_StageSelectCarousel& carousel, int worldIndex, int preferStage);


	void RefreshProgressUnlocks(cmp_StageSelectCarousel& carousel);

	constexpr float kUnlockBannerSeconds = 2.4f;  // 「開放！」の文字を出す長さ


	void BeginUnlockPresentationIfPending(cmp_StageSelectCarousel& carousel, int worldIndex, int preferStage);


	void UpdateUnlockPresentation(ECS::World& world, ECS::Entity self, cmp_StageSelectCarousel& carousel, float dt);

}
