#pragma once

#include <cmath>

#include <DirectXMath.h>

#include "Scr/Common/Move/EntityTransformUtility.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/ECS/ECSWorld.h"

// cmp_OffsetMover / cmp_MovingWall の Move Offset の解釈をそろえる。
//
// Move Offset は「ワールドでの移動量（m）」。Inspector の数字どおりの距離・向きに動く。
// 実際に書き換えるのはローカル位置なので、親の回転・拡縮を打ち消してから足す。
// 以前はローカル位置へそのまま足していたため、親を 0.8 倍にした壁が 10m の指定で 8m しか動かない、
// 親を 90 度回した壁が横向きの指定で別の向きへ動く、といったずれが出ていた。
//
// 「自分の回転で方向を決める」が ON の時は、Move Offset を自分のワールドでの向き（拡縮は除く）で回す。
// TRS の回転値は行列モードの Transform では元の向きを表していないことがあるので、world 行列の基底を使う。
namespace MoverOffsetUtility
{
	// 親の world 行列。親が無ければ単位行列。
	inline Math::Matrix ResolveParentWorld(ECS::World& world, const ECS::TransformComponent& transform)
	{
		if (transform.hasParent && transform.parent.IsValid() && world.IsAlive(transform.parent))
		{
			return ECS::EntityTransformUtility::BuildFreshWorld(world, transform.parent);
		}
		return Math::Matrix::Identity;
	}

	// 自分のワールドでの向きだけを取り出した行列（各軸を正規化して拡縮を除く）。
	inline DirectX::XMMATRIX OwnWorldRotation(const ECS::TransformComponent& transform)
	{
		using namespace DirectX;
		const XMMATRIX m = static_cast<XMMATRIX>(transform.world);
		XMMATRIX r = XMMatrixIdentity();
		for (int i = 0; i < 3; ++i)
		{
			const XMVECTOR axis = m.r[i];
			const float length = XMVectorGetX(XMVector3Length(axis));
			r.r[i] = (std::isfinite(length) && length > 1.0e-6f)
				? XMVectorSetW(XMVectorScale(axis, 1.0f / length), 0.0f)
				: XMMatrixIdentity().r[i];
		}
		return r;
	}

	// Move Offset → ワールドでの移動量。
	inline DirectX::XMFLOAT3 OffsetToWorld(const DirectX::XMFLOAT3& offset, bool usesRotation,
		const ECS::TransformComponent& transform)
	{
		if (!usesRotation) return offset;
		DirectX::XMFLOAT3 out{};
		DirectX::XMStoreFloat3(&out, DirectX::XMVector3TransformNormal(
			DirectX::XMLoadFloat3(&offset), OwnWorldRotation(transform)));
		return out;
	}

	// Move Offset → 親のローカル空間での移動量（ローカル位置へ足す値）。
	inline DirectX::XMFLOAT3 OffsetToLocal(ECS::World& world, const ECS::TransformComponent& transform,
		const DirectX::XMFLOAT3& offset, bool usesRotation)
	{
		using namespace DirectX;
		const XMFLOAT3 worldOffset = OffsetToWorld(offset, usesRotation, transform);
		const XMMATRIX parentWorld = static_cast<XMMATRIX>(ResolveParentWorld(world, transform));
		XMVECTOR determinant{};
		const XMMATRIX inverseParent = XMMatrixInverse(&determinant, parentWorld);
		const float det = XMVectorGetX(determinant);
		if (!std::isfinite(det) || std::fabs(det) < 1.0e-12f) return worldOffset;

		XMFLOAT3 local{};
		XMStoreFloat3(&local, XMVector3TransformNormal(XMLoadFloat3(&worldOffset), inverseParent));
		if (!std::isfinite(local.x) || !std::isfinite(local.y) || !std::isfinite(local.z)) return worldOffset;
		return local;
	}

	// 逆変換。ローカル位置の差（Gizmo で動かした量など）→ Move Offset。
	inline DirectX::XMFLOAT3 LocalDeltaToOffset(ECS::World& world, const ECS::TransformComponent& transform,
		const DirectX::XMFLOAT3& localDelta, bool usesRotation)
	{
		using namespace DirectX;
		const XMMATRIX parentWorld = static_cast<XMMATRIX>(ResolveParentWorld(world, transform));
		XMVECTOR worldDelta = XMVector3TransformNormal(XMLoadFloat3(&localDelta), parentWorld);
		if (usesRotation)
		{
			// 回転行列は直交なので、転置が逆行列。
			worldDelta = XMVector3TransformNormal(worldDelta, XMMatrixTranspose(OwnWorldRotation(transform)));
		}
		XMFLOAT3 out{};
		XMStoreFloat3(&out, worldDelta);
		return out;
	}
}
