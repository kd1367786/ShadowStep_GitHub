#include "Pch.h"
#include "Scr/Game/LightZone/sys_GameLightRenderProvider.h"

#include "Scr/Game/LightZone/cmp_GameLightEmitter.h"
#include "Scr/Game/LightZone/cmp_ShadowZone.h"
#include "Scr/Common/Render/Light/LightRenderProviderRegistry.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"

namespace HRGen_sys_GameLightRenderProvider
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_GameLightRenderProvider);
	static constexpr const char* kProviderKey = "MyGame.DoppelGhost.LightZones";

	static Math::Vector3 ToVector3(const DirectX::XMFLOAT3& value)
	{
		return Math::Vector3(value.x, value.y, value.z);
	}

	static DirectX::XMFLOAT3 ToFloat3(const Math::Vector3& value)
	{
		return DirectX::XMFLOAT3(value.x, value.y, value.z);
	}

	static bool IsFinite3(const Math::Vector3& value)
	{
		return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
	}

	static Math::Vector3 ResolvePosition(
		ECS::World& world,
		ECS::Entity entity,
		bool followTransform,
		const DirectX::XMFLOAT3& manualPosition,
		const DirectX::XMFLOAT3& localOffset)
	{
		const Math::Vector3 offset = ToVector3(localOffset);
		if (followTransform)
		{
			if (const auto* transform = world.Get<ECS::TransformComponent>(entity))
			{
				const Math::Vector3 position = Math::Vector3::Transform(offset, transform->world);
				if (IsFinite3(position)) return position;
			}
		}

		const Math::Vector3 manual = ToVector3(manualPosition) + offset;
		return IsFinite3(manual) ? manual : Math::Vector3::Zero;
	}

	static Math::Vector3 ResolveDirection(
		ECS::World& world,
		ECS::Entity entity,
		bool followTransformRotation,
		const DirectX::XMFLOAT3& localDirection)
	{
		Math::Vector3 direction = ToVector3(localDirection);
		if (followTransformRotation)
		{
			if (const auto* transform = world.Get<ECS::TransformComponent>(entity))
			{
				const Math::Vector3 rotated = Math::Vector3::TransformNormal(direction, transform->world);
				if (IsFinite3(rotated) && rotated.LengthSquared() > 1.0e-8f) direction = rotated;
			}
		}

		if (!IsFinite3(direction) || direction.LengthSquared() <= 1.0e-8f)
			direction = Math::Vector3(0.0f, -1.0f, 0.0f);
		direction.Normalize();
		return direction;
	}

	static Math::Matrix ResolveShadowZoneWorld(
		ECS::World& world,
		ECS::Entity entity,
		const ECS::cmp_ShadowZone& zone)
	{
		const Math::Vector3 offset = ToVector3(zone.localOffset);
		if (!zone.followTransform)
			return Math::Matrix::CreateTranslation(ToVector3(zone.manualPosition) + offset);

		const auto* transform = world.Get<ECS::TransformComponent>(entity);
		if (!transform)
			return Math::Matrix::CreateTranslation(ToVector3(zone.manualPosition) + offset);

		Math::Matrix base = transform->world;
		if (!zone.useTransformScale)
		{
			Math::Vector3 scale = Math::Vector3::One;
			Math::Quaternion rotation = Math::Quaternion::Identity;
			Math::Vector3 translation = Math::Vector3::Zero;
			Math::Matrix decomposable = base;
			if (decomposable.Decompose(scale, rotation, translation))
			{
				rotation.Normalize();
				base = Math::Matrix::CreateFromQuaternion(rotation) * Math::Matrix::CreateTranslation(translation);
			}
		}
		return Math::Matrix::CreateTranslation(offset) * base;
	}

	static void SetZoneWorldToLocal(LocalEnvironmentZone& outZone, const Math::Matrix& zoneWorld)
	{
		Math::Matrix inverse = zoneWorld.Invert();
		const bool finite =
			std::isfinite(inverse._11) && std::isfinite(inverse._12) && std::isfinite(inverse._13) && std::isfinite(inverse._14) &&
			std::isfinite(inverse._21) && std::isfinite(inverse._22) && std::isfinite(inverse._23) && std::isfinite(inverse._24) &&
			std::isfinite(inverse._31) && std::isfinite(inverse._32) && std::isfinite(inverse._33) && std::isfinite(inverse._34) &&
			std::isfinite(inverse._41) && std::isfinite(inverse._42) && std::isfinite(inverse._43) && std::isfinite(inverse._44);
		if (!finite) inverse = Math::Matrix::Identity;

		outZone.worldToLocalX = DirectX::XMFLOAT4(inverse._11, inverse._21, inverse._31, inverse._41);
		outZone.worldToLocalY = DirectX::XMFLOAT4(inverse._12, inverse._22, inverse._32, inverse._42);
		outZone.worldToLocalZ = DirectX::XMFLOAT4(inverse._13, inverse._23, inverse._33, inverse._43);
	}

	static Math::Vector3 ResolveWorldScale(ECS::World& world, ECS::Entity entity, bool useTransformScale)
	{
		if (!useTransformScale) return Math::Vector3::One;
		const auto* transform = world.Get<ECS::TransformComponent>(entity);
		if (!transform) return Math::Vector3::One;

		const auto& m = transform->world;
		Math::Vector3 scale(
			std::sqrt(m._11 * m._11 + m._12 * m._12 + m._13 * m._13),
			std::sqrt(m._21 * m._21 + m._22 * m._22 + m._23 * m._23),
			std::sqrt(m._31 * m._31 + m._32 * m._32 + m._33 * m._33));
		if (!IsFinite3(scale)) return Math::Vector3::One;
		scale.x = (std::max)(std::fabs(scale.x), 0.001f);
		scale.y = (std::max)(std::fabs(scale.y), 0.001f);
		scale.z = (std::max)(std::fabs(scale.z), 0.001f);
		return scale;
	}

	static float ResolveShadowVisualRadius(ECS::World& world, ECS::Entity entity, const ECS::cmp_ShadowZone& zone)
	{
		const Math::Vector3 scale = (zone.followTransform && zone.useTransformScale)
			? ResolveWorldScale(world, entity, true)
			: Math::Vector3::One;

		float radius = zone.sphereRadius * (std::max)(scale.x, (std::max)(scale.y, scale.z));
		switch (static_cast<ECS::ShadowZoneShape>(std::clamp(zone.shape, 0, 3)))
		{
		case ECS::ShadowZoneShape::Box:
		{
			const Math::Vector3 extents(
				zone.boxHalfExtents.x * scale.x,
				zone.boxHalfExtents.y * scale.y,
				zone.boxHalfExtents.z * scale.z);
			radius = extents.Length();
			break;
		}
		case ECS::ShadowZoneShape::Cylinder:
		{
			const float horizontal = zone.cylinderRadius * (std::max)(scale.x, scale.z);
			const float vertical = zone.cylinderHalfHeight * scale.y;
			radius = std::sqrt(horizontal * horizontal + vertical * vertical);
			break;
		}
		case ECS::ShadowZoneShape::Cone:
			radius = zone.coneLength * (std::max)(scale.x, (std::max)(scale.y, scale.z));
			break;
		case ECS::ShadowZoneShape::Sphere:
		default:
			break;
		}

		if (!std::isfinite(radius)) radius = 3.0f;
		return std::clamp(radius * zone.darknessRadiusScale, 0.01f, 100000.0f);
	}

	static float DistanceSq(const ECS::LightRender::CollectContext& context, const Math::Vector3& position)
	{
		if (!context.hasCamera) return 0.0f;
		return (position - ToVector3(context.cameraPosition)).LengthSquared();
	}

	static ECS::LightRender::RuntimeBinding MakeGameLightBinding(
		ECS::cmp_GameLightEmitter& light,
		const ECS::LightRender::CollectContext& context)
	{
		ECS::LightRender::RuntimeBinding binding{};
		binding.slot = &light.runtimeLightSlot;
		binding.status = &light.runtimeStatus;
		if (light.visualShadowEnabled)
		{
			binding.appliedStatus = light.surroundingGlowEnabled
				? (context.editorPreview ? "Editor: 描画Light・周囲Glow・影適用" : "描画Light・周囲Glow・影適用 / Gameplay判定中")
				: (context.editorPreview ? "Editor: 描画Light・影適用" : "描画Light・影適用 / Gameplay判定中");
		}
		else
		{
			binding.appliedStatus = light.surroundingGlowEnabled
				? (context.editorPreview ? "Editor: 描画Light・周囲Glow適用" : "描画Light・周囲Glow適用 / Gameplay判定中")
				: (context.editorPreview ? "Editor: 描画Light適用" : "描画Light適用 / Gameplay判定中");
		}
		binding.shadowDroppedStatus = "描画Light・Glow適用 / Cube描画影は上限4灯のためOFF";
		binding.rejectedStatus = "描画Light上限超過 / Glow・Gameplay判定は有効";
		return binding;
	}

	static ECS::LightRender::RuntimeBinding MakeGameZoneBinding(
		ECS::cmp_GameLightEmitter& light,
		const std::string& appliedStatus)
	{
		ECS::LightRender::RuntimeBinding binding{};
		binding.slot = &light.runtimeVisualZoneSlot;
		binding.status = &light.runtimeStatus;
		binding.appliedStatus = appliedStatus;
		binding.rejectedStatus = "Visual Zone上限超過 / Gameplay判定は有効";
		return binding;
	}

	static ECS::LightRender::RuntimeBinding MakeShadowZoneBinding(
		ECS::cmp_ShadowZone& zone,
		const ECS::LightRender::CollectContext& context)
	{
		ECS::LightRender::RuntimeBinding binding{};
		binding.slot = &zone.runtimeVisualZoneSlot;
		binding.status = &zone.runtimeStatus;
		if (zone.runtimePlayersInside == 0)
			binding.appliedStatus = context.editorPreview ? "Editor: 周囲を減光中 / Player判定待機" : "周囲を減光中 / Player判定待機";
		binding.rejectedStatus = "Visual Zone上限超過 / Safe判定は有効";
		return binding;
	}

	static void CollectShadowZone(ECS::World& world, const ECS::LightRender::CollectContext& context,
		ECS::Entity entity, ECS::cmp_ShadowZone& zone, std::vector<ECS::LightRender::ZoneSubmission>& zones)
	{
		zone.Sanitize();
		if (context.resetRuntimeCounters) zone.runtimePlayersInside = 0;
		zone.runtimeVisualZoneSlot = -1;
		zone.runtimeStatus = zone.enabled ? "Shadow Zone待機中" : "Shadow Zone無効";
		if (!zone.enabled || !zone.visualDarknessEnabled || zone.darknessStrength <= 0.0f) return;

		// Gameplay の Safe/Shadow 判定が有効な ShadowZone は、親の表示演出に関係なく
		// 必ず同じ範囲を暗く描画する。ParentScaleReveal だけで Visual Zone を消すと、
		// 「見た目は明るいのに Shadow 判定」という不一致が起きるため、ここでは追従しない。
		const Math::Matrix zoneWorld = ResolveShadowZoneWorld(world, entity, zone);
		const float zoneDeterminant = zoneWorld.Determinant();
		if (!std::isfinite(zoneDeterminant) || std::fabs(zoneDeterminant) <= 1.0e-6f)
		{
			// SnapShown/RevealをNodeGraphから受けた同フレームは、親Transformが
			// hiddenScale のままのことがある。特異行列をIdentityへフォールバック
			// して巨大な安全光を1フレーム出すより、Hierarchy更新を待つ。
			zone.runtimeStatus = "Shadow Zone waiting for revealed parent transform";
			return;
		}

		const Math::Vector3 position = zoneWorld.Translation();
		const float visualScale = std::clamp(zone.darknessRadiusScale, 0.05f, 10.0f);

		ECS::LightRender::ZoneSubmission candidate{};
		auto& z = candidate.zone;
		z.position = ToFloat3(position);
		z.range = ResolveShadowVisualRadius(world, entity, zone);
		z.color = zone.darknessColor;
		z.strength = -zone.darknessStrength;
		z.edgeEmphasis = (zone.emphasizeSafeBoundary && zone.boundaryOutlineEnabled) ? zone.boundaryOutlineStrength : 0.0f;
		z.hazeStrength = zone.boundaryHazeEnabled ? zone.boundaryHazeStrength : 0.0f;
		z.hazeScale = zone.boundaryHazeScale;
		z.hazeSpeed = zone.boundaryHazeSpeed;
		z.boundaryWidth = zone.boundaryWidth;
		z.edgeSoftness = zone.visualEdgeSoftness;
		SetZoneWorldToLocal(z, zoneWorld);

		switch (static_cast<ECS::ShadowZoneShape>(std::clamp(zone.shape, 0, 3)))
		{
		case ECS::ShadowZoneShape::Sphere:
			z.shape = 0;
			z.shapeParams = DirectX::XMFLOAT3(zone.sphereRadius * visualScale, 1.0f, 1.0f);
			break;
		case ECS::ShadowZoneShape::Box:
			z.shape = 2;
			z.shapeParams = DirectX::XMFLOAT3(
				zone.boxHalfExtents.x * visualScale, zone.boxHalfExtents.y * visualScale, zone.boxHalfExtents.z * visualScale);
			break;
		case ECS::ShadowZoneShape::Cylinder:
			z.shape = 3;
			z.shapeParams = DirectX::XMFLOAT3(zone.cylinderRadius * visualScale, zone.cylinderHalfHeight * visualScale, 1.0f);
			break;
		case ECS::ShadowZoneShape::Cone:
		default:
			zone.runtimeDirection = ToFloat3(ResolveDirection(world, entity, zone.followTransformRotation, zone.direction));
			z.direction = zone.runtimeDirection;
			z.spotInnerCos = zone.SpotInnerCos();
			z.spotOuterCos = zone.SpotOuterCos();
			z.spotFalloff = zone.spotFalloff;
			z.shape = 1;
			break;
		}
		// Safe判定本体は装飾Glow/Auraより先に32枠へ残す。
		candidate.priority = zone.visualPriority + 1000;
		candidate.distanceSq = DistanceSq(context, position);
		candidate.runtime = MakeShadowZoneBinding(zone, context);
		zones.push_back(std::move(candidate));
	}

	// Game Light を中心にした球 (Spot なら円錐) の Visual Zone。色・強さ・縁の表現は呼び出し側で入れる。
	static ECS::LightRender::ZoneSubmission MakeGameLightZone(const ECS::cmp_GameLightEmitter& light,
		const Math::Vector3& position, float distanceSq, float range, float edgeSoftness, bool isSpot)
	{
		ECS::LightRender::ZoneSubmission submission{};
		auto& z = submission.zone;
		z.position = ToFloat3(position);
		z.range = range;
		z.shapeParams = DirectX::XMFLOAT3(range, 1.0f, 1.0f);
		z.edgeSoftness = edgeSoftness;
		z.boundaryWidth = light.boundaryWidth;
		SetZoneWorldToLocal(z, Math::Matrix::CreateTranslation(position));
		if (isSpot)
		{
			z.direction = light.runtimeDirection;
			z.spotInnerCos = light.SpotInnerCos();
			z.spotOuterCos = light.SpotOuterCos();
			z.spotFalloff = light.spotFalloff;
			z.shape = 1;
		}
		submission.distanceSq = distanceSq;
		return submission;
	}

	// Gameplay Danger / 周囲Glow / Inner Glow / Fantasy Veil の Visual Zone。
	static void CollectGameLightZones(ECS::cmp_GameLightEmitter& light, const Math::Vector3& position,
		float distanceSq, bool isSpot, std::vector<ECS::LightRender::ZoneSubmission>& zones)
	{
		if (light.gameplayDangerEnabled)
		{
			auto danger = MakeGameLightZone(light, position, distanceSq, light.EffectiveDangerRadius(), light.visualEdgeSoftness, isSpot);
			danger.zone.color = DirectX::XMFLOAT3(
				std::clamp(light.color.x * 0.85f + 0.18f, 0.0f, 1.5f),
				std::clamp(light.color.y * 0.55f + 0.08f, 0.0f, 1.5f),
				std::clamp(light.color.z * 0.35f + 0.03f, 0.0f, 1.5f));
			danger.zone.strength = std::clamp(0.22f + light.damagePerSecond * 0.18f, 0.22f, 0.42f);
			danger.zone.edgeEmphasis = light.boundaryOutlineEnabled ? light.boundaryOutlineStrength : 0.0f;
			danger.zone.hazeStrength = light.boundaryHazeEnabled ? light.boundaryHazeStrength : 0.0f;
			danger.zone.hazeScale = light.boundaryHazeScale;
			danger.zone.hazeSpeed = light.boundaryHazeSpeed;
			// Gameplay Danger本体は装飾Glow/Auraより先に32枠へ残す。
			danger.priority = light.visualPriority + 1008;
			danger.runtime = MakeGameZoneBinding(light, "Gameplay Danger可視化中");
			zones.push_back(std::move(danger));
		}

		if (light.surroundingGlowEnabled && light.glowStrength > 0.0f)
		{
			auto glow = MakeGameLightZone(light, position, distanceSq, light.EffectiveGlowRadius(), light.visualEdgeSoftness, isSpot);
			glow.zone.color = light.color;
			glow.zone.strength = light.glowStrength;
			glow.zone.edgeEmphasis = -1.0f;
			glow.priority = light.visualPriority;
			glow.runtime = MakeGameZoneBinding(light, "周囲Glow適用中");
			zones.push_back(std::move(glow));

			if (light.layeredGlowEnabled && light.innerGlowStrength > 0.0f)
			{
				auto inner = MakeGameLightZone(light, position, distanceSq,
					(std::max)(0.01f, light.EffectiveGlowRadius() * light.innerGlowRadiusScale), light.innerGlowEdgeSoftness, isSpot);
				inner.zone.color = light.innerGlowColor;
				inner.zone.strength = light.innerGlowStrength;
				inner.zone.edgeEmphasis = -2.0f;
				inner.priority = light.visualPriority + 1;
				inner.runtime = MakeGameZoneBinding(light, "Inner Glow適用中");
				zones.push_back(std::move(inner));
			}
		}

		if (light.fantasyAuraEnabled && light.fantasyAuraStrength > 0.0f)
		{
			auto fantasy = MakeGameLightZone(light, position, distanceSq,
				(std::max)(0.01f, light.EffectiveGlowRadius() * light.fantasyAuraRadiusScale),
				(std::max)(light.visualEdgeSoftness, 0.18f), isSpot);
			fantasy.zone.color = light.fantasyAuraColor;
			fantasy.zone.strength = light.fantasyAuraStrength;
			fantasy.zone.edgeEmphasis = -3.0f;
			fantasy.zone.hazeStrength = light.fantasyAuraShimmerStrength;
			fantasy.zone.hazeScale = light.fantasyAuraShimmerScale;
			fantasy.zone.hazeSpeed = light.fantasyAuraShimmerSpeed;
			fantasy.priority = light.visualPriority + 2;
			fantasy.runtime = MakeGameZoneBinding(light, "Fantasy Veil適用中");
			zones.push_back(std::move(fantasy));
		}
	}

	static void CollectGameLight(ECS::World& world, const ECS::LightRender::CollectContext& context,
		ECS::Entity entity, ECS::cmp_GameLightEmitter& light,
		std::vector<ECS::LightRender::LightSubmission>& lights, std::vector<ECS::LightRender::ZoneSubmission>& zones)
	{
		light.Sanitize();
		light.runtimeLightSlot = -1;
		light.runtimeVisualZoneSlot = -1;
		if (context.resetRuntimeCounters)
		{
			light.runtimePlayersInside = 0;
			light.runtimePlayersDanger = 0;
			light.runtimePlayersBlocked = 0;
		}

		const Math::Vector3 position = ResolvePosition(world, entity, light.followTransform, light.manualPosition, light.localOffset);
		light.runtimePosition = ToFloat3(position);
		const bool isSpot = light.emissionShape == static_cast<int>(ECS::LocalLightShape::Spot);
		const Math::Vector3 direction = isSpot
			? ResolveDirection(world, entity, light.followTransformRotation, light.direction)
			: Math::Vector3(0.0f, -1.0f, 0.0f);
		light.runtimeDirection = ToFloat3(direction);
		if (!light.enabled)
		{
			light.runtimeStatus = "Game Light無効";
			return;
		}

		const float distanceSq = DistanceSq(context, position);
		CollectGameLightZones(light, position, distanceSq, isSpot, zones);
		if (!light.renderLight)
		{
			light.runtimeStatus = light.gameplayDangerEnabled
				? (light.surroundingGlowEnabled ? "Gameplay判定 / 周囲Glow有効" : "Gameplay判定のみ")
				: (light.surroundingGlowEnabled ? "周囲Glowのみ" : "描画Light・GameplayともOFF");
			return;
		}

		ECS::LightRender::LightSubmission candidate{};
		auto& l = candidate.light;
		l.position = ToFloat3(position);
		l.range = light.range;
		l.color = light.color;
		l.intensity = light.intensity;
		l.shadowStrength = light.visualShadowEnabled ? light.visualShadowStrength : 0.0f;
		l.shadowBias = light.visualShadowBias;
		l.shadowNormalBias = light.visualShadowNormalBias;
		l.shadowSoftness = light.visualShadowSoftness;
		l.shadowNear = light.visualShadowNear;
		l.direction = light.runtimeDirection;
		l.spotInnerCos = light.SpotInnerCos();
		l.spotOuterCos = light.SpotOuterCos();
		l.spotFalloff = light.spotFalloff;
		l.lightType = isSpot ? 1 : 0;
		if (light.gameplayReadabilityEnabled)
		{
			l.dangerReadabilityStrength = light.dangerReadabilityStrength;
			l.shadowReadabilityColor = light.shadowReadabilityColor;
			l.shadowReadabilityStrength = light.shadowReadabilityStrength;
		}
		candidate.priority = light.renderPriority;
		candidate.distanceSq = distanceSq;
		candidate.runtime = MakeGameLightBinding(light, context);
		lights.push_back(std::move(candidate));
	}

	static void Collect(
		ECS::World& world,
		const ECS::LightRender::CollectContext& context,
		std::vector<ECS::LightRender::LightSubmission>& lights,
		std::vector<ECS::LightRender::ZoneSubmission>& zones)
	{
		world.ViewAll<ECS::cmp_ShadowZone>([&](ECS::Entity entity, ECS::cmp_ShadowZone& zone)
			{
				CollectShadowZone(world, context, entity, zone, zones);
			});
		world.ViewAll<ECS::cmp_GameLightEmitter>([&](ECS::Entity entity, ECS::cmp_GameLightEmitter& light)
			{
				CollectGameLight(world, context, entity, light, lights, zones);
			});
	}

	static void InstallFeature(ECS::World& world)
	{
		(void)world;
		ECS::LightRender::RegisterOrReplaceProvider(kProviderKey, &Collect);
	}

	static void Cmd_Rebuild(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		if (host.RebuildScenePipelines) host.RebuildScenePipelines(scene);
		if (host.Log)
		{
			const std::string message = HotReload::MakeCommandLabel(kTypeKey, ": provider rebuild requested");
			host.Log(message.c_str());
		}
	}
}

void Register_sys_GameLightRenderProvider(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(
			host,
			"Default",
			sys_GameLightRenderProvider,
			939,
			&HRGen_sys_GameLightRenderProvider::InstallFeature);
	}

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(
		host,
		sys_GameLightRenderProvider,
		&HRGen_sys_GameLightRenderProvider::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered game light render provider: ", HRGen_sys_GameLightRenderProvider::kTypeKey)
			: HotReload::MakePrefixedLabel("Provider installer unavailable or failed: ", HRGen_sys_GameLightRenderProvider::kTypeKey);
		host.Log(message.c_str());
	}
}
