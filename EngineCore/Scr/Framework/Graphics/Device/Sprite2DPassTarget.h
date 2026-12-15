#pragma once

#include "Framework/Core/EngineCoreAPI.h"

#include <d3d12.h>
#include <cstdint>

// Sprite2Dパスが今どのレンダーターゲットへ描いているかを公開する。
//
// D3D12のコマンドリストは書き込み専用で、OMGetRenderTargets が無い。
// そのため2Dパスの途中で一旦オフスクリーンへ描いて戻したい処理は、
// 「元のRTVが何だったか」を自力で知る手段がない。
// アプリ側がパス開始時にここへ登録し、途中で割り込む側が読んで復帰する。
namespace Sprite2DPassTarget
{
	ENGINECORE_API void Set(D3D12_CPU_DESCRIPTOR_HANDLE rtv, uint32_t width, uint32_t height);
	ENGINECORE_API void Clear();

	// パス実行中なら true。rtv/width/height に現在の描画先が入る。
	ENGINECORE_API bool Get(D3D12_CPU_DESCRIPTOR_HANDLE& outRtv, uint32_t& outWidth, uint32_t& outHeight);

	// 元のRTVとビューポート/シザーを再設定する。オフスクリーンから戻る時に使う。
	ENGINECORE_API bool Restore(ID3D12GraphicsCommandList* cmd);
}
