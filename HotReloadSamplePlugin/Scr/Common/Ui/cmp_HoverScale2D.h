#pragma once

#include <algorithm>
#include <cmath>
#include <string>
#include <DirectXMath.h>
#include <imgui.h>
#include <imgui_stdlib.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"

namespace ECS
{
	// cmp_CollisionNode2DのHover状態に合わせてTransformのScaleを補間するUI向けコンポーネント。
	struct cmp_HoverScale2D : public IComponent
	{
		bool enabled = true;
		bool captureCurrentScaleOnStart = true;
		// TransformのScaleをInspector/Gizmo/別Systemで変更した時、
		// その値を新しい通常Scaleとして取り込む。
		bool captureExternalScaleEdits = true;
		bool initialized = false;
		DirectX::XMFLOAT3 normalScale{ 1.0f, 1.0f, 1.0f };
		DirectX::XMFLOAT3 hoverScale{ 1.1f, 1.1f, 1.0f };
		float speed = 14.0f;
		std::string collisionCueName = "SceneButton";

		// Runtime only. 保存しない。
		bool hasLastAppliedScale = false;
		DirectX::XMFLOAT3 lastAppliedScale{ 1.0f, 1.0f, 1.0f };

		void SaveData(Json& json) const override;

		void LoadData(const Json& json) override;

		void ExposeToEditor() override;

	private:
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

