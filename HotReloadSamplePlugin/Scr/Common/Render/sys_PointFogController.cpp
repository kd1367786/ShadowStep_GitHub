#include "Pch.h"
#include "Scr/Common/Render/sys_PointFogController.h"

#include "Scr/Common/Render/cmp_PointFogController.h"
#include "Framework/Runtime/RuntimePlainFogSettings.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"

#include <optional>

namespace HRGen_sys_PointFogController
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_PointFogController);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<sys_PointFogController>();
	}

	static DirectX::XMFLOAT3 ResolveCenter(ECS::World& world, ECS::Entity entity, const ECS::cmp_PointFogController& fog)
	{
		DirectX::XMFLOAT3 center = fog.manualPosition;
		if (fog.followTransform)
		{
			if (const auto* transform = world.Get<ECS::TransformComponent>(entity))
			{
				center = DirectX::XMFLOAT3(transform->world._41, transform->world._42, transform->world._43);
			}
		}

		center.x += fog.offset.x;
		center.y += fog.offset.y;
		center.z += fog.offset.z;
		return center;
	}

	static RuntimePlainFogSettings::PointFog ToRuntimePointFog(
		ECS::World& world,
		ECS::Entity entity,
		const ECS::cmp_PointFogController& c,
		bool fogEnabled,
		float density,
		float maxOpacity)
	{
		RuntimePlainFogSettings::PointFog fog{};
		fog.enable = fogEnabled;
		fog.shape = static_cast<uint32_t>(std::clamp(c.shape, 0, static_cast<int>(ECS::PointFogShape::Donut)));
		fog.position = ResolveCenter(world, entity, c);
		fog.color = c.color;
		fog.horizontalRadius = c.horizontalRadius;
		fog.verticalRadius = c.verticalRadius;
		fog.innerRadius = c.innerRadius;
		fog.density = density;
		fog.maxOpacity = maxOpacity;
		return RuntimePlainFogSettings::SanitizePointFog(fog);
	}

	static float EasePointFogTransition(float t, int easeMode)
	{
		t = std::clamp(t, 0.0f, 1.0f);
		switch (std::clamp(easeMode, 0, 2))
		{
		case 0:
			return t;
		case 1:
		{
			const float inv = 1.0f - t;
			return 1.0f - inv * inv;
		}
		case 2:
		default:
			return t * t * (3.0f - 2.0f * t);
		}
	}

	static void AdvanceTransition(ECS::cmp_PointFogController& fog, float dt)
	{
		if (!fog.transitionActive) return;

		fog.runtimeOverrideActive = true;
		fog.runtimeOverrideFogEnabled = true;

		const float duration = std::max(fog.transitionDurationSeconds, 0.0f);
		if (!std::isfinite(duration) || duration <= 0.0001f)
		{
			fog.runtimeOverrideDensity = fog.transitionTargetDensity;
			fog.runtimeOverrideMaxOpacity = fog.transitionTargetMaxOpacity;
			fog.transitionActive = false;
			fog.transitionElapsedSeconds = duration;
			if (fog.disableAtTransitionEnd) fog.runtimeOverrideFogEnabled = false;
			return;
		}

		const float safeDt = std::clamp(std::isfinite(dt) ? dt : 0.0f, 0.0f, 0.25f);
		fog.transitionElapsedSeconds = std::min(fog.transitionElapsedSeconds + safeDt, duration);

		const float t = fog.transitionElapsedSeconds / duration;
		const float eased = EasePointFogTransition(t, fog.transitionEaseMode);
		fog.runtimeOverrideDensity = fog.transitionStartDensity +
			(fog.transitionTargetDensity - fog.transitionStartDensity) * eased;
		fog.runtimeOverrideMaxOpacity = fog.transitionStartMaxOpacity +
			(fog.transitionTargetMaxOpacity - fog.transitionStartMaxOpacity) * eased;

		if (fog.transitionElapsedSeconds >= duration)
		{
			fog.runtimeOverrideDensity = fog.transitionTargetDensity;
			fog.runtimeOverrideMaxOpacity = fog.transitionTargetMaxOpacity;
			fog.transitionActive = false;
			if (fog.disableAtTransitionEnd) fog.runtimeOverrideFogEnabled = false;
		}
	}


	static bool IsCurrentRenderWorld(ECS::World& world)
	{
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		return scene != nullptr &&
			&scene->GetECS() == &world &&
			world.IsGlobalRenderStatePublishingEnabled();
	}

	static void Cmd_Rebuild(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		if (host.RebuildScenePipelines) host.RebuildScenePipelines(scene);
		if (host.Log)
		{
			const std::string message = HotReload::MakeCommandLabel(kTypeKey, ": rebuild requested");
			host.Log(message.c_str());
		}
	}
}

void ECS::sys_PointFogController::ApplyControllers(ECS::World& world, float dt, bool editorPreview, bool advanceTransition)
{
	// pending/旧SceneのSystemから共有PointFog配列を消さない。
	// SceneManagerが現在Sceneへ許可したWorldだけが最終描画状態を所有する。
	if (!HRGen_sys_PointFogController::IsCurrentRenderWorld(world)) return;

	Debug::CpuScope loopScope("sys_PointFogController/ControllersLoop");
	RuntimePlainFogSettings::BeginPointFogFrame();

	uint32_t submittedCount = 0;
	// PointFog is render state, not gameplay simulation. Run Only / Stop All filters
	// World::View() during PreUpdate/Update. Because BeginPointFogFrame() clears the
	// list first, using View() here could leave zero submitted fog volumes for the
	// frame and make every point fog disappear only in Play mode.
	world.ViewAll<ECS::cmp_PointFogController>([&](ECS::Entity entity, ECS::cmp_PointFogController& fog)
		{
			// EditorとPlayの境界で、前のモードの演出値を必ず破棄する。
			// Scene保存値は触らないため、Play中に霧を消してもEditor表示が消えない。
			if (editorPreview)
			{
				if (!fog.runtimeEditorPreviewActive)
				{
					fog.ResetRuntimeVisualState();
					fog.runtimeEditorPreviewActive = true;
				}
			}
			else if (fog.runtimeEditorPreviewActive)
			{
				fog.ResetRuntimeVisualState();
				fog.runtimeEditorPreviewActive = false;
			}

			if (!fog.enabled)
			{
				fog.runtimeStatus = editorPreview ? "Editor: component disabled" : "Component disabled";
				return;
			}

			if (advanceTransition)
			{
				HRGen_sys_PointFogController::AdvanceTransition(fog, dt);
			}

			fog.Sanitize();
			fog.runtimeCenter = HRGen_sys_PointFogController::ResolveCenter(world, entity, fog);

			const bool effectiveFogEnabled = editorPreview
				? fog.fogEnabled
				: (fog.runtimeOverrideActive ? fog.runtimeOverrideFogEnabled : fog.fogEnabled);
			const float effectiveDensity = (!editorPreview && fog.runtimeOverrideActive)
				? fog.runtimeOverrideDensity
				: fog.density;
			const float effectiveMaxOpacity = (!editorPreview && fog.runtimeOverrideActive)
				? fog.runtimeOverrideMaxOpacity
				: fog.maxOpacity;

			if (!effectiveFogEnabled)
			{
				fog.runtimeStatus = editorPreview ? "Editor PointFog OFF" : "PointFog OFF";
				return;
			}

			const bool submitted = RuntimePlainFogSettings::SubmitPointFog(
				HRGen_sys_PointFogController::ToRuntimePointFog(
					world,
					entity,
					fog,
					effectiveFogEnabled,
					effectiveDensity,
					effectiveMaxOpacity));
			if (submitted)
			{
				++submittedCount;
				if (!editorPreview && fog.transitionActive)
				{
					fog.runtimeStatus = "PointFog演出中";
				}
				else
				{
					fog.runtimeStatus = editorPreview ? "Editor PointFog適用中" : "PointFog適用中";
				}
			}
			else
			{
				fog.runtimeStatus = "PointFog上限 8 個を超えたため未適用";
			}
		});

	(void)submittedCount;
}

void ECS::sys_PointFogController::PreUpdate(ECS::World& world, float dt)
{
	// Edit modeではEditorPreviewだけが地点霧を提出する。
	// 進行度はNodeGraph側で制御し、このSystemは描画状態だけを提出する。
	if (!EditorRuntimeState::ShouldRunGameSimulation()) return;
	ApplyControllers(world, dt, false, false);
}

void ECS::sys_PointFogController::Update(ECS::World& world, float dt)
{
	// PreUpdateとUpdateの両方で進めると2倍速になるため、Transition時間更新はUpdateだけ。
	ApplyControllers(world, dt, false, true);
}

void ECS::sys_PointFogController::PreDraw(ECS::World& world)
{
	// NodeGraphはUpdate優先度30000でFog/CSV状態を変更する。
	// 描画直前にもう一度リストを再構築し、同じフレームの最終状態だけをGPUへ渡す。
	const bool editorPreview = !EditorRuntimeState::ShouldRunGameSimulation();
	ApplyControllers(world, 0.0f, editorPreview, false);
}

void ECS::sys_PointFogController::EditorPreview(ECS::World& world, float dt)
{
	ApplyControllers(world, dt, true, false);
}

void Register_sys_PointFogController(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_PointFogController, 31000, &HRGen_sys_PointFogController::InstallFeature);
	}

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_PointFogController, &HRGen_sys_PointFogController::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_PointFogController::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_PointFogController::kTypeKey);
		host.Log(message.c_str());
	}
}
