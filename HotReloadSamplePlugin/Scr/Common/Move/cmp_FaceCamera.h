#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include <DirectXMath.h>
#include <imgui.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
	// カメラ方向へモデルを向けるコンポーネント。
	// 看板、キャラクター名札、モデルに貼った画像を常に見やすくする用途で使う。
	struct cmp_FaceCamera final : public IComponent
	{
		bool enabled = true;
		bool yawOnly = true; // 旧互換: trueの時はY軸だけ。下のAffect XYZでより細かく管理する。
		bool affectRotationX = false;
		bool affectRotationY = true;
		bool affectRotationZ = false;

		// モデルの正面軸。モデルや板ポリゴンの作り方によって正面が違うため選べるようにする。
		// 0:+Z / 1:-Z / 2:+X / 3:-X
		int forwardAxis = 0;

		DirectX::XMFLOAT3 rotationOffsetDegrees{ 0.0f, 0.0f, 0.0f };
		float minDistance = 0.001f;

		// カメラ追従は見た目用に使うことが多いため、既定では重い描画経路へ流さない。
		// 必要なEntityだけONにできる。
		bool writeVelocity = false;
		bool castShadow = false;
		bool registerDxr = false;

		static float AxisYawOffsetRadians(int axis)
		{
			switch (std::clamp(axis, 0, 3))
			{
			case 1: return DirectX::XM_PI;        // -Z front
			case 2: return -DirectX::XM_PIDIV2;   // +X front
			case 3: return DirectX::XM_PIDIV2;    // -X front
			case 0:
			default: return 0.0f;                 // +Z front
			}
		}

		void SaveData(Json& json) const override;

		void LoadData(const Json& json) override;

		void ExposeToEditor() override;

		void SetYawOnlyMode()
		{
			yawOnly = true;
			affectRotationX = false;
			affectRotationY = true;
			affectRotationZ = false;
		}

		void SetXYZMode()
		{
			yawOnly = false;
			affectRotationX = true;
			affectRotationY = true;
			affectRotationZ = true;
		}

		void SyncLegacyYawOnly()
		{
			yawOnly = affectRotationY && !affectRotationX && !affectRotationZ;
		}

	private:
		static float SafeDegree(const Json& value, float fallback)
		{
			if (!value.is_number()) return fallback;
			const float v = value.get<float>();
			return std::isfinite(v) ? std::clamp(v, -360.0f, 360.0f) : fallback;
		}

		static void LoadVec3(const Json& json, const char* key, DirectX::XMFLOAT3& out)
		{
			if (!json.contains(key) || !json[key].is_array() || json[key].size() < 3) return;
			out.x = SafeDegree(json[key][0], out.x);
			out.y = SafeDegree(json[key][1], out.y);
			out.z = SafeDegree(json[key][2], out.z);
		}
	};
}


void Register_cmp_FaceCamera(HotReload::HostContext& host, HotReload::SceneContext& scene);
