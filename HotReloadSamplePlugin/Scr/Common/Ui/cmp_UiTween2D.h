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
	// NodeGraphから命令して、2D UI用のTexture(EntityのTransform)を滑らかに拡縮・移動するコンポーネント。
	// PointerEnter/PointerExitなどの判定はcmp_CollisionNode2Dが担当し、このコンポーネントはUI演出の目標値だけを持つ。
	struct cmp_UiTween2D : public IComponent
	{
		enum class TargetState : int
		{
			Normal = 0,
			Hover = 1,
		};

		bool enabled = true;
		bool animateScale = true;
		// cmp_CollisionNode2DのHover状態を毎フレーム読み取り、
		// NodeGraph接続が無くてもボタンを拡縮できるようにする。
		// NodeGraphだけで明示制御したい場合はOFFにする。
		bool autoFollowCollision2DHover = true;
		std::string collisionCueName = "SceneButton";
		// TransformのScaleをInspector/Gizmo/別Systemで変更した時、
		// その値を新しい通常Scaleとして取り込む。これをしないと、
		// 一度取得したnormalScaleへ毎フレーム戻り、ボタンScaleを変えても拡縮が崩れる。
		bool captureExternalScaleEdits = true;
		// 位置補間は、Transformの手動移動を邪魔しやすいため既定ではOFF。
		// Hoverで上下に動かしたい時だけONにする。
		bool animatePosition = false;
		bool captureExternalPositionEdits = true;

		// Hover中に拡大したまま止めず、軽く「大きく→小さく→大きく」と呼吸するように動かす。
		bool hoverPulseEnabled = true;
		float hoverPulseAmount = 0.055f;
		float hoverPulseFrequency = 2.25f;
		float hoverPulseTime = 0.0f;

		// Scene読み込み直後のTransformを通常状態として使う。
		// TextureとCollisionNode2Dを同じTransformで動かす場合も、開始位置を基準にしてHoverOffsetだけを加える。
		bool captureCurrentAsNormalOnStart = true;
		bool makeHoverScaleFromCapturedNormal = true;
		bool initialized = false;

		DirectX::XMFLOAT3 normalScale{ 1.0f, 1.0f, 1.0f };
		DirectX::XMFLOAT3 hoverScale{ 1.1f, 1.1f, 1.0f };
		DirectX::XMFLOAT3 hoverScaleMultiplier{ 1.1f, 1.1f, 1.0f };

		DirectX::XMFLOAT3 basePosition{ 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT3 normalOffset{ 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT3 hoverOffset{ 0.0f, 8.0f, 0.0f };

		float scaleSpeed = 14.0f;
		float positionSpeed = 14.0f;

		TargetState targetState = TargetState::Normal;
		bool snapNextFrame = false;

		// Runtime only. 保存しない。
		// sys_UiTween2Dが最後に書いたScaleを覚え、Inspector/Gizmo/別SystemによるScale変更を検出して
		// normalScaleへ取り込む。これによりretitleのボタンScaleを変えても古いScaleへ戻されない。
		bool hasLastAppliedScale = false;
		DirectX::XMFLOAT3 lastAppliedScale{ 1.0f, 1.0f, 1.0f };

		// sys_UiTween2Dが最後に書いた位置を覚え、Inspector/Gizmo/別Systemによる移動を検出して
		// basePositionへ取り込む。これによりEntityを動かしても原点へ戻されない。
		bool hasLastAppliedPosition = false;
		DirectX::XMFLOAT3 lastAppliedPosition{ 0.0f, 0.0f, 0.0f };

		std::string runtimeStatus = "UI Tween 2D待機中";

		void RequestHoverIn(bool snap = false)
		{
			if (targetState != TargetState::Hover)
			{
				hoverPulseTime = 0.0f;
			}
			targetState = TargetState::Hover;
			snapNextFrame = snapNextFrame || snap;
			runtimeStatus = snap ? "Hover状態へ即時反映" : "Hover状態へ補間中 / Pulse中";
		}

		void RequestHoverOut(bool snap = false)
		{
			targetState = TargetState::Normal;
			hoverPulseTime = 0.0f;
			snapNextFrame = snapNextFrame || snap;
			runtimeStatus = snap ? "通常状態へ即時反映" : "通常状態へ補間中";
		}

		void RequestCaptureCurrentAsNormal()
		{
			initialized = false;
			hasLastAppliedScale = false;
			hasLastAppliedPosition = false;
			runtimeStatus = "現在のTransformを通常状態として再取得します";
		}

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

