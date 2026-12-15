#include "Pch.h"
#include "Scr/Game/Player/Movement/PlayerCharacterController.h"
#include "Scr/Common/Node/cmp_NodeGraph.h"
#include "Scr/Game/Player/Movement/PlayerFloatMotion.h"
#include "Scr/Game/Player/PlayerSignals.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Scr/Game/Shared/GameSharedState.h"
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
#include "Scr/Game/Player/PlayerCommon.h"
#include "Scr/Game/Player/PlayerActionState.h"
#include "Scr/Game/Player/Lighting/PlayerLightingZone.h"
#include "Scr/Game/Player/Editor/PlayerNodeFunctions.h"

using namespace PlayerSignals;

namespace PlayerRuntime
{
	namespace
	{
	float GetCapsuleCenterOffsetY(const cmp_Player& player)
	{
		return player.m_capsuleRadius + player.m_capsuleHeight * 0.5f;
	}

	float GetFootY(const cmp_Player& player, const MathVector3& transformPosition)
	{
		return player.m_useFootPositionAsOrigin
			? transformPosition.y
			: transformPosition.y - GetCapsuleCenterOffsetY(player);
	}

	void SetFootY(const cmp_Player& player, MathVector3& transformPosition, float footY)
	{
		transformPosition.y = player.m_useFootPositionAsOrigin
			? footY
			: footY + GetCapsuleCenterOffsetY(player);
	}

	void InvalidateStableGround(cmp_Player& player)
	{
		player.m_stableGroundYValid = false;
	}

	float ResolveStableGroundY(cmp_Player& player, float measuredGroundY)
	{
		if (!std::isfinite(measuredGroundY))
		{
			return measuredGroundY;
		}

		if (!player.m_stabilizeGroundSnap)
		{
			player.m_stableGroundY = measuredGroundY;
			player.m_stableGroundYValid = true;
			return measuredGroundY;
		}

		const float epsilon = (std::max)(0.0f, player.m_groundSnapStableEpsilon);
		if (player.m_stableGroundYValid && std::fabs(measuredGroundY - player.m_stableGroundY) <= epsilon)
		{
			return player.m_stableGroundY;
		}

		player.m_stableGroundY = measuredGroundY;
		player.m_stableGroundYValid = true;
		return measuredGroundY;
	}

	void SnapFootToGround(cmp_Player& player, MathVector3& transformPosition, float measuredGroundY)
	{
		SetFootY(player, transformPosition, ResolveStableGroundY(player, measuredGroundY));
	}
	}

	MathVector3 GetCapsuleCenter(const cmp_Player& player, const MathVector3& transformPosition)
	{
		if (player.m_useFootPositionAsOrigin)
		{
			return transformPosition + MathVector3(0.0f, GetCapsuleCenterOffsetY(player), 0.0f);
		}
		return transformPosition;
	}
	namespace
	{

	Physics::CollisionGroup ResolveCharacterMask(const cmp_Player& player)
	{
		const uint16_t mask = (player.m_characterCollisionMask != 0)
			? player.m_characterCollisionMask
			: kDefaultCharacterCollisionMask;
		return static_cast<Physics::CollisionGroup>(mask);
	}

	Physics::CollisionGroup ResolveGroundCollisionMask(const cmp_Player& player)
	{
		// Ground queries must never treat Trigger volumes as floor. Many gameplay/event triggers use
		// CollisionType::All for broad compatibility; if Trigger stays in the group mask, those boxes
		// also match the Ground type bit and can make the character snap/land on an invisible volume.
		constexpr uint16_t physicalGroundGroups =
			static_cast<uint16_t>(Physics::CollisionGroup::Default) |
			static_cast<uint16_t>(Physics::CollisionGroup::Static);
		const uint16_t configured = (player.m_characterCollisionMask != 0)
			? player.m_characterCollisionMask
			: kDefaultCharacterCollisionMask;
		const uint16_t filtered = configured & physicalGroundGroups;
		return static_cast<Physics::CollisionGroup>(filtered != 0 ? filtered : physicalGroundGroups);
	}

	uint32_t ResolveCharacterBlockTypeMask(const cmp_Player& player)
	{
		const uint32_t mask = (player.m_characterBlockTypeMask != 0u)
			? player.m_characterBlockTypeMask
			: kDefaultCharacterBlockTypeMask;

		// 移動/押し出しは物理的な壁・床だけに限定する。
		// Damage/Sight/Event/Sensor/Player系まで含めると、ノード用Triggerやステージポイントで
		// 入力なしでもPlayerが押し出される。
		const uint32_t allowed =
			static_cast<uint32_t>(Physics::CollisionType::Default) |
			static_cast<uint32_t>(Physics::CollisionType::Ground) |
			static_cast<uint32_t>(Physics::CollisionType::Bump);

		const uint32_t filtered = mask & allowed;
		return (filtered != 0u) ? filtered : kDefaultCharacterBlockTypeMask;
	}

	uint32_t ResolveGroundTypeMask(const cmp_Player& player)
	{
		return (player.m_groundTypeMask != 0u) ? player.m_groundTypeMask : kDefaultGroundTypeMask;
	}

	bool TypeMaskOverlaps(uint32_t value, uint32_t mask)
	{
		return mask == 0u || (value & mask) != 0u;
	}

	bool GroupMaskOverlaps(Physics::CollisionGroup value, uint16_t mask)
	{
		return (static_cast<uint16_t>(value) & mask) != 0u;
	}

	bool ScanGroundRuntimeReady(ECS::World& world, const cmp_Player& player)
	{
		if (!player.m_waitForGroundColliderRuntime)
		{
			return true;
		}

		const uint16_t physicalGroundGroups =
			static_cast<uint16_t>(Physics::CollisionGroup::Default) |
			static_cast<uint16_t>(Physics::CollisionGroup::Static);
		const uint16_t configuredMask = player.m_characterCollisionMask != 0
			? player.m_characterCollisionMask
			: kDefaultCharacterCollisionMask;
		const uint16_t collisionMask = (configuredMask & physicalGroundGroups) != 0
			? (configuredMask & physicalGroundGroups)
			: physicalGroundGroups;
		const uint32_t groundTypeMask = ResolveGroundTypeMask(player);
		bool hasCandidate = false;
		bool hasPendingCandidate = false;

		// Ground readiness is an ALL-candidates condition. The old ANY-ready test could be
		// satisfied by a small collider while the local Terrain/ModelBatch was still building.
		world.View<ECS::cmp_Collider>(
			[&](ECS::Entity, ECS::cmp_Collider& collider)
				{
					if (!collider.enabled) return;
					if (!GroupMaskOverlaps(collider.group, collisionMask)) return;
					if (!TypeMaskOverlaps(collider.typeMask, groundTypeMask)) return;

					hasCandidate = true;
					if (!collider.runtimeCreated) hasPendingCandidate = true;
				});

		world.View<ECS::cmp_ModelBatchCollider>(
			[&](ECS::Entity, ECS::cmp_ModelBatchCollider& collider)
				{
					if (!collider.enabled) return;
					if (!GroupMaskOverlaps(collider.group, collisionMask)) return;
					if (!TypeMaskOverlaps(collider.typeMask, groundTypeMask)) return;

					hasCandidate = true;
					if (!collider.runtimeCreated || collider.runtimeCreatedCount <= 0)
					{
						hasPendingCandidate = true;
					}
				});

		// A scene with no ground candidates must not wait forever. Otherwise every enabled
		// candidate used by the physical ground query has to be ready.
		return !hasCandidate || !hasPendingCandidate;
	}

	bool HasGroundRuntimeReadyCached(ECS::World& world, cmp_Player& player, float dt)
	{
		const uint64_t physicsEpoch = Physics::PhysicsWorld::Instance().GetRuntimeResetEpoch();
		if (player.m_groundRuntimePhysicsEpoch != physicsEpoch)
		{
			player.m_groundRuntimePhysicsEpoch = physicsEpoch;
			player.m_groundRuntimeReadyCached = false;
			player.m_groundRuntimeEverReady = false;
			player.m_groundRuntimeCheckTimer = 0.0f;
			player.m_groundRuntimeBallisticFallbackActive = false;
			player.m_groundRuntimeBallisticStartFootY = 0.0f;
			player.m_groundRuntimeSpawnHoldSeconds = 0.0f;
			player.m_groundInitialized = false;
			player.m_grounded = false;
			InvalidateStableGround(player);
		}
		if (!player.m_waitForGroundColliderRuntime)
		{
			player.m_groundRuntimeReadyCached = true;
			player.m_groundRuntimeEverReady = true;
			return true;
		}

		if (player.m_groundRuntimeEverReady) return true;

		player.m_groundRuntimeCheckTimer -= (std::max)(0.0f, dt);
		if (player.m_groundRuntimeCheckTimer > 0.0f)
		{
			return player.m_groundRuntimeReadyCached;
		}

		player.m_groundRuntimeCheckTimer = (std::max)(0.02f, player.m_groundRuntimeCheckIntervalSeconds);
		player.m_groundRuntimeReadyCached = ScanGroundRuntimeReady(world, player);
		if (player.m_groundRuntimeReadyCached) player.m_groundRuntimeEverReady = true;
		return player.m_groundRuntimeReadyCached;
	}

	float ResolveSlopeCos(const cmp_Player& player)
	{
		const float radians = DirectX::XMConvertToRadians(std::clamp(player.m_maxSlopeAngleDeg, 0.0f, 89.0f));
		return std::cos(radians);
	}

	bool IsWalkableGround(const cmp_Player& player, const DirectX::XMFLOAT3& normal)
	{
		return normal.y >= ResolveSlopeCos(player);
	}

	float ResolveGroundSnapLimit(const cmp_Player& player, bool wasGrounded)
	{
		const float snapDistance = (std::max)(0.0f, player.m_groundSnapDistance);
		if (!wasGrounded)
		{
			// 空中では大きく吸着しない。着地は下方向のCapsuleCastを主に使い、
			// Raycastのスナップは接触直前の補正だけにする。
			return (std::min)(snapDistance, kAirGroundSnapDistance);
		}

		// 接地中も Ground Snap Distance 以上には吸着しない。
		// 大きい落差は段差処理ではなく落下処理へ渡す。
		const float walkDownDistance = (std::max)(0.0f, player.m_stepHeight + kStepDownSnapPadding);
		return (std::min)(snapDistance, walkDownDistance);
	}


	bool IsMostlyHorizontalMove(const MathVector3& move)
	{
		return std::fabs(move.y) <= 0.001f && (std::fabs(move.x) > 0.00001f || std::fabs(move.z) > 0.00001f);
	}

	bool IsCeilingHit(const Physics::RaycastHit& hit)
	{
		return hit.normal.y <= kCeilingNormalY;
	}

	bool IsVerticalSideHit(const Physics::RaycastHit& hit)
	{
		return std::fabs(hit.normal.y) <= kVerticalSideNormalY;
	}

	bool IsSteepSlopeHit(const cmp_Player& player, const Physics::RaycastHit& hit)
	{
		// 歩ける床ではないが、上向き成分を持つ面は「崖の側面」ではなく急坂として扱う。
		// ここを崖扱いで無視すると、急坂に入り込んで押し戻しが暴れる。
		return hit.normal.y > kVerticalSideNormalY && !IsWalkableGround(player, hit.normal);
	}


	MathVector3 NormalizeHorizontalNormal(const DirectX::XMFLOAT3& normal)
	{
		MathVector3 n = MakeVector3(normal);
		n.y = 0.0f;
		if (n.LengthSquared() < kMinDirectionLengthSq)
		{
			return MathVector3(0.0f, 0.0f, 0.0f);
		}

		n.Normalize();
		return n;
	}

	void RegisterWallContact(cmp_Player& player, const DirectX::XMFLOAT3& normal)
	{
		const MathVector3 horizontalNormal = NormalizeHorizontalNormal(normal);
		if (horizontalNormal.LengthSquared() < kMinDirectionLengthSq)
		{
			return;
		}

		player.m_wallNormal = MakeFloat3(horizontalNormal);
		player.m_wallContactTimer = kWallContactGraceTime;
		player.m_hitWall = true;
	}

	MathVector3 ClipMoveIntoCachedWall(cmp_Player& player, MathVector3 move, float dt)
	{
		if (player.m_wallContactTimer <= 0.0f || move.LengthSquared() < kMinMoveLengthSq)
		{
			return move;
		}

		(void)dt;

		MathVector3 wallNormal = NormalizeHorizontalNormal(player.m_wallNormal);
		if (wallNormal.LengthSquared() < kMinDirectionLengthSq)
		{
			return move;
		}

		const float intoWall = move.Dot(wallNormal);
		if (intoWall < -kWallContactClipEpsilon)
		{
			move -= wallNormal * intoWall;
			move.y = 0.0f;
		}

		return move;
	}
	}

	void* ResolveIgnoredUser(ECS::World& world, ECS::Entity entity)
	{
		if (auto* physicsSystem = world.GetSystem<ECS::sys_PhysicsCollider>())
		{
			return physicsSystem->GetColliderUserPointer(entity);
		}
		return nullptr;
	}
	namespace
	{

	struct GroundProbeResult
	{
		bool hit = false;
		bool walkable = false;
		float groundY = 0.0f;
		float distance = -1.0f;
		DirectX::XMFLOAT3 normal{ 0.0f, 1.0f, 0.0f };
		// 当たった Collider（Bullet の user ポインタ）。動く床に乗っているかの判断に使う。
		void* user = nullptr;
	};

	bool CanSnapToGround(
		const cmp_Player& player,
		const MathVector3& transformPosition,
		const GroundProbeResult& ground,
		float snapLimit)
	{
		if (!ground.hit || !ground.walkable)
		{
			return false;
		}

		const float footY = GetFootY(player, transformPosition);
		const float deltaToGround = footY - ground.groundY;
		return deltaToGround >= -kGroundPenetrationTolerance && deltaToGround <= snapLimit;
	}

	bool CanFollowGroundAfterHorizontalMove(
		const cmp_Player& player,
		const MathVector3& transformPosition,
		const GroundProbeResult& ground,
		bool wasGrounded,
		float snapLimit)
	{
		if (!ground.hit || !ground.walkable)
		{
			return false;
		}

		const float footY = GetFootY(player, transformPosition);
		const float deltaToGround = footY - ground.groundY;
		const float maxStepUp = wasGrounded
			? (std::max)(0.0f, player.m_stepHeight + kStepUpTolerance)
			: kGroundPenetrationTolerance;

		// deltaToGround < 0 は、移動先の床が現在の足元より上にある状態。
		// 接地中の水平移動では、段差・坂を登るために Step Height まで上方向スナップを許可する。
		// これを通常の接地判定にも使うと、空中から強く吸い付くので横移動直後だけに限定する。
		return deltaToGround >= -maxStepUp && deltaToGround <= snapLimit;
	}

	GroundProbeResult ProbeGroundAtOffset(
		const cmp_Player& player,
		const MathVector3& transformPosition,
		const MathVector3& horizontalOffset,
		void* ignoredUser,
		float extraDown = 0.0f)
	{
		GroundProbeResult result{};

		const float footY = GetFootY(player, transformPosition);
		const float rayUp = (std::max)(0.0f, player.m_groundRayUpOffset + player.m_stepHeight);
		const float rayDown = (std::max)(0.05f, player.m_groundSnapDistance + player.m_stepHeight + player.m_groundRayUpOffset + 0.05f + (std::max)(0.0f, extraDown));

		const MathVector3 from(transformPosition.x + horizontalOffset.x, footY + rayUp, transformPosition.z + horizontalOffset.z);
		const MathVector3 to(transformPosition.x + horizontalOffset.x, footY - rayDown, transformPosition.z + horizontalOffset.z);

		Physics::RaycastHit hit{};
		const bool found = Physics::PhysicsWorld::Instance().RaycastIgnoringUserByGroupOnly(
			MakeFloat3(from),
			MakeFloat3(to),
			hit,
			ignoredUser,
			ResolveGroundCollisionMask(player),
			ResolveGroundTypeMask(player));

		if (!found)
		{
			return result;
		}

		const float totalDistance = (from - to).Length();
		result.hit = true;
		result.walkable = IsWalkableGround(player, hit.normal);
		result.groundY = hit.point.y;
		result.distance = totalDistance * std::clamp(hit.fraction, 0.0f, 1.0f);
		result.normal = hit.normal;
		result.user = hit.user;
		return result;
	}

	void AcceptGroundCandidate(GroundProbeResult& best, const GroundProbeResult& candidate)
	{
		if (!candidate.hit)
		{
			return;
		}

		if (!best.hit)
		{
			best = candidate;
			return;
		}

		if (candidate.walkable && !best.walkable)
		{
			best = candidate;
			return;
		}

		if (candidate.walkable == best.walkable)
		{
			// 段差・階段では最も高い歩行可能面を足場として扱う。
			// ただし側面サンプルまで常に最高点優先にすると、隣の高い床や坂の端を拾って横移動が引っかかる。
			// 側面サンプルの制限は AcceptGroundCandidateLimited で行い、ここでは許可済み候補だけを比較する。
			if (candidate.groundY > best.groundY + 0.001f ||
				(std::fabs(candidate.groundY - best.groundY) <= 0.001f && candidate.distance < best.distance))
			{
				best = candidate;
			}
		}
	}

	void AcceptGroundCandidateLimited(
		GroundProbeResult& best,
		const GroundProbeResult& candidate,
		float referenceFootY,
		float maxRiseFromReference)
	{
		if (!candidate.hit)
		{
			return;
		}

		if (candidate.walkable &&
			candidate.groundY > referenceFootY + (std::max)(0.0f, maxRiseFromReference))
		{
			return;
		}

		AcceptGroundCandidate(best, candidate);
	}

	float ResolveGroundProbeRadius(const cmp_Player& player)
	{
		return (std::max)(0.0f, player.m_capsuleRadius - player.m_capsuleSkinWidth - kGroundProbeInset);
	}

	bool CanUseCenterGroundFastPath(
		const cmp_Player& player,
		const GroundProbeResult& center,
		float referenceFootY)
	{
		if (!center.hit || !center.walkable || center.normal.y < kGroundProbeFastPathMinNormalY)
		{
			return false;
		}

		const float verticalTolerance = (std::max)(
			kGroundProbeFastPathVerticalTolerance,
			(std::max)(0.0f, player.m_groundSnapStableEpsilon) * 4.0f);
		return std::fabs(center.groundY - referenceFootY) <= verticalTolerance;
	}

	bool IsSameGroundProbePosition(const MathVector3& a, const MathVector3& b)
	{
		return (a - b).LengthSquared() <= kGroundProbeReusePositionEpsilonSq;
	}

	GroundProbeResult ProbeGround(const cmp_Player& player, const MathVector3& transformPosition, void* ignoredUser)
	{
		return ProbeGroundAtOffset(player, transformPosition, MathVector3(0.0f, 0.0f, 0.0f), ignoredUser);
	}

	GroundProbeResult ProbeGroundSupport(
		const cmp_Player& player,
		const MathVector3& transformPosition,
		void* ignoredUser,
		MathVector3 preferredMove = MathVector3(0.0f, 0.0f, 0.0f),
		float extraDown = 0.0f)
	{
		GroundProbeResult best{};
		const float referenceFootY = GetFootY(player, transformPosition);
		const GroundProbeResult center = ProbeGroundAtOffset(
			player,
			transformPosition,
			MathVector3(0.0f, 0.0f, 0.0f),
			ignoredUser,
			extraDown);
		AcceptGroundCandidate(best, center);

		// 中央が現在の足元付近にある歩行可能面を正しく拾えているなら、
		// 周囲4本は同じ平面/BVHを再走査するだけなので省略する。
		// 段差・急坂・崖際・Mesh継ぎ目では条件から外れ、従来どおり周囲Rayへフォールバックする。
		if (CanUseCenterGroundFastPath(player, center, referenceFootY))
		{
			return best;
		}

		const float probeRadius = ResolveGroundProbeRadius(player);
		if (probeRadius <= 0.0f)
		{
			return best;
		}

		preferredMove.y = 0.0f;
		if (preferredMove.LengthSquared() >= kMinMoveLengthSq)
		{
			preferredMove.Normalize();
			const MathVector3 side(-preferredMove.z, 0.0f, preferredMove.x);

			// 進行方向の足元は段差・坂を滑らかに上るため、Step Heightまで高い床を許可する。
			const float forwardRise = (std::max)(player.m_stepHeight + kStepUpTolerance, kGroundForwardProbeRiseTolerance);
			AcceptGroundCandidateLimited(best, ProbeGroundAtOffset(player, transformPosition, preferredMove * (probeRadius * kGroundProbeForwardScale), ignoredUser, extraDown), referenceFootY, forwardRise);
			AcceptGroundCandidateLimited(best, ProbeGroundAtOffset(player, transformPosition, preferredMove * (probeRadius * 0.45f), ignoredUser, extraDown), referenceFootY, forwardRise);

			// 側面の足元は支持判定用。ここで隣の高い床を拾うと、壁際・坂の端で上下に引っかかるため、
			// 現在の足元より少し高い程度までに制限する。
			AcceptGroundCandidateLimited(best, ProbeGroundAtOffset(player, transformPosition, side * (probeRadius * kGroundProbeSideScale), ignoredUser, extraDown), referenceFootY, kGroundSideProbeRiseTolerance);
			AcceptGroundCandidateLimited(best, ProbeGroundAtOffset(player, transformPosition, -side * (probeRadius * kGroundProbeSideScale), ignoredUser, extraDown), referenceFootY, kGroundSideProbeRiseTolerance);
		}
		else
		{
			const float idleRadius = probeRadius * kGroundProbeIdleScale;
			AcceptGroundCandidateLimited(best, ProbeGroundAtOffset(player, transformPosition, MathVector3(idleRadius, 0.0f, 0.0f), ignoredUser, extraDown), referenceFootY, kGroundSideProbeRiseTolerance);
			AcceptGroundCandidateLimited(best, ProbeGroundAtOffset(player, transformPosition, MathVector3(-idleRadius, 0.0f, 0.0f), ignoredUser, extraDown), referenceFootY, kGroundSideProbeRiseTolerance);
			AcceptGroundCandidateLimited(best, ProbeGroundAtOffset(player, transformPosition, MathVector3(0.0f, 0.0f, idleRadius), ignoredUser, extraDown), referenceFootY, kGroundSideProbeRiseTolerance);
			AcceptGroundCandidateLimited(best, ProbeGroundAtOffset(player, transformPosition, MathVector3(0.0f, 0.0f, -idleRadius), ignoredUser, extraDown), referenceFootY, kGroundSideProbeRiseTolerance);
		}

		return best;
	}

	GroundProbeResult ProbeGroundDuringFallAtOffset(
		const cmp_Player& player,
		const MathVector3& transformPosition,
		const MathVector3& horizontalOffset,
		float verticalMoveY,
		void* ignoredUser)
	{
		GroundProbeResult result{};
		if (verticalMoveY >= 0.0f)
		{
			return result;
		}

		const float footY = GetFootY(player, transformPosition);
		const float startY = footY + kGroundSweepStartPadding;
		const float endY = footY + verticalMoveY - kGroundSweepEndPadding;
		const MathVector3 from(transformPosition.x + horizontalOffset.x, startY, transformPosition.z + horizontalOffset.z);
		const MathVector3 to(transformPosition.x + horizontalOffset.x, endY, transformPosition.z + horizontalOffset.z);

		Physics::RaycastHit hit{};
		const bool found = Physics::PhysicsWorld::Instance().RaycastIgnoringUserByGroupOnly(
			MakeFloat3(from),
			MakeFloat3(to),
			hit,
			ignoredUser,
			ResolveGroundCollisionMask(player),
			ResolveGroundTypeMask(player));

		if (!found)
		{
			return result;
		}

		result.hit = true;
		result.walkable = IsWalkableGround(player, hit.normal);
		result.groundY = hit.point.y;
		result.distance = (from - to).Length() * std::clamp(hit.fraction, 0.0f, 1.0f);
		result.normal = hit.normal;
		result.user = hit.user;

		if (!result.walkable)
		{
			return result;
		}

		const float minAllowedY = footY + verticalMoveY - kGroundPenetrationTolerance;
		const float maxAllowedY = footY + kGroundPenetrationTolerance;
		if (result.groundY < minAllowedY || result.groundY > maxAllowedY)
		{
			return GroundProbeResult{};
		}

		return result;
	}

	bool IsGroundMissingOrTooLow(
		const cmp_Player& player,
		const MathVector3& probePosition,
		float referenceFootY,
		void* ignoredUser)
	{
		const GroundProbeResult ground = ProbeGround(player, probePosition, ignoredUser);
		if (!ground.hit || !ground.walkable)
		{
			return true;
		}

		const float dropDistance = referenceFootY - ground.groundY;
		return dropDistance > ResolveGroundSnapLimit(player, true) + kStepDownSnapPadding;
	}

	bool IsLeavingGroundByHorizontalMove(
		const cmp_Player& player,
		const MathVector3& startPosition,
		const MathVector3& targetPosition,
		void* ignoredUser)
	{
		MathVector3 move = targetPosition - startPosition;
		if (!IsMostlyHorizontalMove(move))
		{
			return false;
		}

		move.y = 0.0f;
		if (move.LengthSquared() < kMinMoveLengthSq)
		{
			return false;
		}
		move.Normalize();

		const float startFootY = GetFootY(player, startPosition);
		if (IsGroundMissingOrTooLow(player, targetPosition, startFootY, ignoredUser))
		{
			return true;
		}

		// 崖の角では、プレイヤー中心の足元レイだけだとまだ床を拾うことがある。
		// その状態で下側カプセルが崖の側面へ当たると「壁」と誤判定して端で止まるため、
		// 進行方向側の足元も確認し、前側が空なら横移動を止めずに落下へ渡す。
		const float forwardProbeDistance =
			(std::max)(player.m_capsuleRadius + kLedgeForwardProbePadding, player.m_capsuleRadius * 0.75f);
		MathVector3 leadingPosition = targetPosition + move * forwardProbeDistance;
		leadingPosition.y = targetPosition.y;
		return IsGroundMissingOrTooLow(player, leadingPosition, startFootY, ignoredUser);
	}

	bool CanTreatLowHitAsGroundFollow(
		const cmp_Player& player,
		const MathVector3& startPosition,
		const MathVector3& targetPosition,
		const Physics::RaycastHit& hit,
		void* ignoredUser)
	{
		if (hit.normal.y < kSlopeGraceNormalY)
		{
			return false;
		}

		const float startFootY = GetFootY(player, startPosition);
		const GroundProbeResult targetGround = ProbeGroundSupport(player, targetPosition, ignoredUser, targetPosition - startPosition);
		if (!targetGround.hit || !targetGround.walkable)
		{
			return false;
		}

		const float maxAllowedGroundY = startFootY + (std::max)(0.0f, player.m_stepHeight) + kSlopeGroundFollowPadding;
		const float minAllowedGroundY = startFootY - ResolveGroundSnapLimit(player, true) - kStepDownSnapPadding;
		return targetGround.groundY >= minAllowedGroundY && targetGround.groundY <= maxAllowedGroundY;
	}

	bool ShouldIgnoreHorizontalBlockingHit(
		const cmp_Player& player,
		const MathVector3& startPosition,
		const MathVector3& targetPosition,
		const Physics::RaycastHit& hit,
		void* ignoredUser)
	{
		const MathVector3 move = targetPosition - startPosition;
		if (!IsMostlyHorizontalMove(move))
		{
			return false;
		}

		// 横移動中のCapsuleCastは、床・坂・床の縁を最初のヒットとして返すことがある。
		// これを壁扱いすると崖の手前で止まるため、歩行可能な面は横移動のブロックから外す。
		if (IsWalkableGround(player, hit.normal))
		{
			return true;
		}

		if (IsSteepSlopeHit(player, hit) &&
			CanTreatLowHitAsGroundFollow(player, startPosition, targetPosition, hit, ignoredUser))
		{
			return true;
		}

		if (hit.normal.y < -0.05f)
		{
			return false;
		}

		const float startFootY = GetFootY(player, startPosition);
		const float lowContactMaxY = startFootY +
			(std::min)(player.m_capsuleRadius * kLedgeVerticalIgnoreHeightRatio,
				(std::max)(0.0f, player.m_stepHeight) + kLedgeLowContactPadding);

		// 崖の角だけを横移動ブロックから外す。
		// 以前は足元から高い位置まで無視していたため、低い壁やモデル側面へ斜めに入り込みやすかった。
		if (hit.point.y <= lowContactMaxY &&
			hit.normal.y >= -0.02f &&
			IsLeavingGroundByHorizontalMove(player, startPosition, targetPosition, ignoredUser))
		{
			return true;
		}

		if (hit.point.y > lowContactMaxY)
		{
			return false;
		}

		return CanTreatLowHitAsGroundFollow(player, startPosition, targetPosition, hit, ignoredUser);
	}

	bool CastPlayerCapsule(
		const cmp_Player& player,
		const MathVector3& fromTransformPosition,
		const MathVector3& toTransformPosition,
		void* ignoredUser,
		Physics::RaycastHit& outHit,
		void* ignoredUser2 = nullptr)
	{
		const MathVector3 delta = toTransformPosition - fromTransformPosition;
		if (delta.LengthSquared() < kMinMoveLengthSq)
		{
			outHit = Physics::RaycastHit{};
			return false;
		}

		const float castRadius = (std::max)(kMinCapsuleRadius, player.m_capsuleRadius - player.m_capsuleSkinWidth);
		const float castHeight = (std::max)(kMinCapsuleHeight, player.m_capsuleHeight);
		const MathVector3 fromCenter = GetCapsuleCenter(player, fromTransformPosition);
		const MathVector3 toCenter = GetCapsuleCenter(player, toTransformPosition);

		return Physics::PhysicsWorld::Instance().CapsuleCastIgnoringUsersByGroupOnly(
			MakeFloat3(fromCenter),
			MakeFloat3(toCenter),
			castRadius,
			castHeight,
			outHit,
			ignoredUser,
			ignoredUser2,
			ResolveCharacterMask(player),
			ResolveCharacterBlockTypeMask(player));
	}

	bool CastPlayerGroundCapsule(
		const cmp_Player& player,
		const MathVector3& fromTransformPosition,
		const MathVector3& toTransformPosition,
		void* ignoredUser,
		Physics::RaycastHit& outHit)
	{
		const MathVector3 delta = toTransformPosition - fromTransformPosition;
		if (delta.LengthSquared() < kMinMoveLengthSq)
		{
			outHit = Physics::RaycastHit{};
			return false;
		}

		const float castRadius = (std::max)(kMinCapsuleRadius, player.m_capsuleRadius - player.m_capsuleSkinWidth);
		const float castHeight = (std::max)(kMinCapsuleHeight, player.m_capsuleHeight);
		const MathVector3 fromCenter = GetCapsuleCenter(player, fromTransformPosition);
		const MathVector3 toCenter = GetCapsuleCenter(player, toTransformPosition);

		// Falling must not depend on the center-foot ray alone. A ray can pass exactly through a
		// triangle seam or a very small hole in an authored terrain mesh. Sweep the actual player
		// capsule as a fallback, but restrict it to physical Ground/Default colliders so gameplay
		// Trigger volumes can never become an invisible floor.
		return Physics::PhysicsWorld::Instance().CapsuleCastIgnoringUserByGroupOnly(
			MakeFloat3(fromCenter),
			MakeFloat3(toCenter),
			castRadius,
			castHeight,
			outHit,
			ignoredUser,
			ResolveGroundCollisionMask(player),
			ResolveGroundTypeMask(player));
	}

	float GetCapsuleTopY(const cmp_Player& player, const MathVector3& transformPosition)
	{
		return GetFootY(player, transformPosition) + player.m_capsuleHeight + player.m_capsuleRadius * 2.0f;
	}

	bool MakeWallBodyCapsule(
		const cmp_Player& player,
		const MathVector3& transformPosition,
		MathVector3& outCenter,
		float& outRadius,
		float& outHeight)
	{
		outRadius = (std::max)(kMinCapsuleRadius, player.m_capsuleRadius - player.m_capsuleSkinWidth);

		const float footY = GetFootY(player, transformPosition);
		const float topY = GetCapsuleTopY(player, transformPosition);
		// 横移動では足元の球を壁判定に使わない。
		// 床・坂・崖の縁を壁として拾うと、端で停止したり上下に震えたりするため、
		// 足元より少し上の胴体部分だけで壁を判定する。
		const float wallProbeLift = (std::min)(
			(std::max)(0.0f, player.m_stepHeight) * kWallBodyStepRatio,
			outRadius * kWallBodyRadiusRatio);
		float bodyBottomY = footY + wallProbeLift + kWallBodyBottomPadding;
		float bodyTopY = topY - kWallBodyTopPadding;
		if (bodyTopY <= bodyBottomY + outRadius * 2.0f + kMinCapsuleHeight)
		{
			bodyBottomY = footY + outRadius * 0.35f;
			bodyTopY = topY - outRadius * 0.20f;
		}

		const float totalHeight = bodyTopY - bodyBottomY;
		if (totalHeight <= outRadius * 2.0f)
		{
			outHeight = kMinCapsuleHeight;
		}
		else
		{
			outHeight = (std::max)(kMinCapsuleHeight, totalHeight - outRadius * 2.0f);
		}

		outCenter = transformPosition;
		outCenter.y = (bodyBottomY + bodyTopY) * 0.5f;
		return true;
	}

	bool CastWallBodyCapsule(
		const cmp_Player& player,
		const MathVector3& fromTransformPosition,
		const MathVector3& toTransformPosition,
		void* ignoredUser,
		Physics::RaycastHit& outHit,
		void* ignoredUser2 = nullptr)
	{
		const MathVector3 delta = toTransformPosition - fromTransformPosition;
		if (delta.LengthSquared() < kMinMoveLengthSq)
		{
			outHit = Physics::RaycastHit{};
			return false;
		}

		MathVector3 fromCenter{};
		MathVector3 toCenter{};
		float radius = 0.0f;
		float height = 0.0f;
		if (!MakeWallBodyCapsule(player, fromTransformPosition, fromCenter, radius, height))
		{
			return false;
		}

		float ignoredRadius = 0.0f;
		float ignoredHeight = 0.0f;
		MakeWallBodyCapsule(player, toTransformPosition, toCenter, ignoredRadius, ignoredHeight);

		return Physics::PhysicsWorld::Instance().CapsuleCastIgnoringUsersByGroupOnly(
			MakeFloat3(fromCenter),
			MakeFloat3(toCenter),
			radius,
			height,
			outHit,
			ignoredUser,
			ignoredUser2,
			ResolveCharacterMask(player),
			ResolveCharacterBlockTypeMask(player));
	}

	bool IsCapsuleOverlappingBlockingCollider(
		const cmp_Player& player,
		const MathVector3& transformPosition,
		void* ignoredUser)
	{
		const float overlapRadius = (std::max)(kMinCapsuleRadius, player.m_capsuleRadius - player.m_capsuleSkinWidth);
		const float overlapHeight = (std::max)(kMinCapsuleHeight, player.m_capsuleHeight);
		const MathVector3 center = GetCapsuleCenter(player, transformPosition);
		// ContactTestは非常に小さい接触でもpenetrating扱いになりやすい。
		// 許容量が小さすぎると段差・坂で毎フレーム押し戻しが走って引っかかるため、
		// sweepで止める本処理を優先し、重なり復帰は深いめり込みだけに限定する。
		const float allowedPenetration = (std::max)(kOverlapAllowedPenetrationMin, player.m_capsuleSkinWidth * kOverlapAllowedPenetrationSkinRatio);
		return Physics::PhysicsWorld::Instance().IsCapsulePenetratingIgnoringUserByGroupOnly(
			MakeFloat3(center),
			overlapRadius,
			overlapHeight,
			ignoredUser,
			ResolveCharacterMask(player),
			ResolveCharacterBlockTypeMask(player),
			allowedPenetration);
	}

	bool IsWallBodyOverlappingBlockingCollider(
		const cmp_Player& player,
		const MathVector3& transformPosition,
		void* ignoredUser)
	{
		MathVector3 center{};
		float radius = 0.0f;
		float height = 0.0f;
		if (!MakeWallBodyCapsule(player, transformPosition, center, radius, height))
		{
			return false;
		}

		// 横移動中の安全確認では足元球を含めない。
		// フルカプセルでContactTestすると、坂・段差・地面との深めの接触まで「めり込み」と判定し、
		// 壁でもない場所で開始位置へ戻されて引っかかる。
		const float allowedPenetration = (std::max)(
			kHorizontalOverlapAllowedPenetrationMin,
			player.m_capsuleSkinWidth * kHorizontalOverlapAllowedPenetrationSkinRatio);
		return Physics::PhysicsWorld::Instance().IsCapsulePenetratingIgnoringUserByGroupOnly(
			MakeFloat3(center),
			radius,
			height,
			ignoredUser,
			ResolveCharacterMask(player),
			ResolveCharacterBlockTypeMask(player),
			allowedPenetration);
	}


	bool ComputeWallBodyDepenetration(
		const cmp_Player& player,
		const MathVector3& transformPosition,
		void* ignoredUser,
		MathVector3& outCorrection,
		DirectX::XMFLOAT3& outNormal)
	{
		outCorrection = MathVector3(0.0f, 0.0f, 0.0f);
		outNormal = { 0.0f, 0.0f, 0.0f };

		MathVector3 center{};
		float radius = 0.0f;
		float height = 0.0f;
		if (!MakeWallBodyCapsule(player, transformPosition, center, radius, height))
		{
			return false;
		}

		DirectX::XMFLOAT3 correction{};
		const bool hit = Physics::PhysicsWorld::Instance().ComputeCapsuleDepenetrationIgnoringUserByGroupOnly(
			MakeFloat3(center),
			radius,
			height,
			ignoredUser,
			ResolveCharacterMask(player),
			ResolveCharacterBlockTypeMask(player),
			correction,
			outNormal,
			kWallDepenetrationAllowedDistance,
			kWallDepenetrationMaxDistance,
			kWallDepenetrationMinNormalY,
			kWallDepenetrationMaxNormalY);

		if (!hit)
		{
			return false;
		}

		outCorrection = MakeVector3(correction);
		outCorrection.y = 0.0f;
		return outCorrection.LengthSquared() >= kMinMoveLengthSq;
	}

	bool ComputeFullCapsuleWallDepenetration(
		const cmp_Player& player,
		const MathVector3& transformPosition,
		void* ignoredUser,
		MathVector3& outCorrection,
		DirectX::XMFLOAT3& outNormal)
	{
		outCorrection = MathVector3(0.0f, 0.0f, 0.0f);
		outNormal = { 0.0f, 0.0f, 0.0f };

		const float radius = (std::max)(kMinCapsuleRadius, player.m_capsuleRadius - player.m_capsuleSkinWidth);
		const float height = (std::max)(kMinCapsuleHeight, player.m_capsuleHeight);
		const MathVector3 center = GetCapsuleCenter(player, transformPosition);

		DirectX::XMFLOAT3 correction{};
		const bool hit = Physics::PhysicsWorld::Instance().ComputeCapsuleDepenetrationIgnoringUserByGroupOnly(
			MakeFloat3(center),
			radius,
			height,
			ignoredUser,
			ResolveCharacterMask(player),
			ResolveCharacterBlockTypeMask(player),
			correction,
			outNormal,
			kWallDepenetrationAllowedDistance,
			kWallDepenetrationMaxDistance,
			kWallDepenetrationMinNormalY,
			kFullCapsuleWallDepenetrationMaxNormalY);

		if (!hit)
		{
			return false;
		}

		outCorrection = MakeVector3(correction);
		outCorrection.y = 0.0f;
		return outCorrection.LengthSquared() >= kMinMoveLengthSq;
	}

	bool ResolveWallPenetration(
		cmp_Player& player,
		MathVector3& position,
		void* ignoredUser,
		bool useFullCapsuleSafety)
	{
		bool resolved = false;
		for (int i = 0; i < kWallDepenetrationMaxIterations; ++i)
		{
			MathVector3 correction{};
			DirectX::XMFLOAT3 normal{};
			bool hasCorrection = ComputeWallBodyDepenetration(player, position, ignoredUser, correction, normal);

			if (!hasCorrection && useFullCapsuleSafety)
			{
				hasCorrection = ComputeFullCapsuleWallDepenetration(player, position, ignoredUser, correction, normal);
			}

			if (!hasCorrection)
			{
				break;
			}

			position += correction;
			RegisterWallContact(player, normal);
			resolved = true;
		}

		return resolved;
	}

	bool TryFindNonOverlappingPosition(
		const cmp_Player& player,
		const MathVector3& basePosition,
		const MathVector3& preferredEscapeDirection,
		void* ignoredUser,
		MathVector3& outPosition)
	{
		if (!IsCapsuleOverlappingBlockingCollider(player, basePosition, ignoredUser))
		{
			outPosition = basePosition;
			return true;
		}

		MathVector3 escape = preferredEscapeDirection;
		escape.y = 0.0f;
		if (escape.LengthSquared() >= kMinDirectionLengthSq)
		{
			escape.Normalize();
		}
		else
		{
			escape = MathVector3(0.0f, 0.0f, 0.0f);
		}

		const MathVector3 sideA(-escape.z, 0.0f, escape.x);
		const MathVector3 sideB(escape.z, 0.0f, -escape.x);
		std::array<MathVector3, 12> directions{
			-escape,
			sideA,
			sideB,
			MathVector3(1.0f, 0.0f, 0.0f),
			MathVector3(-1.0f, 0.0f, 0.0f),
			MathVector3(0.0f, 0.0f, 1.0f),
			MathVector3(0.0f, 0.0f, -1.0f),
			MathVector3(0.7071f, 0.0f, 0.7071f),
			MathVector3(-0.7071f, 0.0f, 0.7071f),
			MathVector3(0.7071f, 0.0f, -0.7071f),
			MathVector3(-0.7071f, 0.0f, -0.7071f),
			MathVector3(0.0f, 1.0f, 0.0f),
		};

		for (int step = 0; step < kDepenetrationDistanceSteps; ++step)
		{
			const float t = (kDepenetrationDistanceSteps <= 1)
				? 1.0f
				: static_cast<float>(step) / static_cast<float>(kDepenetrationDistanceSteps - 1);
			const float distance = kDepenetrationMinDistance + (kDepenetrationMaxDistance - kDepenetrationMinDistance) * t;
			for (const MathVector3& dir : directions)
			{
				if (dir.LengthSquared() < kMinDirectionLengthSq)
				{
					continue;
				}

				const MathVector3 candidate = basePosition + dir * distance;
				if (!IsCapsuleOverlappingBlockingCollider(player, candidate, ignoredUser))
				{
					outPosition = candidate;
					return true;
				}
			}
		}

		return false;
	}

	MathVector3 ResolveOverlappingPosition(
		cmp_Player& player,
		const MathVector3& previousSafePosition,
		const MathVector3& candidatePosition,
		const MathVector3& preferredEscapeDirection,
		void* ignoredUser)
	{
		if (!IsCapsuleOverlappingBlockingCollider(player, candidatePosition, ignoredUser))
		{
			return candidatePosition;
		}

		MathVector3 recovered{};
		if (TryFindNonOverlappingPosition(player, candidatePosition, preferredEscapeDirection, ignoredUser, recovered))
		{
			return recovered;
		}

		if (!IsCapsuleOverlappingBlockingCollider(player, previousSafePosition, ignoredUser))
		{
			return previousSafePosition;
		}

		if (TryFindNonOverlappingPosition(player, previousSafePosition, preferredEscapeDirection, ignoredUser, recovered))
		{
			return recovered;
		}

		return candidatePosition;
	}

	bool TryFindNonOverlappingWallBodyPosition(
		const cmp_Player& player,
		const MathVector3& basePosition,
		const MathVector3& preferredEscapeDirection,
		void* ignoredUser,
		MathVector3& outPosition)
	{
		if (!IsWallBodyOverlappingBlockingCollider(player, basePosition, ignoredUser))
		{
			outPosition = basePosition;
			return true;
		}

		MathVector3 escape = preferredEscapeDirection;
		escape.y = 0.0f;
		if (escape.LengthSquared() >= kMinDirectionLengthSq)
		{
			escape.Normalize();
		}
		else
		{
			escape = MathVector3(0.0f, 0.0f, 0.0f);
		}

		const MathVector3 sideA(-escape.z, 0.0f, escape.x);
		const MathVector3 sideB(escape.z, 0.0f, -escape.x);
		std::array<MathVector3, 11> directions{
			-escape,
			sideA,
			sideB,
			MathVector3(1.0f, 0.0f, 0.0f),
			MathVector3(-1.0f, 0.0f, 0.0f),
			MathVector3(0.0f, 0.0f, 1.0f),
			MathVector3(0.0f, 0.0f, -1.0f),
			MathVector3(0.7071f, 0.0f, 0.7071f),
			MathVector3(-0.7071f, 0.0f, 0.7071f),
			MathVector3(0.7071f, 0.0f, -0.7071f),
			MathVector3(-0.7071f, 0.0f, -0.7071f),
		};

		for (int step = 0; step < kDepenetrationDistanceSteps; ++step)
		{
			const float t = (kDepenetrationDistanceSteps <= 1)
				? 1.0f
				: static_cast<float>(step) / static_cast<float>(kDepenetrationDistanceSteps - 1);
			const float distance = kDepenetrationMinDistance + (kDepenetrationMaxDistance - kDepenetrationMinDistance) * t;
			for (const MathVector3& dir : directions)
			{
				if (dir.LengthSquared() < kMinDirectionLengthSq)
				{
					continue;
				}

				const MathVector3 candidate = basePosition + dir * distance;
				if (!IsWallBodyOverlappingBlockingCollider(player, candidate, ignoredUser))
				{
					outPosition = candidate;
					return true;
				}
			}
		}

		return false;
	}

	MathVector3 ResolveHorizontalOverlappingPosition(
		cmp_Player& player,
		const MathVector3& previousSafePosition,
		const MathVector3& candidatePosition,
		const MathVector3& preferredEscapeDirection,
		void* ignoredUser)
	{
		if (!IsWallBodyOverlappingBlockingCollider(player, candidatePosition, ignoredUser))
		{
			return candidatePosition;
		}

		MathVector3 recovered{};
		if (TryFindNonOverlappingWallBodyPosition(player, candidatePosition, preferredEscapeDirection, ignoredUser, recovered))
		{
			return recovered;
		}

		if (!IsWallBodyOverlappingBlockingCollider(player, previousSafePosition, ignoredUser))
		{
			return previousSafePosition;
		}

		if (TryFindNonOverlappingWallBodyPosition(player, previousSafePosition, preferredEscapeDirection, ignoredUser, recovered))
		{
			return recovered;
		}

		return candidatePosition;
	}


	float ResolveWallSweepSkinFraction(const cmp_Player& player, float moveLength, float extraDistance = 0.0f)
	{
		if (!std::isfinite(moveLength) || moveLength <= 1.0e-5f)
		{
			return 0.0f;
		}

		const float skinDistance = (std::max)(
			kWallSweepSkinDistanceMin,
			player.m_capsuleSkinWidth * kWallSweepSkinDistanceRatio + (std::max)(0.0f, extraDistance));
		return (std::min)(0.45f, skinDistance / moveLength);
	}

	float ResolveWallSeparationDistance(const cmp_Player& player)
	{
		return (std::max)(
			kWallSeparationDistanceMin,
			player.m_capsuleSkinWidth * kWallSeparationDistanceRatio);
	}

	void OffsetAwayFromWall(
		MathVector3& position,
		const cmp_Player& player,
		const DirectX::XMFLOAT3& normal,
		float scale = 1.0f)
	{
		MathVector3 wallNormal = MakeVector3(normal);
		wallNormal.y = 0.0f;
		if (wallNormal.LengthSquared() < kMinDirectionLengthSq)
		{
			return;
		}

		wallNormal.Normalize();
		position += wallNormal * (ResolveWallSeparationDistance(player) * (std::max)(0.0f, scale));
	}

	MathVector3 PullBackToNearestSafeWallBodyPosition(
		cmp_Player& player,
		const MathVector3& startPosition,
		const MathVector3& move,
		void* ignoredUser)
	{
		if (move.LengthSquared() < kMinMoveLengthSq)
		{
			return startPosition;
		}

		MathVector3 target = startPosition + move;
		if (ResolveWallPenetration(player, target, ignoredUser, true))
		{
			return target;
		}

		if (!IsWallBodyOverlappingBlockingCollider(player, target, ignoredUser))
		{
			return target;
		}

		// 壁沿い移動後の最終確認では、横方向へ探索して押し出すと角や斜め壁で引っかかりやすい。
		// そのため、移動ベクトル上で一番進める安全位置へ戻すだけにする。
		const std::array<float, 5> fractions{ 0.875f, 0.75f, 0.50f, 0.25f, 0.0f };
		for (float fraction : fractions)
		{
			const MathVector3 candidate = startPosition + move * fraction;
			if (!IsWallBodyOverlappingBlockingCollider(player, candidate, ignoredUser))
			{
				return candidate;
			}
		}

		return startPosition;
	}

	MathVector3 MakeHorizontalSlideMove(const MathVector3& remainingMove, const Physics::RaycastHit& hit)
	{
		MathVector3 slide = remainingMove;
		slide.y = 0.0f;

		MathVector3 horizontalNormal = MakeVector3(hit.normal);
		horizontalNormal.y = 0.0f;
		if (horizontalNormal.LengthSquared() < kMinDirectionLengthSq)
		{
			return MathVector3(0.0f, 0.0f, 0.0f);
		}
		horizontalNormal.Normalize();

		const float normalComponent = slide.Dot(horizontalNormal);
		if (normalComponent < 0.0f)
		{
			slide -= horizontalNormal * normalComponent;
		}
		slide.y = 0.0f;
		return slide;
	}

	// 移動が、当たった面へ入り込む成分を持たない（離れる・面に沿う）か。
	// 触れたまま（浅くめり込んだまま）始まった Sweep は、この向きでも fraction 0 の当たりを返すことがある。
	bool IsMoveLeavingOrAlongSurface(const MathVector3& move, const DirectX::XMFLOAT3& normal)
	{
		MathVector3 horizontalMove = move;
		horizontalMove.y = 0.0f;
		MathVector3 horizontalNormal = MakeVector3(normal);
		horizontalNormal.y = 0.0f;
		if (horizontalMove.LengthSquared() < kMinMoveLengthSq) return false;
		// 法線が取れない（深いめり込みで Sweep が向きを出せない）時は、向きで止める理由が無い。
		if (horizontalNormal.LengthSquared() < kMinDirectionLengthSq) return true;
		horizontalMove.Normalize();
		horizontalNormal.Normalize();
		constexpr float kAlongSurfaceTolerance = 0.05f;
		return horizontalMove.Dot(horizontalNormal) >= -kAlongSurfaceTolerance;
	}

	MathVector3 SlideMoveWithCapsule(
		cmp_Player& player,
		const MathVector3& startPosition,
		const MathVector3& desiredMove,
		void* ignoredUser,
		bool airborneMove)
	{
		if (desiredMove.LengthSquared() < kMinMoveLengthSq)
		{
			return startPosition;
		}

		const MathVector3 targetPosition = startPosition + desiredMove;
		Physics::RaycastHit hit{};
		if (!CastWallBodyCapsule(player, startPosition, targetPosition, ignoredUser, hit))
		{
			Physics::RaycastHit fullHit{};
			if (CastPlayerCapsule(player, startPosition, targetPosition, ignoredUser, fullHit) &&
				!IsWalkableGround(player, fullHit.normal) &&
				!ShouldIgnoreHorizontalBlockingHit(player, startPosition, targetPosition, fullHit, ignoredUser))
			{
				hit = fullHit;
			}
			else
			{
				return PullBackToNearestSafeWallBodyPosition(player, startPosition, desiredMove, ignoredUser);
			}
		}

		if (IsWalkableGround(player, hit.normal) ||
			ShouldIgnoreHorizontalBlockingHit(player, startPosition, targetPosition, hit, ignoredUser))
		{
			return PullBackToNearestSafeWallBodyPosition(player, startPosition, desiredMove, ignoredUser);
		}

		RegisterWallContact(player, hit.normal);

		const bool initialContact = hit.fraction <= kWallInitialContactFraction;

		// 触れたまま始まった当たりで、壁へ入り込む成分の無い移動（離れる・沿う）は止めない。
		// 動く床・壁の端（角）に押し付けられた後は、毎フレームこの当たりが返り、どの向きにも動けなくなっていた。
		// 進んだ先のめり込みは、最終確認（押し出し・安全位置へ戻す）に任せる。
		if (initialContact && IsMoveLeavingOrAlongSurface(desiredMove, hit.normal))
		{
			return PullBackToNearestSafeWallBodyPosition(player, startPosition, desiredMove, ignoredUser);
		}

		MathVector3 remaining = desiredMove;
		MathVector3 slide = MakeHorizontalSlideMove(remaining, hit);

		// 壁へ押し込み続けているだけなら、接触点で押し戻さずその場に残す。
		// 特にジャンプ中は、ここで壁から離す補正を毎フレーム入れると上昇と競合して引っかかる。
		if (initialContact && slide.LengthSquared() < kMinMoveLengthSq)
		{
			return startPosition;
		}

		const float safeFraction = (std::max)(0.0f, hit.fraction - ResolveWallSweepSkinFraction(player, desiredMove.Length()));
		MathVector3 position = startPosition + desiredMove * safeFraction;

		if (!initialContact)
		{
			OffsetAwayFromWall(position, player, hit.normal, airborneMove ? kAirborneWallSeparationScale : 1.0f);
		}
		else if (IsWallBodyOverlappingBlockingCollider(player, position, ignoredUser))
		{
			OffsetAwayFromWall(position, player, hit.normal, kWallInitialContactSeparationScale);
		}

		if (slide.LengthSquared() < kMinMoveLengthSq)
		{
			return position;
		}

		const MathVector3 slideTarget = position + slide;
		Physics::RaycastHit slideHit{};
		if (CastWallBodyCapsule(player, position, slideTarget, ignoredUser, slideHit) &&
			!IsWalkableGround(player, slideHit.normal) &&
			!ShouldIgnoreHorizontalBlockingHit(player, position, slideTarget, slideHit, ignoredUser))
		{
			// 壁沿いの移動が、同じ面（角の斜めの法線など）に触れたままの当たりで止められた時は、沿って進める。
			if (slideHit.fraction <= kWallInitialContactFraction && IsMoveLeavingOrAlongSurface(slide, slideHit.normal))
			{
				return PullBackToNearestSafeWallBodyPosition(player, position, slide, ignoredUser);
			}

			const float slideSafe = (std::max)(0.0f, slideHit.fraction - ResolveWallSweepSkinFraction(player, slide.Length(), kSlideRetryFractionSkin));
			MathVector3 slidePosition = position + slide * slideSafe;
			if (slideHit.fraction > kWallInitialContactFraction)
			{
				OffsetAwayFromWall(slidePosition, player, slideHit.normal, airborneMove ? kAirborneWallSeparationScale : 1.0f);
			}
			return PullBackToNearestSafeWallBodyPosition(player, position, slidePosition - position, ignoredUser);
		}

		return PullBackToNearestSafeWallBodyPosition(player, position, slide, ignoredUser);
	}

	bool TryStepUp(
		cmp_Player& player,
		const MathVector3& startPosition,
		const MathVector3& horizontalMove,
		void* ignoredUser,
		MathVector3& outPosition)
	{
		if (!player.m_grounded || player.m_stepHeight <= 0.0f || horizontalMove.LengthSquared() < kMinMoveLengthSq)
		{
			return false;
		}

		const float startFootY = GetFootY(player, startPosition);
		const MathVector3 up(0.0f, player.m_stepHeight, 0.0f);
		Physics::RaycastHit upHit{};
		if (CastPlayerCapsule(player, startPosition, startPosition + up, ignoredUser, upHit) &&
			!IsWalkableGround(player, upHit.normal))
		{
			// 上方向のSweepは、接地中の床や段差角を初期接触として返すことがある。
			// 天井・明確な壁だけをStepUpの阻害として扱う。
			if (!IsVerticalSideHit(upHit) || upHit.point.y > startFootY + player.m_stepHeight + kStepUpTolerance)
			{
				return false;
			}
		}

		const MathVector3 raisedStart = startPosition + up;
		const MathVector3 raisedTarget = raisedStart + horizontalMove;
		Physics::RaycastHit forwardHit{};
		if (CastPlayerCapsule(player, raisedStart, raisedTarget, ignoredUser, forwardHit) &&
			!IsWalkableGround(player, forwardHit.normal))
		{
			GroundProbeResult forwardGround = ProbeGroundSupport(player, raisedTarget, ignoredUser, horizontalMove);
			const bool looksLikeRealStep =
				IsVerticalSideHit(forwardHit) &&
				forwardGround.hit &&
				forwardGround.walkable &&
				forwardGround.groundY > startFootY + kStepActualRiseEpsilon &&
				forwardGround.groundY <= startFootY + player.m_stepHeight + kStepUpTolerance;
			if (!looksLikeRealStep)
			{
				return false;
			}
		}

		GroundProbeResult ground = ProbeGroundSupport(player, raisedTarget, ignoredUser, horizontalMove);
		if (!ground.hit || !ground.walkable)
		{
			return false;
		}

		const float maxAllowedGroundY = startFootY + player.m_stepHeight + 0.03f;
		const float minAllowedGroundY = startFootY - 0.03f;
		if (ground.groundY > maxAllowedGroundY || ground.groundY < minAllowedGroundY)
		{
			return false;
		}

		outPosition = raisedTarget;
		SnapFootToGround(player, outPosition, ground.groundY);
		player.m_groundNormal = ground.normal;
		player.m_lastGroundHitDistance = ground.distance;
		player.m_runtimeGroundUser = ground.user;
		return true;
	}

	MathVector3 MoveHorizontalSingleStep(
		cmp_Player& player,
		const MathVector3& startPosition,
		const MathVector3& horizontalMove,
		void* ignoredUser,
		bool airborneMove)
	{
		if (horizontalMove.LengthSquared() < kMinMoveLengthSq)
		{
			return startPosition;
		}

		const MathVector3 target = startPosition + horizontalMove;
		Physics::RaycastHit hit{};
		if (!CastWallBodyCapsule(player, startPosition, target, ignoredUser, hit))
		{
			Physics::RaycastHit fullHit{};
			if (CastPlayerCapsule(player, startPosition, target, ignoredUser, fullHit) &&
				!IsWalkableGround(player, fullHit.normal) &&
				!ShouldIgnoreHorizontalBlockingHit(player, startPosition, target, fullHit, ignoredUser))
			{
				hit = fullHit;
			}
			else
			{
				// Sweepで拾えない初期重なり・薄い壁だけ、胴体カプセルで最終確認する。
				// 通常の床・坂は足元を除いた胴体カプセルでは反応しにくいため、前回のような引っかかりを増やさず、
				// 壁へ深く入った場合だけ安全位置へ戻せる。
				return PullBackToNearestSafeWallBodyPosition(player, startPosition, horizontalMove, ignoredUser);
			}
		}

		if (IsWalkableGround(player, hit.normal) ||
			ShouldIgnoreHorizontalBlockingHit(player, startPosition, target, hit, ignoredUser))
		{
			return PullBackToNearestSafeWallBodyPosition(player, startPosition, horizontalMove, ignoredUser);
		}

		MathVector3 stepped{};
		if (TryStepUp(player, startPosition, horizontalMove, ignoredUser, stepped))
		{
			return stepped;
		}

		return SlideMoveWithCapsule(player, startPosition, horizontalMove, ignoredUser, airborneMove);
	}


	MathVector3 MoveHorizontalWithStep(
		cmp_Player& player,
		const MathVector3& startPosition,
		const MathVector3& horizontalMove,
		void* ignoredUser,
		bool airborneMove)
	{
		if (horizontalMove.LengthSquared() < kMinMoveLengthSq)
		{
			return startPosition;
		}

		// 以前は「残り移動 = 入力移動 - 実際に動いた量」を再度Sweepしていた。
		// 壁に沿って滑った場合、残り移動に再び壁へ押し込む成分が戻るため、角・段差・急坂で
		// 1フレーム内に「滑る→戻る→また当たる」を繰り返し、引っかかりや震えの原因になっていた。
		// SlideMoveWithCapsule側で一度だけ安全位置＋壁沿い移動まで処理するため、ここでは再反復しない。
		(void)kHorizontalMoveMaxIterations;
		return MoveHorizontalSingleStep(player, startPosition, horizontalMove, ignoredUser, airborneMove);
	}
	}

	MathVector3 ReadMoveInput()
	{
		MathVector3 input(0.0f, 0.0f, 0.0f);
		if (KEY.ButtonPush('A') || KEY.ButtonPush(VK_LEFT))  input.x -= 1.0f;
		if (KEY.ButtonPush('D') || KEY.ButtonPush(VK_RIGHT)) input.x += 1.0f;
		if (KEY.ButtonPush('W') || KEY.ButtonPush(VK_UP))    input.z += 1.0f;
		if (KEY.ButtonPush('S') || KEY.ButtonPush(VK_DOWN))  input.z -= 1.0f;

		// パッド: 左スティック（倒した量で歩く速さが変わる）と十字キー。
		if (KEY.ControllerButtonPush(XINPUT_GAMEPAD_DPAD_LEFT))  input.x -= 1.0f;
		if (KEY.ControllerButtonPush(XINPUT_GAMEPAD_DPAD_RIGHT)) input.x += 1.0f;
		if (KEY.ControllerButtonPush(XINPUT_GAMEPAD_DPAD_UP))    input.z += 1.0f;
		if (KEY.ControllerButtonPush(XINPUT_GAMEPAD_DPAD_DOWN))  input.z -= 1.0f;
		float stickX = 0.0f, stickY = 0.0f;
		KEY.GetLeftStick(stickX, stickY);
		input.x += stickX;
		input.z += stickY;

		const float lenSq = input.LengthSquared();
		if (lenSq > 1.0f)
		{
			input.Normalize();
		}
		return input;
	}
	namespace
	{


	struct CameraMoveBasis
	{
		MathVector3 right{ 1.0f, 0.0f, 0.0f };
		MathVector3 forward{ 0.0f, 0.0f, 1.0f };
		bool valid = false;
	};

	CameraMoveBasis MakeCameraMoveBasisFromCamera(const cmp_PlayerCamera& camera)
	{
		CameraMoveBasis basis{};
		const auto rotation = DirectX::SimpleMath::Matrix::CreateRotationY(camera.m_yaw);

		// sys_PlayerCamera.cpp と同じ基準で、ターゲットからカメラへ向かう水平オフセットを作る。
		// Place Camera Behind Target がONなら、yaw=0 のカメラはプレイヤーの -Z 側にいる。
		const MathVector3 baseCameraOffset = camera.m_placeBehindTarget
			? MathVector3(0.0f, 0.0f, -1.0f)
			: MathVector3(0.0f, 0.0f, 1.0f);
		MathVector3 targetToCamera = MathVector3::Transform(baseCameraOffset, rotation);
		MathVector3 cameraRight = MathVector3::Transform(MathVector3::Right, rotation);
		targetToCamera.y = 0.0f;
		cameraRight.y = 0.0f;

		if (targetToCamera.LengthSquared() < kMinDirectionLengthSq || cameraRight.LengthSquared() < kMinDirectionLengthSq)
		{
			return basis;
		}

		targetToCamera.Normalize();
		cameraRight.Normalize();

		// Wキーは「カメラが見ている水平前方」へ進ませる。
		// これはターゲットからカメラへの方向ではなく、その反対方向。
		basis.forward = -targetToCamera;
		basis.right = cameraRight;
		basis.valid = true;
		return basis;
	}

	CameraMoveBasis ResolveCameraMoveBasis(ECS::World& world, ECS::Entity playerEntity)
	{
		if (const auto* ownCamera = world.Get<cmp_PlayerCamera>(playerEntity))
		{
			if (ownCamera->enabled)
			{
				return MakeCameraMoveBasisFromCamera(*ownCamera);
			}
		}

		CameraMoveBasis result{};
		world.View<cmp_PlayerCamera>(
			[&](ECS::Entity cameraEntity, cmp_PlayerCamera& camera)
			{
				if (result.valid || !camera.enabled)
				{
					return;
				}

				// PlayerCameraがPlayerと同じEntityにある場合は、そのPlayer専用として扱う。
				if (world.Has<cmp_Player>(cameraEntity) && cameraEntity.index != playerEntity.index)
				{
					return;
				}

				result = MakeCameraMoveBasisFromCamera(camera);
			});

		return result;
	}

	MathVector3 ResolveMoveDirection(ECS::World& world, ECS::Entity entity, const cmp_Player& player, const MathVector3& input)
	{
		if (!player.m_cameraRelativeMove || input.LengthSquared() < kMinMoveLengthSq)
		{
			return input;
		}

		const CameraMoveBasis basis = ResolveCameraMoveBasis(world, entity);
		if (!basis.valid)
		{
			return input;
		}

		MathVector3 moveDirection = basis.right * input.x + basis.forward * input.z;
		moveDirection.y = 0.0f;
		const float lenSq = moveDirection.LengthSquared();
		if (lenSq > 1.0f)
		{
			moveDirection.Normalize();
		}
		else if (lenSq < kMinMoveLengthSq)
		{
			return MathVector3(0.0f, 0.0f, 0.0f);
		}

		return moveDirection;
	}


	float NormalizeAngleRadians(float angle)
	{
		if (!std::isfinite(angle))
		{
			return 0.0f;
		}

		angle = std::fmod(angle + kPi, kTwoPi);
		if (angle < 0.0f)
		{
			angle += kTwoPi;
		}
		return angle - kPi;
	}

	float MoveAngleToward(float current, float target, float maxStep)
	{
		const float delta = NormalizeAngleRadians(target - current);
		const float absDelta = std::fabs(delta);
		if (absDelta <= maxStep)
		{
			return NormalizeAngleRadians(target);
		}

		return NormalizeAngleRadians(current + std::copysign(maxStep, delta));
	}

	void RotateTransformToMoveDirection(ECS::TransformComponent& transform, const cmp_Player& player, const MathVector3& moveDirection, float dt)
	{
		if (!player.m_rotateToMoveDirection || moveDirection.LengthSquared() < kMinMoveLengthSq)
		{
			return;
		}

		// 移動方向そのものは変更しない。見た目のモデル正面だけが逆向きなので180度補正する。
		const float targetYaw = NormalizeAngleRadians(
			std::atan2(moveDirection.x, moveDirection.z) +
			kPi +
			DirectX::XMConvertToRadians(player.m_modelForwardYawOffsetDeg));

		float nextYaw = targetYaw;
		if (player.m_smoothRotateToMoveDirection && player.m_rotateToMoveDirectionSpeedDeg > 0.0f && dt > 0.0f)
		{
			const float currentYaw = NormalizeAngleRadians(transform.transform.rotation.y);
			const float snapAngle = DirectX::XMConvertToRadians((std::max)(0.0f, player.m_rotateToMoveDirectionSnapAngleDeg));
			const float maxStep = DirectX::XMConvertToRadians(player.m_rotateToMoveDirectionSpeedDeg) * dt;
			const float delta = std::fabs(NormalizeAngleRadians(targetYaw - currentYaw));
			nextYaw = (delta <= snapAngle) ? targetYaw : MoveAngleToward(currentYaw, targetYaw, maxStep);
		}

		if (std::fabs(NormalizeAngleRadians(nextYaw - transform.transform.rotation.y)) <= kRotationWriteEpsilon)
		{
			return;
		}

		transform.transform.rotation.y = nextYaw;
		transform.transform.matrixMode = false;
		transform.transform.MarkDirty();
		transform.dirty = true;
	}

	}

	bool IsStagePresentationInputGateLocked(ECS::World& world)
	{
		// Time.Manipulation.LockInput is primarily the time-operation UI gate.
		// Pickup presentations and other gameplay events also use it, so the gate
		// alone must never be treated as a global Player movement lock.
		// Stage opening is the case where the scene is globally stopped (RunOnly)
		// while the gate is locked; that combination is the dedicated presentation
		// latch used to keep gravity/input from advancing before StageStart begins.
		bool inputGateLocked = false;
		world.ViewAll<ECS::cmp_TimeController>([&](ECS::Entity, ECS::cmp_TimeController& controller)
			{
				if (!controller.enabled) return;
				if (!controller.runtimeInputGateAllowed) inputGateLocked = true;
			});
		if (!inputGateLocked) return false;

		const ECS::SystemPhaseMask stopped = world.GetGloballyStoppedUpdatePhases();
		const ECS::SystemPhaseMask gameplayPhases =
			ECS::PhaseBit(ECS::SystemPhase::PreUpdate) |
			ECS::PhaseBit(ECS::SystemPhase::Update) |
			ECS::PhaseBit(ECS::SystemPhase::PostUpdate);
		return (stopped & gameplayPhases) != ECS::SystemPhaseMask_None;
	}
	namespace
	{

	bool IsStageStartPresentationMotionActiveOrPending(ECS::World& world, ECS::Entity entity)
	{
		auto* renderer = world.Get<ECS::cmp_ModelRenderer>(entity);
		if (!renderer) return false;

		const auto* cue = renderer->FindMotionCue("StageStart");
		if (!cue || !cue->enabled) return false;
		// Motion.PlayCueはNodeGraph側でrequestPlayを立て、ModelAnimatorが後段で実再生する。
		// その1フレームも物理を進めると低FPS時に開始位置から大きく落ちるためPendingもHold対象にする。
		if (cue->requestPlay) return true;

		const int animationIndex = renderer->ResolveMotionCueAnimationIndex(*cue);
		if (animationIndex < 0) return false;
		auto work = renderer->GetModelWorkShared();
		if (!work || work->GetCurrentAnimationIndex() != animationIndex) return false;
		return cue->loop || !work->IsCurrentAnimationFinished();
	}

	bool IsFinitePosition(const MathVector3& position)
	{
		return std::isfinite(position.x) &&
			std::isfinite(position.y) &&
			std::isfinite(position.z);
	}

	bool IsFiniteMatrix(const Math::Matrix& matrix)
	{
		DirectX::XMFLOAT4X4 values{};
		DirectX::XMStoreFloat4x4(&values, static_cast<DirectX::XMMATRIX>(matrix));
		const float* element = &values._11;
		for (int i = 0; i < 16; ++i)
		{
			if (!std::isfinite(element[i])) return false;
		}
		return true;
	}
	}

	MathVector3 GetTransformWorldPosition(
		ECS::World& world,
		ECS::Entity entity,
		const ECS::TransformComponent& transform)
	{
		// PlayerはTransformHierarchySystemより後に親やInspector値が変更される場合がある。
		// キャッシュ済みworldではなく、現在のLocal行列と親階層から毎回正しいWorldを作る。
		if (entity.IsValid() && world.IsAlive(entity))
		{
			const Math::Matrix freshWorld = ECS::EntityTransformUtility::BuildFreshWorld(world, entity);
			const MathVector3 freshPosition = freshWorld.Translation();
			if (IsFinitePosition(freshPosition)) return freshPosition;
		}

		const MathVector3 cachedWorldPosition = transform.world.Translation();
		if (IsFinitePosition(cachedWorldPosition)) return cachedWorldPosition;
		return transform.transform.position;
	}
	bool WriteTransformWorldPosition(
		ECS::World& world,
		ECS::Entity entity,
		ECS::TransformComponent& transform,
		const MathVector3& worldPosition)
	{
		if (!IsFinitePosition(worldPosition)) return false;

		Math::Matrix currentWorldMatrix = ECS::EntityTransformUtility::BuildFreshWorld(world, entity);
		if (!IsFiniteMatrix(currentWorldMatrix)) currentWorldMatrix = transform.world;
		if (!IsFiniteMatrix(currentWorldMatrix))
		{
			currentWorldMatrix = transform.transform.GetLocalMatrixSM();
		}

		const MathVector3 currentWorld = currentWorldMatrix.Translation();
		const MathVector3 delta = worldPosition - currentWorld;
		if (!transform.dirty && !transform.transform.dirty && delta.LengthSquared() <= kTransformWriteEpsilonSq)
		{
			return false;
		}

		const bool hasValidParent =
			transform.hasParent &&
			transform.parent.IsValid() &&
			transform.parent != entity &&
			world.IsAlive(transform.parent) &&
			world.Has<ECS::TransformComponent>(transform.parent);

		if (hasValidParent)
		{
			// 回転・Scale・親由来のShearを崩さず、World平行移動成分だけを更新する。
			// 以前はTRSモードへ強制変換し、古いparent.worldでLocal座標を逆算していたため、
			// F5直後や親の値を変更したFrameにPlayerが別位置へ跳ぶことがあった。
			Math::Matrix desiredWorld = currentWorldMatrix;
			desiredWorld._41 = worldPosition.x;
			desiredWorld._42 = worldPosition.y;
			desiredWorld._43 = worldPosition.z;
			desiredWorld._44 = 1.0f;

			const Math::Matrix parentWorld = ECS::EntityTransformUtility::BuildFreshWorld(world, transform.parent);
			const float determinant = parentWorld.Determinant();
			if (!IsFiniteMatrix(parentWorld) || !std::isfinite(determinant) || std::fabs(determinant) <= 1.0e-8f)
			{
				return false;
			}

			const Math::Matrix localMatrix = desiredWorld * parentWorld.Invert();
			if (!IsFiniteMatrix(localMatrix)) return false;

			transform.transform.SetLocalMatrix(localMatrix);
			transform.world = desiredWorld;
		}
		else
		{
			// 親なしPlayerは従来通りTRSを直接更新する。
			transform.transform.position = worldPosition;
			transform.transform.matrixMode = false;
			transform.transform.hasMatrixModeTRSSnapshot = false;
			transform.transform.MarkDirty();
			transform.world = transform.transform.GetLocalMatrixSM();
		}

		transform.dirty = true;
		return true;
	}
	namespace
	{
	// 1回の UpdateCharacterController の間、各段階が共有する状態。
	struct ControllerFrame
	{
		ECS::World& world;
		ECS::Entity entity;
		cmp_Player& player;
		void* ignoredUser = nullptr;
		// 横移動は安定化した dt、縦の弾道は実経過時間で進める。
		float dt = 0.0f;
		float verticalDt = 0.0f;
		bool wasGroundedAtFrameStart = false;
		bool jumpProfileAtFrameStart = false;
		bool jumpedThisFrame = false;
		// ジャンプボタンを押し続けているか。浮遊感の滑空に使う。
		bool jumpHeld = false;
		bool landedByBoundedFall = false;
		// このフレームの前に、動く床・壁に運ばれた / 押された。
		bool movedByMover = false;
		// ジャンプ中に、このフレームの重力が動かしてよい最も低い Y。
		float lowestAuthorizedAirborneY = 0.0f;
		// 直近の床 Probe 結果と、その Probe を撃った位置。位置が変わらなければ同じ床 Ray を撃ち直さない。
		GroundProbeResult lastGround{};
		MathVector3 lastGroundPosition{};
	};

	void ClearJumpState(cmp_Player& player)
	{
		player.m_jumpGravityProfileActive = false;
		player.m_jumpAirTimeSeconds = 0.0f;
		player.m_jumpDescendingTimeSeconds = 0.0f;
	}

	// 演出や地面の準備を待つ間、重力も進めずにその場へ留める。
	void HoldControllerInPlace(cmp_Player& player)
	{
		player.m_verticalVelocity = 0.0f;
		PlayerFloatMotion::ResetMotion(player);
		ClearJumpState(player);
		player.m_groundRuntimeBallisticFallbackActive = false;
		player.m_hitWall = false;
		player.m_lastGroundHitDistance = -1.0f;
		player.m_debugVerticalSimulationDt = 0.0f;
		player.m_debugVerticalAcceleration = 0.0f;
		player.m_debugVerticalMoveY = 0.0f;
	}

	// Probe で見つけた床へ足を合わせて接地させる。
	void SnapToProbedGround(cmp_Player& player, MathVector3& position, const GroundProbeResult& ground)
	{
		SnapFootToGround(player, position, ground.groundY);
		player.m_verticalVelocity = 0.0f;
		player.m_grounded = true;
		player.m_groundNormal = ground.normal;
		player.m_lastGroundHitDistance = ground.distance;
		player.m_runtimeGroundUser = ground.user;
	}

	void LeaveGround(cmp_Player& player)
	{
		player.m_grounded = false;
		InvalidateStableGround(player);
		player.m_groundNormal = { 0.0f, 1.0f, 0.0f };
		player.m_runtimeGroundUser = nullptr;
	}

	bool IsPresentationHoldingController(ECS::World& world, ECS::Entity entity)
	{
		// Terrain/Camera/Fogなどの初期描画準備が完了する前にPlayerだけ落下・移動すると、
		// StageStartをReady待ちにした分だけ開始位置がずれる。見た目の準備中はCharacterController
		// だけを保持し、Renderer/Camera等の準備処理は通常通り進める。
		if (!SceneManager::Instance().IsCurrentScenePresentationReady(&world))
			return true;

		// StageStartは「演出用の一時停止」で、通常の重力停止とは分離する。
		// Player Entity自体は動かしたままなのでCamera / Debug Wire / ModelAnimatorは更新を続ける。
		// ただし開始MotionのPending～完了まではCharacterControllerだけ座標を保持し、
		// 空中配置でもJump/Fall Motionと重力がStageStartを上書きしないようにする。
		return IsStagePresentationInputGateLocked(world) &&
			IsStageStartPresentationMotionActiveOrPending(world, entity);
	}

	bool TryHoldAtSpawnUntilGroundReady(cmp_Player& player, bool groundRuntimeReady)
	{
		// ステージ開始直後（まだ一度も接地していない間）に地面のColliderが間に合っていなければ、その場で待つ。
		// 地形の Static Mesh Collider は低優先度の別スレッドで作るため、リトライ直後やDebugビルドでは数秒かかる。
		// 重力を進め続けると地面より先に落下死判定（Y=-6）へ入り、倒れる → 読み込み直す → また落ちる、を繰り返して
		// リトライ画面から抜けられなくなる。空中に置いたPlayerがずっと浮いたままにならないよう、待つのは上限まで。
		constexpr float kMaxSpawnGroundHoldSeconds = 10.0f;
		if (groundRuntimeReady || player.m_groundInitialized ||
			player.m_groundRuntimeSpawnHoldSeconds >= kMaxSpawnGroundHoldSeconds)
			return false;

		if (Debug::CpuScopeProfiler::IsEnabled() && player.m_groundRuntimeSpawnHoldSeconds <= 0.0f)
			Debug::CpuScopeProfiler::Record("Event/Player holding at spawn until ground collider", 1.0);
		player.m_groundRuntimeSpawnHoldSeconds += std::clamp(std::isfinite(DELTA_TIME) ? DELTA_TIME : 0.0f, 0.0f, 0.1f);
		return true;
	}

	// 地面の Collider を待たずに落ち始めた区間を記録し、Collider が用意できた時に通り抜けた床へ戻す。
	void TrackGroundRuntimeFallback(ControllerFrame& f, MathVector3& position, bool groundRuntimeReady)
	{
		cmp_Player& player = f.player;
		if (Debug::CpuScopeProfiler::IsEnabled() && groundRuntimeReady == player.m_groundRuntimeBallisticFallbackActive)
		{
			// 地面のColliderを待ちながら落ち始めた / 地面が用意できた瞬間を、高さと一緒に残す。
			char info[96];
			std::snprintf(info, sizeof(info), "y=%.2f vy=%.2f", position.y, player.m_verticalVelocity);
			Debug::CpuScopeProfiler::Record(groundRuntimeReady ? "Event/Player ground collider ready" : "Event/Player falling before ground collider", 1.0, info);
		}
		if (!groundRuntimeReady)
		{
			if (!player.m_groundRuntimeBallisticFallbackActive)
			{
				player.m_groundRuntimeBallisticFallbackActive = true;
				player.m_groundRuntimeBallisticStartFootY = GetFootY(player, position);
			}
			return;
		}
		if (!player.m_groundRuntimeBallisticFallbackActive)
			return;

		// Collision may have become queryable after this player already moved through the future
		// floor. Ray from the foot height where the unverified fall began down through the current
		// foot position. Only recover a surface that was actually crossed; a floor still below us
		// remains an ordinary ballistic landing.
		const float currentFootY = GetFootY(player, position);
		const float startFootY = (std::max)(player.m_groundRuntimeBallisticStartFootY, currentFootY);
		MathVector3 recoveryProbePosition = position;
		recoveryProbePosition.y += startFootY - currentFootY;
		const float crossedDistance = (std::max)(0.0f, startFootY - currentFootY);
		const GroundProbeResult recoveryGround = ProbeGroundAtOffset(
			player, recoveryProbePosition, MathVector3(0.0f, 0.0f, 0.0f), f.ignoredUser,
			crossedDistance + (std::max)(2.0f, player.m_initialGroundSearchDistance));
		player.m_groundRuntimeBallisticFallbackActive = false;
		if (recoveryGround.hit && recoveryGround.walkable &&
			recoveryGround.groundY <= startFootY + kGroundPenetrationTolerance &&
			currentFootY <= recoveryGround.groundY + kGroundPenetrationTolerance)
		{
			SnapToProbedGround(player, position, recoveryGround);
			player.m_groundInitialized = true;
		}
	}

	void BeginControllerFrame(ControllerFrame& f, const MathVector3& position)
	{
		cmp_Player& player = f.player;
		f.wasGroundedAtFrameStart = player.m_grounded;
		f.jumpProfileAtFrameStart = player.m_jumpGravityProfileActive;
		f.lowestAuthorizedAirborneY = position.y;
		player.m_debugControllerFrameStartY = position.y;
		player.m_debugControllerFrameEndY = position.y;
		player.m_debugAuthorizedMinY = position.y;
		player.m_debugVerticalSimulationDt = f.verticalDt;
		player.m_debugVerticalAcceleration = 0.0f;
		player.m_debugVerticalMoveY = 0.0f;
		player.m_debugAirborneVerticalGuardTriggered = false;
		player.m_debugLastLandingMode = 0;
	}

	// フレーム冒頭の床確認。接地を維持できるかを決め、できれば床へ足を合わせる。
	void ResolveFrameStartGround(ControllerFrame& f, MathVector3& position)
	{
		cmp_Player& player = f.player;
		const bool initialGroundProbe = !player.m_groundInitialized;
		const float initialGroundSearch = initialGroundProbe
			? (std::max)(0.0f, player.m_initialGroundSearchDistance)
			: 0.0f;

		// On the very first controller frame, probe from a little above the authored spawn point.
		// This recovers safely when the saved foot position is a few centimeters inside a Terrain
		// triangle, while keeping the actual Transform unchanged until a real floor is confirmed.
		constexpr float kInitialGroundProbeLift = 0.75f;
		MathVector3 probePosition = position;
		if (initialGroundProbe) probePosition.y += kInitialGroundProbeLift;
		const GroundProbeResult ground = ProbeGroundSupport(
			player, probePosition, f.ignoredUser, MathVector3(0.0f, 0.0f, 0.0f),
			initialGroundSearch + (initialGroundProbe ? kInitialGroundProbeLift : 0.0f));
		// InitialGroundSearchDistance is a SEARCH range, not a snap permission. The old code reused
		// the whole search distance as initialSnapLimit, so a player several metres above a valid
		// floor could be teleported straight to it instead of falling. Only contact-scale correction
		// is allowed here; every larger gap is airborne and goes through the ballistic solver below.
		const float initialSnapLimit = initialGroundProbe
			? (std::max)(kAirGroundSnapDistance, player.m_groundSnapStableEpsilon * 2.0f)
			: ResolveGroundSnapLimit(player, f.wasGroundedAtFrameStart);
		bool closeToGround = false;
		if (initialGroundProbe)
		{
			const float footY = GetFootY(player, position);
			const float deltaToGround = footY - ground.groundY;
			const float penetrationRecovery = (std::max)(kInitialGroundProbeLift, player.m_stepHeight + 0.25f);
			closeToGround = ground.hit && ground.walkable &&
				deltaToGround >= -penetrationRecovery && deltaToGround <= initialSnapLimit;
		}
		else
		{
			// Broad support probes are for KEEPING an already-grounded player on stairs/slopes.
			// They must never promote an airborne player back to grounded: an outer foot ray can
			// see a nearby rock/ledge before the center foot reaches it and create an early snap.
			closeToGround = f.wasGroundedAtFrameStart &&
				!player.m_jumpGravityProfileActive &&
				CanSnapToGround(player, position, ground, initialSnapLimit);
		}

		// If the player was already standing and the floor query disappears only because a static
		// Terrain/TriMesh collider is being rebuilt asynchronously, do not convert that one-frame
		// runtime hole into a real fall. Re-scan readiness only on a missed support probe, so normal
		// grounded frames keep the fast cached path. A genuine ledge with all colliders ready still
		// becomes airborne immediately.
		const bool preserveGroundDuringColliderWarmup =
			!closeToGround &&
			f.wasGroundedAtFrameStart &&
			!player.m_jumpGravityProfileActive &&
			player.m_verticalVelocity <= 0.0f &&
			!ScanGroundRuntimeReady(f.world, player);

		player.m_grounded =
			(closeToGround && player.m_verticalVelocity <= 0.0f) ||
			preserveGroundDuringColliderWarmup;
		if (closeToGround && player.m_grounded)
		{
			SnapToProbedGround(player, position, ground);
		}
		else if (preserveGroundDuringColliderWarmup)
		{
			// Keep the authored/current foot height until the physical ground body is queryable again.
			// This is only used for an already-grounded player; airborne spawns still fall normally.
			player.m_verticalVelocity = 0.0f;
		}
		else
		{
			LeaveGround(player);
		}
		// The startup probe is a one-frame placement correction only. Never keep the controller in
		// an "initial" state waiting for a floor to enter a short ray range: that creates a deadlock
		// because gravity is exactly what must move the player into that range.
		player.m_groundInitialized = true;

		if (player.m_grounded)
			ClearJumpState(player);

		// ground はこの位置(XZ)の床結果。SnapでYだけ合わせた後も同じ床結果を再利用できる。
		f.lastGround = ground;
		f.lastGroundPosition = position;
	}

	bool TryStartJump(cmp_Player& player, bool allowInput)
	{
		// 自動操縦（計測用）のジャンプも同じ入口から。
		const bool jumpRequested = allowInput && (KEY.ButtonOne(VK_SPACE) || KEY.ControllerButtonOne(XINPUT_GAMEPAD_A) || GameSharedState::ConsumeDebugPlayerJump());
		if (!jumpRequested || !player.m_grounded)
			return false;

		player.m_verticalVelocity = player.m_jumpPower;
		player.m_grounded = false;
		player.m_jumpGravityProfileActive = true;
		player.m_jumpAirTimeSeconds = 0.0f;
		player.m_jumpDescendingTimeSeconds = 0.0f;
		InvalidateStableGround(player);
		// ジャンプしたことは呼び出し側がノードへ知らせる（Player.Jumped）。
		return true;
	}

	MathVector3 ResolveFrameMoveDirection(ControllerFrame& f, bool allowInput)
	{
		const MathVector3 input = allowInput && f.player.m_inputMoveEnabled
			? ReadMoveInput() : MathVector3(0.0f, 0.0f, 0.0f);
		MathVector3 moveDirection = ResolveMoveDirection(f.world, f.entity, f.player, input);
		// 自動操縦（計測用 sys_BenchAutopilot）。有効な間は、ワールド座標の向きで移動入力を置き換える。
		float apX = 0.0f, apZ = 0.0f;
		if (allowInput && GameSharedState::GetDebugAutopilotMove(apX, apZ))
		{
			moveDirection = MathVector3(apX, 0.0f, apZ);
			if (moveDirection.LengthSquared() > 1.0f) moveDirection.Normalize();
		}
		return moveDirection;
	}

	// 横移動（壁ずり・段差）を行い、接地していれば移動先の床へ追従させる。実際に使った移動量を返す。
	MathVector3 MoveHorizontallyAndFollowGround(ControllerFrame& f, MathVector3& position, const MathVector3& moveDirection)
	{
		cmp_Player& player = f.player;
		const float control = (player.m_grounded || f.jumpedThisFrame || f.wasGroundedAtFrameStart)
			? 1.0f
			: std::clamp(player.m_airControl, 0.0f, 4.0f);
		// 目標の速さは従来と同じ（入力の向き × 移動速度 × 空中操作）。浮遊感が有効なら、そこへ慣性で寄せる。
		MathVector3 targetVelocity = moveDirection * (player.m_moveSpeed * control);
		targetVelocity.y = 0.0f;
		const bool hasMoveInput = moveDirection.LengthSquared() >= kMinMoveLengthSq;
		const bool airborneForInertia = !player.m_grounded && !f.jumpedThisFrame;
		const MathVector3 velocity = PlayerFloatMotion::StepHorizontalVelocity(
			player, targetVelocity, hasMoveInput, airborneForInertia, f.dt);
		MathVector3 horizontalMove = velocity * f.dt;
		horizontalMove.y = 0.0f;
		horizontalMove = ClipMoveIntoCachedWall(player, horizontalMove, f.dt);
		// 壁で削られた分は速さからも捨てる。残すと壁へ押し付け続け、離れた瞬間に飛び出す。
		if (f.dt > 1.0e-6f)
			player.m_runtimeHorizontalVelocity = MakeFloat3(horizontalMove / f.dt);

		const bool wasGroundedBeforeHorizontal = player.m_grounded;
		const bool airborneHorizontalMove = f.jumpedThisFrame || !player.m_grounded || player.m_verticalVelocity > 0.0f;
		position = MoveHorizontalWithStep(player, position, horizontalMove, f.ignoredUser, airborneHorizontalMove);

		// 移動結果が同じ位置なら、フレーム冒頭と全く同じ床Rayをもう一度撃たない。
		const GroundProbeResult afterHorizontalGround = IsSameGroundProbePosition(position, f.lastGroundPosition)
			? f.lastGround
			: ProbeGroundSupport(player, position, f.ignoredUser, horizontalMove);
		bool snappedAfterHorizontal = false;
		if (wasGroundedBeforeHorizontal &&
			!f.jumpedThisFrame && !player.m_jumpGravityProfileActive && player.m_verticalVelocity <= 0.0f)
		{
			const float snapLimit = ResolveGroundSnapLimit(player, true);
			if (CanFollowGroundAfterHorizontalMove(player, position, afterHorizontalGround, wasGroundedBeforeHorizontal, snapLimit))
			{
				SnapToProbedGround(player, position, afterHorizontalGround);
				snappedAfterHorizontal = true;
			}
		}

		if (!snappedAfterHorizontal && wasGroundedBeforeHorizontal && !f.jumpedThisFrame)
		{
			// A real ledge must start falling immediately, but an async Terrain/TriMesh rebuild can
			// temporarily remove the floor from Bullet for a few frames. Re-check the actual collider
			// set only on this miss and preserve Y while a ground candidate is still pending.
			if (!ScanGroundRuntimeReady(f.world, player))
			{
				player.m_grounded = true;
				player.m_verticalVelocity = 0.0f;
			}
			else
			{
				LeaveGround(player);
			}
		}

		// afterHorizontalGround はこの位置で取得済み。以降に実座標が変わらなければ最終床確認でも再利用する。
		f.lastGround = afterHorizontalGround;
		f.lastGroundPosition = position;
		return horizontalMove;
	}

	// 一定重力の弾道を segmentDt だけ進めた時の移動量と終速度。
	void IntegrateBallisticSegment(const cmp_Player& player, float segmentDt, float acceleration, float& outMoveY, float& outEndVelocity)
	{
		// Normal jump/fall stays under constant gravity. The previous hard terminal-speed
		// branch changed a long fall into exactly constant distance-per-frame once -35 m/s
		// was reached, which looked like periodic stepping. Keep only an emergency ceiling
		// far outside normal gameplay so the visible trajectory remains a parabola.
		constexpr float kEmergencyFallSpeed = -120.0f;
		const float configuredEmergency = std::clamp(player.m_terminalFallSpeed, kEmergencyFallSpeed, -1.0f);
		const float emergencyLimit = (std::min)(configuredEmergency, -80.0f);
		const float startVelocity = (std::max)(player.m_verticalVelocity, emergencyLimit);
		outMoveY = 0.0f;
		outEndVelocity = startVelocity;
		if (segmentDt <= 0.0f) return;

		outMoveY = startVelocity * segmentDt + 0.5f * acceleration * segmentDt * segmentDt;
		outEndVelocity = startVelocity + acceleration * segmentDt;
		if (!std::isfinite(outEndVelocity)) outEndVelocity = emergencyLimit;
		outEndVelocity = (std::max)(outEndVelocity, emergencyLimit);
	}

	// 下向きの弾道移動 moveY の間に足が届く床を探す。
	GroundProbeResult ProbeFallGround(const ControllerFrame& f, const MathVector3& position, const MathVector3& verticalTarget, float moveY)
	{
		const cmp_Player& player = f.player;
		GroundProbeResult fallGround = ProbeGroundDuringFallAtOffset(
			player, position, MathVector3(0.0f, 0.0f, 0.0f), moveY, f.ignoredUser);
		if (fallGround.hit)
			return fallGround;

		// The exact center-foot ray is cheap and remains the primary landing test. If it misses,
		// sweep the player capsule through the same ballistic displacement. This closes small
		// triangle seams/edge gaps without widening normal ground snap or landing on a side ledge.
		Physics::RaycastHit capsuleGroundHit{};
		if (CastPlayerGroundCapsule(player, position, verticalTarget, f.ignoredUser, capsuleGroundHit) &&
			IsWalkableGround(player, capsuleGroundHit.normal))
		{
			const float currentFootY = GetFootY(player, position);
			const float predictedFootY = currentFootY + moveY;
			if (capsuleGroundHit.point.y <= currentFootY + kGroundPenetrationTolerance &&
				capsuleGroundHit.point.y >= predictedFootY - kGroundPenetrationTolerance)
			{
				fallGround.hit = true;
				fallGround.walkable = true;
				fallGround.groundY = capsuleGroundHit.point.y;
				fallGround.distance = (std::max)(0.0f, -moveY) * std::clamp(capsuleGroundHit.fraction, 0.0f, 1.0f);
				fallGround.normal = capsuleGroundHit.normal;
				fallGround.user = capsuleGroundHit.user;
			}
		}
		if (fallGround.hit && fallGround.walkable)
			return fallGround;

		// 高い段の縁に乗った時の取りこぼし対策。
		// 中央の足が縁の外（ずっと下の地面の上）にあり、足元の球だけが縁の角に乗っていると、
		// 中央の Ray は床を拾わず、Capsule の掃引は角の斜めの法線しか返さないので「歩けない面」になる。
		// すると着地できないまま毎フレーム落ちて角へめり込み、押し出しで元の高さへ戻される。
		// 空中のままなのでジャンプもできず、縁の上で動けなくなっていた。
		// そこで足元の円の内側にも同じ下向きの Ray を飛ばす。どの Ray もこのフレームの落下量の範囲だけを見るので、
		// 離れた床へ早めに吸い付くことはない（足元の形が実際にこのフレームで床を通り過ぎた時だけ着地する）。
		const float ringRadius = ResolveGroundProbeRadius(player) * 0.75f;
		if (ringRadius > 1.0e-3f)
		{
			constexpr float kDiagonal = 0.70710678f;
			const MathVector3 offsets[8]{
				MathVector3(1.0f, 0.0f, 0.0f), MathVector3(-1.0f, 0.0f, 0.0f),
				MathVector3(0.0f, 0.0f, 1.0f), MathVector3(0.0f, 0.0f, -1.0f),
				MathVector3(kDiagonal, 0.0f, kDiagonal), MathVector3(-kDiagonal, 0.0f, kDiagonal),
				MathVector3(kDiagonal, 0.0f, -kDiagonal), MathVector3(-kDiagonal, 0.0f, -kDiagonal),
			};
			for (const MathVector3& dir : offsets)
			{
				const GroundProbeResult candidate = ProbeGroundDuringFallAtOffset(
					player, position, dir * ringRadius, moveY, f.ignoredUser);
				if (!candidate.hit || !candidate.walkable) continue;
				// 一番高い床（最初に触れる床）を使う。
				if (!fallGround.walkable || candidate.groundY > fallGround.groundY) fallGround = candidate;
			}
		}
		return fallGround;
	}

	void LandFromFall(ControllerFrame& f, MathVector3& position, const GroundProbeResult& fallGround, float moveY, float endVelocity)
	{
		cmp_Player& player = f.player;
		// The floor may only stop motion inside the displacement gravity authorized this frame.
		// Moving by the measured foot-to-floor distance is exact spatial collision resolution,
		// not a ground snap; the value is clamped to this frame's ballistic travel.
		const float currentFootY = GetFootY(player, position);
		const float downwardTravel = (std::max)(0.0f, -moveY);
		const float distanceToFloor = std::clamp(currentFootY - fallGround.groundY, 0.0f, downwardTravel);
		position.y -= distanceToFloor;
		// 着地の「とん」。段差を少し降りただけの小さな落下では鳴らさず、強く落ちたほど大きく。
		const float impactSpeed = std::fabs(endVelocity);
		// 勢いのある着地。音などはノード（Player.Landed の受信ノード）が出す。
		if (impactSpeed > 3.0f) NODEGRAPH_SIGNAL(f.world, f.entity, PlayerSignals::PlayerLanded);
		player.m_stableGroundY = fallGround.groundY;
		player.m_stableGroundYValid = true;
		player.m_verticalVelocity = 0.0f;
		player.m_grounded = true;
		ClearJumpState(player);
		player.m_groundNormal = fallGround.normal;
		player.m_lastGroundHitDistance = fallGround.distance;
		player.m_runtimeGroundUser = fallGround.user;
		f.landedByBoundedFall = true;
		player.m_debugLastLandingMode = 1;
	}

	// 空中の縦移動。床・天井との衝突を含めて、このフレームの経過時間ぶん弾道を進める。
	void SimulateVerticalMotion(ControllerFrame& f, MathVector3& position)
	{
		cmp_Player& player = f.player;
		// Vertical motion is solved from the ballistic equation for the elapsed frame time.
		// Do NOT run a fixed 60 Hz position loop here: this engine renders only once after Update and
		// has no transform interpolation between those internal ticks, so fixed substeps become a
		// visible staircase.  Collision is continuous (sweep/ray) and only the apex can split a frame.
		if (player.m_jumpGravityProfileActive)
		{
			player.m_jumpAirTimeSeconds = (std::min)(10.0f, player.m_jumpAirTimeSeconds + f.verticalDt);
		}

		float verticalTimeRemaining = f.verticalDt;
		for (int verticalPhase = 0; verticalPhase < 2 && verticalTimeRemaining > 1.0e-6f && !player.m_grounded; ++verticalPhase)
		{
			// 浮遊感: 頂点で重力を弱め、落下は最高速度へなめらかに近づける（OFFなら一定重力）。
			const float acceleration = PlayerFloatMotion::ResolveVerticalAcceleration(player, player.m_verticalVelocity);
			player.m_debugVerticalAcceleration = acceleration;
			float phaseDt = verticalTimeRemaining;

			// A frame can straddle the apex. Split exactly at v=0 so an upward ceiling sweep and a
			// downward floor sweep never get collapsed into one net displacement. This is not a fixed
			// timestep; it is the single physical event where the direction actually changes.
			if (player.m_verticalVelocity > 0.0f && acceleration < -1.0e-6f)
			{
				const float timeToApex = player.m_verticalVelocity / -acceleration;
				if (timeToApex > 1.0e-6f && timeToApex < phaseDt)
				{
					phaseDt = timeToApex;
				}
			}

			float moveY = 0.0f;
			float endVelocity = player.m_verticalVelocity;
			IntegrateBallisticSegment(player, phaseDt, acceleration, moveY, endVelocity);
			endVelocity = PlayerFloatMotion::ClampFallVelocity(player, player.m_verticalVelocity, endVelocity);
			player.m_debugVerticalMoveY += moveY;
			verticalTimeRemaining = (std::max)(0.0f, verticalTimeRemaining - phaseDt);

			if (std::fabs(moveY) <= 1.0e-7f)
			{
				player.m_verticalVelocity = std::fabs(endVelocity) <= 1.0e-5f ? 0.0f : endVelocity;
				continue;
			}

			const MathVector3 verticalMove(0.0f, moveY, 0.0f);
			const MathVector3 verticalTarget = position + verticalMove;
			if (f.jumpedThisFrame || f.jumpProfileAtFrameStart || player.m_jumpGravityProfileActive)
			{
				f.lowestAuthorizedAirborneY = (std::min)(f.lowestAuthorizedAirborneY, verticalTarget.y);
			}

			if (moveY < 0.0f)
			{
				const GroundProbeResult fallGround = ProbeFallGround(f, position, verticalTarget, moveY);
				bool exactFallLanding = fallGround.hit && fallGround.walkable;
				if (player.m_jumpGravityProfileActive)
				{
					player.m_jumpDescendingTimeSeconds = (std::min)(10.0f,
						player.m_jumpDescendingTimeSeconds + phaseDt);

					// Keep only a short takeoff guard. Landing itself is determined by the center foot
					// physically crossing the floor during THIS ballistic displacement.
					const bool minimumAirborneTimePassed = player.m_jumpAirTimeSeconds >= 0.08f;
					const float currentFootY = GetFootY(player, position);
					const float exactCrossingAllowance = std::fabs(moveY) + 0.025f;
					const float footToGround = currentFootY - fallGround.groundY;
					const bool crossedFloorThisFrame = fallGround.hit && fallGround.walkable &&
						footToGround >= -0.01f && footToGround <= exactCrossingAllowance;
					exactFallLanding = minimumAirborneTimePassed && crossedFloorThisFrame;
				}

				if (exactFallLanding)
				{
					LandFromFall(f, position, fallGround, moveY, endVelocity);
					break;
				}

				// 歩けない急な面（塔の根元の斜面・モデルの斜めの部分など）の上へ落ちた時。
				// 以前は落下の移動で形を一切見ずに真下へ進めていたので、斜面の中へ体が入り、
				// 押し出し（横向き）と落下（下向き）が毎フレーム釣り合って、斜面に埋まったまま動けなくなっていた。
				// 体の Capsule で掃いて斜面に触れた所で止め、残りの落下は斜面に沿って滑らせる。
				// 滑った先で歩ける床に届けば、次のフレームの着地判定で普通に着地する。
				Physics::RaycastHit steepHit{};
				if (CastPlayerCapsule(player, position, verticalTarget, f.ignoredUser, steepHit) && steepHit.hit &&
					!IsWalkableGround(player, steepHit.normal))
				{
					const float safeFraction = (std::max)(0.0f, std::clamp(steepHit.fraction, 0.0f, 1.0f) - kHitFractionSkin);
					MathVector3 slidePosition = position + verticalMove * safeFraction;
					MathVector3 normal = MakeVector3(steepHit.normal);
					if (normal.LengthSquared() >= kMinDirectionLengthSq)
					{
						normal.Normalize();
						const MathVector3 remaining = verticalMove * (1.0f - safeFraction);
						MathVector3 slide = remaining - normal * remaining.Dot(normal);
						// 面から離れる向きへ少しだけ浮かせ、触れたまま始まる掃引で毎回止められないようにする。
						slide += normal * kSteepSlideSeparation;
						if (slide.LengthSquared() >= kMinMoveLengthSq)
						{
							Physics::RaycastHit slideHit{};
							if (CastPlayerCapsule(player, slidePosition, slidePosition + slide, f.ignoredUser, slideHit) && slideHit.hit &&
								slideHit.fraction > kWallInitialContactFraction)
							{
								slidePosition += slide * (std::max)(0.0f, slideHit.fraction - kHitFractionSkin);
							}
							else if (!slideHit.hit || slideHit.fraction > kWallInitialContactFraction ||
								IsMoveLeavingOrAlongSurface(slide, slideHit.normal))
							{
								slidePosition += slide;
							}
						}
					}
					RegisterWallContact(player, steepHit.normal);
					position = slidePosition;
					player.m_verticalVelocity = endVelocity;
					player.m_grounded = false;
					continue;
				}

				position = verticalTarget;
				player.m_verticalVelocity = endVelocity;
				player.m_grounded = false;
			}
			else
			{
				Physics::RaycastHit verticalHit{};
				if (CastPlayerCapsule(player, position, verticalTarget, f.ignoredUser, verticalHit) && IsCeilingHit(verticalHit))
				{
					const float safeFraction = (std::max)(0.0f, verticalHit.fraction - kHitFractionSkin);
					position += verticalMove * safeFraction;
					player.m_verticalVelocity = 0.0f;
				}
				else
				{
					position = verticalTarget;
					player.m_verticalVelocity = endVelocity;
				}
			}

			// If this phase ended exactly at the apex, normalize tiny residual velocity to zero and
			// let the remaining frame time immediately begin the downward ballistic phase.
			if (!player.m_grounded && std::fabs(player.m_verticalVelocity) <= 1.0e-5f)
			{
				player.m_verticalVelocity = 0.0f;
			}
		}
	}

	// 移動後の壁めり込み解消と、接地中の最終的な床合わせ。
	void SettleAfterMove(ControllerFrame& f, MathVector3& position, const MathVector3& horizontalMove)
	{
		cmp_Player& player = f.player;
		// 最後に胴体カプセルだけで深い壁めり込みを確認する。
		// 入力なし・接地中にも毎フレーム押し出すと、Trigger/Event系や浅い接触でPlayerが勝手に動く。
		// そのため横移動中、または空中/上昇中の保険としてだけ実行する。
		// 動く床・壁に運ばれた / 押されたフレームも行う。床ごと壁へ寄せられた時、入力が無いと
		// 壁の中へ入ったまま次の床確認がそこから始まり、壁や地面をすり抜けていた。
		const bool needsWallDepenetrationSafety =
			f.movedByMover ||
			horizontalMove.LengthSquared() >= kMinMoveLengthSq ||
			!player.m_grounded ||
			std::fabs(player.m_verticalVelocity) > 0.0001f;
		const bool wallDepenetrated = needsWallDepenetrationSafety &&
			ResolveWallPenetration(player, position, f.ignoredUser, true);

		// 横移動後の床確認から位置が変わっていない平地フレームでは、3回目の同一床Probeを省略する。
		// 落下・着地・壁押し戻しで位置が変わった時は必ず再Probeするため、すり抜け対策は維持する。
		const GroundProbeResult landingGround =
			!wallDepenetrated && IsSameGroundProbePosition(position, f.lastGroundPosition)
			? f.lastGround
			: ProbeGroundSupport(player, position, f.ignoredUser);
		const float landingSnapLimit = player.m_grounded
			? ResolveGroundSnapLimit(player, true)
			: (std::min)(player.m_groundSnapDistance, kLandingSettleSnapDistance);
		// Final broad support is only a settle pass for a player that is ALREADY grounded.
		// Falling players must be landed by the exact center-foot crossing above.
		if (player.m_grounded && !f.landedByBoundedFall && !f.jumpedThisFrame && !player.m_jumpGravityProfileActive &&
			player.m_verticalVelocity <= 0.0f && CanSnapToGround(player, position, landingGround, landingSnapLimit))
		{
			SnapToProbedGround(player, position, landingGround);
			ClearJumpState(player);
			player.m_debugLastLandingMode = 2;
		}
	}

	// 床・坂に埋まった体を外へ出す。
	//
	// 壁の押し出し（ResolveWallPenetration）は横向きの補正しかせず（補正の Y は 0）、
	// 法線が上向きの面（床・ゆるい坂・段の上面）は「床の仕事」として対象外にしている。
	// 一方の床合わせは、足元の少し上（Ray Up Offset + Step Height）から下へ Ray を飛ばすだけなので、
	// 足元がそれより深く床の中へ入ると、Ray が形の内側から始まって上面を拾えない。
	// 塔の土台のような三角形メッシュ（中身が空）の斜めの所へ着地して足元が沈むと、
	// 誰も上へ押し出さないまま、横の押し出しだけが毎フレーム掛かり、体が半分埋まって動けなくなっていた。
	//
	// ここでは「体が形に深くめり込んでいる時だけ」、
	//   1. 体の高さの範囲で、足元より上にある歩ける面を上から探し、その上へ持ち上げる
	//   2. 無ければ、めり込まない一番近い位置へ逃がす
	// を行う。めり込んでいない普段のフレームでは何もしない。
	void RecoverFromEmbeddedGeometry(ControllerFrame& f, MathVector3& position)
	{
		cmp_Player& player = f.player;
		if (!IsCapsuleOverlappingBlockingCollider(player, position, f.ignoredUser)) return;

		const float footY = GetFootY(player, position);
		const float bodyHeight = player.m_capsuleHeight + player.m_capsuleRadius * 2.0f;
		const float maxLift = (std::max)(0.2f, bodyHeight * kEmbeddedFloorMaxLiftRatio);
		// 体の中心の真下だけを見る。周りの点まで見ると、壁の角や段の縁で隣の高い面を拾って体が浮き上がる。
		const MathVector3 offsets[1]{ MathVector3(0.0f, 0.0f, 0.0f) };

		// 上から下へ。形の外（体の高さより上）から始めるので、三角形メッシュの上面を正しく拾える。
		bool foundFloor = false;
		float floorY = footY;
		DirectX::XMFLOAT3 floorNormal{ 0.0f, 1.0f, 0.0f };
		void* floorUser = nullptr;
		for (const MathVector3& offset : offsets)
		{
			const MathVector3 from(position.x + offset.x, footY + maxLift + 0.05f, position.z + offset.z);
			const MathVector3 to(position.x + offset.x, footY - 0.01f, position.z + offset.z);
			Physics::RaycastHit hit{};
			if (!Physics::PhysicsWorld::Instance().RaycastIgnoringUserByGroupOnly(
				MakeFloat3(from), MakeFloat3(to), hit, f.ignoredUser,
				ResolveGroundCollisionMask(player), ResolveGroundTypeMask(player)))
			{
				continue;
			}
			if (!IsWalkableGround(player, hit.normal)) continue;
			if (hit.point.y <= footY + kEmbeddedFloorMinDepth || hit.point.y > footY + maxLift) continue;
			if (!foundFloor || hit.point.y > floorY)
			{
				foundFloor = true;
				floorY = hit.point.y;
				floorNormal = hit.normal;
				floorUser = hit.user;
			}
		}

		if (foundFloor)
		{
			MathVector3 lifted = position;
			SetFootY(player, lifted, floorY);
			if (!IsCapsuleOverlappingBlockingCollider(player, lifted, f.ignoredUser))
			{
				position = lifted;
				InvalidateStableGround(player);
				if (player.m_verticalVelocity <= 0.0f)
				{
					// 持ち上げた先の床に立たせる。次のフレームから普通に歩ける・跳べる。
					SnapFootToGround(player, position, floorY);
					player.m_verticalVelocity = 0.0f;
					player.m_grounded = true;
					ClearJumpState(player);
					player.m_groundNormal = floorNormal;
					player.m_runtimeGroundUser = floorUser;
				}
				player.m_debugEmbeddedRecoveryCount++;
				return;
			}
		}
		// 床が見つからない（壁・角への接触）は、ここでは何もしない。
		// 以前は「めり込まない一番近い位置」（最大 0.6m 先）へ移していたので、壁沿いに歩いて角へ来ると
		// 角に少し押し付けただけで体が数十 cm 飛び、瞬間移動のように見えていた。壁は横の押し出しに任せる。
	}

	void EnforceAirborneVerticalContinuity(ControllerFrame& f, MathVector3& position)
	{
		cmp_Player& player = f.player;
		// Hard safety invariant for authored jumps: no code in this controller is allowed to move
		// the player farther down than gravity actually integrated this frame. This also protects
		// against future ground-probe/step changes reintroducing the one-frame fall teleport.
		if (f.jumpedThisFrame || f.jumpProfileAtFrameStart)
		{
			const float minimumAllowedY = f.lowestAuthorizedAirborneY - kAirborneVerticalContinuityTolerance;
			if (position.y < minimumAllowedY)
			{
				position.y = minimumAllowedY;
				player.m_debugAirborneVerticalGuardTriggered = true;
				// A clamped downward teleport cannot be a valid landing. Keep the jump airborne and
				// let the next frame continue the normal, bounded descent.
				if (player.m_grounded)
				{
					player.m_grounded = false;
					player.m_jumpGravityProfileActive = true;
					player.m_verticalVelocity = (std::min)(player.m_verticalVelocity, -0.05f);
					InvalidateStableGround(player);
				}
			}
		}
		player.m_debugAuthorizedMinY = f.lowestAuthorizedAirborneY;
		player.m_debugControllerFrameEndY = position.y;
	}
	}

	bool UpdateCharacterController(ECS::World& world, ECS::Entity entity, cmp_Player& player, float dt, float verticalDt, bool allowInput)
	{
		player.m_actionStateChanged = false;
		player.m_hitWall = false;
		player.m_lastGroundHitDistance = -1.0f;
		// 動く床・壁が PreUpdate で立てた印は、このフレームの Controller で1回だけ使う。
		const bool movedByMover = player.m_runtimeMovedByMover;
		player.m_runtimeMovedByMover = false;
		player.m_wallContactTimer = (std::max)(0.0f, player.m_wallContactTimer - (std::max)(0.0f, dt));
		if (player.m_wallContactTimer <= 0.0f)
		{
			player.m_wallNormal = { 0.0f, 0.0f, 0.0f };
		}

		if (!player.m_characterControllerEnabled || dt < kMinControllerDt)
		{
			return false;
		}
		dt = std::min(dt, kMaxControllerDt);

		SanitizeCharacterController(player);

		auto* transform = world.Get<ECS::TransformComponent>(entity);
		if (!transform)
		{
			transform = world.Emplace<ECS::TransformComponent>(entity);
			if (!transform) return false;
		}

		if (IsPresentationHoldingController(world, entity))
		{
			HoldControllerInPlace(player);
			return true;
		}

		// Collider warmup and gravity are independent concerns. The previous code returned here
		// while a static ground BVH was still being prepared, which literally stopped the Y
		// simulation. A player placed high above the floor therefore hovered until collision became
		// ready instead of accelerating under gravity. Keep simulating; if the floor comes online
		// after the player has crossed it, TrackGroundRuntimeFallback resolves that one startup race.
		const bool groundRuntimeReady = HasGroundRuntimeReadyCached(world, player, dt);
		if (TryHoldAtSpawnUntilGroundReady(player, groundRuntimeReady))
		{
			HoldControllerInPlace(player);
			return true;
		}

		ControllerFrame frame{ world, entity, player };
		frame.ignoredUser = ResolveIgnoredUser(world, entity);
		frame.movedByMover = movedByMover;
		frame.dt = dt;
		// Horizontal collision remains on the stabilized controller dt, but verticalDt is the real
		// elapsed gameplay time resolved in sys_Player::Update. Using the same stabilized 1/60 snap
		// for Y changes gravity whenever the actual frame rate is not exactly 60 fps.
		frame.verticalDt = std::clamp(verticalDt, 0.0f, kMaxVerticalSimulationDt);
		Physics::PhysicsWorld::Instance().SynchronizeOwnerTransforms(false);

		MathVector3 position = GetTransformWorldPosition(world, entity, *transform);
		TrackGroundRuntimeFallback(frame, position, groundRuntimeReady);
		BeginControllerFrame(frame, position);
		ResolveFrameStartGround(frame, position);

		frame.jumpedThisFrame = TryStartJump(player, allowInput);
		// 跳び上がった瞬間。音などはノード（Player.Jumped の受信ノード）が出す。
		if (frame.jumpedThisFrame) NODEGRAPH_SIGNAL(world, entity, PlayerSignals::PlayerJumped);
		frame.jumpHeld = allowInput && (KEY.ButtonPush(VK_SPACE) || KEY.ControllerButtonPush(XINPUT_GAMEPAD_A));
		PlayerFloatMotion::Sanitize(player);
		PlayerFloatMotion::UpdateGlide(player, frame.jumpHeld, frame.verticalDt);
		const MathVector3 moveDirection = ResolveFrameMoveDirection(frame, allowInput);
		const bool hasMoveInput = moveDirection.LengthSquared() >= kMinMoveLengthSq;
		if (allowInput)
		{
			RotateTransformToMoveDirection(*transform, player, moveDirection, dt);
		}

		const MathVector3 horizontalMove = MoveHorizontallyAndFollowGround(frame, position, moveDirection);
		SimulateVerticalMotion(frame, position);
		SettleAfterMove(frame, position, horizontalMove);
		EnforceAirborneVerticalContinuity(frame, position);
		// 最後に、床・坂・壁へ深く埋まっていないかを確かめる（埋まっていたら外へ出す）。
		// 上の縦の連続性の保証は「下へ」の瞬間移動だけを禁じるので、上へ出すこの処理とはぶつからない。
		RecoverFromEmbeddedGeometry(frame, position);

		SetPlayerActionState(world, entity, player, ResolvePlayerActionState(player, hasMoveInput, frame.jumpedThisFrame));

		if (WriteTransformWorldPosition(world, entity, *transform, position))
		{
			Physics::PhysicsWorld::Instance().SynchronizeOwnerTransforms(false);
		}
		return true;
	}

	MathVector3 ClampMoverDisplacementBeforeSync(
		ECS::World& world,
		ECS::Entity entity,
		const cmp_Player& player,
		const MathVector3& from,
		const MathVector3& to,
		void* moverUser)
	{
		void* ignoredUser = ResolveIgnoredUser(world, entity);
		// 自分の Collider と、押している動く物の Collider の両方を除いて掃く。
		// 以前は動く物を除けず、触れている動く物が「一番近い相手」として返るとその先の壁・地形が見えなかった。
		// そのため動く物と別のモデルの間に挟まれると、押す移動を止められずに壁の中へ押し込んでいた。

		MathVector3 result = from;

		// 横: 足元の球を除いた胴体カプセルで掃く。乗っている床の上面や床の縁を壁として拾わない。
		MathVector3 horizontal = to - from;
		horizontal.y = 0.0f;
		const float horizontalLength = horizontal.Length();
		if (std::isfinite(horizontalLength) && horizontalLength > 1.0e-5f)
		{
			Physics::RaycastHit hit{};
			if (CastWallBodyCapsule(player, result, result + horizontal, ignoredUser, hit, moverUser) && hit.hit)
			{
				const float safeFraction = (std::max)(0.0f,
					std::clamp(hit.fraction, 0.0f, 1.0f) - ResolveWallSweepSkinFraction(player, horizontalLength));
				result += horizontal * safeFraction;
			}
			else
			{
				result += horizontal;
			}
		}

		// 上: カプセル全体で掃き、天井に当たったらそこで止める。押し上げられて天井を抜けないように。
		const float rise = to.y - from.y;
		if (std::isfinite(rise) && rise > 1.0e-5f)
		{
			const MathVector3 riseTarget = result + MathVector3(0.0f, rise, 0.0f);
			Physics::RaycastHit hit{};
			if (CastPlayerCapsule(player, result, riseTarget, ignoredUser, hit, moverUser) && hit.hit && IsCeilingHit(hit))
			{
				const float safeFraction = (std::max)(0.0f, std::clamp(hit.fraction, 0.0f, 1.0f) - kHitFractionSkin);
				result.y += rise * safeFraction;
			}
			else
			{
				result.y = riseTarget.y;
			}
		}
		return result;
	}

	MathVector3 ClampMoverDropAfterSync(
		ECS::World& world,
		ECS::Entity entity,
		const cmp_Player& player,
		const MathVector3& from,
		float drop)
	{
		if (!std::isfinite(drop) || drop <= 1.0e-5f) return from;

		// 動く物の Collider はもう下がった位置にいる。下へ掃いて最初に当たった床で止める。
		// 下がった床そのものなら運ぶ距離いっぱいで当たり、床の縁が地面や段にかかっていればそこで止まる
		// （運ばれた Player が地面の中へ入り、次の床確認が地面の内側から始まってすり抜けていた）。
		const MathVector3 target = from - MathVector3(0.0f, drop, 0.0f);
		Physics::RaycastHit hit{};
		if (!CastPlayerCapsule(player, from, target, ResolveIgnoredUser(world, entity), hit) || !hit.hit)
		{
			return target;
		}
		// 横向きの面（壁）に擦っただけなら止めない。壁は Controller の押し出しに任せる。
		if (hit.normal.y <= kVerticalSideNormalY) return target;

		const float safeFraction = (std::max)(0.0f, std::clamp(hit.fraction, 0.0f, 1.0f) - kHitFractionSkin);
		return from - MathVector3(0.0f, drop * safeFraction, 0.0f);
	}

	bool IsMoverEscapePositionFree(
		ECS::World& world,
		ECS::Entity entity,
		const cmp_Player& player,
		const MathVector3& position)
	{
		if (!IsFinitePosition(position)) return false;
		// 逃げ先は壁・地形・動く物に実際にめり込まない所だけ（Controller の深いめり込み判定より厳しく見る）。
		const float radius = (std::max)(kMinCapsuleRadius, player.m_capsuleRadius - player.m_capsuleSkinWidth);
		const float height = (std::max)(kMinCapsuleHeight, player.m_capsuleHeight);
		return !Physics::PhysicsWorld::Instance().IsCapsulePenetratingIgnoringUserByGroupOnly(
			MakeFloat3(GetCapsuleCenter(player, position)),
			radius,
			height,
			ResolveIgnoredUser(world, entity),
			ResolveCharacterMask(player),
			ResolveCharacterBlockTypeMask(player),
			kWallDepenetrationAllowedDistance * 2.0f);
	}
	MathVector3 ResolveSceneToSunDirection(const LightConstantBuffer& lightData)
	{
		MathVector3 sceneToSun{};
		if (lightData.lightCount > 0)
		{
			// lights[0]は実際にシャドウマップを作っている平行光。
			// 日没時のHeld Sun Directionもここへ反映されるため、見た目の影と物理レイを一致させる。
			sceneToSun = -MakeVector3(lightData.lights[0].position);
		}

		if (sceneToSun.LengthSquared() < kMinDirectionLengthSq)
		{
			sceneToSun = MathVector3(
				lightData.skySunDirection.x,
				lightData.skySunDirection.y,
				lightData.skySunDirection.z);
		}

		if (sceneToSun.LengthSquared() < kMinDirectionLengthSq)
		{
			sceneToSun = MathVector3(0.35f, 0.72f, -0.45f);
		}

		sceneToSun.Normalize();
		return sceneToSun;
	}
}
