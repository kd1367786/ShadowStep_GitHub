#pragma once

#include <algorithm>

#include "Framework/Graphics/Device/Dx12Device.h"

// 2D（Sprite2D パス・文字・2D の当たり判定）の座標系。
//
// UI は 1280x720 の画面で作られているので、2D の座標は「高さ 720」の仮想キャンバスで扱い、
// 描く時に実際の解像度へ拡大する。幅は画面の縦横比に合わせる（16:9 なら 1280）。
// これで実ピクセルが 1920x1080 や 2560x1440 になっても、配置と大きさは同じ見た目のまま、
// 絵と文字は実解像度でくっきり描かれる。
//
// 座標は今までどおり「画面中心が原点・右と上が正」。
namespace Sprite2DCanvas
{
	inline constexpr float kDesignHeight = 720.0f;

	inline float PixelWidth()
	{
		return static_cast<float>((std::max)(Dx12Device::Instance().GetWidth(), 1u));
	}

	inline float PixelHeight()
	{
		return static_cast<float>((std::max)(Dx12Device::Instance().GetHeight(), 1u));
	}

	// 1 キャンバス単位が何ピクセルか。
	inline float Scale()
	{
		return PixelHeight() / kDesignHeight;
	}

	inline float Height()
	{
		return kDesignHeight;
	}

	inline float Width()
	{
		return PixelWidth() / Scale();
	}
}
