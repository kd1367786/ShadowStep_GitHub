#pragma once

#include "Framework/Core/EngineCoreAPI.h"
#include <DirectXMath.h>

struct AppSolarPosition
{
	DirectX::XMFLOAT3 sceneToSun;
	float sunHeight = 0.0f;
};

namespace AppSolarConfig
{
	// 白夜（Midnight Sun）。太陽が地平線下へ沈まず、1日かけて周囲を一周する。
	// 平均高度を中心に ±kMidnightSunSwingDegrees の範囲を上下しながら方位角が360度回る。
	inline constexpr float kMidnightSunSwingDegrees = 12.0f;
	inline constexpr float kDefaultMidnightSunElevationDegrees = 28.0f;
	inline constexpr float kMinMidnightSunElevationDegrees = kMidnightSunSwingDegrees + 2.0f;
	inline constexpr float kMaxMidnightSunElevationDegrees = 90.0f - kMidnightSunSwingDegrees;
}

// ゲーム内の時刻・緯度・軸設定から、シーン空間での太陽方向を求める。
// midnightSun を有効にすると緯度と赤緯を白夜が成立する組み合わせへ差し替え、
// 太陽高度が常に正のまま方位角だけが24時間で一周する軌道になる。
ENGINECORE_API AppSolarPosition AppCalculatePhysicalSunPosition(
	float hour,
	float latitudeDegrees,
	float dayOfYear,
	float eastAxisYawDegrees,
	bool flipEastWest,
	bool flipNorthSouth,
	bool invertWorldY,
	bool midnightSun = false,
	float midnightSunElevationDegrees = AppSolarConfig::kDefaultMidnightSunElevationDegrees);
