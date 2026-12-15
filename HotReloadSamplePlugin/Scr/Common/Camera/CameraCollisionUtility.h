#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include <SimpleMath.h>

#include "Framework/Physics/PhysicsWorld.h"
#include "Scr/Common/Physics/sys_PhysicsCollider.h"
#include "Framework/ECS/ECSWorld.h"

namespace CameraCollisionUtility
{
	namespace Math = DirectX::SimpleMath;

	constexpr float kMinDistance = 0.05f;
	constexpr float kMinSegmentLength = 0.05f;
	constexpr float kMinVectorSq = 1.0e-6f;

	inline bool IsFiniteVector(const Math::Vector3& value)
	{
		return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
	}

	inline DirectX::XMFLOAT3 ToFloat3(const Math::Vector3& v)
	{
		return DirectX::XMFLOAT3(v.x, v.y, v.z);
	}

	inline Math::Vector3 ToVector3(const DirectX::XMFLOAT3& v)
	{
		return Math::Vector3(v.x, v.y, v.z);
	}

	inline void* ResolveIgnoredColliderUser(ECS::World& world, ECS::Entity entity)
	{
		if (auto* physicsSystem = world.GetSystem<ECS::sys_PhysicsCollider>())
		{
			return physicsSystem->GetColliderUserPointer(entity);
		}
		return nullptr;
	}

	template<class TCamera>
	inline Physics::CollisionGroup ResolveCollisionMask(const TCamera& camera)
	{
		uint16_t mask = 0;
		if (camera.m_collisionUseDefault) mask |= static_cast<uint16_t>(Physics::CollisionGroup::Default);
		if (camera.m_collisionUseStatic) mask |= static_cast<uint16_t>(Physics::CollisionGroup::Static);
		if (camera.m_collisionUseTrigger) mask |= static_cast<uint16_t>(Physics::CollisionGroup::Trigger);
		if (mask == 0)
		{
			// A zero/legacy mask must not silently bring gameplay Trigger volumes back into the
			// camera obstruction query. Only physical geometry is a safe fallback.
			mask = static_cast<uint16_t>(Physics::CollisionGroup::Default) |
				static_cast<uint16_t>(Physics::CollisionGroup::Static);
		}
		return static_cast<Physics::CollisionGroup>(mask);
	}

	inline uint32_t DefaultCameraCollisionTypeMask()
	{
		return static_cast<uint32_t>(Physics::CollisionType::Default) |
			static_cast<uint32_t>(Physics::CollisionType::Ground) |
			static_cast<uint32_t>(Physics::CollisionType::Bump) |
			static_cast<uint32_t>(Physics::CollisionType::Sight) |
			static_cast<uint32_t>(Physics::CollisionType::Camera);
	}

	template<class TCamera>
	inline uint32_t ResolveCollisionTypeMask(const TCamera& camera)
	{
		// Respect the serialized/editor mask exactly. Expanding Bump(4) to Ground/Default/Sight
		// behind the user's back made a camera configured for walls also collide with terrain,
		// event geometry and unrelated meshes. Near a roof/ledge that changed the nearest hit from
		// frame to frame and looked exactly like the player was bouncing during a fall.
		return camera.m_collisionTypeMask != 0u
			? camera.m_collisionTypeMask
			: DefaultCameraCollisionTypeMask();
	}

	inline bool RaycastSegment(
		const Math::Vector3& from,
		const Math::Vector3& to,
		void* ignored,
		Physics::CollisionGroup mask,
		uint32_t typeMask,
		Physics::RaycastHit& outHit)
	{
		return Physics::PhysicsWorld::Instance().RaycastIgnoringUserByGroupOnly(
			ToFloat3(from),
			ToFloat3(to),
			outHit,
			ignored,
			mask,
			typeMask);
	}

	inline bool SphereCastSegment(
		const Math::Vector3& from,
		const Math::Vector3& to,
		float radius,
		void* ignored,
		Physics::CollisionGroup mask,
		uint32_t typeMask,
		Physics::RaycastHit& outHit)
	{
		const float safeRadius = std::clamp(radius, 0.01f, 5.0f);

		// PhysicsWorldには球Sweep専用APIがないため、極短いY軸CapsuleCastを球に近いプローブとして使う。
		// OverlapSphereは毎フレームGhostを作り、Physics Debug ON時に問い合わせ用の球が表示されるため使わない。
		const float sphereLikeHeight = (std::max)(0.01f, safeRadius * 0.05f);
		return Physics::PhysicsWorld::Instance().CapsuleCastIgnoringUserByGroupOnly(
			ToFloat3(from),
			ToFloat3(to),
			safeRadius,
			sphereLikeHeight,
			outHit,
			ignored,
			mask,
			typeMask);
	}

	inline Math::Vector3 SafeDirection(const Math::Vector3& from, const Math::Vector3& to, const Math::Vector3& fallback)
	{
		Math::Vector3 dir = to - from;
		if (!IsFiniteVector(dir) || dir.LengthSquared() < kMinVectorSq)
		{
			dir = fallback;
		}
		if (dir.LengthSquared() < kMinVectorSq)
		{
			dir = Math::Vector3::Forward;
		}
		dir.Normalize();
		return dir;
	}

	template<class TCamera>
	inline Math::Vector3 ResolveSegmentCollision(
		ECS::World& world,
		ECS::Entity ignoredEntity,
		const TCamera& camera,
		const Math::Vector3& anchor,
		const Math::Vector3& desiredPosition)
	{
		if (!camera.m_enableCollisionRay)
		{
			return desiredPosition;
		}

		// Use one deterministic center probe. The old four-offset-ray minimum was unstable near
		// roof edges: a side ray could hit a different triangle for a single frame and instantly
		// collapse the camera distance. Optional sphere/capsule sweep remains available when a
		// camera explicitly asks for it.
		Math::Vector3 toCamera = desiredPosition - anchor;
		const float length = toCamera.Length();
		if (length < kMinSegmentLength)
		{
			return desiredPosition;
		}

		Math::Vector3 dir = toCamera / length;
		if (!IsFiniteVector(dir) || dir.LengthSquared() < kMinVectorSq)
		{
			return desiredPosition;
		}

		void* ignored = ResolveIgnoredColliderUser(world, ignoredEntity);
		const Physics::CollisionGroup mask = ResolveCollisionMask(camera);
		const uint32_t typeMask = ResolveCollisionTypeMask(camera);

		// A center ray alone is not enough for TPS cameras: the camera has volume, so at wall and
		// building corners the near plane can already be inside geometry even when the center ray is clear.
		// When sphere collision is enabled, use the sphere-like capsule sweep as the primary volume test
		// and keep the ray as a thin-geometry fallback. Choose whichever obstruction is nearer.
		bool hasHit = false;
		float nearestFraction = 1.0f;

		if (camera.m_enableCollisionSphereCast)
		{
			Physics::RaycastHit sphereHit{};
			if (SphereCastSegment(anchor, desiredPosition, camera.m_collisionRadius, ignored, mask, typeMask, sphereHit))
			{
				const float fraction = std::clamp(sphereHit.fraction, 0.0f, 1.0f);
				nearestFraction = fraction;
				hasHit = true;
			}
		}

		Physics::RaycastHit rayHit{};
		if (RaycastSegment(anchor, desiredPosition, ignored, mask, typeMask, rayHit))
		{
			const float fraction = std::clamp(rayHit.fraction, 0.0f, 1.0f);
			if (!hasHit || fraction < nearestFraction)
			{
				nearestFraction = fraction;
				hasHit = true;
			}
		}

		if (!hasHit)
		{
			return desiredPosition;
		}

		const float hitDistance = length * nearestFraction;
		const float skin = std::clamp((std::max)(camera.m_collisionSkin, 0.20f), 0.02f, 1.0f);
		const float safeDistance = std::clamp(hitDistance - skin, kMinDistance, length);
		const Math::Vector3 corrected = anchor + dir * safeDistance;
		return IsFiniteVector(corrected) ? corrected : desiredPosition;
	}

	// カメラの位置そのものが空いているなら、間に挟まった物では寄らない距離を返す。
	//
	// 従来は「注視点からカメラへの線で最初に当たった物の手前」へ寄せていたので、柱や木の幹が
	// 間を横切るたびにカメラが数メートル前へ跳び、通り過ぎると戻る、を繰り返していた（酔いの原因）。
	// 挟まった物はシースルーで透かせば見えるので、寄る必要があるのは「カメラの位置が壁・地面の中に入る時」だけ。
	//
	// カメラの位置が形の中かどうかは、注視点からカメラまでに面を何回またいだかで判断する。
	// 三角形メッシュ（地形・柱・壁）は表裏どちらの面も Ray が拾うので、偶数回なら外、奇数回なら中。
	// 箱などの凸形状は内側から Ray を飛ばすと出口の面を返さないので、1回だけの時はカメラ側からも
	// Ray を飛ばし、同じ物の出口の面が間にあればカメラは外にあるとみなす。
	// カメラの位置が外でも、面に触れるほど近ければ（カメラの幅ぶん）、最後の物を出た所までの範囲で少し引く。
	// 中にある・判断できない時は firstHitSafeDistance（従来どおり最初の物の手前）を返す。
	template<class TCamera>
	inline float ResolveCameraDistanceKeepingBehindOccluders(
		ECS::World& world,
		ECS::Entity ignoredEntity,
		const TCamera& camera,
		const Math::Vector3& anchor,
		const Math::Vector3& desiredPosition,
		float firstHitSafeDistance)
	{
		const Math::Vector3 toCamera = desiredPosition - anchor;
		const float length = toCamera.Length();
		if (!std::isfinite(length) || length < kMinSegmentLength) return firstHitSafeDistance;
		const Math::Vector3 dir = toCamera / length;

		void* ignored = ResolveIgnoredColliderUser(world, ignoredEntity);
		const Physics::CollisionGroup mask = ResolveCollisionMask(camera);
		const uint32_t typeMask = ResolveCollisionTypeMask(camera);

		// 注視点からカメラまでの面のまたぎを数える。
		constexpr int kMaxCrossings = 10;
		constexpr float kStepPastSurface = 0.01f;
		int crossings = 0;
		float firstHit = 0.0f;
		float lastHit = 0.0f;
		void* firstUser = nullptr;
		float travelled = 0.0f;
		while (crossings < kMaxCrossings && length - travelled > kStepPastSurface * 2.0f)
		{
			const Math::Vector3 from = anchor + dir * travelled;
			Physics::RaycastHit hit{};
			if (!RaycastSegment(from, desiredPosition, ignored, mask, typeMask, hit) || !hit.hit) break;
			const float d = travelled + (length - travelled) * std::clamp(hit.fraction, 0.0f, 1.0f);
			if (crossings == 0)
			{
				firstHit = d;
				firstUser = hit.user;
			}
			++crossings;
			lastHit = d;
			travelled = d + kStepPastSurface;
		}
		if (crossings == 0) return length;
		if (crossings >= kMaxCrossings) return firstHitSafeDistance;

		bool cameraOutside = (crossings % 2) == 0;
		if (!cameraOutside && crossings == 1)
		{
			Physics::RaycastHit back{};
			if (RaycastSegment(desiredPosition, anchor, ignored, mask, typeMask, back) && back.hit && back.user == firstUser)
			{
				const float backFromAnchor = length * (1.0f - std::clamp(back.fraction, 0.0f, 1.0f));
				if (backFromAnchor > firstHit + 0.02f)
				{
					cameraOutside = true;
					lastHit = backFromAnchor;
				}
			}
		}
		if (!cameraOutside) return firstHitSafeDistance;

		// カメラの幅ぶん、面に触れていないか。触れていれば、最後の物を出た所までの範囲で少し引く。
		const float radius = (std::max)(camera.m_collisionRadius, 0.05f);
		// 球に近い短いカプセルで、実際の接触（ContactTest）を見る。AABB の重なりでは大きな地形に常に当たってしまう。
		const auto touchesSurface = [&](float distance)
		{
			const Math::Vector3 at = anchor + dir * distance;
			return Physics::PhysicsWorld::Instance().IsCapsulePenetratingIgnoringUserByGroupOnly(
				ToFloat3(at), radius, 0.01f, ignored, mask, typeMask, 0.005f);
		};
		if (!touchesSurface(length)) return length;
		const float nearest = lastHit + radius;
		if (nearest >= length) return firstHitSafeDistance;
		constexpr int kBackOffSteps = 8;
		for (int i = 1; i <= kBackOffSteps; ++i)
		{
			const float d = length - (length - nearest) * static_cast<float>(i) / static_cast<float>(kBackOffSteps);
			if (!touchesSurface(d)) return d;
		}
		return firstHitSafeDistance;
	}

	// 先読みの寄り先。注視点からカメラへ、カメラより太い球を何段か掃いて、
	// 物が視線に近づいてくるほど少しずつ短くなる距離を返す（まだ視線は遮られていない段階から寄り始める）。
	//
	// 細い Ray だけだと、柱の端が視線を横切った瞬間に距離が数メートル一気に縮み、カメラが跳ぶ。
	// 太さの違う球で段階的に当たりを見ると、物が近づくにつれて 1/3 ずつ寄り先が手前へ移るので、
	// ばねでなめらかに寄せれば、視線が遮られる頃にはもう手前へ来ている。
	// 始点の球が最初から何かに触れている（壁に背を付けて立っている等）段は判断に使わない。
	template<class TCamera>
	inline float ResolveAnticipatedCameraDistance(
		ECS::World& world,
		ECS::Entity ignoredEntity,
		const TCamera& camera,
		const Math::Vector3& anchor,
		const Math::Vector3& desiredPosition,
		float maxRadius)
	{
		const Math::Vector3 toCamera = desiredPosition - anchor;
		const float length = toCamera.Length();
		if (!std::isfinite(length) || length < kMinSegmentLength) return length;

		void* ignored = ResolveIgnoredColliderUser(world, ignoredEntity);
		const Physics::CollisionGroup mask = ResolveCollisionMask(camera);
		const uint32_t typeMask = ResolveCollisionTypeMask(camera);
		const float skin = std::clamp((std::max)(camera.m_collisionSkin, 0.20f), 0.02f, 1.0f);
		const float baseRadius = (std::max)(camera.m_collisionRadius, 0.05f);
		if (maxRadius <= baseRadius + 1.0e-3f) return length;

		constexpr int kStages = 3;
		float total = 0.0f;
		for (int stage = 1; stage <= kStages; ++stage)
		{
			const float radius = baseRadius + (maxRadius - baseRadius) * static_cast<float>(stage) / static_cast<float>(kStages);
			float stageDistance = length;
			Physics::RaycastHit hit{};
			if (SphereCastSegment(anchor, desiredPosition, radius, ignored, mask, typeMask, hit) && hit.hit)
			{
				const float fraction = std::clamp(hit.fraction, 0.0f, 1.0f);
				if (fraction > 0.02f)
				{
					stageDistance = std::clamp(length * fraction - skin, kMinDistance, length);
				}
			}
			total += stageDistance;
		}
		return total / static_cast<float>(kStages);
	}

	template<class TCamera>
	inline Math::Vector3 ResolveFpsEyeCollision(
		ECS::World& world,
		ECS::Entity ignoredEntity,
		const TCamera& camera,
		const Math::Vector3& desiredEye,
		const Math::Vector3& forward,
		const Math::Vector3& right)
	{
		(void)right;
		if (!camera.m_enableCollisionRay)
		{
			return desiredEye;
		}

		void* ignored = ResolveIgnoredColliderUser(world, ignoredEntity);
		const Physics::CollisionGroup mask = ResolveCollisionMask(camera);
		const uint32_t typeMask = ResolveCollisionTypeMask(camera);
		const float skin = std::clamp(camera.m_collisionSkin, 0.0f, 1.0f);
		const float probe = std::clamp(camera.m_forwardProbeDistance, 0.02f, 10.0f);
		const float backwardLimit = std::clamp(camera.m_backwardResolveLimit, 0.02f, 10.0f);

		Math::Vector3 safeForward = forward;
		if (safeForward.LengthSquared() < kMinVectorSq) safeForward = Math::Vector3::Forward;
		safeForward.Normalize();

		// FPSはカメラ位置を大きく動かさず、前方Rayで壁が近い時だけ少し後ろへ逃がす。
		// Sphere/CapsuleCastは毎フレームの負荷とデバッグ表示を避けるため使わない。
		const Math::Vector3 probeEnd = desiredEye + safeForward * probe;
		float pushBack = 0.0f;

		Physics::RaycastHit hit{};
		if (RaycastSegment(desiredEye, probeEnd, ignored, mask, typeMask, hit))
		{
			const float d = probe * std::clamp(hit.fraction, 0.0f, 1.0f);
			pushBack = (std::max)(pushBack, probe - d + skin);
		}

		Math::Vector3 corrected = desiredEye;
		if (pushBack > 0.0f)
		{
			corrected -= safeForward * (std::min)(pushBack, backwardLimit);
		}

		return IsFiniteVector(corrected) ? corrected : desiredEye;
	}
}
