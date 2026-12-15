#include "Pch.h"
#include "cmp_TpsCamera.h"

#include "Framework/ECS/Components/Move/TransformComponent.h"

// ---- ヘッダーから移動したInspector補助処理 ----

void ECS::cmp_TpsCamera::DrawTpsCameraEditor(const char* title, bool playerCompatible)
{
	ImGui::TextDisabled(title ? title : "TPS Camera");
	ImGui::Checkbox("有効###Enabled", &enabled);
	ImGui::DragInt("カメラの優先度###Camera Priority", &cameraPriority, 1.0f, -10000, 10000);
	ImGui::TextDisabled("Cameraの最終採用はsys_Cameraが一括で行います。演出Cameraは高いPriorityにしてください。");

	ImGui::SeparatorText("対象");
	const char* targetLabels[] = { "自身のTransform", "既定追従先 → 自分自身", "ワールド位置を固定" };
	int targetMode = std::clamp(m_targetMode, 0, 2);
	if (ImGui::Combo("対象モード###Target Mode", &targetMode, targetLabels, IM_ARRAYSIZE(targetLabels)))
	{
		m_targetMode = targetMode;
		m_runtimeTargetAnchorValid = false;
	}
	if (playerCompatible)
	{
		ImGui::TextDisabled("ゲーム側が登録した既定の追従対象を注視します。見つからない時はSelf Transformへ戻します。");
	}
	else
	{
		ImGui::TextDisabled("Self TransformならこのEntityのTransformを注視点にします。");
	}
	if (m_targetMode == Target_FixedWorldPosition)
	{
		float fixedPos[3] = { m_fixedTargetPosition.x, m_fixedTargetPosition.y, m_fixedTargetPosition.z };
		if (ImGui::DragFloat3("固定対象位置###Fixed Target Position", fixedPos, 0.05f))
		{
			m_fixedTargetPosition = DirectX::SimpleMath::Vector3(fixedPos[0], fixedPos[1], fixedPos[2]);
			m_runtimeTargetAnchorValid = false;
		}
	}

	ImGui::SeparatorText("TPS カメラ");
	ImGui::SliderFloat("感度###Sensitivity", &m_sensitivity, 0.05f, 10.0f, "%.2f");
	ImGui::Checkbox("右マウスボタンのドラッグが必要###Require Right Mouse Drag", &m_requireRightMouse);
	if (playerCompatible)
	{
		m_lockCursorInPlay = false;
		m_hideCursorWhileLocked = false;
		ImGui::TextDisabled("このCameraは、カーソル固定/非表示をcmp_MouseCursor側に任せます。");
	}
	else
	{
		ImGui::TextDisabled("Play中はカメラ側でカーソルを中央固定し、Raw Inputで無限回転できます。");
		ImGui::Checkbox("Play中はカーソルを固定###Lock Cursor In Play", &m_lockCursorInPlay);
		ImGui::Checkbox("Cursor While Lockedを非表示###Hide Cursor While Locked", &m_hideCursorWhileLocked);
	}
	m_enableEnterLookToggle = false;
	m_enterLookActive = false;
	ImGui::Checkbox("右クリック中はImGuiの入力捕捉を無視###Ignore ImGui Capture While Right Mouse", &m_ignoreImGuiMouseCaptureWhenRightMouse);
	ImGui::Checkbox("Yawのみ操作／Pitch固定###Yaw Only / Fixed Pitch", &m_lockPitchToFixedAngle);
	ImGui::SliderFloat("固定Pitch角度（度）###Fixed Pitch Deg", &m_fixedPitchDeg, -45.0f, 70.0f, "%.1f deg");
	ImGui::TextDisabled("Yaw OnlyをONにすると、Y軸回転と距離変更だけの見下ろしTPSになります。");
	ImGui::Checkbox("X軸を反転###Invert X", &m_invertX);
	ImGui::Checkbox("Y軸を反転###Invert Y", &m_invertY);

	ImGui::SliderFloat("カメラ距離###Camera Distance", &m_cameraDistance, m_minCameraDistance, m_maxCameraDistance, "%.2f");
	ImGui::SliderFloat("最小カメラ距離###Min Camera Distance", &m_minCameraDistance, 0.05f, m_maxCameraDistance, "%.2f");
	ImGui::SliderFloat("最大カメラ距離###Max Camera Distance", &m_maxCameraDistance, 1.0f, 100.0f, "%.2f");
	ImGui::Checkbox("マウスホイールでズーム###Mouse Wheel Zoom", &m_enableMouseWheelZoom);
	ImGui::SliderFloat("ズーム速度###Zoom Speed", &m_zoomSpeed, 0.05f, 10.0f, "%.2f");
	ImGui::SliderFloat("対象高さ###Target Height", &m_targetHeight, -2.0f, 5.0f, "%.2f");
	ImGui::SliderFloat("カメラ高さオフセット###Camera Height Offset", &m_cameraHeightOffset, -3.0f, 3.0f, "%.2f");
	ImGui::SliderFloat("肩位置のオフセット###Shoulder Offset", &m_shoulderOffset, -3.0f, 3.0f, "%.2f");
	ImGui::SliderFloat("注視点の横オフセット###LookAt Side Offset", &m_lookAtSideOffset, -3.0f, 3.0f, "%.2f");
	ImGui::SliderFloat("注視点の前方オフセット###LookAt Forward Offset", &m_lookAtForwardOffset, -5.0f, 5.0f, "%.2f");
	ImGui::Checkbox("対象の背後にカメラを配置###Place Camera Behind Target", &m_placeBehindTarget);
	ImGui::SliderFloat("追従補間係数###Follow Lerp", &m_followLerp, 0.0f, 1.0f, "%.2f");
	ImGui::SliderFloat("対象のデッドゾーン###Target Dead Zone", &m_targetDeadZone, 0.0f, 0.05f, "%.4f");

	ImGui::SeparatorText("カメラ衝突");
	ImGui::Checkbox("Collision Rayを有効化###Enable Collision Ray", &m_enableCollisionRay);
	ImGui::Checkbox("Camera Volume Sweepを使用###Use Camera Volume Sweep", &m_enableCollisionSphereCast);
	ImGui::SliderFloat("衝突半径###Collision Radius", &m_collisionRadius, 0.03f, 1.50f, "%.2f");
	ImGui::SliderFloat("衝突の余白###Collision Skin", &m_collisionSkin, 0.00f, 0.50f, "%.2f");
	ImGui::SliderFloat("衝突探索の高さ補正###Collision Probe Lift", &m_collisionProbeLift, 0.00f, 1.00f, "%.2f");
	ImGui::Checkbox("静的物体に当たる###Hit Static", &m_collisionUseStatic);
	ImGui::Checkbox("既定物体に当たる###Hit Default", &m_collisionUseDefault);
	ImGui::Checkbox("トリガーに当たる###Hit Trigger", &m_collisionUseTrigger);
	ImGui::SliderFloat("衝突 Release 速度###Collision Release Speed", &m_collisionReleaseSpeed, 1.0f, 40.0f, "%.1f m/s");
	ImGui::Checkbox("挟まった物では寄らない（透かす）###Collision Keep Distance Behind Occluders", &m_collisionKeepDistanceBehindOccluders);
	ImGui::SliderFloat("寄る時のなめらかさ###Collision Pull In Smooth Time", &m_collisionPullInSmoothTime, 0.0f, 0.5f, "%.2f 秒");
	ImGui::SliderFloat("離れる時のなめらかさ###Collision Release Smooth Time", &m_collisionReleaseSmoothTime, 0.0f, 1.5f, "%.2f 秒");
	ImGui::SliderFloat("先読みの太さ###Collision Anticipation Radius", &m_collisionAnticipationRadius, 0.0f, 1.5f, "%.2f m");
	ImGui::SliderFloat("回す先の先読み###Collision Rotation Look Ahead", &m_collisionRotationLookAhead, 0.0f, 0.6f, "%.2f 秒");
	if (ImGui::SmallButton("カメラヒット: ワールド Geometry###Camera Hit: World Geometry"))
	{
		m_collisionTypeMask =
			static_cast<uint32_t>(Physics::CollisionType::Default) |
			static_cast<uint32_t>(Physics::CollisionType::Ground) |
			static_cast<uint32_t>(Physics::CollisionType::Bump) |
			static_cast<uint32_t>(Physics::CollisionType::Sight) |
			static_cast<uint32_t>(Physics::CollisionType::Camera);
	}
	ImGui::SameLine();
	if (ImGui::SmallButton("衝突のみ###Bump Only"))
	{
		m_collisionTypeMask = static_cast<uint32_t>(Physics::CollisionType::Bump);
	}
	ImGui::SameLine();
	if (ImGui::SmallButton("衝突 + カメラ###Bump + Camera"))
	{
		m_collisionTypeMask = static_cast<uint32_t>(Physics::CollisionType::Bump) |
			static_cast<uint32_t>(Physics::CollisionType::Camera);
	}
	if (ImGui::SmallButton("衝突＋視界###Bump + Sight"))
	{
		m_collisionTypeMask = static_cast<uint32_t>(Physics::CollisionType::Bump) |
			static_cast<uint32_t>(Physics::CollisionType::Sight);
	}
	ImGui::SameLine();
	if (ImGui::SmallButton("カメラヒット: すべて###Camera Hit: All"))
	{
		m_collisionTypeMask = static_cast<uint32_t>(Physics::CollisionType::All);
	}
	ImGui::InputScalar("衝突タイプマスク###Collision Type Mask", ImGuiDataType_U32, &m_collisionTypeMask, nullptr, nullptr, "%08X", ImGuiInputTextFlags_CharsHexadecimal);
	ImGui::TextDisabled("LookAtから本来のカメラ位置へ中心RayとCamera Volume Sweepを行い、建物や壁の手前へカメラを寄せます。");
	ImGui::TextDisabled("追従対象のWall Type Maskと同じBump系にすると、追従対象とカメラの押し出し対象がそろいます。");

	ImGui::SliderAngle("ヨー角###Yaw", &m_yaw, -180.0f, 180.0f);
	ImGui::SliderAngle("ピッチ角###Pitch", &m_pitch, m_minPitchDeg, m_maxPitchDeg);
	ImGui::SliderFloat("最小 Pitch 度###Min Pitch Deg", &m_minPitchDeg, -89.0f, 0.0f, "%.1f");
	ImGui::SliderFloat("最大 Pitch 度###Max Pitch Deg", &m_maxPitchDeg, 0.0f, 89.0f, "%.1f");

	ImGui::SeparatorText("投影");
	DrawProjectionEditor("FOV");

	ImGui::SeparatorText("実行時");
	ImGui::Text("カメラ有効: %s", m_runtimeCameraValid ? "true" : "false");
	ImGui::Text("カメラ位置: %.2f / %.2f / %.2f", m_runtimeCameraPosition.x, m_runtimeCameraPosition.y, m_runtimeCameraPosition.z);
	ImGui::Text("注視点: %.2f / %.2f / %.2f", m_runtimeLookAt.x, m_runtimeLookAt.y, m_runtimeLookAt.z);
	ImGui::Text("追従基点: %s / %.2f / %.2f / %.2f", m_runtimeTargetAnchorValid ? "true" : "false", m_runtimeTargetAnchor.x, m_runtimeTargetAnchor.y, m_runtimeTargetAnchor.z);
	ImGui::Text("衝突距離: %s / %.2f", m_runtimeCollisionDistanceValid ? "valid" : "reset", m_runtimeCollisionDistance);
	ImGui::TextDisabled("TargetのTransformは上書きしません。Camera行列だけを更新します。");
}



// ---- エディタ表示・保存/読込 ----

void ECS::cmp_TpsCamera::ExposeToEditor()
{
	DrawTpsCameraEditor("TPS Camera", false);
}

void ECS::cmp_TpsCamera::SaveData(Json& json) const
{
	SaveTpsData(json);
}

void ECS::cmp_TpsCamera::LoadData(const Json& json)
{
	LoadTpsData(json);
}

namespace HRGen_cmp_TpsCamera
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_TpsCamera);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 1001;
	static constexpr ECS::Editor::ComponentCategory kCategory =
		ECS::Editor::ComponentCategory::Camera;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<cmp_TpsCamera>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e))
		{
			w.Emplace<ECS::TransformComponent>(e);
		}
		if (!w.Has<cmp_TpsCamera>(e))
		{
			w.Emplace<cmp_TpsCamera>(e);
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<cmp_TpsCamera>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<cmp_TpsCamera>(e))
		{
			c->ExposeToEditor();
			c->DrawEditorPreviewControls(e, "cmp_TpsCamera");
		}
	}
}

void Register_cmp_TpsCamera(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_TpsCamera,
		HRGen_cmp_TpsCamera::kCategory,
		HRGen_cmp_TpsCamera::kOrder,
		&HRGen_cmp_TpsCamera::Has,
		&HRGen_cmp_TpsCamera::Add,
		&HRGen_cmp_TpsCamera::Remove,
		&HRGen_cmp_TpsCamera::Draw);

	HOTRELOAD_REGISTER_ECS_COMPONENT_FACTORY_AUTO(cmp_TpsCamera, HRGen_cmp_TpsCamera::kOrder, ownerId);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_TpsCamera::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_TpsCamera::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
