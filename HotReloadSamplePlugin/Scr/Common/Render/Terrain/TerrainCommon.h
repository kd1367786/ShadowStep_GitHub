#pragma once

#include <cmath>
#include <string>

// 地形 (cmp_TerrainRenderer) と、その編集画面・ファイル入出力で共有する定数と小さな補助。
namespace TerrainCommon
{
	// 地面テクスチャのレイヤー数。0番は画像なしの白い地面。
	constexpr int kTextureLayerCount = 8;
	// 高さ格子のサンプル数の範囲。257 を超えると編集中の再構築とColliderの生成が重くなりすぎる。
	constexpr int kMinResolution = 3;
	constexpr int kMaxResolution = 257;
	constexpr int kMaxSerializedSamples = kMaxResolution * kMaxResolution;
	// 合成地表テクスチャの一辺の範囲。
	constexpr int kMinBlendTextureResolution = 64;
	constexpr int kMaxBlendTextureResolution = 2048;

	inline float SafeFinite(float value, float fallback)
	{
		return std::isfinite(value) ? value : fallback;
	}

	// Transform の拡縮値を、0 や NaN にならない正の倍率にする。
	inline float SafeAbsScale(float value)
	{
		const float s = std::fabs(SafeFinite(value, 1.0f));
		return s > 1.0e-4f ? s : 1.0e-4f;
	}

	inline bool HasNonUnitScale(float x, float y, float z)
	{
		return std::fabs(SafeAbsScale(x) - 1.0f) > 1.0e-4f ||
			std::fabs(SafeAbsScale(y) - 1.0f) > 1.0e-4f ||
			std::fabs(SafeAbsScale(z) - 1.0f) > 1.0e-4f;
	}

	// 画像の書き出し先を Asset/ 配下の相対パスに限定する。絶対パスや .. を含む入力は fallbackFile に置き換える。
	std::string NormalizeTerrainAssetPath(const std::string& value, const char* fallbackFile);
	// プリセット JSON の保存先を Data/ 配下の相対パスに限定する。
	std::string NormalizeTerrainDataPath(const std::string& value, const char* fallbackFile);
}
