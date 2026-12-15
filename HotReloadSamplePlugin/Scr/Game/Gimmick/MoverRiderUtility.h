#pragma once

// 動く床・壁（cmp_OffsetMover / cmp_MovingWall）が、乗っている Player を運び、ぶつかった Player を押し出す。
// 両方の System で同じ処理を使う（もとは sys_OffsetMover の中にあった）。

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

#include <DirectXMath.h>

#include "Scr/Game/Player/cmp_Player.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Move/EntityTransformUtility.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Scr/Common/Physics/sys_PhysicsCollider.h"
#include "Scr/Game/Player/Movement/PlayerCharacterController.h"

namespace MoverRider
{
	// ---- すり抜け防止 ----
	//
	// Player は自分の移動の中で床・壁を押し返すが、押し返せる距離には上限がある。
	// 相手が1フレームでそれを超えて動くと Player が形の内側へ入り、そのまま抜けてしまう。
	// そこで動く側が、自分の移動量を細かく刻みながら Player を運ぶ・押し出す。
	//
	// 形は Collider の三角形ではなくモデルの境界ボックスで見る。
	// Bullet の問い合わせは相手を1つに絞れず、周りの地形まで拾ってしまうため。

	// 上に乗っているとみなす、足元と箱の隙間。
	constexpr float kRiderTolerance = 0.12f;
	// これより強く上向きに跳んでいる間は、乗っていない扱いにする。
	constexpr float kRiderMaxRiseSpeed = 0.5f;
	// これより浅い重なりは接触とみなして押さない。
	constexpr float kAllowedPenetration = 0.005f;
	// 1フレームに刻む回数の上限。極端な移動量でも処理が膨らまないようにする。
	constexpr int kMaxSubsteps = 64;
	// 横へ動く床の上面が足元からこの高さ以内なら、横へ押さずに上へ乗せる（段差を上るのと同じ扱い）。
	constexpr float kEdgeStepLift = 0.15f;
	// Controller が動く物を足元の床としていても、足元が上面からこれより下なら乗っている扱いにしない。
	// 見た目（境界ボックス）と Collider の上面のずれはこの範囲で許す。
	constexpr float kGroundUserTopTolerance = 0.35f;

	struct MoverBox
	{
		DirectX::XMFLOAT3 center{ 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT3 axis[3]{};
		float half[3]{ 0.0f, 0.0f, 0.0f };
	};

	struct PlayerCapsule
	{
		float radius = 0.35f;
		float halfHeight = 0.55f;
		// Transform位置からカプセル中心までの高さ。
		float centerOffsetY = 0.0f;
	};

	// モデル境界ボックスを world 行列で置いた有向箱を作る。スケールは軸の長さから取る。
	inline bool BuildMoverBox(ECS::World& world, ECS::Entity entity, const Math::Matrix& worldMatrix, float padding, MoverBox& out)
	{
		using namespace DirectX;
		const auto* renderer = world.Get<ECS::cmp_ModelRenderer>(entity);
		if (!renderer) return false;
		const auto data = renderer->GetModelDataShared();
		if (!data || !data->HasBounds()) return false;

		const XMMATRIX m = static_cast<XMMATRIX>(worldMatrix);
		const XMFLOAT3& localCenter = data->GetBoundsCenter();
		const XMFLOAT3& localExtents = data->GetBoundsExtents();
		XMStoreFloat3(&out.center, XMVector3TransformCoord(XMLoadFloat3(&localCenter), m));

		const float extents[3]{ localExtents.x, localExtents.y, localExtents.z };
		for (int i = 0; i < 3; ++i)
		{
			const XMVECTOR basis = m.r[i];
			const float length = XMVectorGetX(XMVector3Length(basis));
			if (!std::isfinite(length) || length <= 1.0e-6f) return false;
			XMStoreFloat3(&out.axis[i], XMVectorScale(basis, 1.0f / length));
			out.half[i] = (std::max)(extents[i], 0.0f) * length + padding;
		}
		return true;
	}

	inline DirectX::XMVECTOR ClosestPointOnBox(const MoverBox& box, DirectX::FXMVECTOR point)
	{
		using namespace DirectX;
		const XMVECTOR center = XMLoadFloat3(&box.center);
		const XMVECTOR offset = XMVectorSubtract(point, center);
		XMVECTOR result = center;
		for (int i = 0; i < 3; ++i)
		{
			const XMVECTOR axis = XMLoadFloat3(&box.axis[i]);
			const float d = std::clamp(XMVectorGetX(XMVector3Dot(offset, axis)), -box.half[i], box.half[i]);
			result = XMVectorAdd(result, XMVectorScale(axis, d));
		}
		return result;
	}

	// 箱の中心から見た、指定方向への箱の厚み（半分）。
	inline float BoxExtentAlong(const MoverBox& box, DirectX::FXMVECTOR direction)
	{
		using namespace DirectX;
		float extent = 0.0f;
		for (int i = 0; i < 3; ++i)
		{
			extent += std::fabs(XMVectorGetX(XMVector3Dot(XMLoadFloat3(&box.axis[i]), direction))) * box.half[i];
		}
		return extent;
	}

	inline PlayerCapsule ResolvePlayerCapsule(const cmp_Player& player)
	{
		PlayerCapsule capsule{};
		capsule.radius = (std::max)(std::isfinite(player.m_capsuleRadius) ? player.m_capsuleRadius : 0.35f, 0.01f);
		capsule.halfHeight = (std::max)(std::isfinite(player.m_capsuleHeight) ? player.m_capsuleHeight : 1.10f, 0.0f) * 0.5f;
		capsule.centerOffsetY = player.m_useFootPositionAsOrigin ? (capsule.radius + capsule.halfHeight) : 0.0f;
		// 当たりの太さは Controller と同じ「半径 - Skin」にする（中心の高さは本来の半径のまま）。
		// Controller は Collider からこの太さだけ離れて止まるので、本来の半径で測ると、壁に触れて立っているだけで
		// 「めり込んでいる」と判定し、壁が面に沿って動くたびに Player を壁の端まで押し流していた。
		const float skin = std::isfinite(player.m_capsuleSkinWidth) ? (std::max)(player.m_capsuleSkinWidth, 0.0f) : 0.0f;
		capsule.radius = (std::max)(capsule.radius - skin, 0.01f);
		return capsule;
	}

	// カプセルの芯（線分）と箱の最短距離と、その2点。凸同士なので、線分上の点と箱上の点を
	// 交互に最寄りへ寄せていくと数回で収束する。
	inline float CapsuleBoxClosest(const MoverBox& box, const PlayerCapsule& capsule, DirectX::FXMVECTOR position,
		DirectX::XMVECTOR& outOnSegment, DirectX::XMVECTOR& outOnBox)
	{
		using namespace DirectX;
		const XMVECTOR center = XMVectorAdd(position, XMVectorSet(0.0f, capsule.centerOffsetY, 0.0f, 0.0f));
		const XMVECTOR a = XMVectorSubtract(center, XMVectorSet(0.0f, capsule.halfHeight, 0.0f, 0.0f));
		const XMVECTOR ab = XMVectorSet(0.0f, capsule.halfHeight * 2.0f, 0.0f, 0.0f);
		const float abLengthSq = XMVectorGetX(XMVector3LengthSq(ab));

		const auto closestT = [&](FXMVECTOR p) -> float
		{
			if (abLengthSq <= 1.0e-8f) return 0.0f;
			return std::clamp(XMVectorGetX(XMVector3Dot(XMVectorSubtract(p, a), ab)) / abLengthSq, 0.0f, 1.0f);
		};

		float t = closestT(XMLoadFloat3(&box.center));
		for (int i = 0; i < 6; ++i)
		{
			const XMVECTOR onSegment = XMVectorAdd(a, XMVectorScale(ab, t));
			const float next = closestT(ClosestPointOnBox(box, onSegment));
			const bool converged = std::fabs(next - t) <= 1.0e-4f;
			t = next;
			if (converged) break;
		}

		outOnSegment = XMVectorAdd(a, XMVectorScale(ab, t));
		outOnBox = ClosestPointOnBox(box, outOnSegment);
		return XMVectorGetX(XMVector3Length(XMVectorSubtract(outOnSegment, outOnBox)));
	}

	inline float CapsuleBoxDistance(const MoverBox& box, const PlayerCapsule& capsule, DirectX::FXMVECTOR position)
	{
		DirectX::XMVECTOR onSegment{};
		DirectX::XMVECTOR onBox{};
		return CapsuleBoxClosest(box, capsule, position, onSegment, onBox);
	}

	inline bool CapsuleOverlapsBox(const MoverBox& box, const PlayerCapsule& capsule, DirectX::FXMVECTOR position)
	{
		return CapsuleBoxDistance(box, capsule, position) < capsule.radius - kAllowedPenetration;
	}

	// 足元の球が箱の上面に触れているか。横から触れているだけの壁は乗っている扱いにしない。
	inline bool IsStandingOnBox(const MoverBox& box, const PlayerCapsule& capsule, const cmp_Player& player, DirectX::FXMVECTOR position)
	{
		using namespace DirectX;
		if (player.m_verticalVelocity > kRiderMaxRiseSpeed) return false;

		const XMVECTOR footSphere = XMVectorAdd(position,
			XMVectorSet(0.0f, capsule.centerOffsetY - capsule.halfHeight, 0.0f, 0.0f));
		const XMVECTOR closest = ClosestPointOnBox(box, footSphere);
		const float distance = XMVectorGetX(XMVector3Length(XMVectorSubtract(footSphere, closest)));
		if (distance > capsule.radius + kRiderTolerance) return false;
		return XMVectorGetY(closest) <= XMVectorGetY(footSphere) - capsule.radius * 0.5f;
	}

	// 重なっている Player を direction へ動かし、箱から出るまでの最短距離を返す。
	// 直線と凸形の重なりは1区間なので、出た側と入っている側の二分探索で決まる。
	inline float FindSeparationDistance(const MoverBox& box, const PlayerCapsule& capsule,
		DirectX::FXMVECTOR position, DirectX::FXMVECTOR direction, float maxDistance)
	{
		using namespace DirectX;
		float inside = 0.0f;
		float outside = maxDistance;
		if (CapsuleOverlapsBox(box, capsule, XMVectorAdd(position, XMVectorScale(direction, outside))))
		{
			return outside;
		}
		for (int i = 0; i < 16; ++i)
		{
			const float mid = (inside + outside) * 0.5f;
			if (CapsuleOverlapsBox(box, capsule, XMVectorAdd(position, XMVectorScale(direction, mid)))) inside = mid;
			else outside = mid;
		}
		return outside;
	}

	// sys_Player と同じ書き方で、Player の World 平行移動だけを差し替える。
	inline void WritePlayerWorldPosition(ECS::World& world, ECS::Entity entity, ECS::TransformComponent& transform,
		const Math::Vector3& worldPosition)
	{
		const bool hasValidParent =
			transform.hasParent &&
			transform.parent.IsValid() &&
			transform.parent != entity &&
			world.IsAlive(transform.parent) &&
			world.Has<ECS::TransformComponent>(transform.parent);

		if (hasValidParent)
		{
			Math::Matrix desiredWorld = ECS::EntityTransformUtility::BuildFreshWorld(world, entity);
			desiredWorld._41 = worldPosition.x;
			desiredWorld._42 = worldPosition.y;
			desiredWorld._43 = worldPosition.z;

			const Math::Matrix parentWorld = ECS::EntityTransformUtility::BuildFreshWorld(world, transform.parent);
			const float determinant = parentWorld.Determinant();
			if (!std::isfinite(determinant) || std::fabs(determinant) <= 1.0e-8f) return;

			transform.transform.SetLocalMatrix(desiredWorld * parentWorld.Invert());
			transform.world = desiredWorld;
		}
		else
		{
			transform.transform.position = worldPosition;
			transform.transform.matrixMode = false;
			transform.transform.hasMatrixModeTRSSnapshot = false;
			transform.transform.MarkDirty();
			transform.world = transform.transform.GetLocalMatrixSM();
		}
		transform.dirty = true;
	}

	// 動く物の今フレームの移動 delta に対して、Player を運ぶ・押し出す。
	// 乗っている Player を運ぶか・押し出しの余白・1回で進める最大距離。
	struct RiderSettings
	{
		bool carryRiders = true;
		float pushPadding = 0.02f;
		float maxSubstepDistance = 0.10f;
	};

	// 乗っているか。Controller が最後に立った床がこの動く物の Collider なら、境界ボックスの形に関係なく乗っている。
	// 境界ボックスだけで見ると、見た目と Collider がずれた床では乗っていても運ばれず、床だけ先に動いて
	// 足元が床の中に入っていた（上昇中ならそのまま床をすり抜けて落ちる）。
	inline bool IsRidingMover(const MoverBox& box, const PlayerCapsule& capsule, const cmp_Player& player,
		DirectX::FXMVECTOR position, void* moverUser)
	{
		if (player.m_verticalVelocity > kRiderMaxRiseSpeed) return false;
		if (moverUser && player.m_grounded && player.m_runtimeGroundUser == moverUser)
		{
			// 足元が動く物の上面の近くにある時だけ。壁に寄り添って立つと、足元の確認の一部が壁の中から始まり、
			// 壁の Collider を「床」として拾うことがある。それで乗っている扱いになり、壁の横に立つ Player が
			// 壁と一緒に運ばれていた（壁の端が通り過ぎるまで離れられなかった）。
			const float boxTop = box.center.y + BoxExtentAlong(box, DirectX::XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
			const float footBottom = DirectX::XMVectorGetY(position) + capsule.centerOffsetY - capsule.halfHeight - capsule.radius;
			if (footBottom >= boxTop - kGroundUserTopTolerance) return true;
		}
		return IsStandingOnBox(box, capsule, player, position);
	}

	// 下りてくる物の下にいる Player を、横の一番近い出口へ押し出す。下へ押すと地面へ押し込むことになる。
	// 以前は下りてくる物は一切押さなかったため、真下にいる Player は箱の中へ入ったままになっていた。
	inline bool FindHorizontalEscape(const MoverBox& box, const PlayerCapsule& capsule,
		DirectX::FXMVECTOR position, float searchDistance, DirectX::XMVECTOR& outPush)
	{
		using namespace DirectX;
		constexpr float kDiagonal = 0.70710678f;
		const XMVECTOR directions[8]{
			XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f), XMVectorSet(-1.0f, 0.0f, 0.0f, 0.0f),
			XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f), XMVectorSet(0.0f, 0.0f, -1.0f, 0.0f),
			XMVectorSet(kDiagonal, 0.0f, kDiagonal, 0.0f), XMVectorSet(-kDiagonal, 0.0f, kDiagonal, 0.0f),
			XMVectorSet(kDiagonal, 0.0f, -kDiagonal, 0.0f), XMVectorSet(-kDiagonal, 0.0f, -kDiagonal, 0.0f),
		};
		float best = searchDistance;
		bool found = false;
		for (const XMVECTOR& direction : directions)
		{
			const float distance = FindSeparationDistance(box, capsule, position, direction, searchDistance);
			if (distance < best)
			{
				best = distance;
				outPush = XMVectorScale(direction, distance);
				found = true;
			}
		}
		return found;
	}

	// これより深く動く物の中へ入っている Player を「挟まれた」とみなして逃がす。浅い接触は Controller の押し出しに任せる。
	constexpr float kEmbeddedDepth = 0.04f;

	// 動く物の実際の Collider に対する押し戻し（offset は Collider を仮にずらす量）。
	// 境界ボックスではなく Collider の形で測るので、端が崩れた壁・段のある床でも、見えている形どおりに押す。
	inline bool ComputeColliderPush(const PlayerCapsule& capsule, DirectX::FXMVECTOR position, void* moverUser,
		DirectX::FXMVECTOR offset, float maxCorrection, DirectX::XMVECTOR& outCorrection)
	{
		using namespace DirectX;
		if (!moverUser) return false;
		XMFLOAT3 center{};
		XMStoreFloat3(&center, XMVectorAdd(position, XMVectorSet(0.0f, capsule.centerOffsetY, 0.0f, 0.0f)));
		XMFLOAT3 shift{};
		XMStoreFloat3(&shift, offset);
		XMFLOAT3 correction{};
		XMFLOAT3 normal{};
		if (!Physics::PhysicsWorld::Instance().ComputeCapsuleDepenetrationAgainstUser(
			center, capsule.radius, capsule.halfHeight * 2.0f, moverUser, shift, correction, normal,
			kAllowedPenetration, maxCorrection))
		{
			return false;
		}
		outCorrection = XMVectorSet(correction.x, correction.y, correction.z, 0.0f);
		const float length = XMVectorGetX(XMVector3Length(outCorrection));
		return std::isfinite(length) && length > 1.0e-5f;
	}

	// 動く物と別のモデル・地形の間に挟まれ、新しい位置の動く物の中へ入ったままの Player を、
	// 開いている側（横へ抜ける・上に乗る）の一番近い所へ押し出す。逃げ先は壁・地形・動く物にめり込まない所だけ。
	// 動く物を突き抜ける向き（動く物の進む向きの逆）は探さない。
	inline bool FindSqueezeEscape(ECS::World& world, ECS::Entity playerEntity, const cmp_Player& player,
		const PlayerCapsule& capsule, const MoverBox& padded,
		DirectX::FXMVECTOR position, DirectX::FXMVECTOR moveDirection, DirectX::XMVECTOR& outPosition)
	{
		using namespace DirectX;
		constexpr float kDiagonal = 0.70710678f;
		XMVECTOR forward = XMVectorSetY(moveDirection, 0.0f);
		const float forwardLength = XMVectorGetX(XMVector3Length(forward));
		forward = (std::isfinite(forwardLength) && forwardLength > 1.0e-4f)
			? XMVectorScale(forward, 1.0f / forwardLength)
			: XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f);
		const XMVECTOR side = XMVectorSet(-XMVectorGetZ(forward), 0.0f, XMVectorGetX(forward), 0.0f);
		const XMVECTOR candidates[]{
			side, XMVectorNegate(side), XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f), forward,
			XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f), XMVectorSet(-1.0f, 0.0f, 0.0f, 0.0f),
			XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f), XMVectorSet(0.0f, 0.0f, -1.0f, 0.0f),
			XMVectorSet(kDiagonal, 0.0f, kDiagonal, 0.0f), XMVectorSet(-kDiagonal, 0.0f, kDiagonal, 0.0f),
			XMVectorSet(kDiagonal, 0.0f, -kDiagonal, 0.0f), XMVectorSet(-kDiagonal, 0.0f, -kDiagonal, 0.0f),
		};

		float best = (std::numeric_limits<float>::max)();
		bool found = false;
		for (const XMVECTOR& direction : candidates)
		{
			// 動く物を突き抜ける向き（進む向きの逆に近い向き）は使わない。
			if (XMVectorGetX(XMVector3Dot(direction, forward)) < -0.5f) continue;
			const float maxDistance = BoxExtentAlong(padded, direction) * 2.0f + (capsule.radius + capsule.halfHeight) * 2.0f;
			const float stepDistance = (std::max)(0.04f, maxDistance / 48.0f);
			for (float d = stepDistance; d <= maxDistance && d < best; d += stepDistance)
			{
				const XMVECTOR candidate = XMVectorAdd(position, XMVectorScale(direction, d));
				XMFLOAT3 c{};
				XMStoreFloat3(&c, candidate);
				if (!PlayerRuntime::IsMoverEscapePositionFree(world, playerEntity, player, PlayerRuntime::MathVector3(c.x, c.y, c.z))) continue;
				best = d;
				outPosition = candidate;
				found = true;
				break;
			}
		}
		return found;
	}

	// 動く物の今フレームの移動 delta に対して、Player を運ぶ・押し出す。
	//
	// 流れ:
	//  1. 箱（モデル境界）を刻みながら動かし、乗っている Player を運ぶ・ぶつかった Player を押し出す。
	//  2. 横と上の分を、周りの地形で止める（動く物の Collider はまだ前の位置）。
	//  3. syncMoverBody() で動く物の Collider を新しい位置へ動かす（どの経路でも必ず1回呼ぶ）。
	//  4. 下の分を、新しい位置の床・周りの地形で止める。
	// 以前は運ぶ・押す移動が周りの地形を一切見ていなかったため、床が下がると縁の地面へ、
	// 壁へ寄ると壁の中へ Player を押し込み、次の床確認が地形の内側から始まってすり抜けていた。
	template <class SyncMoverBody>
	inline void ResolvePlayersAgainstMover(ECS::World& world, ECS::Entity moverEntity, const RiderSettings& mover,
		const Math::Matrix& previousWorld, const Math::Vector3& delta, SyncMoverBody&& syncMoverBody)
	{
		using namespace DirectX;
		const float distance = delta.Length();
		MoverBox startBox{};
		if (!std::isfinite(distance) || distance <= 1.0e-5f ||
			!BuildMoverBox(world, moverEntity, previousWorld, mover.pushPadding, startBox))
		{
			syncMoverBody();
			return;
		}

		auto* physics = world.GetSystem<ECS::sys_PhysicsCollider>();
		void* moverUser = physics ? physics->GetColliderUserPointer(moverEntity) : nullptr;

		const int steps = std::clamp(
			static_cast<int>(std::ceil(distance / (std::max)(mover.maxSubstepDistance, 0.01f))),
			1, kMaxSubsteps);
		const XMVECTOR totalDelta = XMVectorSet(delta.x, delta.y, delta.z, 0.0f);
		const XMVECTOR stepDelta = XMVectorScale(totalDelta, 1.0f / static_cast<float>(steps));
		const XMVECTOR direction = XMVectorScale(totalDelta, 1.0f / distance);
		const XMVECTOR up = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
		const float stepLength = distance / static_cast<float>(steps);
		// 下へ動く物は、進む向きへ押すと Player を地面へ押し込む。真下にいる Player は横へ逃がす。
		const bool movingDown = XMVectorGetY(direction) < -0.7f;

		struct PendingMove
		{
			ECS::Entity entity{};
			XMFLOAT3 start{};
			XMFLOAT3 target{};
			bool riding = false;
			bool pushedUp = false;
		};
		std::vector<PendingMove> pending;

		world.View<cmp_Player, ECS::TransformComponent>(
			[&](ECS::Entity playerEntity, cmp_Player& player, ECS::TransformComponent&)
			{
				if (playerEntity == moverEntity) return;
				// ゴール演出中の Player は演出が毎フレーム姿勢を決める。ここで押す・運ぶと
				// 演出の位置と行き来して、プレイヤーとカメラが小刻みに揺れていた。
				if (player.m_goal) return;

				const PlayerCapsule capsule = ResolvePlayerCapsule(player);
				const Math::Vector3 startPosition =
					ECS::EntityTransformUtility::BuildFreshWorld(world, playerEntity).Translation();
				if (!std::isfinite(startPosition.x) || !std::isfinite(startPosition.y) || !std::isfinite(startPosition.z)) return;

				XMVECTOR position = XMVectorSet(startPosition.x, startPosition.y, startPosition.z, 1.0f);
				MoverBox box = startBox;
				bool riding = mover.carryRiders && IsRidingMover(box, capsule, player, position, moverUser);
				bool moved = false;
				bool pushedUp = false;

				for (int step = 0; step < steps; ++step)
				{
					XMStoreFloat3(&box.center, XMVectorAdd(XMLoadFloat3(&box.center), stepDelta));

					if (riding)
					{
						position = XMVectorAdd(position, stepDelta);
						moved = true;
						continue;
					}

					if (!CapsuleOverlapsBox(box, capsule, position)) continue;

					const float searchDistance = stepLength
						+ BoxExtentAlong(box, direction) * 2.0f
						+ (capsule.radius + capsule.halfHeight) * 2.0f;

					if (movingDown)
					{
						// 上に居る（カプセルの中心が箱の上面より上）なら、箱は離れていくだけなので押さない。
						const float boxTop = box.center.y + BoxExtentAlong(box, up);
						const float capsuleCenterY = XMVectorGetY(position) + capsule.centerOffsetY;
						if (capsuleCenterY >= boxTop) continue;

						const float horizontalSearch = BoxExtentAlong(box, XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f)) * 2.0f
							+ BoxExtentAlong(box, XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f)) * 2.0f
							+ capsule.radius * 2.0f;
						XMVECTOR push{};
						if (FindHorizontalEscape(box, capsule, position, horizontalSearch, push))
						{
							position = XMVectorAdd(position, push);
							moved = true;
						}
						continue;
					}

					// 動く物の実際の Collider で、この刻みの位置での押し戻しを測る。
					// 境界ボックスは大まかな絞り込みにだけ使う（端が崩れた壁などでは、ボックスは見えている形より大きい）。
					// 以前はボックスで押していたため、壁の角の何も無い所で押されて、角に吸い付くように感じていた。
					XMVECTOR correction{};
					bool hasCorrection = false;
					if (moverUser)
					{
						const XMVECTOR offset = XMVectorScale(stepDelta, static_cast<float>(step + 1));
						hasCorrection = ComputeColliderPush(capsule, position, moverUser, offset,
							stepLength + capsule.radius * 2.0f, correction);
						if (!hasCorrection) continue;
					}

					// 横へ動く床の上面が足元へ潜り込んだだけ（足が上面のすぐ上）なら、横へ押さずに段差のように上へ乗せる。
					// 横へ押すと、床の端に立つ Player が床の進む向きへ弾き出され、床ごと引きずられたり跳んだりしていた。
					if (std::fabs(XMVectorGetY(direction)) < 0.7f)
					{
						const float boxTop = box.center.y + BoxExtentAlong(box, up);
						const float footBottom = XMVectorGetY(position) + capsule.centerOffsetY - capsule.halfHeight - capsule.radius;
						if (boxTop - footBottom <= kEdgeStepLift)
						{
							const float lift = FindSeparationDistance(box, capsule, position, up, kEdgeStepLift + mover.pushPadding + 0.02f);
							if (!CapsuleOverlapsBox(box, capsule, XMVectorAdd(position, XMVectorScale(up, lift))))
							{
								position = XMVectorAdd(position, XMVectorScale(up, lift));
								moved = true;
								pushedUp = true;
								if (mover.carryRiders) riding = true;
								continue;
							}
						}
					}

					if (hasCorrection)
					{
						// 押す向きは Collider の面の法線。下向きには押さない（地面へ押し込むため）、横の成分だけで押す。
						if (XMVectorGetY(correction) < 0.0f) correction = XMVectorSetY(correction, 0.0f);
						const float correctionLength = XMVectorGetX(XMVector3Length(correction));
						if (!std::isfinite(correctionLength) || correctionLength <= 1.0e-5f) continue;
						const XMVECTOR pushDirection = XMVectorScale(correction, 1.0f / correctionLength);
						// 面に沿って動いている・離れていく物は、触れているだけなので押さない（壁沿いに引きずらない）。
						if (XMVectorGetX(XMVector3Dot(stepDelta, pushDirection)) <= 1.0e-6f) continue;
						position = XMVectorAdd(position, correction);
						moved = true;
						if (XMVectorGetY(pushDirection) > 0.3f) pushedUp = true;
					}
					else
					{
						// Collider が無い動く物だけ、境界ボックスの面の法線で押す。
						XMVECTOR onSegment{};
						XMVECTOR onBox{};
						const float contactDistance = CapsuleBoxClosest(box, capsule, position, onSegment, onBox);
						XMVECTOR pushDirection = direction;
						float pushSearch = searchDistance;
						if (contactDistance > 1.0e-4f)
						{
							XMVECTOR normal = XMVectorScale(XMVectorSubtract(onSegment, onBox), 1.0f / contactDistance);
							if (XMVectorGetY(normal) < 0.0f)
							{
								normal = XMVectorSetY(normal, 0.0f);
								const float horizontalLength = XMVectorGetX(XMVector3Length(normal));
								if (horizontalLength <= 1.0e-4f) continue;
								normal = XMVectorScale(normal, 1.0f / horizontalLength);
							}
							if (XMVectorGetX(XMVector3Dot(stepDelta, normal)) <= 1.0e-6f) continue;
							pushDirection = normal;
							pushSearch = stepLength + capsule.radius * 2.0f + mover.pushPadding;
						}
						const float push = FindSeparationDistance(box, capsule, position, pushDirection, pushSearch);
						position = XMVectorAdd(position, XMVectorScale(pushDirection, push));
						moved = true;
						if (XMVectorGetY(pushDirection) > 0.3f) pushedUp = true;
					}

					// 下から持ち上げられた後は上に乗っているので、以降の刻みは一緒に運ぶ。
					if (mover.carryRiders && IsStandingOnBox(box, capsule, player, position)) riding = true;
				}

				if (!moved) return;

				PendingMove move{};
				move.entity = playerEntity;
				move.start = XMFLOAT3(startPosition.x, startPosition.y, startPosition.z);
				XMStoreFloat3(&move.target, position);
				move.riding = riding;
				move.pushedUp = pushedUp;
				pending.push_back(move);
			});

		// 2. 横と上の分を周りの地形で止める。動く物の Collider はまだ前の位置にいる。
		bool anyDrop = false;
		std::vector<float> drops(pending.size(), 0.0f);
		for (size_t i = 0; i < pending.size(); ++i)
		{
			PendingMove& move = pending[i];
			const auto* player = world.Get<cmp_Player>(move.entity);
			if (!player) continue;
			const PlayerRuntime::MathVector3 from(move.start.x, move.start.y, move.start.z);
			const PlayerRuntime::MathVector3 to(move.target.x, move.target.y, move.target.z);
			const PlayerRuntime::MathVector3 clamped =
				PlayerRuntime::ClampMoverDisplacementBeforeSync(world, move.entity, *player, from, to, moverUser);
			drops[i] = (std::max)(0.0f, move.start.y - move.target.y);
			move.target = XMFLOAT3(clamped.x, clamped.y, clamped.z);
			if (drops[i] > 1.0e-5f) anyDrop = true;
		}

		// 3. 動く物の Collider を新しい位置へ。
		syncMoverBody();

		// 4. 下の分を、下がった床・周りの地形で止める。Kinematic の床は owner 行列から同期されるので先に反映する。
		if (anyDrop) Physics::PhysicsWorld::Instance().SynchronizeOwnerTransforms(false);

		// 新しい位置の形（逃がす距離の見積もりに使う）。
		MoverBox endSolid{};
		const bool hasEndSolid = BuildMoverBox(world, moverEntity, previousWorld, 0.0f, endSolid);
		if (hasEndSolid) XMStoreFloat3(&endSolid.center, XMVectorAdd(XMLoadFloat3(&endSolid.center), totalDelta));
		MoverBox endPadded = startBox;
		XMStoreFloat3(&endPadded.center, XMVectorAdd(XMLoadFloat3(&endPadded.center), totalDelta));

		for (size_t i = 0; i < pending.size(); ++i)
		{
			PendingMove& move = pending[i];
			auto* player = world.Get<cmp_Player>(move.entity);
			auto* playerTransform = world.Get<ECS::TransformComponent>(move.entity);
			if (!player || !playerTransform) continue;

			if (drops[i] > 1.0e-5f)
			{
				const PlayerRuntime::MathVector3 from(move.target.x, move.target.y, move.target.z);
				const PlayerRuntime::MathVector3 dropped =
					PlayerRuntime::ClampMoverDropAfterSync(world, move.entity, *player, from, drops[i]);
				move.target = XMFLOAT3(dropped.x, dropped.y, dropped.z);
			}

			if (!std::isfinite(move.target.x) || !std::isfinite(move.target.y) || !std::isfinite(move.target.z)) continue;

			// 押し出しが周りの壁・地形で止められ（挟まれ）、新しい位置の動く物の中へ入ったままなら、開いている側へ押し出す。
			// 乗っている Player は上面に立っているだけなので対象外。
			if (!move.riding && hasEndSolid)
			{
				const PlayerCapsule capsule = ResolvePlayerCapsule(*player);
				const XMVECTOR target = XMLoadFloat3(&move.target);
				bool squeezed = false;
				if (moverUser)
				{
					// 動く物の Collider はもう新しい位置にある。
					XMVECTOR correction{};
					if (ComputeColliderPush(capsule, target, moverUser, XMVectorZero(), capsule.radius * 2.0f, correction))
					{
						squeezed = XMVectorGetX(XMVector3Length(correction)) > kEmbeddedDepth;
					}
				}
				else
				{
					squeezed = CapsuleBoxDistance(endSolid, capsule, target) < capsule.radius - kEmbeddedDepth;
				}

				XMVECTOR escaped{};
				if (squeezed && FindSqueezeEscape(world, move.entity, *player, capsule, endPadded, target, direction, escaped))
				{
					// 上へ逃がした（動く物の上に乗せた）時は、落下速度を引きずらないようにする。
					if (XMVectorGetY(escaped) > move.target.y + 1.0e-3f) move.pushedUp = true;
					XMStoreFloat3(&move.target, escaped);
				}
			}

			WritePlayerWorldPosition(world, move.entity, *playerTransform,
				Math::Vector3(move.target.x, move.target.y, move.target.z));

			// 運ばれた / 持ち上げられた Player が、前フレームの落下速度や接地の高さを引きずらないようにする。
			if ((move.riding || move.pushedUp) && player->m_verticalVelocity < 0.0f) player->m_verticalVelocity = 0.0f;
			player->m_stableGroundYValid = false;
			player->m_runtimeMovedByMover = true;
		}
	}
}
