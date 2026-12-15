#pragma once

#include <algorithm>
#include <cstdint>
#include <cmath>
#include <memory>

#include <SimpleMath.h>

#include "Scr/Common/Camera/cmp_Camera.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"
#include "Framework/Physics/PhysicsTypes.h"

namespace ECS
{
struct cmp_TpsCamera : public cmp_Camera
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

	// 視点操作。
	float m_sensitivity = 1.0f;
	bool m_requireRightMouse = false;
	bool m_enableEnterLookToggle = false;
	bool m_enterLookActive = false;
	bool m_ignoreImGuiMouseCaptureWhenRightMouse = true;
	bool m_lockCursorInPlay = true;
	bool m_hideCursorWhileLocked = true;
	bool m_lockPitchToFixedAngle = false;
	float m_fixedPitchDeg = 18.0f;
	bool m_invertX = true;
	bool m_invertY = true;

	// TPSカメラ設定。
	float m_cameraDistance = 6.5f;
	float m_minCameraDistance = 0.75f;
	float m_maxCameraDistance = 30.0f;
	bool m_enableMouseWheelZoom = true;
	float m_zoomSpeed = 1.25f;
	float m_targetHeight = 1.45f;
	float m_cameraHeightOffset = 0.15f;
	float m_shoulderOffset = 0.45f;
	float m_lookAtSideOffset = 0.0f;
	// 注視点を視線前方へずらす。武器ADS時は武器ごとの値へ補間される。
	float m_lookAtForwardOffset = 0.0f;
	bool m_placeBehindTarget = true;
	float m_followLerp = 1.0f;
	float m_targetDeadZone = 0.003f;

	// カメラ衝突補正。
	// TPSではカメラ自体に幅があるため、中心Ray + Sphere相当Sweepを併用して建物の角へのめり込みを防ぐ。
	bool m_enableCollisionRay = true;
	bool m_enableCollisionSphereCast = true;
	float m_collisionRadius = 0.30f;
	float m_collisionSkin = 0.18f;
	float m_collisionProbeLift = 0.0f;
	bool m_collisionUseStatic = true;
	bool m_collisionUseDefault = true;
	// Event/interaction Trigger volumes are not camera walls.
	bool m_collisionUseTrigger = false;
	uint32_t m_collisionTypeMask =
		static_cast<uint32_t>(Physics::CollisionType::Default) |
		static_cast<uint32_t>(Physics::CollisionType::Ground) |
		static_cast<uint32_t>(Physics::CollisionType::Bump) |
		static_cast<uint32_t>(Physics::CollisionType::Sight) |
		static_cast<uint32_t>(Physics::CollisionType::Camera);
	// When an obstruction disappears, return to the requested distance gradually instead of
	// jumping several metres in one frame. Moving inward remains immediate for clipping safety.
	float m_collisionReleaseSpeed = 12.0f;
	// ONなら、カメラと注視点の間に物が挟まっただけ（カメラの位置そのものは空いている）の時は寄らない。
	// 挟まった物はシースルー（透かし）で見せる。柱や木の裏を通るたびにカメラが前後へ跳ぶのを防ぐ。
	// カメラの位置が壁・地面の中に入る時だけ寄る。OFF は従来どおり、最初に当たった物の手前へ寄る。
	bool m_collisionKeepDistanceBehindOccluders = false;
	// 寄る時・離れる時のなめらかさ（秒）。0 なら寄るのは即座、離れるのは m_collisionReleaseSpeed の等速（従来どおり）。
	float m_collisionPullInSmoothTime = 0.0f;
	float m_collisionReleaseSmoothTime = 0.0f;
	// 先読みの太さ（m）。カメラの幅より太い球で視線のまわりを見て、物が近づく段階から寄り始める。
	// 0（またはカメラの幅以下）なら先読みしない。視線を遮る物の手前へは、先読みが間に合わなくても必ず寄る。
	float m_collisionAnticipationRadius = 0.0f;
	// 回す先の先読み（秒）。カメラを回している速さから、この秒数だけ先の向きも調べて、そちらの物にも早めに寄る。
	// 先読みの太さが 0 の時は使わない。0 なら回す先は見ない。
	float m_collisionRotationLookAhead = 0.0f;

	// カメラの回転角度。単位はラジアン。
	float m_yaw = 0.0f;
	float m_pitch = DirectX::XMConvertToRadians(12.0f);
	float m_minPitchDeg = -65.0f;
	float m_maxPitchDeg = 70.0f;

	// 実行時状態。TargetのTransformを書き換えず、ここにカメラ行列を保持する。
	bool m_runtimeCameraValid = false;
	DirectX::SimpleMath::Matrix m_runtimeCameraWorld = DirectX::SimpleMath::Matrix::Identity;
	DirectX::SimpleMath::Vector3 m_runtimeCameraPosition = DirectX::SimpleMath::Vector3::Zero;
	DirectX::SimpleMath::Vector3 m_runtimeLookAt = DirectX::SimpleMath::Vector3::Zero;
	bool m_runtimeTargetAnchorValid = false;
	DirectX::SimpleMath::Vector3 m_runtimeTargetAnchor = DirectX::SimpleMath::Vector3::Zero;
	bool m_runtimeCollisionDistanceValid = false;
	float m_runtimeCollisionDistance = 0.0f;
	float m_runtimeCollisionDistanceVelocity = 0.0f; // 寄る・離れるをなめらかにするばねの速さ
	float m_runtimeRequestedCameraDistance = 0.0f;   // 物に寄っていない時の、注視点からカメラまでの距離
	bool  m_runtimeRotationRateValid = false;        // 回す速さの記録が使えるか
	float m_runtimePrevYaw = 0.0f;
	float m_runtimePrevPitch = 0.0f;
	float m_runtimeYawRate = 0.0f;                   // 回す速さ（ラジアン/秒、均した値）
	float m_runtimePitchRate = 0.0f;

	~cmp_TpsCamera() override = default;

	void DrawTpsCameraEditor(const char* title, bool playerCompatible);


	void ExposeToEditor() override;

	void SaveTpsData(Json& json) const
	{
		json["enabled"] = enabled;
		json["cameraPriority"] = cameraPriority;
		json["targetMode"] = m_targetMode;
		json["fixedTargetPosition"] = { m_fixedTargetPosition.x, m_fixedTargetPosition.y, m_fixedTargetPosition.z };
		json["sensitivity"] = m_sensitivity;
		json["requireRightMouse"] = m_requireRightMouse;
		json["enableEnterLookToggle"] = false;
		json["ignoreImGuiMouseCaptureWhenRightMouse"] = m_ignoreImGuiMouseCaptureWhenRightMouse;
		json["lockCursorInPlay"] = m_lockCursorInPlay;
		json["hideCursorWhileLocked"] = m_hideCursorWhileLocked;
		json["lockPitchToFixedAngle"] = m_lockPitchToFixedAngle;
		json["fixedPitchDeg"] = m_fixedPitchDeg;
		json["invertX"] = m_invertX;
		json["invertY"] = m_invertY;
		SaveProjectionData(json, "fov");
		json["cameraDistance"] = m_cameraDistance;
		json["minCameraDistance"] = m_minCameraDistance;
		json["maxCameraDistance"] = m_maxCameraDistance;
		json["enableMouseWheelZoom"] = m_enableMouseWheelZoom;
		json["zoomSpeed"] = m_zoomSpeed;
		json["targetHeight"] = m_targetHeight;
		json["cameraHeightOffset"] = m_cameraHeightOffset;
		json["shoulderOffset"] = m_shoulderOffset;
		json["lookAtSideOffset"] = m_lookAtSideOffset;
		json["lookAtForwardOffset"] = m_lookAtForwardOffset;
		json["placeBehindTarget"] = m_placeBehindTarget;
		json["followLerp"] = m_followLerp;
		json["targetDeadZone"] = m_targetDeadZone;
		json["enableCollisionRay"] = m_enableCollisionRay;
		json["enableCollisionSphereCast"] = m_enableCollisionSphereCast;
		json["collisionRadius"] = m_collisionRadius;
		json["collisionSkin"] = m_collisionSkin;
		json["collisionProbeLift"] = m_collisionProbeLift;
		json["collisionUseStatic"] = m_collisionUseStatic;
		json["collisionUseDefault"] = m_collisionUseDefault;
		json["collisionUseTrigger"] = m_collisionUseTrigger;
		json["collisionTypeMask"] = m_collisionTypeMask;
		json["collisionReleaseSpeed"] = m_collisionReleaseSpeed;
		json["collisionKeepDistanceBehindOccluders"] = m_collisionKeepDistanceBehindOccluders;
		json["collisionPullInSmoothTime"] = m_collisionPullInSmoothTime;
		json["collisionReleaseSmoothTime"] = m_collisionReleaseSmoothTime;
		json["collisionAnticipationRadius"] = m_collisionAnticipationRadius;
		json["collisionRotationLookAhead"] = m_collisionRotationLookAhead;
		json["yaw"] = m_yaw;
		json["pitch"] = m_pitch;
		json["minPitchDeg"] = m_minPitchDeg;
		json["maxPitchDeg"] = m_maxPitchDeg;
	}

	void SaveData(Json& json) const override;

	void LoadTpsData(const Json& json)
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
		m_enableEnterLookToggle = false;
		m_enterLookActive = false;
		m_ignoreImGuiMouseCaptureWhenRightMouse = json.value("ignoreImGuiMouseCaptureWhenRightMouse", m_ignoreImGuiMouseCaptureWhenRightMouse);
		m_lockCursorInPlay = json.value("lockCursorInPlay", true);
		m_hideCursorWhileLocked = json.value("hideCursorWhileLocked", m_hideCursorWhileLocked);
		m_lockPitchToFixedAngle = json.value("lockPitchToFixedAngle", m_lockPitchToFixedAngle);
		m_fixedPitchDeg = json.value("fixedPitchDeg", m_fixedPitchDeg);
		m_invertX = json.value("invertX", true);
		m_invertY = json.value("invertY", true);
		LoadProjectionData(json, "fov", "fovDeg");
		m_cameraDistance = json.value("cameraDistance", m_cameraDistance);
		m_minCameraDistance = json.value("minCameraDistance", m_minCameraDistance);
		m_maxCameraDistance = json.value("maxCameraDistance", m_maxCameraDistance);
		m_enableMouseWheelZoom = json.value("enableMouseWheelZoom", m_enableMouseWheelZoom);
		m_zoomSpeed = json.value("zoomSpeed", m_zoomSpeed);
		m_targetHeight = json.value("targetHeight", json.value("cameraHeight", m_targetHeight));
		m_cameraHeightOffset = json.value("cameraHeightOffset", m_cameraHeightOffset);
		m_shoulderOffset = json.value("shoulderOffset", m_shoulderOffset);
		m_lookAtSideOffset = json.value("lookAtSideOffset", m_lookAtSideOffset);
		m_lookAtForwardOffset = json.value("lookAtForwardOffset", m_lookAtForwardOffset);
		m_placeBehindTarget = json.value("placeBehindTarget", m_placeBehindTarget);
		m_followLerp = json.value("followLerp", m_followLerp);
		m_targetDeadZone = json.value("targetDeadZone", m_targetDeadZone);
		m_enableCollisionRay = json.value("enableCollisionRay", m_enableCollisionRay);
		m_enableCollisionSphereCast = json.value("enableCollisionSphereCast", m_enableCollisionSphereCast);
		m_collisionRadius = json.value("collisionRadius", m_collisionRadius);
		m_collisionSkin = json.value("collisionSkin", m_collisionSkin);
		m_collisionProbeLift = json.value("collisionProbeLift", m_collisionProbeLift);
		m_collisionUseStatic = json.value("collisionUseStatic", m_collisionUseStatic);
		m_collisionUseDefault = json.value("collisionUseDefault", m_collisionUseDefault);
		m_collisionUseTrigger = json.value("collisionUseTrigger", false);
		m_collisionTypeMask = json.value("collisionTypeMask", m_collisionTypeMask);
		m_collisionReleaseSpeed = json.value("collisionReleaseSpeed", m_collisionReleaseSpeed);
		if (!std::isfinite(m_collisionReleaseSpeed)) m_collisionReleaseSpeed = 12.0f;
		m_collisionReleaseSpeed = std::clamp(m_collisionReleaseSpeed, 1.0f, 100.0f);
		m_collisionKeepDistanceBehindOccluders = json.value("collisionKeepDistanceBehindOccluders", m_collisionKeepDistanceBehindOccluders);
		m_collisionPullInSmoothTime = json.value("collisionPullInSmoothTime", m_collisionPullInSmoothTime);
		m_collisionReleaseSmoothTime = json.value("collisionReleaseSmoothTime", m_collisionReleaseSmoothTime);
		if (!std::isfinite(m_collisionPullInSmoothTime)) m_collisionPullInSmoothTime = 0.0f;
		if (!std::isfinite(m_collisionReleaseSmoothTime)) m_collisionReleaseSmoothTime = 0.0f;
		m_collisionPullInSmoothTime = std::clamp(m_collisionPullInSmoothTime, 0.0f, 1.0f);
		m_collisionReleaseSmoothTime = std::clamp(m_collisionReleaseSmoothTime, 0.0f, 3.0f);
		m_collisionAnticipationRadius = json.value("collisionAnticipationRadius", m_collisionAnticipationRadius);
		if (!std::isfinite(m_collisionAnticipationRadius)) m_collisionAnticipationRadius = 0.0f;
		m_collisionAnticipationRadius = std::clamp(m_collisionAnticipationRadius, 0.0f, 2.0f);
		m_collisionRotationLookAhead = json.value("collisionRotationLookAhead", m_collisionRotationLookAhead);
		if (!std::isfinite(m_collisionRotationLookAhead)) m_collisionRotationLookAhead = 0.0f;
		m_collisionRotationLookAhead = std::clamp(m_collisionRotationLookAhead, 0.0f, 1.0f);
		const uint32_t legacyBumpOnly = static_cast<uint32_t>(Physics::CollisionType::Bump);
		const uint32_t legacyBumpCamera = legacyBumpOnly | static_cast<uint32_t>(Physics::CollisionType::Camera);
		if (m_collisionTypeMask == 0u || m_collisionTypeMask == legacyBumpOnly || m_collisionTypeMask == legacyBumpCamera)
		{
			m_collisionTypeMask =
				static_cast<uint32_t>(Physics::CollisionType::Default) |
				static_cast<uint32_t>(Physics::CollisionType::Ground) |
				static_cast<uint32_t>(Physics::CollisionType::Bump) |
				static_cast<uint32_t>(Physics::CollisionType::Sight) |
				static_cast<uint32_t>(Physics::CollisionType::Camera);
		}
		m_yaw = json.value("yaw", m_yaw);
		m_pitch = json.value("pitch", m_pitch);
		m_minPitchDeg = json.value("minPitchDeg", m_minPitchDeg);
		m_maxPitchDeg = json.value("maxPitchDeg", m_maxPitchDeg);

		m_runtimeCameraValid = false;
		m_runtimeCameraWorld = DirectX::SimpleMath::Matrix::Identity;
		m_runtimeCameraPosition = DirectX::SimpleMath::Vector3::Zero;
		m_runtimeLookAt = DirectX::SimpleMath::Vector3::Zero;
		m_runtimeTargetAnchorValid = false;
		m_runtimeTargetAnchor = DirectX::SimpleMath::Vector3::Zero;
		m_runtimeCollisionDistanceValid = false;
		m_runtimeCollisionDistance = 0.0f;
	}

	void LoadData(const Json& json) override;
};
} // namespace ECS

// 旧コード向けの型名。保存データ・HotReload登録キーは変更しません。
using cmp_TpsCamera = ECS::cmp_TpsCamera;

void Register_cmp_TpsCamera(HotReload::HostContext& host, HotReload::SceneContext& scene);
