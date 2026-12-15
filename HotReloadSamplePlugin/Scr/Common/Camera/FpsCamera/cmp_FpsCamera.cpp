#include "Pch.h"
#include "cmp_FpsCamera.h"

#include "Framework/ECS/Components/Move/TransformComponent.h"


// ---- エディタ表示・保存/読込 ----

void ECS::cmp_FpsCamera::ExposeToEditor()
{
	ImGui::TextDisabled("FPSカメラ");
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
	ImGui::TextDisabled("Self TransformならこのEntityのTransform位置を目の基準にするため、Playerなしで動きます。");
	if (m_targetMode == Target_FixedWorldPosition)
	{
		float fixedPos[3] = { m_fixedTargetPosition.x, m_fixedTargetPosition.y, m_fixedTargetPosition.z };
		if (ImGui::DragFloat3("固定対象位置###Fixed Target Position", fixedPos, 0.05f))
		{
			m_fixedTargetPosition = DirectX::SimpleMath::Vector3(fixedPos[0], fixedPos[1], fixedPos[2]);
			m_runtimeTargetAnchorValid = false;
		}
	}

	ImGui::SeparatorText("FPS カメラ");
	ImGui::SliderFloat("感度###Sensitivity", &m_sensitivity, 0.05f, 10.0f, "%.2f");
	ImGui::Checkbox("右マウスボタンのドラッグが必要###Require Right Mouse Drag", &m_requireRightMouse);
	ImGui::Checkbox("Play中はカーソルを固定###Lock Cursor In Play", &m_lockCursorInPlay);
	ImGui::Checkbox("Cursor While Lockedを非表示###Hide Cursor While Locked", &m_hideCursorWhileLocked);
	ImGui::Checkbox("右クリック中はImGuiの入力捕捉を無視###Ignore ImGui Capture While Right Mouse", &m_ignoreImGuiMouseCaptureWhenRightMouse);
	ImGui::TextDisabled("Play中はカメラ側でカーソルを中央固定し、Raw Inputで無限回転できます。");
	ImGui::Checkbox("X軸を反転###Invert X", &m_invertX);
	ImGui::Checkbox("Y軸を反転###Invert Y", &m_invertY);
	ImGui::SliderFloat("視点の高さ###Eye Height", &m_eyeHeight, -2.0f, 5.0f, "%.2f");
	float eyeOffset[3] = { m_eyeLocalOffset.x, m_eyeLocalOffset.y, m_eyeLocalOffset.z };
	if (ImGui::DragFloat3("視点のローカルオフセット###Eye Local Offset", eyeOffset, 0.02f))
	{
		m_eyeLocalOffset = DirectX::SimpleMath::Vector3(eyeOffset[0], eyeOffset[1], eyeOffset[2]);
	}
	ImGui::Checkbox("Target Yaw As Initial Yawを使用###Use Target Yaw As Initial Yaw", &m_useTargetYawAsInitialYaw);
	ImGui::SliderAngle("ヨー角###Yaw", &m_yaw, -180.0f, 180.0f);
	ImGui::SliderAngle("ピッチ角###Pitch", &m_pitch, m_minPitchDeg, m_maxPitchDeg);
	ImGui::SliderFloat("最小 Pitch 度###Min Pitch Deg", &m_minPitchDeg, -89.0f, 0.0f, "%.1f");
	ImGui::SliderFloat("最大 Pitch 度###Max Pitch Deg", &m_maxPitchDeg, 0.0f, 89.0f, "%.1f");

	ImGui::SeparatorText("カメラ衝突");
	ImGui::Checkbox("Collision Rayを有効化###Enable Collision Ray", &m_enableCollisionRay);
	m_enableCollisionSphereCast = false;
	ImGui::SliderFloat("衝突半径###Collision Radius", &m_collisionRadius, 0.03f, 1.50f, "%.2f");
	ImGui::SliderFloat("衝突の余白###Collision Skin", &m_collisionSkin, 0.00f, 0.50f, "%.2f");
	ImGui::SliderFloat("前方探索距離###Forward Probe Distance", &m_forwardProbeDistance, 0.05f, 2.00f, "%.2f");
	ImGui::SliderFloat("後方の補正上限###Backward Resolve Limit", &m_backwardResolveLimit, 0.05f, 2.00f, "%.2f");
	ImGui::Checkbox("静的物体に当たる###Hit Static", &m_collisionUseStatic);
	ImGui::Checkbox("既定物体に当たる###Hit Default", &m_collisionUseDefault);
	ImGui::Checkbox("トリガーに当たる###Hit Trigger", &m_collisionUseTrigger);
	if (ImGui::SmallButton("カメラ衝突判定：接触のみ###Camera Hit: Bump Only"))
	{
		m_collisionTypeMask = static_cast<uint32_t>(Physics::CollisionType::Bump);
	}
	ImGui::SameLine();
	if (ImGui::SmallButton("衝突 + カメラ###Bump + Camera"))
	{
		m_collisionTypeMask = static_cast<uint32_t>(Physics::CollisionType::Bump) |
			static_cast<uint32_t>(Physics::CollisionType::Camera);
	}
	if (ImGui::SmallButton("カメラヒット: すべて###Camera Hit: All"))
	{
		m_collisionTypeMask = static_cast<uint32_t>(Physics::CollisionType::All);
	}
	ImGui::InputScalar("衝突タイプマスク###Collision Type Mask", ImGuiDataType_U32, &m_collisionTypeMask, nullptr, nullptr, "%08X", ImGuiInputTextFlags_CharsHexadecimal);
	ImGui::TextDisabled("軽量化のため前方Rayのみで補正します。Sphere/CapsuleCastは使いません。");

	ImGui::SeparatorText("投影");
	DrawProjectionEditor("FOV");

	ImGui::SeparatorText("実行時");
	ImGui::Text("カメラ有効: %s", m_runtimeCameraValid ? "true" : "false");
	ImGui::Text("カメラ位置: %.2f / %.2f / %.2f", m_runtimeCameraPosition.x, m_runtimeCameraPosition.y, m_runtimeCameraPosition.z);
	ImGui::Text("前方向: %.2f / %.2f / %.2f", m_runtimeForward.x, m_runtimeForward.y, m_runtimeForward.z);
}

void ECS::cmp_FpsCamera::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["cameraPriority"] = cameraPriority;
	json["targetMode"] = m_targetMode;
	json["fixedTargetPosition"] = { m_fixedTargetPosition.x, m_fixedTargetPosition.y, m_fixedTargetPosition.z };
	json["sensitivity"] = m_sensitivity;
	json["requireRightMouse"] = m_requireRightMouse;
	json["ignoreImGuiMouseCaptureWhenRightMouse"] = m_ignoreImGuiMouseCaptureWhenRightMouse;
	json["lockCursorInPlay"] = m_lockCursorInPlay;
	json["hideCursorWhileLocked"] = m_hideCursorWhileLocked;
	json["invertX"] = m_invertX;
	json["invertY"] = m_invertY;
	json["eyeHeight"] = m_eyeHeight;
	json["eyeLocalOffset"] = { m_eyeLocalOffset.x, m_eyeLocalOffset.y, m_eyeLocalOffset.z };
	json["useTargetYawAsInitialYaw"] = m_useTargetYawAsInitialYaw;
	json["enableCollisionRay"] = m_enableCollisionRay;
	json["enableCollisionSphereCast"] = false;
	json["collisionRadius"] = m_collisionRadius;
	json["collisionSkin"] = m_collisionSkin;
	json["forwardProbeDistance"] = m_forwardProbeDistance;
	json["backwardResolveLimit"] = m_backwardResolveLimit;
	json["collisionUseStatic"] = m_collisionUseStatic;
	json["collisionUseDefault"] = m_collisionUseDefault;
	json["collisionUseTrigger"] = m_collisionUseTrigger;
	json["collisionTypeMask"] = m_collisionTypeMask;
	json["yaw"] = m_yaw;
	json["pitch"] = m_pitch;
	json["minPitchDeg"] = m_minPitchDeg;
	json["maxPitchDeg"] = m_maxPitchDeg;
	SaveProjectionData(json, "fov");
}

void ECS::cmp_FpsCamera::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	cameraPriority = json.value("cameraPriority", cameraPriority);
	m_targetMode = json.value("targetMode", m_targetMode);
	m_targetMode = std::clamp(m_targetMode, 0, 2);
	if (json.contains("fixedTargetPosition") && json["fixedTargetPosition"].is_array())
	{
		const auto& a = json["fixedTargetPosition"];
		if (a.size() >= 3)
		{
			m_fixedTargetPosition = DirectX::SimpleMath::Vector3(a[0].get<float>(), a[1].get<float>(), a[2].get<float>());
		}
	}
	m_sensitivity = json.value("sensitivity", m_sensitivity);
	m_requireRightMouse = json.value("requireRightMouse", m_requireRightMouse);
	m_ignoreImGuiMouseCaptureWhenRightMouse = json.value("ignoreImGuiMouseCaptureWhenRightMouse", m_ignoreImGuiMouseCaptureWhenRightMouse);
	m_lockCursorInPlay = json.value("lockCursorInPlay", true);
	m_hideCursorWhileLocked = json.value("hideCursorWhileLocked", m_hideCursorWhileLocked);
	m_invertX = json.value("invertX", true);
	m_invertY = json.value("invertY", true);
	m_eyeHeight = json.value("eyeHeight", m_eyeHeight);
	if (json.contains("eyeLocalOffset") && json["eyeLocalOffset"].is_array())
	{
		const auto& a = json["eyeLocalOffset"];
		if (a.size() >= 3)
		{
			m_eyeLocalOffset = DirectX::SimpleMath::Vector3(a[0].get<float>(), a[1].get<float>(), a[2].get<float>());
		}
	}
	m_useTargetYawAsInitialYaw = json.value("useTargetYawAsInitialYaw", m_useTargetYawAsInitialYaw);
	m_enableCollisionRay = json.value("enableCollisionRay", m_enableCollisionRay);
	// 旧JSON互換キーは読むが、現在は重さとデバッグ球を避けるため使わない。
	m_enableCollisionSphereCast = false;
	m_collisionRadius = json.value("collisionRadius", m_collisionRadius);
	m_collisionSkin = json.value("collisionSkin", m_collisionSkin);
	m_forwardProbeDistance = json.value("forwardProbeDistance", m_forwardProbeDistance);
	m_backwardResolveLimit = json.value("backwardResolveLimit", m_backwardResolveLimit);
	m_collisionUseStatic = json.value("collisionUseStatic", m_collisionUseStatic);
	m_collisionUseDefault = json.value("collisionUseDefault", m_collisionUseDefault);
	m_collisionUseTrigger = json.value("collisionUseTrigger", true);
	m_collisionTypeMask = json.value("collisionTypeMask", m_collisionTypeMask);
	if (m_collisionTypeMask == 0u)
	{
		m_collisionTypeMask = static_cast<uint32_t>(Physics::CollisionType::Bump) |
			static_cast<uint32_t>(Physics::CollisionType::Camera);
	}
	m_yaw = json.value("yaw", m_yaw);
	m_pitch = json.value("pitch", m_pitch);
	m_minPitchDeg = json.value("minPitchDeg", m_minPitchDeg);
	m_maxPitchDeg = json.value("maxPitchDeg", m_maxPitchDeg);
	LoadProjectionData(json, "fov", "fovDeg");

	m_runtimeCameraValid = false;
	m_runtimeCameraWorld = DirectX::SimpleMath::Matrix::Identity;
	m_runtimeCameraPosition = DirectX::SimpleMath::Vector3::Zero;
	m_runtimeForward = DirectX::SimpleMath::Vector3::Forward;
	m_runtimeTargetAnchorValid = false;
	m_runtimeTargetAnchor = DirectX::SimpleMath::Vector3::Zero;
}

namespace HRGen_cmp_FpsCamera
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_FpsCamera);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 1002;
	static constexpr ECS::Editor::ComponentCategory kCategory =
		ECS::Editor::ComponentCategory::Camera;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<cmp_FpsCamera>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e))
		{
			w.Emplace<ECS::TransformComponent>(e);
		}
		if (!w.Has<cmp_FpsCamera>(e))
		{
			w.Emplace<cmp_FpsCamera>(e);
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<cmp_FpsCamera>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<cmp_FpsCamera>(e))
		{
			c->ExposeToEditor();
			c->DrawEditorPreviewControls(e, "cmp_FpsCamera");
		}
	}
}

void Register_cmp_FpsCamera(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_FpsCamera,
		HRGen_cmp_FpsCamera::kCategory,
		HRGen_cmp_FpsCamera::kOrder,
		&HRGen_cmp_FpsCamera::Has,
		&HRGen_cmp_FpsCamera::Add,
		&HRGen_cmp_FpsCamera::Remove,
		&HRGen_cmp_FpsCamera::Draw);

	HOTRELOAD_REGISTER_ECS_COMPONENT_FACTORY_AUTO(cmp_FpsCamera, HRGen_cmp_FpsCamera::kOrder, ownerId);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_FpsCamera::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_FpsCamera::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
