#include "Pch.h"
#include "Scr/Common/Ui/sys_UiTween2D.h"

#include "Scr/Common/Physics/cmp_CollisionNode2D.h"

namespace
{
	static Math::Vector3 UiTween2D_ToMathVector3(const DirectX::XMFLOAT3& v)
	{
		return { v.x, v.y, v.z };
	}

	static DirectX::XMFLOAT3 UiTween2D_Multiply(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b)
	{
		return { a.x * b.x, a.y * b.y, a.z * b.z };
	}

	static Math::Vector3 UiTween2D_Add(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b)
	{
		return { a.x + b.x, a.y + b.y, a.z + b.z };
	}

	static void UiTween2D_MulInPlace(Math::Vector3& v, float scale)
	{
		v.x *= scale;
		v.y *= scale;
		v.z *= scale;
	}

	static float UiTween2D_SmoothFactor(float speed, float dt)
	{
		if (speed <= 0.0f) return 1.0f;
		return 1.0f - std::exp(-speed * std::max(0.0f, dt));
	}

	static DirectX::XMFLOAT3 UiTween2D_GetPosition(const ECS::TransformComponent& transform)
	{
		return {
			transform.transform.position.x,
			transform.transform.position.y,
			transform.transform.position.z
		};
	}

	static DirectX::XMFLOAT3 UiTween2D_GetScale(const ECS::TransformComponent& transform)
	{
		return {
			transform.transform.scale.x,
			transform.transform.scale.y,
			transform.transform.scale.z
		};
	}

	static DirectX::XMFLOAT3 UiTween2D_DivideSafe(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b)
	{
		auto div = [](float v, float d) -> float
			{
				return (std::fabs(d) > 0.0001f) ? (v / d) : v;
			};
		return { div(a.x, b.x), div(a.y, b.y), div(a.z, b.z) };
	}

	static bool UiTween2D_NearlySame(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b, float eps = 0.001f)
	{
		const float dx = a.x - b.x;
		const float dy = a.y - b.y;
		const float dz = a.z - b.z;
		return (dx * dx + dy * dy + dz * dz) <= eps * eps;
	}

	static DirectX::XMFLOAT3 UiTween2D_RebasePosition(const DirectX::XMFLOAT3& current, const DirectX::XMFLOAT3& offset)
	{
		return { current.x - offset.x, current.y - offset.y, current.z - offset.z };
	}

	static const ECS::cmp_CollisionNode2D::CollisionCue2D* UiTween2D_ResolveCue(const ECS::cmp_CollisionNode2D& node2d, const std::string& cueName)
	{
		if (!cueName.empty())
		{
			if (const auto* named = node2d.FindCue(cueName)) return named;
		}
		return node2d.FirstCue();
	}

	static bool UiTween2D_ReadCollisionHover(const ECS::cmp_CollisionNode2D* node2d, const std::string& cueName, bool& outHover)
	{
		outHover = false;
		if (!node2d || !node2d->enabled) return false;

		const auto* cue = UiTween2D_ResolveCue(*node2d, cueName);
		if (!cue || !cue->enabled || !cue->active) return false;

		outHover = cue->runtimePointerHover;
		return true;
	}

	// 最初のフレームに、今の位置・大きさを通常状態として取り込む。
	static void UiTween2D_InitializeFromTransform(ECS::cmp_UiTween2D& tween, const ECS::TransformComponent& transform)
	{
		if (tween.captureCurrentAsNormalOnStart)
		{
			tween.basePosition = UiTween2D_GetPosition(transform);
			tween.normalScale = UiTween2D_GetScale(transform);
			if (tween.makeHoverScaleFromCapturedNormal)
			{
				tween.hoverScale = UiTween2D_Multiply(tween.normalScale, tween.hoverScaleMultiplier);
			}
		}
		tween.initialized = true;
	}

	// Scale補間ONのEntityをInspector/Gizmo/別Systemで拡大縮小した場合、
	// 前フレームにsys_UiTween2Dが書いたScaleと現在Scaleがズレる。
	// そのズレを「外部からのScale変更」とみなし、normalScaleへ取り込む。
	// これをしないと、retitleのボタンScaleを変更しても保存済みnormalScaleへ戻され、
	// Hover拡縮の基準が古いままになる。
	static void UiTween2D_AbsorbExternalScaleEdit(ECS::cmp_UiTween2D& tween, const ECS::TransformComponent& transform, bool targetHover)
	{
		if (!tween.animateScale || !tween.captureExternalScaleEdits || !tween.hasLastAppliedScale) return;
		const DirectX::XMFLOAT3 currentScale = UiTween2D_GetScale(transform);
		if (UiTween2D_NearlySame(currentScale, tween.lastAppliedScale)) return;

		if (targetHover)
		{
			// Hover中に手動変更された場合は、現在の見た目をHoverScaleとして採用し、
			// 通常Scaleは倍率から逆算する。Pulse中でも次フレーム以降の破綻を防ぐため、
			// 外部編集された値を優先して再基準化する。
			tween.hoverScale = currentScale;
			if (tween.makeHoverScaleFromCapturedNormal)
			{
				tween.normalScale = UiTween2D_DivideSafe(currentScale, tween.hoverScaleMultiplier);
			}
		}
		else
		{
			tween.normalScale = currentScale;
			if (tween.makeHoverScaleFromCapturedNormal)
			{
				tween.hoverScale = UiTween2D_Multiply(tween.normalScale, tween.hoverScaleMultiplier);
			}
		}
		tween.lastAppliedScale = currentScale;
		tween.runtimeStatus = "Transform手動Scaleを通常Scaleへ反映";
	}

	// 位置補間ONのEntityをInspector/Gizmo/別Systemで移動した場合、
	// 前フレームにsys_UiTween2Dが書いた位置と現在位置がズレる。
	// そのズレを「外部からの移動」とみなし、basePositionへ取り込む。
	// これをしないと、保存済みbasePosition(特に0,0,0)へ毎フレーム戻され、Entityが原点固定に見える。
	static void UiTween2D_AbsorbExternalPositionEdit(ECS::cmp_UiTween2D& tween, const ECS::TransformComponent& transform, bool targetHover)
	{
		if (!tween.animatePosition || !tween.captureExternalPositionEdits || !tween.hasLastAppliedPosition) return;
		const DirectX::XMFLOAT3 currentPosition = UiTween2D_GetPosition(transform);
		if (UiTween2D_NearlySame(currentPosition, tween.lastAppliedPosition)) return;
		tween.basePosition = UiTween2D_RebasePosition(currentPosition, targetHover ? tween.hoverOffset : tween.normalOffset);
		tween.lastAppliedPosition = currentPosition;
		tween.runtimeStatus = "Transform手動移動を基準Positionへ反映";
	}

	// HoverScaleを中心に、小さすぎて通常サイズ以下にならない程度のPulseをかける。
	// これで「拡大したまま静止」ではなく、大きくなる→少し小さくなる→大きくなる動きになる。
	static void UiTween2D_UpdateHoverPulse(ECS::cmp_UiTween2D& tween, bool targetHover, float dt, Math::Vector3& targetScale)
	{
		if (targetHover && tween.hoverPulseEnabled && tween.hoverPulseAmount > 0.0f && tween.hoverPulseFrequency > 0.0f)
		{
			constexpr float kTwoPi = 6.28318530718f;
			tween.hoverPulseTime += dt * tween.hoverPulseFrequency * kTwoPi;
			if (tween.hoverPulseTime > kTwoPi * 100.0f)
			{
				tween.hoverPulseTime = std::fmod(tween.hoverPulseTime, kTwoPi);
			}
			const float pulse = 1.0f + std::sin(tween.hoverPulseTime) * tween.hoverPulseAmount;
			UiTween2D_MulInPlace(targetScale, std::max(0.001f, pulse));
			tween.runtimeStatus = "Hover状態 / Pulse中";
		}
		else if (!targetHover)
		{
			tween.hoverPulseTime = 0.0f;
		}
	}

	// 目標の大きさ・位置へ指数的に近づける。書いた値は次フレームの外部編集検出に使う。
	static void UiTween2D_ApplyToTransform(ECS::cmp_UiTween2D& tween, ECS::TransformComponent& transform,
		const Math::Vector3& targetScale, const Math::Vector3& targetPosition, float dt)
	{
		bool changed = false;
		auto& t3 = transform.transform;
		if (tween.animateScale)
		{
			const float t = tween.snapNextFrame ? 1.0f : UiTween2D_SmoothFactor(tween.scaleSpeed, dt);
			t3.scale.x += (targetScale.x - t3.scale.x) * t;
			t3.scale.y += (targetScale.y - t3.scale.y) * t;
			t3.scale.z += (targetScale.z - t3.scale.z) * t;
			tween.lastAppliedScale = UiTween2D_GetScale(transform);
			tween.hasLastAppliedScale = true;
			changed = true;
		}
		else
		{
			// Scaleを書かない設定では、後からONにした時に古いlastAppliedScaleを使わない。
			tween.hasLastAppliedScale = false;
		}

		if (tween.animatePosition)
		{
			const float t = tween.snapNextFrame ? 1.0f : UiTween2D_SmoothFactor(tween.positionSpeed, dt);
			t3.position.x += (targetPosition.x - t3.position.x) * t;
			t3.position.y += (targetPosition.y - t3.position.y) * t;
			t3.position.z += (targetPosition.z - t3.position.z) * t;
			tween.lastAppliedPosition = UiTween2D_GetPosition(transform);
			tween.hasLastAppliedPosition = true;
			changed = true;
		}
		else
		{
			// 位置を書かない設定では、後からONにした時に古いlastAppliedPositionを使わない。
			tween.hasLastAppliedPosition = false;
		}

		if (changed)
		{
			t3.matrixMode = false;
			t3.MarkDirty();
			transform.dirty = true;
		}
	}
}

void ECS::sys_UiTween2D::PostUpdate(World& world, float dt)
{
	if (dt < 0.0f) dt = 0.0f;

	world.View<cmp_UiTween2D>([&](Entity e, cmp_UiTween2D& tween)
	{
		if (!tween.enabled) return;
		auto* transform = world.Get<TransformComponent>(e);
		if (!transform) return;

		if (!tween.initialized) UiTween2D_InitializeFromTransform(tween, *transform);

		bool collisionHover = false;
		if (tween.autoFollowCollision2DHover &&
			UiTween2D_ReadCollisionHover(world.Get<cmp_CollisionNode2D>(e), tween.collisionCueName, collisionHover))
		{
			if (collisionHover) tween.RequestHoverIn(false);
			else tween.RequestHoverOut(false);
		}

		const bool targetHover = tween.targetState == cmp_UiTween2D::TargetState::Hover;
		UiTween2D_AbsorbExternalScaleEdit(tween, *transform, targetHover);
		UiTween2D_AbsorbExternalPositionEdit(tween, *transform, targetHover);

		Math::Vector3 targetScale = UiTween2D_ToMathVector3(targetHover ? tween.hoverScale : tween.normalScale);
		const Math::Vector3 targetPosition = UiTween2D_Add(tween.basePosition, targetHover ? tween.hoverOffset : tween.normalOffset);
		UiTween2D_UpdateHoverPulse(tween, targetHover, dt, targetScale);
		UiTween2D_ApplyToTransform(tween, *transform, targetScale, targetPosition, dt);
		tween.snapNextFrame = false;
	});
}

namespace HRGen_sys_UiTween2D
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_UiTween2D);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_UiTween2D>();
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

void Register_sys_UiTween2D(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		// NodeGraphExecutor(Update)でUI2D.PlayHoverIn/OutがtargetStateを変えた後、PostUpdateで補間する。
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_UiTween2D, 306, &HRGen_sys_UiTween2D::InstallFeature);
	}


	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_UiTween2D, &HRGen_sys_UiTween2D::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_UiTween2D::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_UiTween2D::kTypeKey);
		host.Log(message.c_str());
	}
}
