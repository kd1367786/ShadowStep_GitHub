#include "Pch.h"
#include "Scr/Common/Direction/sys_IrisDirection.h"
#include "Framework/Core/Easing.h"

#include <imgui_stdlib.h>

#include "Scr/Common/Direction/cmp_IrisDirection.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/Core/Logger.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"

namespace
{
	using ECS::cmp_IrisDirection;

	NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(
		kIrisInBegin,
		cmp_IrisDirection,
		"Direction.IrisIn.Begin",
		"Iris In Begin",
		"Direction / Iris",
		"アイリスイン開始時に発火します。黒画面から円形に開く演出です。")

	NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(
		kIrisInFinished,
		cmp_IrisDirection,
		"Direction.IrisIn.Finished",
		"Iris In Finished",
		"Direction / Iris",
		"アイリスイン完了時に発火します。")

	NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(
		kIrisOutBegin,
		cmp_IrisDirection,
		"Direction.IrisOut.Begin",
		"Iris Out Begin",
		"Direction / Iris",
		"アイリスアウト開始時に発火します。ゲーム画面から黒へ閉じる演出です。")

	NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(
		kIrisOutFinished,
		cmp_IrisDirection,
		"Direction.IrisOut.Finished",
		"Iris Out Finished",
		"Direction / Iris",
		"アイリスアウト完了時に発火します。")

	float Clamp01(float v)
	{
		return EngineMath::Clamp01(v);
	}

	float SmoothStep01(float t)
	{
		return EngineMath::SmoothStep01(t);
	}

	ImU32 ToImColor(const DirectX::XMFLOAT4& color, float alphaMul = 1.0f)
	{
		const int r = static_cast<int>(Clamp01(color.x) * 255.0f + 0.5f);
		const int g = static_cast<int>(Clamp01(color.y) * 255.0f + 0.5f);
		const int b = static_cast<int>(Clamp01(color.z) * 255.0f + 0.5f);
		const int a = static_cast<int>(Clamp01(color.w * alphaMul) * 255.0f + 0.5f);
		return IM_COL32(r, g, b, a);
	}

	struct IrisRect
	{
		ImVec2 min{};
		ImVec2 max{};
		float width = 0.0f;
		float height = 0.0f;
		bool valid = false;
		ImDrawList* drawList = nullptr;
	};

	IrisRect ResolveDrawRect()
	{
		IrisRect out{};

		if (ImGui::GetCurrentContext())
		{
			const EditorRuntimeState::GameViewport game = EditorRuntimeState::GetGameViewport();
			if (EditorRuntimeState::HasCurrentFrameDrawTarget(game))
			{
				const auto& vp = game;
				out.min = ImVec2(vp.x, vp.y);
				out.max = ImVec2(vp.x + vp.width, vp.y + vp.height);
				out.width = vp.width;
				out.height = vp.height;
				out.valid = vp.valid && vp.width > 1.0f && vp.height > 1.0f;
				out.drawList = vp.drawList;
				if (out.valid && out.drawList) return out;
			}

			ImGuiViewport* viewport = ImGui::GetMainViewport();
			if (viewport)
			{
				out.min = viewport->Pos;
				out.max = ImVec2(viewport->Pos.x + viewport->Size.x, viewport->Pos.y + viewport->Size.y);
				out.width = viewport->Size.x;
				out.height = viewport->Size.y;
				out.valid = out.width > 1.0f && out.height > 1.0f;
				out.drawList = ImGui::GetForegroundDrawList(viewport);
			}
		}

		return out;
	}

	void DrawIrisOverlay(const ECS::cmp_IrisDirection& iris)
	{
		if (!iris.enabled || !iris.visible) return;
		if (!ImGui::GetCurrentContext()) return;

		const IrisRect rect = ResolveDrawRect();
		if (!rect.valid || !rect.drawList) return;

		const float alpha = Clamp01(iris.color.w);
		if (alpha <= 0.001f) return;

		const float p = Clamp01(iris.progress);
		const float cx = rect.min.x + rect.width * iris.center01.x;
		const float cy = rect.min.y + rect.height * iris.center01.y;

		const float dx0 = cx - rect.min.x;
		const float dx1 = rect.max.x - cx;
		const float dy0 = cy - rect.min.y;
		const float dy1 = rect.max.y - cy;
		const float maxDx = std::max(std::abs(dx0), std::abs(dx1));
		const float maxDy = std::max(std::abs(dy0), std::abs(dy1));
		const float outerRadius = std::sqrt(maxDx * maxDx + maxDy * maxDy) * std::max(0.25f, iris.radiusScale) + 4.0f;

		const float openT = SmoothStep01(p);
		const float holeRadius = outerRadius * openT;
		const float softPx = std::clamp(iris.softness01, 0.0f, 0.5f) * std::min(rect.width, rect.height);

		if (holeRadius <= 0.5f)
		{
			rect.drawList->AddRectFilled(rect.min, rect.max, ToImColor(iris.color, 1.0f));
			return;
		}

		if (holeRadius >= outerRadius - 1.0f)
		{
			return;
		}

		const int seg = std::clamp(iris.segments, 16, 256);
		const float pi = 3.14159265358979323846f;
		const float full = pi * 2.0f;
		const float fullAlpha = Clamp01(iris.color.w);
		const ImU32 fullColor = ToImColor(iris.color, 1.0f);

		rect.drawList->PushClipRect(rect.min, rect.max, true);

		const float solidInner = holeRadius + std::max(0.0f, softPx);
		for (int i = 0; i < seg; ++i)
		{
			const float a0 = full * static_cast<float>(i) / static_cast<float>(seg);
			const float a1 = full * static_cast<float>(i + 1) / static_cast<float>(seg);
			const float c0 = std::cos(a0);
			const float s0 = std::sin(a0);
			const float c1 = std::cos(a1);
			const float s1 = std::sin(a1);

			const ImVec2 outer0(cx + c0 * outerRadius, cy + s0 * outerRadius);
			const ImVec2 outer1(cx + c1 * outerRadius, cy + s1 * outerRadius);
			const ImVec2 inner1(cx + c1 * solidInner, cy + s1 * solidInner);
			const ImVec2 inner0(cx + c0 * solidInner, cy + s0 * solidInner);
			rect.drawList->AddQuadFilled(outer0, outer1, inner1, inner0, fullColor);
		}

		if (softPx > 0.5f)
		{
			constexpr int kSoftSteps = 8;
			for (int ring = 0; ring < kSoftSteps; ++ring)
			{
				const float t0 = static_cast<float>(ring) / static_cast<float>(kSoftSteps);
				const float t1 = static_cast<float>(ring + 1) / static_cast<float>(kSoftSteps);
				const float r0 = holeRadius + softPx * t0;
				const float r1 = holeRadius + softPx * t1;
				const float ringAlpha = fullAlpha * (t1 * t1);
				const ImU32 ringColor = ToImColor(iris.color, ringAlpha / std::max(0.0001f, fullAlpha));

				for (int i = 0; i < seg; ++i)
				{
					const float a0 = full * static_cast<float>(i) / static_cast<float>(seg);
					const float a1 = full * static_cast<float>(i + 1) / static_cast<float>(seg);
					const float c0 = std::cos(a0);
					const float s0 = std::sin(a0);
					const float c1 = std::cos(a1);
					const float s1 = std::sin(a1);

					const ImVec2 p0(cx + c0 * r0, cy + s0 * r0);
					const ImVec2 p1(cx + c1 * r0, cy + s1 * r0);
					const ImVec2 p2(cx + c1 * r1, cy + s1 * r1);
					const ImVec2 p3(cx + c0 * r1, cy + s0 * r1);
					rect.drawList->AddQuadFilled(p0, p1, p2, p3, ringColor);
				}
			}
		}

		rect.drawList->PopClipRect();
	}
}

namespace ECS
{
	SystemPhaseMask sys_IrisDirection::GetPhaseMask() const
	{
		return PhaseBit(SystemPhase::Update) | PhaseBit(SystemPhase::ExportToEditor);
	}

	void sys_IrisDirection::Update(World& world, float dt)
	{
		if (world.IsInitializationPass()) return;
		if (dt < 0.0f) dt = 0.0f;

		world.View<cmp_IrisDirection>([&](Entity entity, cmp_IrisDirection& iris)
			{
				if (!iris.enabled) return;

				if (iris.playOnSceneStart && !iris.runtimeSceneStartPlayed)
				{
					iris.runtimeSceneStartPlayed = true;
					const auto dir = static_cast<cmp_IrisDirection::Direction>(std::clamp(iris.playOnSceneStartDirection, 0, 1));
					iris.RequestPlay(dir, iris.duration, true);
					if (dir == cmp_IrisDirection::Direction::IrisIn)
					{
						NODEGRAPH_SIGNAL(world, entity, kIrisInBegin);
					}
					else
					{
						NODEGRAPH_SIGNAL(world, entity, kIrisOutBegin);
					}
				}

				if (!iris.playing) return;

				const float duration = std::max(0.0f, iris.duration);
				if (duration <= 0.0001f)
				{
					iris.timer = duration;
				}
				else
				{
					iris.timer += dt;
				}

				const float t = duration <= 0.0001f ? 1.0f : Clamp01(iris.timer / duration);
				const float eased = SmoothStep01(t);
				const auto dir = static_cast<cmp_IrisDirection::Direction>(std::clamp(iris.direction, 0, 1));

				if (dir == cmp_IrisDirection::Direction::IrisIn)
				{
					iris.progress = eased;
				}
				else
				{
					iris.progress = 1.0f - eased;
				}

				if (t >= 1.0f)
				{
					iris.playing = false;
					if (dir == cmp_IrisDirection::Direction::IrisIn)
					{
						iris.progress = 1.0f;
						if (iris.hideWhenFullyOpen) iris.visible = false;
						iris.runtimeStatus = "Iris In完了";
						NODEGRAPH_SIGNAL(world, entity, kIrisInFinished);
					}
					else
					{
						iris.progress = 0.0f;
						iris.visible = iris.keepBlackAfterIrisOut;
						iris.runtimeStatus = "Iris Out完了";
						NODEGRAPH_SIGNAL(world, entity, kIrisOutFinished);
					}
				}
			});
	}

	void sys_IrisDirection::ExportToEditor(World& world)
	{
		// GameScreenのImage描画後に重ねる。Sprite2DではなくImGuiオーバーレイにすることで、
		// 専用テクスチャやシェーダーを増やさずHotReload側だけで完結させる。
		world.View<cmp_IrisDirection>([&](Entity, cmp_IrisDirection& iris)
			{
				DrawIrisOverlay(iris);
			});
	}
}

namespace HRGen_sys_IrisDirection
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_IrisDirection);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_IrisDirection>();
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

	static ECS::cmp_IrisDirection* ResolveIris(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.world || !context.entity.IsValid() || !context.world->IsAlive(context.entity)) return nullptr;
		return context.world->Get<ECS::cmp_IrisDirection>(context.entity);
	}

	static float ResolveDuration(Debug::NodeGraph::FunctionContext& context, ECS::cmp_IrisDirection& iris)
	{
		if (!context.node) return iris.duration;
		return (context.node->waitSeconds > 0.0f) ? context.node->waitSeconds : iris.duration;
	}

	static void ConfigureIrisIn(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Iris In";
		node.waitSeconds = 0.0f;
		node.motionOutputTiming = 2; // 0=immediate, 2=finished. 既存フィールドを使いABIを増やさない。
	}

	static void ConfigureIrisOut(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Iris Out";
		node.waitSeconds = 0.0f;
		node.motionOutputTiming = 2;
	}

	static void ConfigureIrisStop(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Iris Stop";
		node.waitSeconds = 0.0f;
		node.motionOutputTiming = 0;
	}

	static void ConfigureIrisOpened(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Iris Set Opened";
		node.waitSeconds = 0.0f;
		node.motionOutputTiming = 0;
	}

	static void ConfigureIrisClosed(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Iris Set Closed";
		node.waitSeconds = 0.0f;
		node.motionOutputTiming = 0;
	}

	static void DrawIrisPlayInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		ImGui::TextWrapped("同じEntityにある cmp_IrisDirection を再生します。StartSequence用Entityに cmp_NodeGraph と cmp_IrisDirection を一緒に付けて使ってください。");
		ImGui::DragFloat("Duration Override 0=Component設定", &context.node->waitSeconds, 0.01f, 0.0f, 30.0f, "%.2f 秒");
		const char* timings[] = { "Immediate（すぐOUT）", "Begin（互換/すぐOUT）", "Finished（完了後OUT）" };
		context.node->motionOutputTiming = std::clamp(context.node->motionOutputTiming, 0, 2);
		ImGui::Combo("OUTのタイミング###OUT Timing", &context.node->motionOutputTiming, timings, IM_ARRAYSIZE(timings));
		if (context.node->runtimeWaitActive)
		{
			ImGui::Text("実行時 wait: %.2f", context.node->runtimeWaitRemaining);
		}
	}

	static void DrawIrisSimpleInspector(Debug::NodeGraph::FunctionContext& context)
	{
		(void)context;
		ImGui::TextWrapped("同じEntityの cmp_IrisDirection に対して即時命令します。");
	}

	static void ExecuteIrisIn(Debug::NodeGraph::FunctionContext& context)
	{
		auto* iris = ResolveIris(context);
		if (!iris)
		{
			Debug::Logger::Instance().Info("NodeGraph", "Iris In failed: cmp_IrisDirection is missing on this Entity.");
			context.continueExecution = false;
			return;
		}

		const float seconds = ResolveDuration(context, *iris);
		iris->RequestIrisIn(seconds, true);
		if (context.world) NODEGRAPH_SIGNAL(*context.world, context.entity, kIrisInBegin);

		if (context.node && context.node->motionOutputTiming == 2)
		{
			context.node->runtimeWaitActive = true;
			context.node->runtimeWaitRemaining = std::max(0.0f, seconds);
			context.continueExecution = false;
		}
	}

	static void ExecuteIrisOut(Debug::NodeGraph::FunctionContext& context)
	{
		auto* iris = ResolveIris(context);
		if (!iris)
		{
			Debug::Logger::Instance().Info("NodeGraph", "Iris Out failed: cmp_IrisDirection is missing on this Entity.");
			context.continueExecution = false;
			return;
		}

		const float seconds = ResolveDuration(context, *iris);
		iris->RequestIrisOut(seconds, true);
		if (context.world) NODEGRAPH_SIGNAL(*context.world, context.entity, kIrisOutBegin);

		if (context.node && context.node->motionOutputTiming == 2)
		{
			context.node->runtimeWaitActive = true;
			context.node->runtimeWaitRemaining = std::max(0.0f, seconds);
			context.continueExecution = false;
		}
	}

	static void ExecuteIrisStop(Debug::NodeGraph::FunctionContext& context)
	{
		if (auto* iris = ResolveIris(context))
		{
			iris->Stop(false);
		}
	}

	static void ExecuteIrisOpened(Debug::NodeGraph::FunctionContext& context)
	{
		if (auto* iris = ResolveIris(context))
		{
			iris->SetOpened();
		}
	}

	static void ExecuteIrisClosed(Debug::NodeGraph::FunctionContext& context)
	{
		if (auto* iris = ResolveIris(context))
		{
			iris->SetClosed();
		}
	}

	static void RegisterNodeFunctions(uint64_t ownerId, HotReload::HostContext& host)
	{
		constexpr std::string_view requiredComponent = "cmp_IrisDirection";
		auto& registry = Debug::NodeGraph::NodeGraphFunctionRegistry::Instance();

		registry.RegisterRaw(
			"Direction.IrisIn.Play",
			"Iris In",
			"Direction / Iris",
			"黒画面から円形に開いてゲーム画面を表示します。",
			0,
			ownerId,
			&ConfigureIrisIn,
			&DrawIrisPlayInspector,
			&ExecuteIrisIn,
			nullptr,
			requiredComponent);

		registry.RegisterRaw(
			"Direction.IrisOut.Play",
			"Iris Out",
			"Direction / Iris",
			"ゲーム画面から円形に閉じて黒くします。",
			10,
			ownerId,
			&ConfigureIrisOut,
			&DrawIrisPlayInspector,
			&ExecuteIrisOut,
			nullptr,
			requiredComponent);

		registry.RegisterRaw(
			"Direction.Iris.Stop",
			"Iris Stop + Hide",
			"Direction / Iris",
			"アイリス演出を停止して非表示にします。",
			20,
			ownerId,
			&ConfigureIrisStop,
			&DrawIrisSimpleInspector,
			&ExecuteIrisStop,
			nullptr,
			requiredComponent);

		registry.RegisterRaw(
			"Direction.Iris.SetOpened",
			"Iris Set Opened",
			"Direction / Iris",
			"アイリスを完全に開いた状態にします。",
			30,
			ownerId,
			&ConfigureIrisOpened,
			&DrawIrisSimpleInspector,
			&ExecuteIrisOpened,
			nullptr,
			requiredComponent);

		registry.RegisterRaw(
			"Direction.Iris.SetClosed",
			"Iris Set Closed",
			"Direction / Iris",
			"アイリスを完全に閉じた黒画面にします。",
			40,
			ownerId,
			&ConfigureIrisClosed,
			&DrawIrisSimpleInspector,
			&ExecuteIrisClosed,
			nullptr,
			requiredComponent);

		if (host.Log) host.Log("Registered Direction / Iris NodeGraph functions.");
	}
}

void Register_sys_IrisDirection(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_IrisDirection, 30020, &HRGen_sys_IrisDirection::InstallFeature);
	}


	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_IrisDirection, &HRGen_sys_IrisDirection::Cmd_Rebuild);

	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	HRGen_sys_IrisDirection::RegisterNodeFunctions(ownerId, host);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_IrisDirection::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_IrisDirection::kTypeKey);
		host.Log(message.c_str());
	}
}
