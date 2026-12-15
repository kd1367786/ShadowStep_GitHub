#pragma once

// 鎖・南京錠・光エフェクトのスプライト描画とテクスチャ生成。

#include "Scr/Game/StageSelect/Carousel/StageSelectCommon.h"

namespace StageSelectRuntime
{
	std::shared_ptr<Texture> LoadLockTexture(const std::string& path);


	// テクスチャの転送は描画コマンドの記録中にはできない（エンジン側で弾かれる）ため、
	// Update / EditorPreview の時点で作っておく。失敗したら次のフレームでまた試す。
	void EnsureLinkTextures();


	void LockWrapCrossCanvas(const cmp_StageSelectCarousel& carousel, const CrystalCanvasAnchor& anchor, float& x, float& y);


	void DrawLockFx(ECS::World& world, const cmp_StageSelectCarousel& carousel);

}
