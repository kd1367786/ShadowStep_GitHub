#pragma once

#include <algorithm>
#include <cmath>
#include <string>

#include <DirectXMath.h>
#include <imgui.h>

#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/ECSWorld.h"

namespace ECS
{
	// 普通の霧を制御するECS。
	// 位置に霧を置くのではなく、Depthからカメラ距離を見て画面全体へ霧色を混ぜる。
	struct cmp_PlainFogController : public IComponent
	{
		bool enabled = true;
		bool fogEnabled = true;
		bool applyEveryFrame = true;
		bool applyOnceOnPlay = true;

		float density = 0.018f;
		float startDistance = 8.0f;
		float endDistance = 180.0f;
		float maxOpacity = 0.82f;
		float skyFogAmount = 0.08f;
		DirectX::XMFLOAT3 color{ 0.66f, 0.74f, 0.82f };

		bool heightFogEnabled = false;
		float baseHeight = 0.0f;
		float heightFalloff = 0.035f;
		float heightStrength = 0.35f;

		// Runtime only.
		bool runtimeApplied = false;
		std::string runtimeStatus = "PlainFog未適用";

		void SaveData(Json& json) const override;

		void LoadData(const Json& json) override;

		void ExposeToEditor() override;

		void ClearRuntime()
		{
			runtimeApplied = false;
			runtimeStatus = "PlainFog未適用";
		}

		void Sanitize()
		{
			density = ClampFinite(density, 0.018f, 0.0f, 1.0f);
			startDistance = ClampFinite(startDistance, 8.0f, 0.0f, 100000.0f);
			endDistance = ClampFinite(endDistance, 180.0f, 1.0f, 100000.0f);
			if (endDistance <= startDistance + 0.01f)
			{
				endDistance = startDistance + 0.01f;
			}
			maxOpacity = ClampFinite(maxOpacity, 0.82f, 0.0f, 1.0f);
			skyFogAmount = ClampFinite(skyFogAmount, 0.08f, 0.0f, 1.0f);
			color.x = ClampFinite(color.x, 0.66f, 0.0f, 1.0f);
			color.y = ClampFinite(color.y, 0.74f, 0.0f, 1.0f);
			color.z = ClampFinite(color.z, 0.82f, 0.0f, 1.0f);
			baseHeight = ClampFinite(baseHeight, 0.0f, -100000.0f, 100000.0f);
			heightFalloff = ClampFinite(heightFalloff, 0.035f, 0.0f, 10.0f);
			heightStrength = ClampFinite(heightStrength, 0.35f, 0.0f, 1.0f);
		}

	private:
		static float ClampFinite(float value, float fallback, float lo, float hi)
		{
			if (!std::isfinite(value)) value = fallback;
			return std::clamp(value, lo, hi);
		}

		static void LoadVec3(const Json& json, const char* key, DirectX::XMFLOAT3& out)
		{
			if (json.contains(key) && json[key].is_array() && json[key].size() >= 3)
			{
				out.x = json[key][0].get<float>();
				out.y = json[key][1].get<float>();
				out.z = json[key][2].get<float>();
			}
		}
	};
}

