#pragma once

#include <algorithm>
#include <cmath>

#include <DirectXMath.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"

namespace ECS::EntityTransformUtility
{
	inline bool IsFinite(const DirectX::XMFLOAT3& value)
	{
		return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
	}

	inline Math::Matrix BuildFreshWorld(ECS::World& world, ECS::Entity entity, int depth = 0)
	{
		auto* transform = world.Get<ECS::TransformComponent>(entity);
		if (!transform) return Math::Matrix::Identity;
		Math::Matrix local = transform->transform.GetLocalMatrixSM();
		if (depth >= 64) return local;
		if (!transform->hasParent || !transform->parent.IsValid() || transform->parent == entity ||
			!world.IsAlive(transform->parent) || !world.Has<ECS::TransformComponent>(transform->parent))
			return local;
		return local * BuildFreshWorld(world, transform->parent, depth + 1);
	}

	inline DirectX::XMFLOAT3 GetWorldPosition(ECS::World& world, ECS::Entity entity)
	{
		const Math::Matrix worldMatrix = BuildFreshWorld(world, entity);
		return { worldMatrix._41, worldMatrix._42, worldMatrix._43 };
	}

	inline bool SetWorldPosition(ECS::World& world, ECS::Entity entity, ECS::TransformComponent& transform, const DirectX::XMFLOAT3& worldPosition)
	{
		if (!IsFinite(worldPosition)) return false;
		DirectX::XMFLOAT3 localPosition = worldPosition;
		if (transform.hasParent && transform.parent.IsValid() && transform.parent != entity &&
			world.IsAlive(transform.parent) && world.Has<ECS::TransformComponent>(transform.parent))
		{
			Math::Matrix parentWorld = BuildFreshWorld(world, transform.parent);
			const float determinant = parentWorld.Determinant();
			if (!std::isfinite(determinant) || std::fabs(determinant) <= 1.0e-8f) return false;
			const Math::Matrix inverseParent = parentWorld.Invert();
			DirectX::XMVECTOR p = DirectX::XMVectorSet(worldPosition.x, worldPosition.y, worldPosition.z, 1.0f);
			p = DirectX::XMVector3TransformCoord(p, inverseParent);
			DirectX::XMStoreFloat3(&localPosition, p);
		}
		transform.transform.matrixMode = false;
		transform.transform.hasMatrixModeTRSSnapshot = false;
		transform.transform.position = { localPosition.x, localPosition.y, localPosition.z };
		transform.transform.MarkDirty();
		transform.world = BuildFreshWorld(world, entity);
		transform.dirty = true;
		return true;
	}

	inline float DistanceSquared(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b, bool moveIn3D)
	{
		const float dx = b.x - a.x;
		const float dy = moveIn3D ? (b.y - a.y) : 0.0f;
		const float dz = b.z - a.z;
		return dx * dx + dy * dy + dz * dz;
	}

	inline DirectX::XMFLOAT3 MoveTowards(const DirectX::XMFLOAT3& current, DirectX::XMFLOAT3 target, float maxDistance, bool moveIn3D)
	{
		if (!moveIn3D) target.y = current.y;
		const float dx = target.x - current.x;
		const float dy = target.y - current.y;
		const float dz = target.z - current.z;
		const float distanceSq = dx * dx + dy * dy + dz * dz;
		if (distanceSq <= 1.0e-12f || maxDistance <= 0.0f) return current;
		const float distance = std::sqrt(distanceSq);
		if (distance <= maxDistance) return target;
		const float scale = maxDistance / distance;
		return { current.x + dx * scale, current.y + dy * scale, current.z + dz * scale };
	}

	inline float NormalizeDegrees(float degrees)
	{
		while (degrees > 180.0f) degrees -= 360.0f;
		while (degrees < -180.0f) degrees += 360.0f;
		return degrees;
	}

	inline void RotateTowardsMovement(ECS::TransformComponent& transform, const DirectX::XMFLOAT3& from,
		const DirectX::XMFLOAT3& to, float speedDegrees, float forwardOffsetDegrees, float dt)
	{
		const float dx = to.x - from.x;
		const float dz = to.z - from.z;
		if (dx * dx + dz * dz <= 1.0e-10f) return;
		const float desired = NormalizeDegrees(
			DirectX::XMConvertToDegrees(std::atan2(dx, dz)) + forwardOffsetDegrees);
		// 長時間実行や複数の向き制御を経ても角度を[-180, 180]へ保ち、
		// +/-180度境界で毎フレーム反対側へ回り直す振動を防ぐ。
		const float current = NormalizeDegrees(
			DirectX::XMConvertToDegrees(transform.transform.rotation.y));
		const float delta = NormalizeDegrees(desired - current);
		const float maxStep = std::max(0.0f, speedDegrees) * std::max(0.0f, dt);
		const float next = NormalizeDegrees(
			current + std::clamp(delta, -maxStep, maxStep));
		transform.transform.matrixMode = false;
		transform.transform.hasMatrixModeTRSSnapshot = false;
		transform.transform.rotation.y = DirectX::XMConvertToRadians(next);
		transform.transform.MarkDirty();
		transform.dirty = true;
	}
}
