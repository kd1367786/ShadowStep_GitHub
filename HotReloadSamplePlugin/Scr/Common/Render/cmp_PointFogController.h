#pragma once

#include <algorithm>
#include <cmath>
#include <string>

#include <DirectXMath.h>
#include <imgui.h>
#include <imgui_stdlib.h>

#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/ECSWorld.h"

namespace ECS
{
	enum class PointFogShape : int
	{
		Ellipsoid = 0,
		Box = 1,
		Cylinder = 2,
		Donut = 3,
	};

	// EntityのTransform座標を中心に、指定半径だけ霧で包む描画専用コンポーネント。
	// 進行度・通行判定・当たり判定は保持せず、NodeGraphと独立したcmp_Colliderで構成する。
	struct cmp_PointFogController : public IComponent
	{
		bool enabled = true;
		bool fogEnabled = true;
		bool followTransform = true;
		int shape = static_cast<int>(PointFogShape::Ellipsoid);

		// Transformが無いEntityや、座標を固定したい時に使う。
		DirectX::XMFLOAT3 manualPosition{ 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT3 offset{ 0.0f, 0.0f, 0.0f };

		float horizontalRadius = 18.0f;
		float verticalRadius = 10.0f;
		float innerRadius = 0.0f;
		float density = 0.85f;
		float maxOpacity = 0.75f;
		DirectX::XMFLOAT3 color{ 0.66f, 0.74f, 0.82f };

		// Runtime only.
		DirectX::XMFLOAT3 runtimeCenter{ 0.0f, 0.0f, 0.0f };
		std::string runtimeStatus = "PointFog未適用";

		// 実行時の見た目だけを上書きする値。
		// fogEnabled / density / maxOpacity はSceneに保存する編集値として保持し、
		// NodeGraphなど外部制御からは編集値を書き換えず、実行時上書きだけを更新する。
		bool runtimeOverrideActive = false;
		bool runtimeOverrideFogEnabled = true;
		float runtimeOverrideDensity = 0.85f;
		float runtimeOverrideMaxOpacity = 0.75f;
		bool runtimeEditorPreviewActive = false;

		// Graphics.PointFog の汎用 Transition action が使うRuntime値。
		// SaveDataには含めず、SceneデータはNodeGraph側の演出設定だけを保持する。
		bool transitionActive = false;
		float transitionStartDensity = 0.85f;
		float transitionStartMaxOpacity = 0.75f;
		float transitionTargetDensity = 0.85f;
		float transitionTargetMaxOpacity = 0.75f;
		float transitionDurationSeconds = 0.0f;
		float transitionElapsedSeconds = 0.0f;
		int transitionEaseMode = 2; // 0=Linear, 1=EaseOut, 2=SmoothStep
		bool disableAtTransitionEnd = false;

		void SaveData(Json& json) const override;

		void LoadData(const Json& json) override;

		void ExposeToEditor() override;

		void Sanitize()
		{
			manualPosition.x = ClampFinite(manualPosition.x, 0.0f, -100000.0f, 100000.0f);
			manualPosition.y = ClampFinite(manualPosition.y, 0.0f, -100000.0f, 100000.0f);
			manualPosition.z = ClampFinite(manualPosition.z, 0.0f, -100000.0f, 100000.0f);
			offset.x = ClampFinite(offset.x, 0.0f, -100000.0f, 100000.0f);
			offset.y = ClampFinite(offset.y, 0.0f, -100000.0f, 100000.0f);
			offset.z = ClampFinite(offset.z, 0.0f, -100000.0f, 100000.0f);
			shape = std::clamp(shape, 0, static_cast<int>(PointFogShape::Donut));
			horizontalRadius = ClampFinite(horizontalRadius, 18.0f, 0.01f, 100000.0f);
			verticalRadius = ClampFinite(verticalRadius, 10.0f, 0.01f, 100000.0f);
			innerRadius = ClampFinite(innerRadius, 0.0f, 0.0f, horizontalRadius - 0.001f);
			density = ClampFinite(density, 0.85f, 0.0f, 10.0f);
			maxOpacity = ClampFinite(maxOpacity, 0.75f, 0.0f, 1.0f);
			transitionStartDensity = ClampFinite(transitionStartDensity, density, 0.0f, 10.0f);
			transitionStartMaxOpacity = ClampFinite(transitionStartMaxOpacity, maxOpacity, 0.0f, 1.0f);
			transitionTargetDensity = ClampFinite(transitionTargetDensity, density, 0.0f, 10.0f);
			transitionTargetMaxOpacity = ClampFinite(transitionTargetMaxOpacity, maxOpacity, 0.0f, 1.0f);
			runtimeOverrideDensity = ClampFinite(runtimeOverrideDensity, density, 0.0f, 10.0f);
			runtimeOverrideMaxOpacity = ClampFinite(runtimeOverrideMaxOpacity, maxOpacity, 0.0f, 1.0f);
			transitionDurationSeconds = ClampFinite(transitionDurationSeconds, 0.0f, 0.0f, 3600.0f);
			transitionElapsedSeconds = ClampFinite(transitionElapsedSeconds, 0.0f, 0.0f, 3600.0f);
			transitionEaseMode = std::clamp(transitionEaseMode, 0, 2);
			color.x = ClampFinite(color.x, 0.66f, 0.0f, 1.0f);
			color.y = ClampFinite(color.y, 0.74f, 0.0f, 1.0f);
			color.z = ClampFinite(color.z, 0.82f, 0.0f, 1.0f);
		}

		void ResetRuntimeVisualState()
		{
			transitionActive = false;
			transitionStartDensity = density;
			transitionStartMaxOpacity = maxOpacity;
			transitionTargetDensity = density;
			transitionTargetMaxOpacity = maxOpacity;
			transitionDurationSeconds = 0.0f;
			transitionElapsedSeconds = 0.0f;
			disableAtTransitionEnd = false;

			runtimeOverrideActive = false;
			runtimeOverrideFogEnabled = fogEnabled;
			runtimeOverrideDensity = density;
			runtimeOverrideMaxOpacity = maxOpacity;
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

