#include "Pch.h"
#include "Scr/Common/Particle/ParticleNodeFunctions.h"
#include <imgui_stdlib.h>

#include "Framework/Core/Logger.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Scr/Common/Particle/cmp_CpuParticleEmitter.h"
#include "Scr/Common/Particle/cmp_GpuParticleEmitter.h"

namespace
{
	using Debug::NodeGraph::FunctionContext;
	using Debug::NodeGraph::NodeGraphNode;

	constexpr const char* kPlayKey = "Particle.PlayCue";
	constexpr const char* kStopKey = "Particle.StopCue";
	constexpr const char* kBurstKey = "Particle.BurstCue";
	constexpr const char* kStopAllKey = "Particle.StopAll";

	// ノードの Cue 名は soundCueName、Burst の数は loopCount に入れる（Audio / Effect ノードと同じ欄の使い方）。
	const std::string& CueNameOf(const NodeGraphNode& node) { return node.soundCueName; }

	struct Emitters
	{
		ECS::cmp_CpuParticleEmitter* cpu = nullptr;
		ECS::cmp_GpuParticleEmitter* gpu = nullptr;
		bool Any() const { return cpu || gpu; }
	};

	Emitters FindEmitters(FunctionContext& context)
	{
		Emitters e{};
		if (!context.world || !context.entity.IsValid()) return e;
		e.cpu = context.world->Get<ECS::cmp_CpuParticleEmitter>(context.entity);
		e.gpu = context.world->Get<ECS::cmp_GpuParticleEmitter>(context.entity);
		return e;
	}

	// 同じ名前の Cue が CPU と GPU の両方にあれば、両方へ出す。
	template <class Fn>
	bool ForCue(Emitters& e, const std::string& name, Fn&& fn)
	{
		bool found = false;
		if (e.cpu && e.cpu->FindCue(name)) { fn(*e.cpu); found = true; }
		if (e.gpu && e.gpu->FindCue(name)) { fn(*e.gpu); found = true; }
		return found;
	}

	void Configure(NodeGraphNode& node, const char* title)
	{
		node.title = title;
		node.soundCueName.clear();
		node.cooldownSeconds = 0.0f;
	}

	void ConfigurePlay(NodeGraphNode& node) { Configure(node, "Play Particle Cue"); }
	void ConfigureStop(NodeGraphNode& node) { Configure(node, "Stop Particle Cue"); }
	void ConfigureBurst(NodeGraphNode& node)
	{
		Configure(node, "Burst Particle Cue");
		node.loopCount = 0; // 0 = Cue の「まとめて出す数」
	}
	void ConfigureStopAll(NodeGraphNode& node) { Configure(node, "Stop All Particle Cues"); }

	void DrawCueInspector(FunctionContext& context)
	{
		if (!context.node) return;
		NodeGraphNode& node = *context.node;
		ImGui::TextWrapped("同じECSオブジェクトの cmp_CpuParticleEmitter / cmp_GpuParticleEmitter にある Cue を名前で呼びます。粒の設定はコンポーネント側で管理します。");

		Emitters e = FindEmitters(context);
		if (context.world && context.entity.IsValid() && !e.Any())
		{
			ImGui::TextWrapped("このECSオブジェクトには cmp_CpuParticleEmitter / cmp_GpuParticleEmitter がありません。");
		}

		const std::string preview = node.soundCueName.empty() ? std::string("未設定") : node.soundCueName;
		if (e.Any() && ImGui::BeginCombo("Cue選択", preview.c_str()))
		{
			auto list = [&](ParticleEmitterComponentBase* emitter, const char* tag)
			{
				if (!emitter) return;
				for (const ParticleCue& cue : emitter->cues)
				{
					const std::string label = cue.name + "  [" + tag + "]";
					if (ImGui::Selectable(label.c_str(), node.soundCueName == cue.name))
					{
						node.soundCueName = cue.name;
						if (node.functionKey == kPlayKey) node.title = "Play " + cue.name;
						else if (node.functionKey == kStopKey) node.title = "Stop " + cue.name;
						else if (node.functionKey == kBurstKey) node.title = "Burst " + cue.name;
					}
				}
			};
			list(e.cpu, "CPU");
			list(e.gpu, "GPU");
			ImGui::EndCombo();
		}
		ImGui::InputText("Cue名", &node.soundCueName);
		if (node.functionKey == kBurstKey)
		{
			ImGui::DragInt("出す数（0 = Cueの「まとめて出す数」）", &node.loopCount, 1.0f, 0, 100000);
		}
		ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");

		if (e.Any() && !node.soundCueName.empty())
		{
			const bool exists = (e.cpu && e.cpu->FindCue(node.soundCueName)) || (e.gpu && e.gpu->FindCue(node.soundCueName));
			if (!exists) ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), "この名前の Cue がありません。");
		}
	}

	void DrawStopAllInspector(FunctionContext& context)
	{
		ImGui::TextWrapped("同じECSオブジェクトの cmp_CpuParticleEmitter / cmp_GpuParticleEmitter の Cue をすべて止めます。出ている粒は寿命まで残ります。");
		if (context.node) ImGui::DragFloat("ノード側クールダウン", &context.node->cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
	}

	bool Resolve(FunctionContext& context, const char* what, Emitters& out, std::string& name)
	{
		if (!context.node) return false;
		out = FindEmitters(context);
		if (!out.Any())
		{
			Debug::Logger::Instance().Info("NodeGraph", "%s failed: cmp_CpuParticleEmitter / cmp_GpuParticleEmitter is missing.", what);
			return false;
		}
		name = CueNameOf(*context.node);
		if (name.empty())
		{
			Debug::Logger::Instance().Info("NodeGraph", "%s failed: Cue is not selected.", what);
			return false;
		}
		return true;
	}

	void ExecutePlay(FunctionContext& context)
	{
		Emitters e{};
		std::string name;
		if (!Resolve(context, "Play Particle Cue", e, name)) return;
		if (!ForCue(e, name, [&](ParticleEmitterComponentBase& c) { c.PlayCue(name); }))
			Debug::Logger::Instance().Info("NodeGraph", "Play Particle Cue failed: Cue is missing: %s", name.c_str());
	}

	void ExecuteStop(FunctionContext& context)
	{
		Emitters e{};
		std::string name;
		if (!Resolve(context, "Stop Particle Cue", e, name)) return;
		ForCue(e, name, [&](ParticleEmitterComponentBase& c) { c.StopCue(name); });
	}

	void ExecuteBurst(FunctionContext& context)
	{
		Emitters e{};
		std::string name;
		if (!Resolve(context, "Burst Particle Cue", e, name)) return;
		const int count = context.node->loopCount;
		if (!ForCue(e, name, [&](ParticleEmitterComponentBase& c) { c.BurstCue(name, count); }))
			Debug::Logger::Instance().Info("NodeGraph", "Burst Particle Cue failed: Cue is missing: %s", name.c_str());
	}

	void ExecuteStopAll(FunctionContext& context)
	{
		Emitters e = FindEmitters(context);
		if (e.cpu) e.cpu->StopAllCues();
		if (e.gpu) e.gpu->StopAllCues();
	}
}

void ParticleNodeFunctions::Register(uint64_t ownerId, HotReload::HostContext& host)
{
	auto& registry = Debug::NodeGraph::NodeGraphFunctionRegistry::Instance();
	registry.RegisterRaw(kPlayKey, "Play Particle Cue", "Particle",
		"cmp_CpuParticleEmitter / cmp_GpuParticleEmitter の Cue を出し始めます。出し続ける Cue は StopCue まで出し続けます。",
		10, ownerId, &ConfigurePlay, &DrawCueInspector, &ExecutePlay, nullptr);
	registry.RegisterRaw(kStopKey, "Stop Particle Cue", "Particle",
		"Cue を止めます。出ている粒は寿命まで残ります。",
		20, ownerId, &ConfigureStop, &DrawCueInspector, &ExecuteStop, nullptr);
	registry.RegisterRaw(kBurstKey, "Burst Particle Cue", "Particle",
		"Cue をまとめて出します（ジャンプ・着地・取得の瞬間など）。",
		30, ownerId, &ConfigureBurst, &DrawCueInspector, &ExecuteBurst, nullptr);
	registry.RegisterRaw(kStopAllKey, "Stop All Particle Cues", "Particle",
		"このECSオブジェクトの Particle Cue をすべて止めます。",
		40, ownerId, &ConfigureStopAll, &DrawStopAllInspector, &ExecuteStopAll, nullptr);
	if (host.Log) host.Log("Registered Particle NodeGraph nodes (PlayCue / StopCue / BurstCue / StopAll).");
}
