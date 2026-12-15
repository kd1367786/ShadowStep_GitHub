#pragma once

#include <algorithm>
#include <cstdint>
#include <memory>

#include <SimpleMath.h>
#include <imgui.h>

#include "Scr/Common/Camera/cmp_Camera.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"
#include "Framework/Physics/PhysicsTypes.h"

namespace ECS
{
struct cmp_FpsCamera : public cmp_Camera
{
	enum TargetMode : int
	{
		Target_SelfTransform = 0,
		// ゲーム側が登録した既定の追従対象（CameraExtension::RegisterDefaultFollowTargetResolver）。無ければ自分のTransform。
		Target_DefaultFollowTargetThenSelf = 1,
		Target_FirstPlayerThenSelf = Target_DefaultFollowTargetThenSelf, // 旧名（保存値は同じ1）
		Target_FixedWorldPosition = 2,
	};

	int m_targetMode = Target_SelfTransform;
	DirectX::SimpleMath::Vector3 m_fixedTargetPosition = DirectX::SimpleMath::Vector3::Zero;

	float m_sensitivity = 1.0f;
	bool m_requireRightMouse = false;
	bool m_ignoreImGuiMouseCaptureWhenRightMouse = true;
	bool m_lockCursorInPlay = true;
	bool m_hideCursorWhileLocked = true;
	bool m_invertX = true;
	bool m_invertY = true;

	// FPS視点の基準。
	float m_eyeHeight = 1.55f;
	DirectX::SimpleMath::Vector3 m_eyeLocalOffset = DirectX::SimpleMath::Vector3::Zero;
	bool m_useTargetYawAsInitialYaw = false;

	// 壁やモデルにNearClipが入るのを抑える補正。
	bool m_enableCollisionRay = true;
	// 旧JSON互換用。現在は軽量化のためRayのみを使う。
	bool m_enableCollisionSphereCast = false;
	float m_collisionRadius = 0.22f;
	float m_collisionSkin = 0.10f;
	float m_forwardProbeDistance = 0.45f;
	float m_backwardResolveLimit = 0.55f;
	bool m_collisionUseStatic = true;
	bool m_collisionUseDefault = true;
	bool m_collisionUseTrigger = true;
	uint32_t m_collisionTypeMask =
		static_cast<uint32_t>(Physics::CollisionType::Bump) |
		static_cast<uint32_t>(Physics::CollisionType::Camera);

	float m_yaw = 0.0f;
	float m_pitch = 0.0f;
	float m_minPitchDeg = -85.0f;
	float m_maxPitchDeg = 85.0f;

	bool m_runtimeCameraValid = false;
	DirectX::SimpleMath::Matrix m_runtimeCameraWorld = DirectX::SimpleMath::Matrix::Identity;
	DirectX::SimpleMath::Vector3 m_runtimeCameraPosition = DirectX::SimpleMath::Vector3::Zero;
	DirectX::SimpleMath::Vector3 m_runtimeForward = DirectX::SimpleMath::Vector3::Forward;
	bool m_runtimeTargetAnchorValid = false;
	DirectX::SimpleMath::Vector3 m_runtimeTargetAnchor = DirectX::SimpleMath::Vector3::Zero;

	~cmp_FpsCamera() override = default;

	void ExposeToEditor() override;

	void SaveData(Json& json) const override;

	void LoadData(const Json& json) override;
};
} // namespace ECS

// 旧コード向けの型名。保存データ・HotReload登録キーは変更しません。
using cmp_FpsCamera = ECS::cmp_FpsCamera;

void Register_cmp_FpsCamera(HotReload::HostContext& host, HotReload::SceneContext& scene);
