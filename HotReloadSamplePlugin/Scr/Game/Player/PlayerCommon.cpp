#include "Pch.h"
#include "Scr/Game/Player/PlayerCommon.h"
#include "Scr/Game/Player/PlayerSignals.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Framework/Debug/CpuScopeProfiler.h"
#include "Framework/Runtime/RuntimeShadowQuery.h"
#include "Framework/Runtime/RuntimeGroundIndicators.h"
#include <imgui_internal.h>
#include <imgui_stdlib.h>
#include "Scr/Game/Player/cmp_Player.h"
#include "Scr/Game/TimeControl/cmp_TimeController.h"
#include "Scr/Common/Move/cmp_ModelNodeFollower.h"
#include "Scr/Common/Move/EntityTransformUtility.h"
#include "Scr/Common/Move/sys_ModelNodeFollower.h"
#include "Scr/Game/LightZone/cmp_GameLightEmitter.h"
#include "Scr/Game/LightZone/cmp_ShadowZone.h"
#include "Scr/Game/LightZone/ShadowJudgeUtility.h"
#include "Scr/Game/Player/cmp_PlayerCamera.h"
#include "Scr/Game/Stage/cmp_StageViewCamera.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Render/cmp_SphereMorphEffect.h"
#include "Scr/Common/Physics/sys_PhysicsCollider.h"
#include "Scr/Common/Physics/cmp_Collider.h"
#include "Scr/Common/Physics/cmp_ModelBatchCollider.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Scr/Game/Presentation/GameSe.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Scr/Game/Player/PlayerActionState.h"
#include "Scr/Game/Player/Movement/PlayerCharacterController.h"
#include "Scr/Game/Player/Lighting/PlayerLightingZone.h"
#include "Scr/Game/Player/Editor/PlayerNodeFunctions.h"

using namespace PlayerSignals;

namespace PlayerRuntime
{
	namespace
	{
	constexpr float kDefaultGroundSnapDistance = 0.16f;
	constexpr float kLegacyStickyGroundSnapDistance = 0.42f;
	constexpr float kLegacySnapDistanceEpsilon = 0.01f;
	constexpr float kLowHorizontalHitPadding = 0.10f;
	constexpr float kGroundedPenetrationTolerance = 0.05f;
	constexpr float kHorizontalMoveMinRemainingSq = 1.0e-6f;
	}

	MathVector3 MakeVector3(const DirectX::XMFLOAT3& value)
	{
		return MathVector3(value.x, value.y, value.z);
	}
	DirectX::XMFLOAT3 MakeFloat3(const MathVector3& value)
	{
		return DirectX::XMFLOAT3(value.x, value.y, value.z);
	}
	namespace
	{

	float ClampFinite(float value, float fallback, float minValue, float maxValue)
	{
		if (!std::isfinite(value)) return fallback;
		return std::clamp(value, minValue, maxValue);
	}
	}

	void SanitizeCharacterController(cmp_Player& player)
	{
		player.m_moveSpeed = ClampFinite(player.m_moveSpeed, 5.0f, 0.0f, 100.0f);
		player.m_jumpPower = ClampFinite(player.m_jumpPower, 10.0f, 0.0f, 120.0f);
		// Legacy profile fields are kept only for Scene/Data compatibility. The runtime jump
		// integrator below deliberately ignores them and always uses constant gravity.
		player.m_jumpRiseGravityScale = 1.0f;
		player.m_jumpApexGravityScale = 1.0f;
		player.m_jumpFallGravityScale = 1.0f;
		player.m_jumpApexVelocityRange = 0.0f;
		player.m_capsuleRadius = ClampFinite(player.m_capsuleRadius, 0.35f, kMinCapsuleRadius, 5.0f);
		player.m_capsuleHeight = ClampFinite(player.m_capsuleHeight, 1.10f, kMinCapsuleHeight, 10.0f);
		player.m_capsuleSkinWidth = ClampFinite(player.m_capsuleSkinWidth, 0.035f, 0.0f, player.m_capsuleRadius * 0.75f);
		if (player.m_nodeCollisionGroup == 0) player.m_nodeCollisionGroup = static_cast<uint16_t>(Physics::CollisionGroup::Trigger);
		if (player.m_nodeCollisionMask == 0) player.m_nodeCollisionMask = static_cast<uint16_t>(Physics::CollisionGroup::All);
		if (player.m_nodeCollisionTypeMask == 0u) player.m_nodeCollisionTypeMask = static_cast<uint32_t>(Physics::CollisionType::Player);
		player.m_stepHeight = ClampFinite(player.m_stepHeight, 0.32f, 0.0f, 2.0f);
		if (std::fabs(player.m_groundSnapDistance - kLegacyStickyGroundSnapDistance) <= kLegacySnapDistanceEpsilon)
		{
			// 旧デフォルトの 0.42 は崖・着地で吸い付きが強すぎるため、新しい自然な値へ移行する。
			player.m_groundSnapDistance = kDefaultGroundSnapDistance;
		}
		player.m_groundSnapDistance = ClampFinite(player.m_groundSnapDistance, kDefaultGroundSnapDistance, 0.0f, 3.0f);
		player.m_groundRayUpOffset = ClampFinite(player.m_groundRayUpOffset, 0.18f, 0.0f, 2.0f);
		player.m_initialGroundSearchDistance = ClampFinite(player.m_initialGroundSearchDistance, 4.0f, 0.0f, 100.0f);
		player.m_groundRuntimeCheckIntervalSeconds = ClampFinite(player.m_groundRuntimeCheckIntervalSeconds, 0.10f, 0.02f, 5.0f);
		player.m_groundSnapStableEpsilon = ClampFinite(player.m_groundSnapStableEpsilon, 0.004f, 0.0f, 0.10f);
		player.m_maxSlopeAngleDeg = ClampFinite(player.m_maxSlopeAngleDeg, 45.0f, 0.0f, 89.0f);
		player.m_gravity = ClampFinite(player.m_gravity, -24.0f, -200.0f, 0.0f);
		// -35 m/s was the old hard gameplay terminal speed. It is too low for a long fall and
		// creates a clearly constant per-frame drop after ~1.5 seconds. Migrate that exact legacy
		// value to an emergency-only ceiling; ordinary jump/fall remains under constant gravity.
		if (std::fabs(player.m_terminalFallSpeed + 35.0f) <= 0.01f)
		{
			player.m_terminalFallSpeed = -80.0f;
		}
		player.m_terminalFallSpeed = ClampFinite(player.m_terminalFallSpeed, -80.0f, -300.0f, -0.1f);
		player.m_jumpFallSpeedLimit = player.m_terminalFallSpeed;
		player.m_airControl = ClampFinite(player.m_airControl, 0.45f, 0.0f, 1.0f);
		player.m_rotateToMoveDirectionSpeedDeg = ClampFinite(player.m_rotateToMoveDirectionSpeedDeg, 540.0f, 0.0f, 3600.0f);
		player.m_rotateToMoveDirectionSnapAngleDeg = ClampFinite(player.m_rotateToMoveDirectionSnapAngleDeg, 0.5f, 0.0f, 45.0f);
		player.m_modelForwardYawOffsetDeg = ClampFinite(player.m_modelForwardYawOffsetDeg, 0.0f, -180.0f, 180.0f);
		const uint16_t legacyCharacterMask =
			static_cast<uint16_t>(Physics::CollisionGroup::Default) |
			static_cast<uint16_t>(Physics::CollisionGroup::Static);
		if (player.m_characterCollisionMask == 0 || player.m_characterCollisionMask == legacyCharacterMask)
		{
			// 旧保存データではTriggerがOFFだったため、「当たり判定だけ」のColliderを壁として拾えなかった。
			player.m_characterCollisionMask = kDefaultCharacterCollisionMask;
		}

		if (player.m_characterBlockTypeMask == 0u || player.m_characterBlockTypeMask == static_cast<uint32_t>(Physics::CollisionType::All))
		{
			// Event/Sensor/Playerを壁押し出し対象にすると、ノード用Triggerやステージポイントで
			// 入力なしでもPlayerが押し出されるため、移動用は物理壁だけへ戻す。
			player.m_characterBlockTypeMask = kDefaultCharacterBlockTypeMask;
		}

		if (player.m_groundTypeMask == 0u)
		{
			// 0 のままだと床を一切拾えないため、通常の床タグへ戻す。
			player.m_groundTypeMask = kDefaultGroundTypeMask;
		}
	}
}
