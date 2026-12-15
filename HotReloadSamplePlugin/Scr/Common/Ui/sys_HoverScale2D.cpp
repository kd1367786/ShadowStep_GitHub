#include "Pch.h"
#include "Scr/Common/Ui/sys_HoverScale2D.h"

namespace
{
	static Math::Vector3 ToVector3(const DirectX::XMFLOAT3& v)
	{
		return { v.x, v.y, v.z };
	}

	static DirectX::XMFLOAT3 GetTransformScale(const ECS::TransformComponent& transform)
	{
		return {
			transform.transform.scale.x,
			transform.transform.scale.y,
			transform.transform.scale.z
		};
	}

	static bool NearlySameScale(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b, float eps = 0.001f)
	{
		const float dx = a.x - b.x;
		const float dy = a.y - b.y;
		const float dz = a.z - b.z;
		return (dx * dx + dy * dy + dz * dz) <= eps * eps;
	}

	static DirectX::XMFLOAT3 ComputeScaleRatio(const DirectX::XMFLOAT3& hover, const DirectX::XMFLOAT3& normal)
	{
		auto div = [](float a, float b) -> float
			{
				return (std::fabs(b) > 0.0001f) ? (a / b) : 1.0f;
			};
		return { div(hover.x, normal.x), div(hover.y, normal.y), div(hover.z, normal.z) };
	}

	static DirectX::XMFLOAT3 MultiplyScale(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b)
	{
		return { a.x * b.x, a.y * b.y, a.z * b.z };
	}

	static DirectX::XMFLOAT3 DivideScale(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b)
	{
		auto div = [](float v, float d) -> float
			{
				return (std::fabs(d) > 0.0001f) ? (v / d) : v;
			};
		return { div(a.x, b.x), div(a.y, b.y), div(a.z, b.z) };
	}
}

void ECS::sys_HoverScale2D::PostUpdate(World& world, float dt)
{
	if (dt < 0.0f) dt = 0.0f;

	world.View<cmp_HoverScale2D>([&](Entity e, cmp_HoverScale2D& hoverScale)
		{
			if (!hoverScale.enabled) return;

			// 新しいノード駆動方式(cmp_UiTween2D)が付いているEntityでは、旧HoverScale2Dの自動Hover追従は止める。
			// これで CollisionNode2D.MouseEnter/MouseExit -> UI2D.PlayHoverIn/Out のノード接続だけがTransformを動かす。
			if (world.Has<cmp_UiTween2D>(e)) return;

			auto* transform = world.Get<TransformComponent>(e);
			auto* node2d = world.Get<cmp_CollisionNode2D>(e);
			if (!transform || !node2d) return;

			if (!hoverScale.initialized)
			{
				if (hoverScale.captureCurrentScaleOnStart)
				{
					hoverScale.normalScale = {
						transform->transform.scale.x,
						transform->transform.scale.y,
						transform->transform.scale.z
					};
					hoverScale.hoverScale = {
						transform->transform.scale.x * 1.1f,
						transform->transform.scale.y * 1.1f,
						transform->transform.scale.z
					};
				}
				hoverScale.initialized = true;
			}

			const auto* cue = hoverScale.collisionCueName.empty()
				? node2d->FirstCue()
				: node2d->FindCue(hoverScale.collisionCueName);
			const bool hovering = node2d->enabled && cue && cue->enabled && cue->active && cue->runtimePointerHover;

			if (hoverScale.captureExternalScaleEdits && hoverScale.hasLastAppliedScale)
			{
				const DirectX::XMFLOAT3 currentScale = GetTransformScale(*transform);
				if (!NearlySameScale(currentScale, hoverScale.lastAppliedScale))
				{
					const DirectX::XMFLOAT3 ratio = ComputeScaleRatio(hoverScale.hoverScale, hoverScale.normalScale);
					if (hovering)
					{
						hoverScale.hoverScale = currentScale;
						hoverScale.normalScale = DivideScale(currentScale, ratio);
					}
					else
					{
						hoverScale.normalScale = currentScale;
						hoverScale.hoverScale = MultiplyScale(currentScale, ratio);
					}
					hoverScale.lastAppliedScale = currentScale;
				}
			}

			const Math::Vector3 target = hovering
				? ToVector3(hoverScale.hoverScale)
				: ToVector3(hoverScale.normalScale);

			const float t = (hoverScale.speed <= 0.0f) ? 1.0f : (1.0f - std::exp(-hoverScale.speed * dt));
			transform->transform.scale.x += (target.x - transform->transform.scale.x) * t;
			transform->transform.scale.y += (target.y - transform->transform.scale.y) * t;
			transform->transform.scale.z += (target.z - transform->transform.scale.z) * t;
			hoverScale.lastAppliedScale = GetTransformScale(*transform);
			hoverScale.hasLastAppliedScale = true;
			transform->transform.matrixMode = false;
			transform->transform.MarkDirty();
			transform->dirty = true;
		});
}

namespace HRGen_sys_HoverScale2D
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_HoverScale2D);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_HoverScale2D>();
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

void Register_sys_HoverScale2D(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_HoverScale2D, 305, &HRGen_sys_HoverScale2D::InstallFeature);
	}


	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_HoverScale2D, &HRGen_sys_HoverScale2D::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_HoverScale2D::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_HoverScale2D::kTypeKey);
		host.Log(message.c_str());
	}
}
