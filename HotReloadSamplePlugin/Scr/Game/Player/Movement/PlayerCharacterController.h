#pragma once

// カプセルによるキャラクターコントローラ（接地・壁・段差・移動回転）。

#include "Scr/Game/Player/PlayerCommon.h"

namespace PlayerRuntime
{
	MathVector3 GetCapsuleCenter(const cmp_Player& player, const MathVector3& transformPosition);

	void* ResolveIgnoredUser(ECS::World& world, ECS::Entity entity);

	MathVector3 ReadMoveInput();

	bool IsStagePresentationInputGateLocked(ECS::World& world);

	MathVector3 GetTransformWorldPosition(
		ECS::World& world,
		ECS::Entity entity,
		const ECS::TransformComponent& transform);

	bool WriteTransformWorldPosition(
		ECS::World& world,
		ECS::Entity entity,
		ECS::TransformComponent& transform,
		const MathVector3& worldPosition);

	bool UpdateCharacterController(ECS::World& world, ECS::Entity entity, cmp_Player& player, float dt, float verticalDt, bool allowInput);

	// 動く床・壁（MoverRiderUtility.h）が Player を運ぶ / 押す移動を、周りの地形で止める。
	// 横と上の分。動く物の Collider をまだ前の位置に置いたまま呼ぶ。moverUser は動く物の Collider の user ポインタ。
	MathVector3 ClampMoverDisplacementBeforeSync(
		ECS::World& world,
		ECS::Entity entity,
		const cmp_Player& player,
		const MathVector3& from,
		const MathVector3& to,
		void* moverUser);

	// 下の分（drop は正の距離）。動く物の Collider を新しい位置へ動かした後に呼ぶ。
	MathVector3 ClampMoverDropAfterSync(
		ECS::World& world,
		ECS::Entity entity,
		const cmp_Player& player,
		const MathVector3& from,
		float drop);

	// 動く床・壁と周りの地形に挟まれて形の中へ入った Player を逃がす先が、周りの地形・動く物の Collider に
	// めり込まないか（動く物の Collider を新しい位置へ動かした後に呼ぶ）。
	bool IsMoverEscapePositionFree(
		ECS::World& world,
		ECS::Entity entity,
		const cmp_Player& player,
		const MathVector3& position);

	MathVector3 ResolveSceneToSunDirection(const LightConstantBuffer& lightData);
}
