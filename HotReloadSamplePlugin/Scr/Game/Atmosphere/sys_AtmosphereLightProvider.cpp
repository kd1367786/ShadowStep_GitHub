#include "Pch.h"
#include "Scr/Game/Atmosphere/sys_AtmosphereLightProvider.h"

#include <chrono>

#include "Scr/Game/Atmosphere/cmp_DecorLight.h"
#include "Scr/Game/Atmosphere/cmp_PlayerLightRig.h"
#include "Scr/Game/Player/cmp_Player.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Render/cmp_DeformableModelRenderer.h"
#include "Scr/Common/Render/Light/LightRenderProviderRegistry.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"

// ここで出すライトはすべて shadowStrength = 0（影なし）。
// ShadowQuery_CS は shadowStrength > 0 のライトだけを「照らされている」と数えるので、
// にぎやかしやプレイヤーのライトアップでゲームの日向／影判定が変わることはない。
namespace HRGen_sys_AtmosphereLightProvider
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_AtmosphereLightProvider);
	static constexpr const char* kProviderKey = "MyGame.Atmosphere.Lights";
	static constexpr float kTwoPi = 6.28318530717958647692f;

	static float NowSeconds()
	{
		using Clock = std::chrono::steady_clock;
		static const Clock::time_point start = Clock::now();
		return std::chrono::duration<float>(Clock::now() - start).count();
	}

	static bool IsFinite3(const Math::Vector3& v)
	{
		return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
	}

	static bool TryGetWorldPosition(ECS::World& world, ECS::Entity entity, const DirectX::XMFLOAT3& localOffset, Math::Vector3& out)
	{
		const auto* transform = world.Get<ECS::TransformComponent>(entity);
		if (!transform) return false;
		const Math::Vector3 p = Math::Vector3::Transform(
			Math::Vector3(localOffset.x, localOffset.y, localOffset.z), transform->world);
		if (!IsFinite3(p)) return false;
		out = p;
		return true;
	}

	// Entityごとに位相をずらし、並べたランタンが同時に瞬かないようにする。
	static float EntityPhase(ECS::Entity entity)
	{
		const uint32_t h = static_cast<uint32_t>(entity.index) * 2654435761u;
		return static_cast<float>(h & 0xFFFFu) / 65535.0f * 37.0f;
	}

	// 炎らしい不規則な明滅。周期の合わない sin を重ね、たまに深く落ちる。
	static float Flicker(float t, float speed, float phase)
	{
		const float s = t * speed + phase;
		const float n = 0.50f * std::sin(s * 1.00f)
			+ 0.30f * std::sin(s * 2.37f + 1.3f)
			+ 0.20f * std::sin(s * 5.11f + 4.1f);
		const float dip = (std::max)(0.0f, std::sin(s * 0.53f + 2.0f) - 0.82f) * 3.0f;
		return std::clamp(n * 0.5f + 0.5f - dip * 0.4f, 0.0f, 1.0f);
	}

	static ECS::LightRender::RuntimeBinding MakeDecorBinding(ECS::cmp_DecorLight& light)
	{
		ECS::LightRender::RuntimeBinding binding{};
		binding.status = &light.runtimeStatus;
		binding.appliedStatus = "適用中";
		binding.shadowDroppedStatus = "適用中";
		binding.rejectedStatus = "ライト枠(31灯)が足りず未適用。優先度を上げるか数を減らしてください";
		return binding;
	}

	// 見た目のモデルへ描画専用の姿勢を書く。Transform は動かさない。
	// 動きが無い時は、自分が書いた姿勢だけを外す（他の演出Systemの姿勢は消さない）。
	static void UpdateModelVisualPose(
		ECS::World& world,
		ECS::Entity entity,
		ECS::cmp_DecorLight& light,
		const Math::Matrix& pose,
		bool active)
	{
		auto* renderer = world.Get<ECS::cmp_ModelRenderer>(entity);
		if (!renderer)
		{
			light.runtimeOwnsVisualPose = false;
			return;
		}

		if (!active)
		{
			if (light.runtimeOwnsVisualPose)
			{
				renderer->m_runtimeVisualPoseActive = false;
				renderer->m_runtimeVisualPose = Math::Matrix::Identity;
				renderer->m_runtimeVisualPrevPose = Math::Matrix::Identity;
				light.runtimeOwnsVisualPose = false;
			}
			return;
		}

		// 前フレームの姿勢を残し、Motion Vector（TAA・モーションブラー）が正しく出るようにする。
		renderer->m_runtimeVisualPrevPose = (renderer->m_runtimeVisualPoseActive && light.runtimeOwnsVisualPose)
			? renderer->m_runtimeVisualPose
			: pose;
		renderer->m_runtimeVisualPose = pose;
		renderer->m_runtimeVisualPoseActive = true;
		light.runtimeOwnsVisualPose = true;
	}

	static void CollectDecorLight(
		ECS::World& world,
		const ECS::LightRender::CollectContext& context,
		ECS::Entity entity,
		ECS::cmp_DecorLight& light,
		std::vector<ECS::LightRender::LightSubmission>& lights,
		float timeSeconds)
	{
		light.Sanitize();
		light.runtimeIntensity = 0.0f;
		if (!light.enabled)
		{
			light.runtimeStatus = "無効";
			UpdateModelVisualPose(world, entity, light, Math::Matrix::Identity, false);
			return;
		}

		Math::Vector3 position;
		if (!TryGetWorldPosition(world, entity, light.localOffset, position))
		{
			light.runtimeStatus = "Transformが無いため未適用";
			return;
		}

		const float phase = EntityPhase(entity);
		const float pulse01 = 0.5f + 0.5f * std::sin(timeSeconds * light.pulseHz * kTwoPi + phase);

		// 漂い・浮遊・回転・膨らみをひとつの姿勢にまとめる。
		// モデルの描画姿勢と光源の位置の両方へ同じものを掛けるので、光と玉がずれない。
		Math::Vector3 offset(0.0f, 0.0f, 0.0f);
		if (light.wanderRadius > 1.0e-4f)
		{
			const float w = timeSeconds * light.wanderSpeed + phase;
			offset.x += std::sin(w * 1.00f) * light.wanderRadius;
			offset.z += std::cos(w * 0.83f + 0.7f) * light.wanderRadius;
			offset.y += std::sin(w * 1.37f + 1.9f) * light.wanderRadius * 0.45f;
		}

		Math::Matrix pose = Math::Matrix::Identity;
		bool hasModelMotion = false;
		if (light.animateModel)
		{
			if (light.modelBobHeight > 1.0e-4f && light.modelBobHz > 0.0f)
			{
				// 置いた位置から上側へだけ動かす（地面へ沈まない）。
				const float bob = 0.5f - 0.5f * std::cos(timeSeconds * light.modelBobHz * kTwoPi + phase * 1.7f);
				offset.y += bob * light.modelBobHeight;
			}

			float scale = 1.0f;
			if (light.modelPulseScale > 1.0e-4f && light.pulseDepth > 1.0e-4f)
			{
				// 光の脈打ちと同じ位相で膨らむ。明るい時に大きい。
				scale = 1.0f + light.modelPulseScale * (pulse01 * 2.0f - 1.0f);
			}

			const float spin = std::fmod(timeSeconds * light.modelSpinSpeed + phase * 57.2958f, 360.0f)
				* (kTwoPi / 360.0f);

			pose = Math::Matrix::CreateScale(scale)
				* Math::Matrix::CreateRotationY(spin)
				* Math::Matrix::CreateTranslation(offset);
			hasModelMotion = offset.LengthSquared() > 1.0e-10f
				|| std::fabs(scale - 1.0f) > 1.0e-5f
				|| std::fabs(light.modelSpinSpeed) > 1.0e-4f;
		}
		else
		{
			pose = Math::Matrix::CreateTranslation(offset);
		}

		UpdateModelVisualPose(world, entity, light, pose, hasModelMotion);

		// 光源もモデルと同じ姿勢で動かす。姿勢は Entity の原点まわりに掛かる（描画側と同じ）。
		if (const auto* transform = world.Get<ECS::TransformComponent>(entity))
		{
			const Math::Vector3 pivot(transform->world._41, transform->world._42, transform->world._43);
			const Math::Vector3 moved = pivot + Math::Vector3::Transform(position - pivot, pose);
			if (IsFinite3(moved)) position = moved;
		}

		const Math::Vector3 camera(context.cameraPosition.x, context.cameraPosition.y, context.cameraPosition.z);
		const float distanceSq = context.hasCamera ? (position - camera).LengthSquared() : 0.0f;
		// 遠い光は休止させるが、境目で急に消えないよう maxCameraDistance から
		// maxCameraDistance + range の間で明るさを 1→0 へなめらかに落とす。
		float distanceFade = 1.0f;
		if (context.hasCamera && light.maxCameraDistance > 0.0f)
		{
			const float fadeStart = light.maxCameraDistance;
			const float fadeEnd = light.maxCameraDistance + (std::max)(light.range, 1.0f);
			if (distanceSq >= fadeEnd * fadeEnd)
			{
				light.runtimeStatus = "カメラから遠いため休止中";
				return;
			}
			if (distanceSq > fadeStart * fadeStart)
			{
				const float t = std::clamp((std::sqrt(distanceSq) - fadeStart) / (fadeEnd - fadeStart), 0.0f, 1.0f);
				distanceFade = 1.0f - t * t * (3.0f - 2.0f * t);
			}
		}

		float scale = distanceFade;
		if (light.flickerDepth > 1.0e-4f)
		{
			scale *= 1.0f - light.flickerDepth * (1.0f - Flicker(timeSeconds, light.flickerSpeed, phase));
		}
		if (light.pulseDepth > 1.0e-4f)
		{
			scale *= 1.0f - light.pulseDepth * (1.0f - pulse01);
		}
		light.runtimeIntensity = light.intensity * scale;

		ECS::LightRender::LightSubmission submission{};
		submission.light.position = DirectX::XMFLOAT3(position.x, position.y, position.z);
		submission.light.range = light.range;
		submission.light.color = light.color;
		submission.light.intensity = light.runtimeIntensity;
		submission.light.shadowStrength = 0.0f;
		submission.priority = light.priority;
		submission.distanceSq = distanceSq;
		submission.runtime = MakeDecorBinding(light);
		lights.push_back(std::move(submission));
	}

	static void PushRigLight(
		std::vector<ECS::LightRender::LightSubmission>& lights,
		const Math::Vector3& position,
		const DirectX::XMFLOAT3& color,
		float intensity,
		float range,
		int priority)
	{
		if (intensity <= 1.0e-4f || !IsFinite3(position)) return;
		ECS::LightRender::LightSubmission submission{};
		submission.light.position = DirectX::XMFLOAT3(position.x, position.y, position.z);
		submission.light.range = range;
		submission.light.color = color;
		submission.light.intensity = intensity;
		submission.light.shadowStrength = 0.0f;
		submission.priority = priority;
		submission.distanceSq = 0.0f;
		lights.push_back(std::move(submission));
	}

	// ライトを受ける描画（Lit / Cartoon）で描かれているか。
	static bool ReceivesSceneLights(ECS::World& world, ECS::Entity entity)
	{
		const DrawPhase3D litPhases = DrawPhase3D::Lit | DrawPhase3D::Cartoon;
		if (const auto* mr = world.Get<ECS::cmp_ModelRenderer>(entity))
		{
			if (mr->enabled && static_cast<std::uint32_t>(mr->drawPhase & litPhases) != 0u) return true;
		}
		if (const auto* dr = world.Get<ECS::cmp_DeformableModelRenderer>(entity))
		{
			if (dr->enabled && static_cast<std::uint32_t>(dr->drawPhase & litPhases) != 0u) return true;
		}
		return false;
	}

	static void CollectPlayerRig(
		ECS::World& world,
		const ECS::LightRender::CollectContext& context,
		ECS::Entity entity,
		std::vector<ECS::LightRender::LightSubmission>& lights)
	{
		ECS::cmp_PlayerLightRig defaults{};
		ECS::cmp_PlayerLightRig* rig = world.Get<ECS::cmp_PlayerLightRig>(entity);
		// 自動では出さない。体のすぐ近くに置く点光源は、頭だけが明るく体の途中に境目が出るうえ、
		// 床まで照らして日陰が見えにくくなるため。プレイヤーの体全体の明るさは
		// DeferredLighting_PS.hlsl のキャラクター用ライト（cmp_ModelRenderer.suppressShadowOutline）で作る。
		// 追加の演出として点光源も欲しい時だけ、cmp_PlayerLightRig を明示的に付ける。
		if (!rig || !ReceivesSceneLights(world, entity)) return;
		const ECS::cmp_PlayerLightRig& r = rig ? *rig : defaults;
		if (!r.enabled) return;

		Math::Vector3 center;
		if (!TryGetWorldPosition(world, entity, r.centerOffset, center)) return;

		// カメラへ向かう水平方向。カメラが真上などで決まらない時は +Z を使う。
		Math::Vector3 toCamera(0.0f, 0.0f, 1.0f);
		if (context.hasCamera)
		{
			Math::Vector3 d(context.cameraPosition.x - center.x, 0.0f, context.cameraPosition.z - center.z);
			if (d.LengthSquared() > 1.0e-6f)
			{
				d.Normalize();
				toCamera = d;
			}
		}

		if (r.keyEnabled)
		{
			const float a = r.keySideAngleDegrees * (kTwoPi / 360.0f);
			const float c = std::cos(a);
			const float s = std::sin(a);
			const Math::Vector3 keyDir(toCamera.x * c - toCamera.z * s, 0.0f, toCamera.x * s + toCamera.z * c);
			const Math::Vector3 keyPos = center + keyDir * r.keyDistance + Math::Vector3(0.0f, r.keyHeight, 0.0f);
			PushRigLight(lights, keyPos, r.keyColor, r.keyIntensity, r.keyRange, r.priority);
		}
		if (r.rimEnabled)
		{
			const Math::Vector3 rimPos = center - toCamera * r.rimDistance + Math::Vector3(0.0f, r.rimHeight, 0.0f);
			PushRigLight(lights, rimPos, r.rimColor, r.rimIntensity, r.rimRange, r.priority);
		}
	}

	static void Collect(
		ECS::World& world,
		const ECS::LightRender::CollectContext& context,
		std::vector<ECS::LightRender::LightSubmission>& lights,
		std::vector<ECS::LightRender::ZoneSubmission>& zones)
	{
		(void)zones;
		const float t = NowSeconds();
		world.ViewAll<ECS::cmp_Player>([&](ECS::Entity entity, ECS::cmp_Player&)
			{
				CollectPlayerRig(world, context, entity, lights);
			});
		world.ViewAll<ECS::cmp_DecorLight>([&](ECS::Entity entity, ECS::cmp_DecorLight& light)
			{
				CollectDecorLight(world, context, entity, light, lights, t);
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

void Register_sys_AtmosphereLightProvider(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(
			host,
			"Default",
			sys_AtmosphereLightProvider,
			940,
			&HRGen_sys_AtmosphereLightProvider::InstallFeature);
	}

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(
		host,
		sys_AtmosphereLightProvider,
		&HRGen_sys_AtmosphereLightProvider::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered atmosphere light provider: ", HRGen_sys_AtmosphereLightProvider::kTypeKey)
			: HotReload::MakePrefixedLabel("Provider installer unavailable or failed: ", HRGen_sys_AtmosphereLightProvider::kTypeKey);
		host.Log(message.c_str());
	}
}
