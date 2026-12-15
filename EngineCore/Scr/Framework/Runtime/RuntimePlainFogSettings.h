#pragma once

#include "Framework/Core/EngineCoreAPI.h"

#include <DirectXMath.h>
#include <array>
#include <cstdint>

namespace RuntimePlainFogSettings
{
	static constexpr uint32_t kMaxPointFogs = 8;

	enum class PointFogShape : uint32_t
	{
		Ellipsoid = 0,
		Box = 1,
		Cylinder = 2,
		Donut = 3,
	};

	struct PointFog
	{
		bool enable = true;
		uint32_t shape = static_cast<uint32_t>(PointFogShape::Ellipsoid);
		DirectX::XMFLOAT3 position{ 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT3 color{ 0.66f, 0.74f, 0.82f };
		float horizontalRadius = 18.0f;
		float verticalRadius = 10.0f;
		float innerRadius = 0.0f;
		float density = 0.85f;
		float maxOpacity = 0.75f;
	};

	struct Settings
	{
		bool enable = false;
		float density = 0.018f;
		float startDistance = 8.0f;
		float endDistance = 180.0f;
		float maxOpacity = 0.82f;
		float skyFogAmount = 0.08f;
		bool heightFogEnabled = false;
		float baseHeight = 0.0f;
		float heightFalloff = 0.035f;
		float heightStrength = 0.35f;
		DirectX::XMFLOAT3 color{ 0.66f, 0.74f, 0.82f };

		// Entity座標を中心に出す地点霧。普通の距離霧とは別枠で保持する。
		uint32_t pointFogCount = 0;
		std::array<PointFog, kMaxPointFogs> pointFogs{};
	};

	ENGINECORE_API Settings GetDefaultSettings() noexcept;
	ENGINECORE_API Settings Sanitize(Settings settings) noexcept;
	ENGINECORE_API PointFog SanitizePointFog(PointFog fog) noexcept;

	// NodeGraph/ECS など、Application 外から普通の距離霧を操作するための共有設定。
	// ここに最後に渡された値がそのまま保持され、Application が毎フレーム反映する。
	// RequestSettings は距離霧・高さ霧だけを更新し、地点霧リストは保持する。
	ENGINECORE_API void RequestSettings(const Settings& settings) noexcept;
	ENGINECORE_API void RequestPlainFogControllerSettings(const Settings& settings) noexcept;
	ENGINECORE_API void ClearPlainFogControllerSettings() noexcept;
	ENGINECORE_API void RequestFullSettings(const Settings& settings) noexcept;
	ENGINECORE_API void RequestEnabled(bool enabled) noexcept;
	ENGINECORE_API void RequestDensity(float density) noexcept;

	// 地点霧は sys_PointFogController が毎フレーム Begin -> Submit の順で再構築する。
	ENGINECORE_API void BeginPointFogFrame() noexcept;
	ENGINECORE_API bool SubmitPointFog(const PointFog& fog) noexcept;
	ENGINECORE_API void ClearPointFogs() noexcept;

	ENGINECORE_API Settings GetSettings() noexcept;
	ENGINECORE_API bool ConsumeDirty(Settings& outSettings) noexcept;
	ENGINECORE_API void Reset() noexcept;
}
