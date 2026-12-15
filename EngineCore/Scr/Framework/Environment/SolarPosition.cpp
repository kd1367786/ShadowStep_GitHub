#include "Pch.h"
#include "Framework/Environment/SolarPosition.h"

#include "Framework/Core/AppMath.h"

AppSolarPosition AppCalculatePhysicalSunPosition(
	float hour,
	float latitudeDegrees,
	float dayOfYear,
	float eastAxisYawDegrees,
	bool flipEastWest,
	bool flipNorthSouth,
	bool invertWorldY,
	bool midnightSun,
	float midnightSunElevationDegrees)
{
	// 近似的な太陽位置を East-North-Up 座標で計算する。
	// hour=12 は南中時刻として扱い、ゲーム内スライダーの挙動を読みやすくするため均時差は省略する。
	hour = std::fmod(hour, 24.0f);
	if (hour < 0.0f)
	{
		hour += 24.0f;
	}

	float latitude = DirectX::XMConvertToRadians(std::clamp(latitudeDegrees, -66.5f, 66.5f));
	const float clampedDay = std::clamp(dayOfYear, 1.0f, 365.0f);
	float declination = DirectX::XMConvertToRadians(23.44f) *
		std::sin((2.0f * kAppPi / 365.0f) * (clampedDay - 80.0f));

	if (midnightSun)
	{
		// 白夜。極圏の夏と同じく、緯度 |L| = 90 - swing、赤緯 |d| = 平均高度 とすると
		// 太陽高度は (平均 - swing) 〜 (平均 + swing) の範囲だけを往復し、地平線を割らない。
		// 緯度・日付スライダーの代わりに、この2値で軌道の高さと振れ幅を決める。
		const float meanElevation = std::clamp(
			std::isfinite(midnightSunElevationDegrees)
				? midnightSunElevationDegrees
				: AppSolarConfig::kDefaultMidnightSunElevationDegrees,
			AppSolarConfig::kMinMidnightSunElevationDegrees,
			AppSolarConfig::kMaxMidnightSunElevationDegrees);
		// 南半球設定でも同じ軌道になるよう、緯度の符号だけ引き継いで太陽の回る向きを反転させる。
		const float hemisphere = (latitudeDegrees < 0.0f) ? -1.0f : 1.0f;
		latitude = hemisphere * DirectX::XMConvertToRadians(90.0f - AppSolarConfig::kMidnightSunSwingDegrees);
		declination = hemisphere * DirectX::XMConvertToRadians(meanElevation);
	}

	const float hourAngle = DirectX::XMConvertToRadians((hour - 12.0f) * 15.0f);

	const float sinLat = std::sin(latitude);
	const float cosLat = std::cos(latitude);
	const float sinDec = std::sin(declination);
	const float cosDec = std::cos(declination);
	const float sinH = std::sin(hourAngle);
	const float cosH = std::cos(hourAngle);

	const float eastSign = flipEastWest ? -1.0f : 1.0f;
	const float northSign = flipNorthSouth ? -1.0f : 1.0f;
	const float ySign = invertWorldY ? -1.0f : 1.0f;

	const float east = (-cosDec * sinH) * eastSign;
	const float north = (cosLat * sinDec - sinLat * cosDec * cosH) * northSign;
	const float physicalUp = sinLat * sinDec + cosLat * cosDec * cosH;

	const float yaw = DirectX::XMConvertToRadians(eastAxisYawDegrees);
	const float cy = std::cos(yaw);
	const float sy = std::sin(yaw);

	const DirectX::XMFLOAT3 eastAxis(cy, 0.0f, sy);
	const DirectX::XMFLOAT3 northAxis(-sy, 0.0f, cy);
	DirectX::XMFLOAT3 dir(
		east * eastAxis.x + north * northAxis.x,
		physicalUp * ySign,
		east * eastAxis.z + north * northAxis.z);

	AppSolarPosition out{};
	out.sceneToSun = AppNormalize3(dir, DirectX::XMFLOAT3(0.35f, 0.72f, -0.45f));
	out.sunHeight = std::clamp(physicalUp, -1.0f, 1.0f);
	return out;
}
