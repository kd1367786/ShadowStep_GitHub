#include "Pch.h"
#include "Scr/Game/Player/Lighting/PlayerLightingZone.h"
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
#include "Scr/Game/Player/Movement/PlayerCharacterController.h"
#include "Scr/Game/Player/Editor/PlayerNodeFunctions.h"

using namespace PlayerSignals;

namespace PlayerRuntime
{
	namespace
	{
	Physics::CollisionGroup ResolveShadowRayMask(const cmp_Player& player)
	{
		uint16_t mask = player.m_shadowCollisionMask;
		if (mask == 0)
		{
			// 何も選ばれていない状態だと必ずfalseになるため、実用側へ戻す。
			mask = kDefaultShadowCollisionMask;
		}
		return static_cast<Physics::CollisionGroup>(mask);
	}

	uint32_t ResolveShadowTypeMask(const cmp_Player& player)
	{
		return (player.m_shadowTypeMask == 0u)
			? static_cast<uint32_t>(Physics::CollisionType::All)
			: player.m_shadowTypeMask;
	}

	struct ShadowSample
	{
		MathVector3 offset{};
	};

	std::array<ShadowSample, 5> BuildShadowSamples(float radius)
	{
		radius = (std::max)(0.0f, radius);
		return {
			ShadowSample{ MathVector3(0.0f, 0.0f, 0.0f) },
			ShadowSample{ MathVector3(radius, 0.0f, 0.0f) },
			ShadowSample{ MathVector3(-radius, 0.0f, 0.0f) },
			ShadowSample{ MathVector3(0.0f, 0.0f, radius) },
			ShadowSample{ MathVector3(0.0f, 0.0f, -radius) },
		};
	}

	bool RaycastShadowSample(
		const MathVector3& samplePosition,
		const MathVector3& sceneToSun,
		float startOffset,
		float rayDistance,
		void* ignoredUser,
		Physics::CollisionGroup collisionMask,
		uint32_t typeMask,
		float& outHitDistance)
	{
		const MathVector3 rayStart = samplePosition + sceneToSun * startOffset;
		const MathVector3 rayEnd = rayStart + sceneToSun * rayDistance;

		DirectX::XMFLOAT3 from{};
		DirectX::XMFLOAT3 to{};
		DirectX::XMStoreFloat3(&from, rayStart);
		DirectX::XMStoreFloat3(&to, rayEnd);

		Physics::RaycastHit hit{};
		const bool blocked = Physics::PhysicsWorld::Instance().RaycastIgnoringUserByGroupOnly(
			from,
			to,
			hit,
			ignoredUser,
			collisionMask,
			typeMask);

		outHitDistance = blocked ? rayDistance * std::clamp(hit.fraction, 0.0f, 1.0f) : -1.0f;
		return blocked;
	}

	MathVector3 ResolveGameLightPosition(
		ECS::World& world,
		ECS::Entity entity,
		const ECS::cmp_GameLightEmitter& light)
	{
		const MathVector3 offset(light.localOffset.x, light.localOffset.y, light.localOffset.z);
		if (light.followTransform)
		{
			if (const auto* transform = world.Get<ECS::TransformComponent>(entity))
			{
				const MathVector3 worldPosition = MathVector3::Transform(offset, transform->world);
				if (std::isfinite(worldPosition.x) && std::isfinite(worldPosition.y) && std::isfinite(worldPosition.z))
				{
					return worldPosition;
				}
			}
		}
		return MathVector3(
			light.manualPosition.x + light.localOffset.x,
			light.manualPosition.y + light.localOffset.y,
			light.manualPosition.z + light.localOffset.z);
	}

	MathVector3 ResolveConeDirection(ECS::World& world, ECS::Entity entity, bool followTransformRotation, const DirectX::XMFLOAT3& localDirection)
	{
		MathVector3 direction(localDirection.x, localDirection.y, localDirection.z);
		if (followTransformRotation)
		{
			if (const auto* transform = world.Get<ECS::TransformComponent>(entity))
			{
				const MathVector3 rotated = MathVector3::TransformNormal(direction, transform->world);
				if (std::isfinite(rotated.x) && std::isfinite(rotated.y) && std::isfinite(rotated.z) && rotated.LengthSquared() > 1.0e-8f) direction = rotated;
			}
		}
		if (!std::isfinite(direction.x) || !std::isfinite(direction.y) || !std::isfinite(direction.z) || direction.LengthSquared() <= 1.0e-8f)
			direction = MathVector3(0.0f, -1.0f, 0.0f);
		direction.Normalize();
		return direction;
	}

	bool IsInsideCone(const MathVector3& origin, const MathVector3& direction, const MathVector3& sample, float maxLength, float outerCos)
	{
		const MathVector3 delta = sample - origin;
		const float distance = delta.Length();
		if (!std::isfinite(distance) || distance > maxLength) return false;
		if (distance <= 1.0e-5f) return true;
		return (delta / distance).Dot(direction) >= outerCos;
	}

	DirectX::SimpleMath::Matrix ResolveShadowZoneWorld(
		ECS::World& world,
		ECS::Entity entity,
		const ECS::cmp_ShadowZone& zone)
	{
		using Matrix = DirectX::SimpleMath::Matrix;
		using Quaternion = DirectX::SimpleMath::Quaternion;

		if (!zone.followTransform)
		{
			return Matrix::CreateTranslation(
				zone.manualPosition.x + zone.localOffset.x,
				zone.manualPosition.y + zone.localOffset.y,
				zone.manualPosition.z + zone.localOffset.z);
		}

		const auto* transform = world.Get<ECS::TransformComponent>(entity);
		if (!transform)
		{
			return Matrix::CreateTranslation(
				zone.manualPosition.x + zone.localOffset.x,
				zone.manualPosition.y + zone.localOffset.y,
				zone.manualPosition.z + zone.localOffset.z);
		}

		Matrix base = transform->world;
		if (!zone.useTransformScale)
		{
			MathVector3 scale = MathVector3::One;
			Quaternion rotation = Quaternion::Identity;
			MathVector3 translation = MathVector3::Zero;
			Matrix decomposable = base;
			if (decomposable.Decompose(scale, rotation, translation))
			{
				rotation.Normalize();
				base = Matrix::CreateFromQuaternion(rotation) * Matrix::CreateTranslation(translation);
			}
		}

		return Matrix::CreateTranslation(zone.localOffset.x, zone.localOffset.y, zone.localOffset.z) * base;
	}

	bool IsInsideShadowZone(
		ECS::World& world, ECS::Entity entity, const ECS::cmp_ShadowZone& zone, const MathVector3& playerSample)
	{
		using Matrix = DirectX::SimpleMath::Matrix;
		Matrix zoneWorld = ResolveShadowZoneWorld(world, entity, zone);
		if (zone.shape == static_cast<int>(ECS::ShadowZoneShape::Cone))
		{
			float scaleFactor = 1.0f;
			if (zone.followTransform && zone.useTransformScale)
			{
				const auto& m = zoneWorld;
				const float sx = std::sqrt(m._11 * m._11 + m._12 * m._12 + m._13 * m._13);
				const float sy = std::sqrt(m._21 * m._21 + m._22 * m._22 + m._23 * m._23);
				const float sz = std::sqrt(m._31 * m._31 + m._32 * m._32 + m._33 * m._33);
				scaleFactor = (std::max)(0.001f, (std::max)(sx, (std::max)(sy, sz)));
			}
			const MathVector3 origin = zoneWorld.Translation();
			const MathVector3 direction = ResolveConeDirection(world, entity, zone.followTransformRotation, zone.direction);
			return IsInsideCone(origin, direction, playerSample, zone.coneLength * scaleFactor, zone.SpotOuterCos());
		}

		Matrix inverse = zoneWorld.Invert();
		const MathVector3 local = MathVector3::Transform(playerSample, inverse);
		if (!std::isfinite(local.x) || !std::isfinite(local.y) || !std::isfinite(local.z)) return false;
		switch (static_cast<ECS::ShadowZoneShape>(std::clamp(zone.shape, 0, 3)))
		{
		case ECS::ShadowZoneShape::Sphere:
			return local.LengthSquared() <= zone.sphereRadius * zone.sphereRadius;
		case ECS::ShadowZoneShape::Cylinder:
			return (local.x * local.x + local.z * local.z) <= zone.cylinderRadius * zone.cylinderRadius && std::fabs(local.y) <= zone.cylinderHalfHeight;
		case ECS::ShadowZoneShape::Cone:
			return false;
		case ECS::ShadowZoneShape::Box:
		default:
			return std::fabs(local.x) <= zone.boxHalfExtents.x && std::fabs(local.y) <= zone.boxHalfExtents.y && std::fabs(local.z) <= zone.boxHalfExtents.z;
		}
	}

	bool IsGameLightBlocked(
		const ECS::cmp_GameLightEmitter& light,
		const MathVector3& playerSample,
		const MathVector3& lightPosition,
		void* ignoredPlayerUser)
	{
		MathVector3 toLight = lightPosition - playerSample;
		const float distance = toLight.Length();
		if (!std::isfinite(distance) || distance <= 0.001f) return false;
		toLight /= distance;

		const float startOffset = (std::min)(light.rayStartOffset, distance * 0.40f);
		const float endOffset = (std::min)(light.rayEndOffset, distance * 0.40f);
		const MathVector3 start = playerSample + toLight * startOffset;
		const MathVector3 end = lightPosition - toLight * endOffset;
		if ((end - start).LengthSquared() <= 1.0e-6f) return false;

		DirectX::XMFLOAT3 from{};
		DirectX::XMFLOAT3 to{};
		DirectX::XMStoreFloat3(&from, start);
		DirectX::XMStoreFloat3(&to, end);

		Physics::RaycastHit hit{};
		const auto collisionMask = static_cast<Physics::CollisionGroup>(
			light.shadowCollisionMask != 0
			? light.shadowCollisionMask
			: kDefaultShadowCollisionMask);
		const uint32_t typeMask = light.shadowTypeMask != 0
			? light.shadowTypeMask
			: static_cast<uint32_t>(Physics::CollisionType::All);

		return Physics::PhysicsWorld::Instance().RaycastIgnoringUserByGroupOnly(
			from,
			to,
			hit,
			ignoredPlayerUser,
			collisionMask,
			typeMask);
	}

	void EmitLightingZoneSignals(ECS::World& world, ECS::Entity entity, cmp_Player& player)
	{
		if (player.m_inSafeZone && !player.m_prevInSafeZone)
		{
			NODEGRAPH_SIGNAL(world, entity, PlayerSafeZoneEnter);
		}
		if (player.m_inDangerZone && !player.m_prevInDangerZone)
		{
			NODEGRAPH_SIGNAL(world, entity, PlayerDangerZoneEnter);
		}
		if (!player.m_inSafeZone && !player.m_inDangerZone &&
			(player.m_prevInSafeZone || player.m_prevInDangerZone))
		{
			NODEGRAPH_SIGNAL(world, entity, PlayerLightingZoneExit);
		}
		player.m_prevInSafeZone = player.m_inSafeZone;
		player.m_prevInDangerZone = player.m_inDangerZone;
	}

	// 危険な光 / 安全な影の集計。priority は重なった時の勝敗に使う。
	struct LightingZoneTally
	{
		bool active = false;
		int priority = (std::numeric_limits<int>::min)();
		float damagePerSecond = 0.0f;
		float exposure = 0.0f;
	};

	// 1つの Game Light が Player に当たっているか。当たっていれば 0..1 の当たり具合を返す (範囲外・遮蔽は負)。
	float EvaluateGameLightOnPlayer(ECS::World& world, ECS::Entity lightEntity, ECS::cmp_GameLightEmitter& light,
		cmp_Player& player, const MathVector3& playerBase, void* ignoredPlayerUser)
	{
		const MathVector3 lightPosition = ResolveGameLightPosition(world, lightEntity, light);
		light.runtimePosition = { lightPosition.x, lightPosition.y, lightPosition.z };
		const MathVector3 playerSample = playerBase + MathVector3(0.0f, light.playerSampleHeight, 0.0f);
		const float distance = (playerSample - lightPosition).Length();
		const float radius = light.EffectiveDangerRadius();
		if (!std::isfinite(distance) || distance > radius || distance < light.innerRadius)
		{
			if (light.runtimePlayersInside == 0)
				light.runtimeStatus = light.renderLight ? "描画Light適用 / Player範囲外" : "Gameplay Light / Player範囲外";
			return -1.0f;
		}
		if (light.emissionShape == static_cast<int>(ECS::LocalLightShape::Spot))
		{
			const MathVector3 direction = ResolveConeDirection(world, lightEntity, light.followTransformRotation, light.direction);
			light.runtimeDirection = { direction.x, direction.y, direction.z };
			if (!IsInsideCone(lightPosition, direction, playerSample, radius, light.SpotOuterCos()))
			{
				light.runtimeStatus = "Spot Light円錐の外 / Safe";
				return -1.0f;
			}
		}

		++light.runtimePlayersInside;
		++player.m_activeGameLightCount;
		if (light.occlusionCreatesShadow && IsGameLightBlocked(light, playerSample, lightPosition, ignoredPlayerUser))
		{
			++light.runtimePlayersBlocked;
			++player.m_blockedGameLightCount;
			light.runtimeStatus = "Playerは範囲内 / 遮蔽物によりShadow";
			return -1.0f;
		}

		++light.runtimePlayersDanger;
		light.runtimeStatus = "Playerへ光が到達 / Damage判定中";
		if (!light.damageDistanceFalloff) return 1.0f;
		const float usableSpan = (std::max)(0.001f, radius - light.innerRadius);
		return std::pow(std::clamp(1.0f - (distance - light.innerRadius) / usableSpan, 0.0f, 1.0f), light.damageFalloffExponent);
	}

	LightingZoneTally CollectGameLightDanger(ECS::World& world, cmp_Player& player, const MathVector3& playerBase, void* ignoredPlayerUser)
	{
		LightingZoneTally danger;
		world.ViewAll<ECS::cmp_GameLightEmitter>([&](ECS::Entity lightEntity, ECS::cmp_GameLightEmitter& light)
		{
			light.Sanitize();
			if (!light.enabled || !light.gameplayDangerEnabled) return;
			const float exposure = EvaluateGameLightOnPlayer(world, lightEntity, light, player, playerBase, ignoredPlayerUser);
			if (exposure < 0.0f) return;
			danger.damagePerSecond += light.damagePerSecond * exposure;
			danger.exposure = (std::max)(danger.exposure, exposure);
			danger.active = true;
			danger.priority = (std::max)(danger.priority, light.gameplayPriority);
		});
		return danger;
	}

	// 足元・胴・頭のどれかが Shadow Zone に入っていれば安全。
	LightingZoneTally CollectShadowZoneSafety(ECS::World& world, cmp_Player& player, const MathVector3& playerBase)
	{
		const float sampleMidHeight = (std::max)(0.10f, player.m_shadowRayHeightOffset);
		const float sampleTopHeight = (std::max)(sampleMidHeight + 0.10f, player.m_capsuleHeight + player.m_capsuleRadius * 0.9f);
		const MathVector3 zoneSamples[] =
		{
			playerBase + MathVector3(0.0f, 0.05f, 0.0f),
			playerBase + MathVector3(0.0f, sampleMidHeight, 0.0f),
			playerBase + MathVector3(0.0f, sampleTopHeight, 0.0f),
		};
		LightingZoneTally safe;
		world.ViewAll<ECS::cmp_ShadowZone>([&](ECS::Entity zoneEntity, ECS::cmp_ShadowZone& zone)
		{
			zone.Sanitize();
			if (!zone.enabled) return;
			const bool inside = std::any_of(std::begin(zoneSamples), std::end(zoneSamples),
				[&](const MathVector3& sample) { return IsInsideShadowZone(world, zoneEntity, zone, sample); });
			if (!inside)
			{
				if (zone.runtimePlayersInside == 0) zone.runtimeStatus = "Player範囲外";
				return;
			}
			++zone.runtimePlayersInside;
			++player.m_activeShadowZoneCount;
			zone.runtimeStatus = "Player範囲内 / Safe Shadow";
			safe.active = true;
			safe.priority = (std::max)(safe.priority, zone.priority);
		});
		return safe;
	}

	void ApplyGameplayLightingZones(
		ECS::World& world,
		ECS::Entity playerEntity,
		cmp_Player& player,
		void* ignoredPlayerUser)
	{
		player.m_inSafeZone = false;
		player.m_inDangerZone = false;
		player.m_activeGameLightCount = 0;
		player.m_blockedGameLightCount = 0;
		player.m_activeShadowZoneCount = 0;
		player.m_lightingZonePriority = 0;
		player.m_gameLightDamageSpeed = 0.0f;
		player.m_gameLightExposure = 0.0f;
		player.m_lightingZoneStatus = "Zoneなし / 太陽判定を使用";

		const auto* playerTransform = player.m_gameplayLightingZonesEnabled ? world.Get<ECS::TransformComponent>(playerEntity) : nullptr;
		if (!player.m_gameplayLightingZonesEnabled)
		{
			player.m_lightingZoneStatus = "Game Light / Shadow Zone無効";
		}
		else if (!playerTransform)
		{
			player.m_lightingZoneStatus = "Player Transformなし";
		}
		else
		{
			const MathVector3 playerBase = playerTransform->world.Translation();
			const LightingZoneTally danger = CollectGameLightDanger(world, player, playerBase, ignoredPlayerUser);
			const LightingZoneTally safe = CollectShadowZoneSafety(world, player, playerBase);

			// Priorityが同じ場合は危険側を優先し、重なり目で無敵にならないようにする。
			const bool safeWins = safe.active && (!danger.active || safe.priority > danger.priority);
			if (safeWins)
			{
				player.m_shadow = true;
				player.m_inSafeZone = true;
				player.m_lightingZonePriority = safe.priority;
				player.m_lightingZoneStatus = danger.active ? "Safe Shadow Priority勝利 / Danger無効化" : "Game Shadow Light優先 / Safe";
			}
			else if (danger.active)
			{
				player.m_shadow = false;
				player.m_inDangerZone = true;
				player.m_lightingZonePriority = danger.priority;
				player.m_gameLightDamageSpeed = danger.damagePerSecond;
				player.m_gameLightExposure = danger.exposure;
				player.m_lightingZoneStatus = "Game Emissive Light到達 / Damage";
			}
			else if (player.m_activeGameLightCount > 0 && player.m_blockedGameLightCount > 0)
			{
				player.m_lightingZoneStatus = "Game Lightは遮蔽済み / 太陽判定を使用";
			}
		}
		EmitLightingZoneSignals(world, playerEntity, player);
	}
	}

	ECS::NightDangerEvaluation ResolveNightDangerEvaluation(ECS::World& world)
	{
		ECS::cmp_TimeController* activeController = nullptr;
		ECS::Entity activeEntity{};
		world.ViewAll<ECS::cmp_TimeController>([&](ECS::Entity entity, ECS::cmp_TimeController& controller)
			{
				if (!controller.enabled) return;
				if (!activeController || entity.index < activeEntity.index)
				{
					activeController = &controller;
					activeEntity = entity;
				}
			});

		if (!activeController) return {};

		// sys_TimeControl(order -1000)がこのフレームに公開した値をそのまま使用する。
		// 見た目だけ先、Player判定だけ次フレームという差を作らない。
		if (activeController->runtimeNightEvaluationValid)
			return ECS::GetPublishedNightDanger(*activeController);

		// 初期化直後など公開前だけ同じ共通関数でフォールバックする。
		return ECS::EvaluateNightDanger(
			*activeController,
			GameSharedState::IsTimeManipulationInputAllowed());
	}
	namespace
	{

	void ApplyNightDangerOverride(cmp_Player& player, const ECS::NightDangerEvaluation& night)
	{
		player.m_nightDangerFactor = night.nightFactor;
		player.m_nightWarningActive = night.warning;
		player.m_nightWarningProgress = night.warningProgress;
		player.m_nightDangerActive = night.danger;
		player.m_nightShadowVisibility = night.shadowVisibility;
		player.m_nightDamageSpeed = night.damagePerSecond;

		if (!night.danger) return;

		// 白い影が完全に消えるDanger境界と同じ評価結果で、Playerの影状態も失効させる。
		// TimeController/SystemやEngineCoreへPlayer依存は持たせない。
		player.m_shadow = false;
		player.m_lightingZoneStatus = "Night Danger / Shadow消失と同時にDamage";
	}
	}

	// シャドウマップ判定で使う、中心のまわり 8 点の単位方向 (cos, sin)。
	constexpr int kShadowRingCount = 8;
	const std::array<DirectX::XMFLOAT2, kShadowRingCount>& ShadowRingDirections()
	{
		static const std::array<DirectX::XMFLOAT2, kShadowRingCount> directions = []
		{
			std::array<DirectX::XMFLOAT2, kShadowRingCount> d{};
			for (int i = 0; i < kShadowRingCount; ++i)
			{
				const float angle = DirectX::XM_2PI * (static_cast<float>(i) / static_cast<float>(kShadowRingCount));
				d[static_cast<size_t>(i)] = { std::cos(angle), std::sin(angle) };
			}
			return d;
		}();
		return directions;
	}

	// 「どのライトからも照らされていない」を影とする。
	bool IsShadowMapPointShadowed(const RuntimeShadowQuery::Result& r, float litThreshold)
	{
		return r.sunVisibility <= litThreshold && r.otherLightVisibility <= litThreshold;
	}

	uint32_t PushShadowQueryPoint(const MathVector3& p)
	{
		RuntimeShadowQuery::Point point{};
		point.worldPos = { p.x, p.y, p.z };
		// シャドウの Normal Offset にしか使わないので真上でよい。
		point.normal = { 0.0f, 1.0f, 0.0f };
		return RuntimeShadowQuery::Push(point);
	}

	// 中心点の結果から m_shadow を決める。
	void ApplyShadowMapCenterResult(cmp_Player& player, uint32_t centerIndex, float threshold)
	{
		RuntimeShadowQuery::Result centerResult{};
		const bool hasResult =
			centerIndex != UINT32_MAX && RuntimeShadowQuery::TryGetResult(centerIndex, centerResult);

		// シャドウマップのカスケードから外れた点は、sunVisibility が 1 で返ってくる。
		// これは「日向だと分かった」ではなく「分からなかった」。
		// そのまま日向として扱うと、影の中に立っていてもカメラの位置や向き次第で
		// 日向判定になり、消滅ゲージが溜まり始めてしまう。
		const bool hasShadowData = hasResult && centerResult.HasSunShadowData();
		player.m_shadowMapQueryResultValid = hasShadowData;
		// 自動計測（PROJECT1_BENCH_PROBE=Player/）用。
		if (Debug::CpuScopeProfiler::IsEnabled() && hasResult)
			Debug::CpuScopeProfiler::Record("Player/sun visibility (x100)", static_cast<double>(centerResult.sunVisibility) * 100.0);

		if (!hasResult)
		{
			// まだ結果が来ていない最初の数フレームは、安全側（影）に倒す。
			// いきなりゲージが溜まり始めないようにするため。
			player.m_shadow = true;
			return;
		}
		player.m_shadowMapQuerySunVisibility = centerResult.sunVisibility;
		player.m_shadowMapQueryOtherLightVisibility = centerResult.otherLightVisibility;
		if (hasShadowData)
		{
			// 境界上でぱたぱた切り替わらないよう、影から日向へ戻るときだけ余分に明るさを要求する。
			const float hysteresis = std::clamp(player.m_shadowLitHysteresis, 0.0f, 0.5f);
			const float effectiveThreshold = player.m_shadow ? (threshold + hysteresis) : threshold;
			player.m_shadow = IsShadowMapPointShadowed(centerResult, effectiveThreshold);
		}
		else if (centerResult.otherLightVisibility > threshold)
		{
			// 太陽のぶんだけ情報が無い状態。太陽以外のライトの影は、カメラに依らない
			// 専用のシャドウマップで引いているので、そちらの結果はそのまま使える。
			// はっきり照らしているライトがあれば日向、無ければ直前の判定を保つ。
			player.m_shadow = false;
		}
	}

	// 周囲 8 点から、安全マージン (影の点の割合) と最も影が深い方向を求める。
	void ApplyShadowMapRingResults(cmp_Player& player, const uint32_t (&ringIndices)[kShadowRingCount],
		const MathVector3 (&ringOffsets)[kShadowRingCount], float threshold)
	{
		int shadowedRing = 0;
		int validRing = 0;
		MathVector3 safest(0.0f, 0.0f, 0.0f);
		for (int i = 0; i < kShadowRingCount; ++i)
		{
			RuntimeShadowQuery::Result ringResult{};
			if (ringIndices[i] == UINT32_MAX) continue;
			if (!RuntimeShadowQuery::TryGetResult(ringIndices[i], ringResult)) continue;
			// 情報が無い点を「日向」として数えると、安全マージンが実際より狭く見える。
			if (!ringResult.HasSunShadowData()) continue;

			++validRing;
			if (!IsShadowMapPointShadowed(ringResult, threshold)) continue;

			++shadowedRing;
			// 影が深い点ほど強く引く。明るい点は寄与しない。
			const float depth = 1.0f - (std::max)(ringResult.sunVisibility, ringResult.otherLightVisibility);
			safest += ringOffsets[i] * depth;
		}

		player.m_shadowSafetyMargin = (validRing > 0)
			? static_cast<float>(shadowedRing) / static_cast<float>(validRing)
			: (player.m_shadow ? 1.0f : 0.0f);

		const float safestLengthSq = safest.x * safest.x + safest.z * safest.z;
		player.m_shadowSafestDirectionValid = safestLengthSq > 1.0e-6f;
		if (player.m_shadowSafestDirectionValid)
		{
			const float inv = 1.0f / std::sqrt(safestLengthSq);
			player.m_shadowSafestDirection = { safest.x * inv, safest.z * inv };
		}
		else
		{
			player.m_shadowSafestDirection = { 0.0f, 0.0f };
		}
	}

	// 安全境界のオーバーレイ。太陽が動くと影も動くので、境界がどこかを目で見えるようにする。
	// 判定と同じ ComputeShadow をシェーダー側でも使うため、表示される境界と実際の安全境界がずれない。
	void PushSafeShadowOverlay(const cmp_Player& player, const MathVector3& worldPosition, float threshold, float sunHeight)
	{
		RuntimeGroundIndicators::Indicator overlay{};
		overlay.kind = RuntimeGroundIndicators::Kind::SafeShadow;
		overlay.origin = { worldPosition.x, worldPosition.y, worldPosition.z };
		overlay.forwardYawRadians = 0.0f;
		overlay.range = (std::max)(1.0f, player.m_shadowSafeZoneOverlayRadius);
		overlay.innerRadius = 0.0f;
		// 全周。角度で切らない。
		overlay.arcDegrees = 360.0f;
		// 坂や階段には乗ってほしいので、判定半径に見合う高さを許す。
		overlay.verticalFalloff = 3.0f;
		overlay.baseColor = player.m_shadowSafeZoneSafeColor;
		overlay.accentColor = player.m_shadowSafeZoneDangerColor;
		overlay.edgeColor = player.m_shadowSafeZoneEdgeColor;
		// SafeShadow ではこれらの意味が変わる。
		// progress01 = 日向とみなすしきい値、alert = 太陽の寄与、
		// farAlphaRatio = 境界の帯の幅、fadeCurve = 帯の外に残す塗り。
		overlay.progress01 = threshold;
		overlay.alert = std::clamp((sunHeight + 0.03f) / 0.06f, 0.0f, 1.0f);
		overlay.farAlphaRatio = std::clamp(player.m_shadowSafeZoneBandWidth, 0.01f, 1.0f);
		overlay.fadeCurve = std::clamp(player.m_shadowSafeZoneFarFillRatio, 0.0f, 1.0f);
		RuntimeGroundIndicators::Push(overlay);
	}

	// 描画が使っているシャドウマップをそのまま引く。
	// 遮蔽物は「描画されたメッシュ」なので、Collider の有無に左右されない。
	// 物理レイ方式で起きていた「見た目は日陰なのに日向判定」がここで消える。
	void EvaluateShadowByShadowMap(cmp_Player& player, const MathVector3& worldPosition, float sunHeight)
	{
		const float heightOffset = (std::max)(0.0f, player.m_shadowRayHeightOffset);
		// 中心1点 + 周囲8点。判定パスは64点まで同じコストなので、
		// 点数を増やしても実質タダ。中心で「今いる場所」を、
		// 周囲で「境界がどれだけ近いか / どちらが安全か」を見る。
		const float marginRadius = (std::max)(0.05f, player.m_shadowMarginSampleRadius);
		const auto& ringDirections = ShadowRingDirections();
		MathVector3 ringOffsets[kShadowRingCount]{};
		for (int i = 0; i < kShadowRingCount; ++i)
		{
			const DirectX::XMFLOAT2& d = ringDirections[static_cast<size_t>(i)];
			ringOffsets[i] = MathVector3(d.x * marginRadius, 0.0f, d.y * marginRadius);
		}
		const MathVector3 basePosition(worldPosition.x, worldPosition.y + heightOffset, worldPosition.z);

		// 添字はフレームをまたいで安定している（毎フレーム同じ順で Push するため）。
		// 結果は数フレーム前のものだが、消滅ゲージは秒単位で溜まるので支障はない。
		const uint32_t centerIndex = PushShadowQueryPoint(basePosition);
		uint32_t ringIndices[kShadowRingCount]{};
		for (int i = 0; i < kShadowRingCount; ++i)
			ringIndices[i] = PushShadowQueryPoint(basePosition + ringOffsets[i]);
		player.m_shadowQueryIndex = centerIndex;

		const float threshold = std::clamp(player.m_shadowMapQueryLitThreshold, 0.01f, 0.99f);
		ApplyShadowMapCenterResult(player, centerIndex, threshold);
		ApplyShadowMapRingResults(player, ringIndices, ringOffsets, threshold);
		if (player.m_shadowSafeZoneOverlayEnabled)
			PushSafeShadowOverlay(player, worldPosition, threshold, sunHeight);

		// レイ方式の統計はこの経路では使わない。Inspector で誤解しないようゼロにする。
		player.m_shadowTotalSamples = 0;
		player.m_shadowBlockedSamples = 0;
		player.m_shadowLightRayCount = 0;
		player.m_shadowBlockedLightCount = 0;
	}

	// 影を落とすライトそれぞれへ物理レイを飛ばし、すべてのライトから遮られている場所だけを影とする。
	void EvaluateShadowByPhysicsRays(cmp_Player& player, const MathVector3& worldPosition,
		const LightConstantBuffer& lightData, void* ignoredUser)
	{
		const MathVector3 sceneToSun = ResolveSceneToSunDirection(lightData);
		const float heightOffset = (std::max)(0.0f, player.m_shadowRayHeightOffset);
		const float startOffset = (std::max)(0.0f, player.m_shadowRayStartOffset);
		const float rayDistance = (std::max)(kMinShadowRayDistance, player.m_shadowRayDistance);
		const float sampleRadius = (std::max)(0.0f, player.m_shadowRaySampleRadius);

		const Physics::CollisionGroup collisionMask = ResolveShadowRayMask(player);
		const uint32_t typeMask = ResolveShadowTypeMask(player);
		const MathVector3 baseSamplePosition = worldPosition + MathVector3(0.0f, heightOffset, 0.0f);

		const auto samples = BuildShadowSamples(sampleRadius);
		const int sampleCount = player.m_shadowUseMultiSample ? static_cast<int>(samples.size()) : 1;

		// 影を落とすライトを集める。太陽は必ず1本目に入る。
		MyGame::ShadowJudge::LightRayBuffer lightRays{};
		const int lightRayCount = MyGame::ShadowJudge::CollectShadowCastingLights(
			lightData, worldPosition, sceneToSun, rayDistance, player.m_shadowConsiderAllLights, lightRays);

		const float requiredRatio = std::clamp(player.m_shadowRequiredBlockedSampleRatio, 0.2f, 1.0f);
		const int requiredBlockedSamples = player.m_shadowUseMultiSample
			? (std::max)(1, static_cast<int>(std::ceil(static_cast<float>(sampleCount) * requiredRatio)))
			: 1;

		float nearestHit = (std::numeric_limits<float>::max)();
		int sunBlockedSamples = 0;
		int blockedLightCount = 0;
		for (int lightIndex = 0; lightIndex < lightRayCount; ++lightIndex)
		{
			const auto& ray = lightRays[static_cast<size_t>(lightIndex)];
			const float lightRayDistance = (std::max)(kMinShadowRayDistance, ray.maxDistance);

			int blockedSamples = 0;
			for (int i = 0; i < sampleCount; ++i)
			{
				float hitDistance = -1.0f;
				if (!RaycastShadowSample(baseSamplePosition + samples[static_cast<size_t>(i)].offset, ray.towardLight,
					startOffset, lightRayDistance, ignoredUser, collisionMask, typeMask, hitDistance))
					continue;
				++blockedSamples;
				if (hitDistance >= 0.0f && hitDistance < nearestHit) nearestHit = hitDistance;
			}

			if (blockedSamples >= requiredBlockedSamples) ++blockedLightCount;
			// 既存のInspector表示は太陽のサンプル数を見ているので、その値は太陽のものを残す。
			if (ray.isPrimarySun) sunBlockedSamples = blockedSamples;
		}

		player.m_shadowTotalSamples = sampleCount;
		player.m_shadowBlockedSamples = sunBlockedSamples;
		player.m_shadowLightRayCount = lightRayCount;
		player.m_shadowBlockedLightCount = blockedLightCount;
		// 1本でも届いているライトがあれば、そこは照らされている。
		player.m_shadow = lightRayCount > 0 && blockedLightCount == lightRayCount;
		player.m_shadowHitDistance = (player.m_shadow && nearestHit < (std::numeric_limits<float>::max)())
			? nearestHit
			: -1.0f;
	}

	void UpdatePlayerShadow(ECS::World& world, ECS::Entity entity, cmp_Player& player, bool physicsAlreadySynchronized,
		const ECS::NightDangerEvaluation& nightDanger)
	{
		player.m_shadowHitDistance = -1.0f;
		player.m_shadowBlockedSamples = 0;
		player.m_shadowTotalSamples = 0;

		const auto* transform = world.Get<ECS::TransformComponent>(entity);
		if (!transform)
		{
			player.m_shadow = false;
			ApplyGameplayLightingZones(world, entity, player, nullptr);
			ApplyNightDangerOverride(player, nightDanger);
			return;
		}

		const auto& lightData = ShaderManager::Instance().Standard().GetLightData();
		// Night Dangerが有効なSceneでは、日没後も描画側と同じHeld Directionで物理レイを続ける。
		// 旧TreatNightAsShadowを優先すると、地形の影が消えた後も一律safeになり無敵時間が生まれる。
		const bool nightShadow = player.m_shadowCheckEnabled
			&& player.m_shadowTreatNightAsShadow
			&& !nightDanger.valid
			&& lightData.timeOfDayParams.y <= player.m_shadowSunHeightThreshold;
		const bool needsSunRay = player.m_shadowCheckEnabled && !nightShadow;
		if (!physicsAlreadySynchronized && (needsSunRay || player.m_gameplayLightingZonesEnabled))
		{
			Physics::PhysicsWorld::Instance().SynchronizeOwnerTransforms(false);
		}

		void* ignoredUser = ResolveIgnoredUser(world, entity);
		if (!player.m_shadowCheckEnabled)
			player.m_shadow = false;
		else if (nightShadow)
			player.m_shadow = true;
		else if (player.m_shadowUseShadowMapQuery)
			EvaluateShadowByShadowMap(player, transform->world.Translation(), lightData.timeOfDayParams.y);
		else
			EvaluateShadowByPhysicsRays(player, transform->world.Translation(), lightData, ignoredUser);

		ApplyGameplayLightingZones(world, entity, player, ignoredUser);
		ApplyNightDangerOverride(player, nightDanger);
	}
}
