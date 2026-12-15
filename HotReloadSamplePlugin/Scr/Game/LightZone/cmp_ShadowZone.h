#pragma once

#include <algorithm>
#include <cmath>
#include <string>

#include <DirectXMath.h>
#include <imgui.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"
#include "Scr/Common/Render/Light/cmp_Light.h"
#include "Scr/Game/LightZone/LightingZoneAccessMode.h"

namespace ECS
{
	enum class ShadowZoneShape : int
	{
		Sphere = 0,
		Box = 1,
		Cylinder = 2,
		Cone = 3,
	};

	// ゲーム固有の「影ライト」。周囲を局所的に暗くし、同じ範囲をPlayerのSafe判定にする。
	struct cmp_ShadowZone final : public IComponent, public LightConeSettings
	{
		bool enabled = true;
		int shape = static_cast<int>(ShadowZoneShape::Box);
		int priority = 100;
		// StageSelect2での侵入制御。FollowGameplayならSafe Zoneとして侵入可能。
		int stageSelectAccessMode = static_cast<int>(LightingZoneAccessMode::FollowGameplay);

		bool followTransform = true;
		DirectX::XMFLOAT3 manualPosition{ 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT3 localOffset{ 0.0f, 0.0f, 0.0f };
		bool useTransformScale = true;

		float sphereRadius = 3.0f;
		DirectX::XMFLOAT3 boxHalfExtents{ 3.0f, 2.0f, 3.0f };
		float cylinderRadius = 3.0f;
		float cylinderHalfHeight = 2.0f;
		float coneLength = 8.0f;

		// 判定だけでなく、Zone周囲の描画色を局所的に暗くして影を見えるようにする。
		// Sphere/Box/Cylinderはゲーム判定と同じTransform・形状で描画し、枠と暗転範囲を一致させる。
		bool visualDarknessEnabled = true;
		DirectX::XMFLOAT3 darknessColor{ 0.008f, 0.012f, 0.025f };
		float darknessStrength = 1.0f;
		float darknessRadiusScale = 1.0f;
		int visualPriority = 100;
		bool emphasizeSafeBoundary = true;
		// GameplayのSafe判定と同じ形・半径に、地面/モデル上で読める明確な輪郭線を出す。
		// Hazeとは独立しているため、もやを弱くしても境界を見失わない。
		bool boundaryOutlineEnabled = true;
		float boundaryOutlineStrength = 1.0f;
		bool boundaryHazeEnabled = true;
		float boundaryHazeStrength = 0.58f;
		float boundaryHazeScale = 0.78f;
		float boundaryHazeSpeed = 0.24f;
		float boundaryWidth = 0.04f;
		float visualEdgeSoftness = 0.0f;

		// Runtime only.
		int runtimePlayersInside = 0;
		int runtimeVisualZoneSlot = -1;
		DirectX::XMFLOAT3 runtimeDirection{ 0.0f, -1.0f, 0.0f };
		std::string runtimeStatus = "Shadow Zone待機中";

		void SaveData(Json& json) const override;

		void LoadData(const Json& json) override;

		void ExposeToEditor() override;

		void Sanitize()
		{
			shape = std::clamp(shape, 0, 3);
			SanitizeCone();
			priority = std::clamp(priority, -10000, 10000);
			stageSelectAccessMode = std::clamp(stageSelectAccessMode, 0, 2);
			SanitizeVec3(manualPosition, { 0.0f, 0.0f, 0.0f }, -100000.0f, 100000.0f);
			SanitizeVec3(localOffset, { 0.0f, 0.0f, 0.0f }, -100000.0f, 100000.0f);
			sphereRadius = ClampFinite(sphereRadius, 3.0f, 0.01f, 100000.0f);
			SanitizeVec3(boxHalfExtents, { 3.0f, 2.0f, 3.0f }, 0.01f, 100000.0f);
			cylinderRadius = ClampFinite(cylinderRadius, 3.0f, 0.01f, 100000.0f);
			cylinderHalfHeight = ClampFinite(cylinderHalfHeight, 2.0f, 0.01f, 100000.0f);
			coneLength = ClampFinite(coneLength, 8.0f, 0.01f, 100000.0f);
			SanitizeVec3(darknessColor, { 0.008f, 0.012f, 0.025f }, 0.0f, 1.0f);
			darknessStrength = ClampFinite(darknessStrength, 1.0f, 0.0f, 1.0f);
			darknessRadiusScale = ClampFinite(darknessRadiusScale, 1.0f, 0.05f, 10.0f);
			visualPriority = std::clamp(visualPriority, -10000, 10000);
			boundaryOutlineStrength = ClampFinite(boundaryOutlineStrength, 1.0f, 0.0f, 2.0f);
			boundaryHazeStrength = ClampFinite(boundaryHazeStrength, 0.58f, 0.0f, 2.0f);
			boundaryHazeScale = ClampFinite(boundaryHazeScale, 0.78f, 0.02f, 8.0f);
			boundaryHazeSpeed = ClampFinite(boundaryHazeSpeed, 0.24f, 0.0f, 4.0f);
			boundaryWidth = ClampFinite(boundaryWidth, 0.04f, 0.01f, 0.45f);
			visualEdgeSoftness = ClampFinite(visualEdgeSoftness, 0.0f, 0.0f, 0.45f);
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

void Register_cmp_ShadowZone(HotReload::HostContext& host, HotReload::SceneContext& scene);
