#pragma once

#include <algorithm>
#include <cmath>
#include <string>

#include <DirectXMath.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
	enum class LocalLightShape : int
	{
		Point = 0,
		Spot = 1,
	};

	// Point / Spot系ライトで共有する汎用的な指向性設定。
	// ゲーム固有の危険判定や進行状態は保持しない。
	struct LightConeSettings
	{
		bool followTransformRotation = true;
		DirectX::XMFLOAT3 direction{ 0.0f, -1.0f, 0.0f }; // Light -> Scene
		float spotInnerAngleDegrees = 24.0f;
		float spotOuterAngleDegrees = 36.0f;
		float spotFalloff = 1.35f;

		void SaveConeData(Json& json) const
		{
			json["followTransformRotation"] = followTransformRotation;
			json["direction"] = Json::array({ direction.x, direction.y, direction.z });
			json["spotInnerAngleDegrees"] = spotInnerAngleDegrees;
			json["spotOuterAngleDegrees"] = spotOuterAngleDegrees;
			json["spotFalloff"] = spotFalloff;
		}

		void LoadConeData(const Json& json)
		{
			followTransformRotation = json.value("followTransformRotation", followTransformRotation);
			LoadVec3Value(json, "direction", direction);
			spotInnerAngleDegrees = json.value("spotInnerAngleDegrees", spotInnerAngleDegrees);
			spotOuterAngleDegrees = json.value("spotOuterAngleDegrees", spotOuterAngleDegrees);
			spotFalloff = json.value("spotFalloff", spotFalloff);
			SanitizeCone();
		}

		void ExposeConeEditor(const char* directionLabel = "Direction (Light -> Scene)");


		void SanitizeCone()
		{
			SanitizeVec3Value(direction, { 0.0f, -1.0f, 0.0f }, -1.0f, 1.0f);
			const float lenSq = direction.x * direction.x + direction.y * direction.y + direction.z * direction.z;
			if (!std::isfinite(lenSq) || lenSq < 1.0e-8f) direction = { 0.0f, -1.0f, 0.0f };
			spotInnerAngleDegrees = ClampFiniteValue(spotInnerAngleDegrees, 24.0f, 1.0f, 88.0f);
			spotOuterAngleDegrees = ClampFiniteValue(spotOuterAngleDegrees, 36.0f, 2.0f, 89.0f);
			spotOuterAngleDegrees = (std::max)(spotOuterAngleDegrees, spotInnerAngleDegrees + 0.5f);
			spotOuterAngleDegrees = (std::min)(spotOuterAngleDegrees, 89.0f);
			spotInnerAngleDegrees = (std::min)(spotInnerAngleDegrees, spotOuterAngleDegrees - 0.5f);
			spotFalloff = ClampFiniteValue(spotFalloff, 1.35f, 0.15f, 8.0f);
		}

		float SpotInnerCos() const
		{
			constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;
			return std::cos(spotInnerAngleDegrees * kDegToRad);
		}

		float SpotOuterCos() const
		{
			constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;
			return std::cos(spotOuterAngleDegrees * kDegToRad);
		}

	protected:
		static float ClampFiniteValue(float value, float fallback, float lo, float hi)
		{
			if (!std::isfinite(value)) value = fallback;
			return std::clamp(value, lo, hi);
		}

		static void SanitizeVec3Value(DirectX::XMFLOAT3& v, const DirectX::XMFLOAT3& fallback, float lo, float hi)
		{
			v.x = ClampFiniteValue(v.x, fallback.x, lo, hi);
			v.y = ClampFiniteValue(v.y, fallback.y, lo, hi);
			v.z = ClampFiniteValue(v.z, fallback.z, lo, hi);
		}

		static void LoadVec3Value(const Json& json, const char* key, DirectX::XMFLOAT3& out)
		{
			if (!json.contains(key) || !json[key].is_array() || json[key].size() < 3) return;
			out.x = json[key][0].get<float>();
			out.y = json[key][1].get<float>();
			out.z = json[key][2].get<float>();
		}
	};

	enum class LightType : int
	{
		Point = 0,
		Directional = 1,
		Spot = 2,
	};

	// StandardShader の追加ライト枠へ送る汎用ライト。
	// Point / Spot はローカル照明、Directional は追加平行光として扱う。
	struct cmp_Light final : public IComponent, public LightConeSettings
	{
		bool enabled = true;
		int type = static_cast<int>(LightType::Point);

		bool followTransform = true;
		DirectX::XMFLOAT3 manualPosition{ 0.0f, 2.0f, 0.0f };
		DirectX::XMFLOAT3 localOffset{ 0.0f, 0.0f, 0.0f };

		DirectX::XMFLOAT3 color{ 1.0f, 0.86f, 0.62f };
		float intensity = 8.0f;
		float range = 8.0f;
		int priority = 0;

		bool castVisualShadow = false;
		float visualShadowStrength = 0.86f;
		// ワールド単位のReceiver Bias。旧normalized depth biasより距離で影が浮きにくい。
		float visualShadowBias = 0.015f;
		float visualShadowNormalBias = 0.020f;
		float visualShadowSoftness = 1.35f;

		bool replaceEnvironmentDirectional = false;

		// Runtime only.
		DirectX::XMFLOAT3 runtimePosition{ 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT3 runtimeDirection{ 0.0f, -1.0f, 0.0f };
		int runtimeSlot = -1;
		std::string runtimeStatus = "Light待機中";

		void SaveData(Json& json) const override;

		void LoadData(const Json& json) override;

		void ExposeToEditor() override;

		void Sanitize()
		{
			type = std::clamp(type, 0, 2);
			SanitizeVec3(manualPosition, { 0.0f, 2.0f, 0.0f }, -100000.0f, 100000.0f);
			SanitizeVec3(localOffset, { 0.0f, 0.0f, 0.0f }, -100000.0f, 100000.0f);
			SanitizeVec3(color, { 1.0f, 0.86f, 0.62f }, 0.0f, 16.0f);
			intensity = ClampFinite(intensity, 8.0f, 0.0f, 100000.0f);
			range = ClampFinite(range, 8.0f, 0.01f, 100000.0f);
			visualShadowStrength = ClampFinite(visualShadowStrength, 0.86f, 0.0f, 1.0f);
			visualShadowBias = ClampFinite(visualShadowBias, 0.015f, 0.0005f, 0.25f);
			visualShadowNormalBias = ClampFinite(visualShadowNormalBias, 0.020f, 0.0f, 0.25f);
			visualShadowSoftness = ClampFinite(visualShadowSoftness, 1.35f, 0.35f, 4.0f);
			priority = std::clamp(priority, -10000, 10000);
			SanitizeCone();
		}

	private:
		static float ClampFinite(float value, float fallback, float lo, float hi)
		{
			if (!std::isfinite(value)) value = fallback;
			return std::clamp(value, lo, hi);
		}

		static void SanitizeVec3(DirectX::XMFLOAT3& v, const DirectX::XMFLOAT3& fallback, float lo, float hi)
		{
			v.x = ClampFinite(v.x, fallback.x, lo, hi);
			v.y = ClampFinite(v.y, fallback.y, lo, hi);
			v.z = ClampFinite(v.z, fallback.z, lo, hi);
		}

		static void LoadVec3(const Json& json, const char* key, DirectX::XMFLOAT3& out)
		{
			if (!json.contains(key) || !json[key].is_array() || json[key].size() < 3) return;
			out.x = json[key][0].get<float>();
			out.y = json[key][1].get<float>();
			out.z = json[key][2].get<float>();
		}
	};
}

void Register_cmp_Light(HotReload::HostContext& host, HotReload::SceneContext& scene);
