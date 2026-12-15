#include "Pch.h"
#include "Scr/Common/Render/sys_SphereMorphEffect.h"

#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Render/cmp_DeformableModelRenderer.h"
#include "Scr/Common/Render/cmp_SphereMorphEffect.h"
#include "Framework/Core/Logger.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"

NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(SphereMorphStarted, cmp_SphereMorphEffect,
	"SphereMorph.Started", "球体モーフ開始", "Sphere Morph",
	"元モデルから球体へ変形し始めた瞬間に発火します。")
NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(SphereMorphPeak, cmp_SphereMorphEffect,
	"SphereMorph.Peak", "完全な球体になった", "Sphere Morph",
	"完全な球体になった瞬間に発火します。ここでモデルやフォームを切り替え、Continueを接続できます。")
NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(SphereMorphFinished, cmp_SphereMorphEffect,
	"SphereMorph.Finished", "球体モーフ完了", "Sphere Morph",
	"球体からモデル形状への復元が完了した瞬間に発火します。")
NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(SphereMorphCancelled, cmp_SphereMorphEffect,
	"SphereMorph.Cancelled", "球体モーフ取消", "Sphere Morph",
	"球体モーフがキャンセルされた瞬間に発火します。")

namespace
{
	constexpr float kMaxDeltaSeconds = 0.10f;
	constexpr float kMinRadius = 0.01f;

	float ClampDelta(float dt)
	{
		if (!std::isfinite(dt)) return 0.0f;
		return std::clamp(dt, 0.0f, kMaxDeltaSeconds);
	}

	float GetUnscaledDelta()
	{
		float dt = static_cast<float>(FpsCounter::Instance().GetDeltaSeconds());
		return ClampDelta(dt);
	}

	float Ease(float t, int mode)
	{
		t = std::clamp(std::isfinite(t) ? t : 0.0f, 0.0f, 1.0f);
		switch (static_cast<ECS::cmp_SphereMorphEffect::EaseMode>(std::clamp(mode, 0, 2)))
		{
		case ECS::cmp_SphereMorphEffect::EaseMode::SmoothStep:
			return t * t * (3.0f - 2.0f * t);
		case ECS::cmp_SphereMorphEffect::EaseMode::Sine:
			return 0.5f - 0.5f * std::cos(t * DirectX::XM_PI);
		case ECS::cmp_SphereMorphEffect::EaseMode::Linear:
		default:
			return t;
		}
	}

	float MaxWorldScale(const Math::Matrix& world)
	{
		const float sx = std::sqrt(world._11 * world._11 + world._12 * world._12 + world._13 * world._13);
		const float sy = std::sqrt(world._21 * world._21 + world._22 * world._22 + world._23 * world._23);
		const float sz = std::sqrt(world._31 * world._31 + world._32 * world._32 + world._33 * world._33);
		const float scale = std::max({ sx, sy, sz });
		return (std::isfinite(scale) && scale > 0.0001f) ? scale : 1.0f;
	}

	void ResolveSphere(ECS::cmp_SphereMorphEffect& morph,
		const ECS::cmp_ModelRenderer& renderer,
		const ECS::TransformComponent& transform)
	{
		// モデル交換の中間点で球の大きさ・中心が跳ねないよう、再生中は開始モデルから求めた球を固定する。
		if (morph.IsActive() && morph.sphereFitLocked) return;

		DirectX::XMFLOAT3 localCenter{ 0.0f, 0.0f, 0.0f };
		float localRadius = morph.sphereRadiusOverride;

		if (morph.autoFitFromModelBounds)
		{
			if (auto data = renderer.GetModelDataShared(); data && data->HasBounds())
			{
				localCenter = data->GetBoundsCenter();
				localRadius = data->GetBoundsRadius() * morph.sphereRadiusMultiplier;
			}
		}

		DirectX::XMVECTOR center = DirectX::XMLoadFloat3(&localCenter);
		center = DirectX::XMVector3TransformCoord(center, static_cast<DirectX::XMMATRIX>(transform.world));
		DirectX::XMStoreFloat3(&morph.resolvedWorldCenter, center);
		morph.resolvedWorldCenter.x += morph.worldCenterOffset.x;
		morph.resolvedWorldCenter.y += morph.worldCenterOffset.y;
		morph.resolvedWorldCenter.z += morph.worldCenterOffset.z;

		if (morph.autoFitFromModelBounds)
			localRadius *= MaxWorldScale(transform.world);
		morph.resolvedSphereRadius = std::max(kMinRadius,
			std::isfinite(localRadius) ? std::fabs(localRadius) : morph.sphereRadiusOverride);
		if (morph.IsActive()) morph.sphereFitLocked = true;
	}

	void StartIfRequested(ECS::World& world, ECS::Entity entity, ECS::cmp_SphereMorphEffect& morph)
	{
		if (morph.runtimeInitialized) return;
		morph.runtimeInitialized = true;
		morph.Sanitize();
		if (morph.playOnStart)
			morph.PlayFull();
	}

	void Advance(ECS::World& world, ECS::Entity entity, ECS::cmp_SphereMorphEffect& morph, float dt)
	{
		const bool wasStarted = morph.startedThisFrame;
		morph.startedThisFrame = false;
		morph.peakReachedThisFrame = false;
		morph.finishedThisFrame = false;
		const bool wasCancelled = morph.cancelledThisFrame;
		morph.cancelledThisFrame = false;

		if (wasStarted)
			NODEGRAPH_SIGNAL(world, entity, SphereMorphStarted);
		if (wasCancelled)
			NODEGRAPH_SIGNAL(world, entity, SphereMorphCancelled);
		if (!morph.enabled) return;

		switch (morph.state)
		{
		case ECS::cmp_SphereMorphEffect::State::MorphToSphere:
		{
			morph.stateTime += dt;
			const float distance = std::max(0.0f, 1.0f - morph.transitionStartAmount);
			const float duration = std::max(0.001f, morph.morphToSphereSeconds * std::max(distance, 0.001f));
			const float eased = Ease(morph.stateTime / duration, morph.easeMode);
			morph.morphAmount = morph.transitionStartAmount + distance * eased;
			if (morph.stateTime >= duration)
			{
				morph.state = ECS::cmp_SphereMorphEffect::State::AtSphere;
				morph.stateTime = 0.0f;
				morph.morphAmount = 1.0f;
				morph.peakReachedThisFrame = true;
				morph.runtimeStatus = morph.waitingForExternalContinue ? "Sphere hold: waiting for Continue" : "Sphere hold";
				NODEGRAPH_SIGNAL(world, entity, SphereMorphPeak);
			}
			break;
		}
		case ECS::cmp_SphereMorphEffect::State::AtSphere:
			morph.morphAmount = 1.0f;
			if (!morph.waitingForExternalContinue && morph.autoReturnFromSphere)
			{
				morph.stateTime += dt;
				if (morph.stateTime >= std::max(0.0f, morph.sphereHoldSeconds))
					morph.PlayFromSphere();
			}
			break;
		case ECS::cmp_SphereMorphEffect::State::MorphFromSphere:
		{
			morph.stateTime += dt;
			const float distance = std::max(0.0f, morph.transitionStartAmount);
			const float duration = std::max(0.001f, morph.morphFromSphereSeconds * std::max(distance, 0.001f));
			morph.morphAmount = distance * (1.0f - Ease(morph.stateTime / duration, morph.easeMode));
			if (morph.stateTime >= duration)
			{
				morph.state = ECS::cmp_SphereMorphEffect::State::Idle;
				morph.stateTime = 0.0f;
				morph.morphAmount = 0.0f;
				morph.transitionStartAmount = 0.0f;
				morph.finishedThisFrame = true;
				morph.sphereFitLocked = false;
				morph.runtimeStatus = "Finished";
				NODEGRAPH_SIGNAL(world, entity, SphereMorphFinished);
			}
			break;
		}
		case ECS::cmp_SphereMorphEffect::State::Idle:
		default:
			morph.morphAmount = 0.0f;
			break;
		}
	}
}

void ECS::sys_SphereMorphEffect::Update(World& world, float dt)
{
	if (world.IsInitializationPass()) return;
	world.View<cmp_SphereMorphEffect, TransformComponent>(
		[&](Entity entity, cmp_SphereMorphEffect& morph, TransformComponent& transform)
		{
			const cmp_ModelRenderer* renderer = nullptr;
			if (const auto* deform = world.Get<cmp_DeformableModelRenderer>(entity)) renderer = deform;
			else renderer = world.Get<cmp_ModelRenderer>(entity);
			if (!renderer) return;

			StartIfRequested(world, entity, morph);
			morph.Sanitize();
			ResolveSphere(morph, *renderer, transform);
			const float step = morph.useUnscaledTime ? GetUnscaledDelta() : ClampDelta(dt);
			Advance(world, entity, morph, step);
		});
}

namespace HRGen_sys_SphereMorphEffect
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_SphereMorphEffect);
	static constexpr const char* kComponentKey = "cmp_SphereMorphEffect";

	enum class NodeAction : int
	{
		PlayFull = 0,
		ToSphereAndWait,
		FromSphere,
		ContinueFromSphere,
		Cancel,
		SnapOriginal,
		SnapSphere,
		Enable,
		DisableAndReset,
		ToggleEnabled,
	};

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_SphereMorphEffect>();
	}

	static void ConfigureNode(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Sphere Morph Settings";
		node.cooldownSeconds = 0.0f;
		if (!node.params.is_object()) node.params = Json::object();
		if (!node.params.contains("action")) node.params["action"] = static_cast<int>(NodeAction::PlayFull);
	}

	static void DrawNode(Debug::NodeGraph::FunctionContext& context)
	{
		ImGui::TextWrapped("cmp_SphereMorphEffectをPlayerやモデル交換処理へ依存せず操作します。Peakイベントでモデルを交換し、その後Continueを呼ぶと、球体から新モデルへ復元できます。");
		if (context.node)
		{
			int action = std::clamp(context.node->GetParam<int>("action", 0), 0, 9);
			const char* items[] = {
				"最初から最後まで再生", "球へ変形して待機", "球から元へ戻す", "球から続きを再生",
				"中断", "元の形に即時復帰", "球に即時変形", "有効化", "無効化してリセット", "有効状態を切り替え"
			};
			if (ImGui::Combo("操作###Action", &action, items, IM_ARRAYSIZE(items)))
				context.node->SetParam("action", action);
		}

		auto* morph = context.world ? context.world->Get<ECS::cmp_SphereMorphEffect>(context.entity) : nullptr;
		if (!morph)
		{
			ImGui::SeparatorText("cmp_SphereMorphEffect");
			ImGui::TextWrapped("このECSにはcmp_SphereMorphEffectがありません。Inspectorで追加してください。");
			return;
		}
		ImGui::SeparatorText("実行時");
		ImGui::Text("有効: %s / 状態: %d", morph->enabled ? "On" : "Off", static_cast<int>(morph->state));
		ImGui::Text("変形量: %.3f / 半径: %.3f", morph->morphAmount, morph->resolvedSphereRadius);
		ImGui::TextWrapped("%s", morph->runtimeStatus.c_str());
	}

	static void ExecuteNode(Debug::NodeGraph::FunctionContext& context)
	{
		auto* morph = context.world ? context.world->Get<ECS::cmp_SphereMorphEffect>(context.entity) : nullptr;
		if (!morph)
		{
			Debug::Logger::Instance().Info("NodeGraph", "SphereMorph.Settings failed: cmp_SphereMorphEffect is missing.");
			return;
		}

		const int raw = context.node ? context.node->GetParam<int>("action", 0) : 0;
		switch (static_cast<NodeAction>(std::clamp(raw, 0, 9)))
		{
		case NodeAction::PlayFull: morph->PlayFull(); break;
		case NodeAction::ToSphereAndWait: morph->PlayToSphere(true); break;
		case NodeAction::FromSphere: morph->PlayFromSphere(); break;
		case NodeAction::ContinueFromSphere: morph->ContinueFromSphere(); break;
		case NodeAction::Cancel: morph->Cancel(true); break;
		case NodeAction::SnapOriginal: morph->SnapOriginal(); break;
		case NodeAction::SnapSphere: morph->SnapSphere(); break;
		case NodeAction::Enable: morph->enabled = true; break;
		case NodeAction::DisableAndReset: morph->enabled = false; morph->SnapOriginal(); break;
		case NodeAction::ToggleEnabled:
			morph->enabled = !morph->enabled;
			if (!morph->enabled) morph->SnapOriginal();
			break;
		}
	}

	static void RegisterNodeFunctions(uint64_t ownerId)
	{
		Debug::NodeGraph::NodeGraphFunctionRegistry::Instance().RegisterRaw(
			"SphereMorph.Settings",
			"Sphere Morph Settings",
			"Render Effect",
			"球体モーフの再生、球体待機、復元、続行、取消を1つのSettingsノードから操作します。",
			35,
			ownerId,
			&ConfigureNode,
			&DrawNode,
			&ExecuteNode,
			nullptr,
			kComponentKey);
	}

	static void Cmd_Rebuild(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		if (host.RebuildScenePipelines) host.RebuildScenePipelines(scene);
	}
}

void Register_sys_SphereMorphEffect(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	bool registered = false;
	if (host.RegisterEcsInstaller)
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_SphereMorphEffect, 900, &HRGen_sys_SphereMorphEffect::InstallFeature);

	HRGen_sys_SphereMorphEffect::RegisterNodeFunctions(ownerId);
	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_SphereMorphEffect, &HRGen_sys_SphereMorphEffect::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_SphereMorphEffect::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_SphereMorphEffect::kTypeKey);
		host.Log(message.c_str());
	}
	(void)scene;
}
