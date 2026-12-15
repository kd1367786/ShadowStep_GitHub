#include "Pch.h"
#include "Scr/Common/Physics/cmp_CollisionNode2D.h"
#include <imgui_stdlib.h>

#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Core/Logger.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"

// ---- ヘッダーから移動したInspector補助処理 ----

void ECS::cmp_CollisionNode2D::DrawShapeEditor(CollisionCue2D& cue, bool& changed)
{
	ImGui::SeparatorText("形状");
	const char* planeNames[] = { "XY（Sprite2D向け）", "XZ（床上の2D判定向け）" };
	int planeIndex = static_cast<int>(cue.plane);
	if (ImGui::Combo("判定平面", &planeIndex, planeNames, IM_ARRAYSIZE(planeNames)))
	{
		cue.plane = static_cast<CollisionNode2DPlane>(std::clamp(planeIndex, 0, 1));
		changed = true;
	}

	const char* shapeNames[] = { "ポイント", "四角", "円" };
	int shapeIndex = static_cast<int>(cue.shape.type);
	if (ImGui::Combo("形", &shapeIndex, shapeNames, IM_ARRAYSIZE(shapeNames)))
	{
		cue.shape.type = static_cast<CollisionNode2DShapeType>(std::clamp(shapeIndex, 0, 2));
		changed = true;
	}

	ImGui::SeparatorText("Transform追従");
	ImGui::TextWrapped("位置と回転には追従します。Scaleまで使うと、Transform Scaleの値によってローカル位置/サイズの変更量も変わります。");
	changed |= ImGui::Checkbox("Transform Scaleでローカル位置も拡縮", &cue.scaleLocalOffsetByTransform);
	changed |= ImGui::Checkbox("Transform Scaleでサイズも拡縮", &cue.scaleShapeSizeByTransform);
	if (ImGui::SmallButton("変更量を固定する"))
	{
		cue.scaleLocalOffsetByTransform = false;
		cue.scaleShapeSizeByTransform = false;
		changed = true;
	}
	ImGui::SameLine();
	if (ImGui::SmallButton("旧動作に戻す"))
	{
		cue.scaleLocalOffsetByTransform = true;
		cue.scaleShapeSizeByTransform = true;
		changed = true;
	}

	ImGui::SeparatorText("ローカル形状");
	changed |= ImGui::DragFloat2("ローカル位置", &cue.shape.localOffset.x, 0.01f);
	if (cue.shape.type == CollisionNode2DShapeType::Rect)
	{
		changed |= ImGui::DragFloat2("半サイズ", &cue.shape.halfSize.x, 0.01f, 0.001f, 100000.0f);
		ImGui::Text("全サイズ: %.3f / %.3f", cue.shape.halfSize.x * 2.0f, cue.shape.halfSize.y * 2.0f);
	}
	else if (cue.shape.type == CollisionNode2DShapeType::Circle)
	{
		changed |= ImGui::DragFloat("半径", &cue.shape.radius, 0.01f, 0.001f, 100000.0f);
	}
	else
	{
		ImGui::TextDisabled("ポイントは位置だけを持ちます。");
	}

	if (ImGui::SmallButton("UI四角 160x64")) { cue.shape = CollisionNode2DShapeDesc::MakeRect(80.0f, 32.0f); cue.plane = CollisionNode2DPlane::XY; changed = true; }
	ImGui::SameLine();
	if (ImGui::SmallButton("標準四角")) { cue.shape = CollisionNode2DShapeDesc::MakeRect(0.5f, 0.5f); changed = true; }
	ImGui::SameLine();
	if (ImGui::SmallButton("円")) { cue.shape = CollisionNode2DShapeDesc::MakeCircle(0.5f); changed = true; }
}

void ECS::cmp_CollisionNode2D::DrawFilterEditor(CollisionCue2D& cue, bool& changed)
{
	const char* groupNames[] = { "既定", "静的", "トリガー", "レイ" };
	Physics::CollisionGroup groups[] = {
		Physics::CollisionGroup::Default,
		Physics::CollisionGroup::Static,
		Physics::CollisionGroup::Trigger,
		Physics::CollisionGroup::Ray,
	};

	int groupIdx = 2;
	for (int i = 0; i < 4; ++i)
	{
		if (cue.group == groups[i]) { groupIdx = i; break; }
	}
	if (ImGui::Combo("自分のGroup", &groupIdx, groupNames, 4))
	{
		cue.group = groups[groupIdx];
		changed = true;
	}

	ImGui::TextUnformatted("衝突するGroup");
	if (ImGui::SmallButton("全部##CollisionNode2DMask")) { cue.mask = Physics::CollisionGroup::All; changed = true; }
	ImGui::SameLine();
	if (ImGui::SmallButton("なし##CollisionNode2DMask")) { cue.mask = static_cast<Physics::CollisionGroup>(0); changed = true; }

	auto maskHas = [&](Physics::CollisionGroup g) { return (static_cast<uint16_t>(cue.mask) & static_cast<uint16_t>(g)) != 0; };
	auto maskSet = [&](Physics::CollisionGroup g, bool on)
	{
		uint16_t m = static_cast<uint16_t>(cue.mask);
		const uint16_t bit = static_cast<uint16_t>(g);
		m = on ? (m | bit) : (m & ~bit);
		cue.mask = static_cast<Physics::CollisionGroup>(m);
	};
	for (int i = 0; i < 4; ++i)
	{
		bool on = maskHas(groups[i]);
		if (ImGui::Checkbox(groupNames[i], &on)) { maskSet(groups[i], on); changed = true; }
	}

	ImGui::Text("自分のTypeMask: 0x%08X", static_cast<unsigned>(cue.typeMask));
	ImGui::Text("対象TypeMask: 0x%08X", static_cast<unsigned>(cue.targetTypeMask));
	if (ImGui::SmallButton("自分=Event")) { cue.typeMask = static_cast<uint32_t>(Physics::CollisionType::Event); changed = true; }
	ImGui::SameLine();
	if (ImGui::SmallButton("対象=全部")) { cue.targetTypeMask = static_cast<uint32_t>(Physics::CollisionType::All); changed = true; }
}



// ---- エディタ表示・保存/読込 ----

void ECS::cmp_CollisionNode2D::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["cues"] = Json::array();
	for (const auto& cue : cues)
	{
		Json c = Json::object();
		c["name"] = cue.name;
		c["enabled"] = cue.enabled;
		c["startActive"] = cue.startActive;
		c["emitPointerSignals"] = cue.emitPointerSignals;
		c["emitOverlapSignals"] = cue.emitOverlapSignals;
		c["emitNamedSignals"] = cue.emitNamedSignals;
		c["debugDraw"] = cue.debugDraw;
		c["plane"] = static_cast<int>(cue.plane);
		c["shape"] = {
			{ "type", static_cast<int>(cue.shape.type) },
			{ "localOffset", Json::array({ cue.shape.localOffset.x, cue.shape.localOffset.y }) },
			{ "halfSize", Json::array({ cue.shape.halfSize.x, cue.shape.halfSize.y }) },
			{ "radius", cue.shape.radius }
		};
		c["scaleLocalOffsetByTransform"] = cue.scaleLocalOffsetByTransform;
		c["scaleShapeSizeByTransform"] = cue.scaleShapeSizeByTransform;
		c["group"] = static_cast<uint16_t>(cue.group);
		c["mask"] = static_cast<uint16_t>(cue.mask);
		c["typeMask"] = cue.typeMask;
		c["targetTypeMask"] = cue.targetTypeMask;
		c["version"] = cue.version;
		json["cues"].push_back(std::move(c));
	}
}

void ECS::cmp_CollisionNode2D::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	cues.clear();

	if (json.contains("cues") && json["cues"].is_array())
	{
		for (const auto& c : json["cues"])
		{
			if (!c.is_object()) continue;
			CollisionCue2D cue;
			LoadCue(c, cue);
			cues.push_back(std::move(cue));
		}
	}
	else
	{
		// 旧データ互換: 以前の単一cueName/shape形式を、1つのCollision2D Cueへ変換する。
		CollisionCue2D cue;
		LoadCue(json, cue);
		cues.push_back(std::move(cue));
	}

	if (cues.empty()) AddCue("SceneButton");
	for (auto& cue : cues)
	{
		SanitizeCue(cue);
		cue.active = cue.startActive;
		cue.ClearRuntime(false);
	}
	runtimeStatus = enabled ? "CollisionNode2D待機中" : "CollisionNode2D無効";
}

void ECS::cmp_CollisionNode2D::ExposeToEditor()
{
	bool changedComponent = false;
	changedComponent |= ImGui::Checkbox("有効", &enabled);
	ImGui::TextWrapped("NodeGraph専用の2D判定です。通常の2D接触用cmp_Collider2Dとは別物です。ポインタが範囲に入った/出た状態はCollision2D Cueで管理します。右クリックなどの入力はMouseノードで独立して扱い、必要な時だけ登録関数 > Collision2D > If Mouse In Collision2D をGateとして挟みます。");

	if (ImGui::Button("+ Collision2D Cue追加"))
	{
		AddCue("SceneButton");
	}
	ImGui::SameLine();
	if (ImGui::Button("+ UIボタン 160x64"))
	{
		auto& cue = AddCue("SceneButton");
		cue.plane = CollisionNode2DPlane::XY;
		cue.shape = CollisionNode2DShapeDesc::MakeRect(80.0f, 32.0f);
		cue.startActive = true;
		cue.active = true;
	}

	for (size_t i = 0; i < cues.size();)
	{
		CollisionCue2D& cue = cues[i];
		ImGui::PushID(static_cast<int>(i));
		bool remove = false;
		bool cueChanged = false;
		const std::string header = cue.name.empty() ? ("Collision2D Cue " + std::to_string(i)) : cue.name;
		if (ImGui::TreeNodeEx(header.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
		{
			cueChanged |= ImGui::Checkbox("有効", &cue.enabled);
			cueChanged |= ImGui::Checkbox("シーン開始時に有効", &cue.startActive);
			if (ImGui::InputText("Cue名", &cue.name)) cueChanged = true;

			cueChanged |= ImGui::Checkbox("Pointer Enter/Hover/Exit信号を出す", &cue.emitPointerSignals);
			cueChanged |= ImGui::Checkbox("2D接触信号を出す", &cue.emitOverlapSignals);
			cueChanged |= ImGui::Checkbox("Cue名つき信号も出す", &cue.emitNamedSignals);
			cueChanged |= ImGui::Checkbox("デバッグ表示用", &cue.debugDraw);

			DrawShapeEditor(cue, cueChanged);

			if (ImGui::TreeNode("衝突フィルター###Collision Filter"))
			{
				DrawFilterEditor(cue, cueChanged);
				ImGui::TreePop();
			}

			if (ImGui::SmallButton("Startテスト")) cue.requestStart = true;
			ImGui::SameLine();
			if (ImGui::SmallButton("Stopテスト")) cue.requestStop = true;
			ImGui::SameLine();
			if (ImGui::SmallButton("このCueを削除")) remove = true;

			ImGui::Text("有効: %s / ホバー: %s / Overlap: %d",
				cue.active ? "true" : "false",
				cue.runtimePointerHover ? "true" : "false",
				cue.runtimeOverlapCount);
			ImGui::TextWrapped("%s", cue.runtimeStatus.c_str());
			ImGui::Text("バージョン: %u", cue.version);

			ImGui::TreePop();
		}
		ImGui::PopID();

		if (remove)
		{
			cues.erase(cues.begin() + static_cast<std::ptrdiff_t>(i));
			continue;
		}

		if (cueChanged)
		{
			SanitizeCue(cue);
			++cue.version;
		}
		++i;
	}

	if (cues.empty())
	{
		ImGui::TextDisabled("Collision2D Cueがありません。+ UIボタン 160x64 か + Collision2D Cue追加で作成してください。");
	}

	ImGui::SeparatorText("実行時の状態");
	runtimeStatus = enabled ? ("Collision2D Cue数: " + std::to_string(cues.size())) : "CollisionNode2D無効";
	ImGui::TextWrapped("%s", runtimeStatus.c_str());

	if (changedComponent)
	{
		if (!enabled)
		{
			for (auto& cue : cues) cue.ClearRuntime(false);
		}
	}
}

namespace HRGen_cmp_CollisionNode2D
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_CollisionNode2D);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 407;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Physics;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_CollisionNode2D>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e))
		{
			w.Emplace<ECS::TransformComponent>(e);
		}
		if (!w.Has<ECS::cmp_CollisionNode2D>(e))
		{
			auto* c = w.Emplace<ECS::cmp_CollisionNode2D>(e);
			if (c && c->cues.empty())
			{
				auto& cue = c->AddCue("SceneButton");
				cue.shape = ECS::CollisionNode2DShapeDesc::MakeRect(0.5f, 0.5f);
				cue.active = cue.startActive;
			}
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<ECS::cmp_CollisionNode2D>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_CollisionNode2D>(e))
		{
			c->ExposeToEditor();
		}
	}

	static bool SaveMain(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_CollisionNode2D>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_CollisionNode2D>(e);
		if (!c) c = w.Emplace<ECS::cmp_CollisionNode2D>(e);
		if (c) c->LoadData(in);
	}
}

namespace HRGen_cmp_CollisionNode2DGraph
{
	static ECS::cmp_CollisionNode2D* FindNode(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.world || !context.entity.IsValid()) return nullptr;
		return context.world->Get<ECS::cmp_CollisionNode2D>(context.entity);
	}

	static ECS::cmp_CollisionNode2D::CollisionCue2D* ResolveCue(ECS::cmp_CollisionNode2D& node2d, const Debug::NodeGraph::NodeGraphNode& graphNode)
	{
		if (!graphNode.collisionCueName.empty()) return node2d.FindCue(graphNode.collisionCueName);
		return node2d.FirstCue();
	}

	static const ECS::cmp_CollisionNode2D::CollisionCue2D* ResolveCue(const ECS::cmp_CollisionNode2D& node2d, const Debug::NodeGraph::NodeGraphNode& graphNode)
	{
		if (!graphNode.collisionCueName.empty()) return node2d.FindCue(graphNode.collisionCueName);
		return node2d.FirstCue();
	}

	static std::string ResolveCueName(ECS::cmp_CollisionNode2D& node2d, const Debug::NodeGraph::NodeGraphNode& graphNode)
	{
		if (!graphNode.collisionCueName.empty()) return graphNode.collisionCueName;
		const auto* cue = node2d.FirstCue();
		return cue ? cue->name : std::string();
	}

	static void ConfigureStartCue(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Start Collision2D Cue";
		node.collisionCueName.clear();
		node.cooldownSeconds = 0.0f;
	}

	static void ConfigureStopCue(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Stop Collision2D Cue";
		node.collisionCueName.clear();
		node.cooldownSeconds = 0.0f;
	}

	static void ConfigureRequireHover(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "If Mouse In Collision2D";
		node.collisionCueName.clear();
		node.cooldownSeconds = 0.0f;
	}

	static void ConfigureRequireOverlap(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "If Collision2D Cue Overlap";
		node.collisionCueName.clear();
		node.cooldownSeconds = 0.0f;
	}

	static bool DrawCueCombo(ECS::cmp_CollisionNode2D& node2d, Debug::NodeGraph::NodeGraphNode& node)
	{
		const std::string preview = node.collisionCueName.empty() ? std::string("未設定") : node.collisionCueName;
		bool changed = false;

		if (node2d.cues.empty())
		{
			ImGui::TextDisabled("cmp_CollisionNode2DにCollision2D Cueがありません。");
			return false;
		}

		if (ImGui::BeginCombo("Cue選択", preview.c_str()))
		{
			for (const auto& cue : node2d.cues)
			{
				if (cue.name.empty()) continue;
				const bool selected = (node.collisionCueName == cue.name);
				std::string label = cue.name;
				if (!cue.enabled) label += "  [無効]";
				if (!cue.active) label += "  [停止中]";
				if (ImGui::Selectable(label.c_str(), selected))
				{
					node.collisionCueName = cue.name;
					changed = true;
				}
				if (selected) ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}

		return changed;
	}

	static void DrawSelectedCueSummary(ECS::cmp_CollisionNode2D& node2d, Debug::NodeGraph::NodeGraphNode& node)
	{
		ECS::cmp_CollisionNode2D::CollisionCue2D* cue = ResolveCue(node2d, node);
		if (!cue)
		{
			ImGui::TextDisabled("Cueが未選択です。");
			if (!node.collisionCueName.empty())
			{
				ImGui::TextWrapped("選択中のCueはcmp_CollisionNode2Dに存在しません。");
				if (ImGui::Button("このCueをcmp_CollisionNode2Dに作成"))
				{
					node2d.EnsureCue(node.collisionCueName);
				}
			}
			return;
		}

		ImGui::SeparatorText("選択Collision2D Cue");
		ImGui::Text("キュー: %s", cue->name.c_str());
		ImGui::Text("有効: %s / 有効: %s / ホバー: %s / Overlap: %d",
			cue->enabled ? "On" : "Off",
			cue->active ? "On" : "Off",
			cue->runtimePointerHover ? "true" : "false",
			cue->runtimeOverlapCount);
		ImGui::Text("形状 type: %d / TargetType: 0x%08X",
			static_cast<int>(cue->shape.type),
			static_cast<unsigned>(cue->targetTypeMask));
		ImGui::TextWrapped("%s", cue->runtimeStatus.c_str());

		if (ImGui::SmallButton("このCueをテスト開始")) cue->requestStart = true;
		ImGui::SameLine();
		if (ImGui::SmallButton("このCueを停止")) cue->requestStop = true;
	}

	static void DrawCueInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& graphNode = *context.node;

		ImGui::TextWrapped("同じECSオブジェクトのcmp_CollisionNode2DにあるCollision2D Cueを参照します。Mouse入力とは独立しており、このノードは『現在ポインタがこの2D範囲内か』などの条件だけを判定します。");

		if (!context.world || !context.entity.IsValid())
		{
			ImGui::InputText("Cue名", &graphNode.collisionCueName);
			ImGui::DragFloat("ノード側クールダウン", &graphNode.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
			return;
		}

		ECS::cmp_CollisionNode2D* node2d = FindNode(context);
		if (!node2d)
		{
			ImGui::TextWrapped("このECSオブジェクトにはcmp_CollisionNode2Dがありません。");
			ImGui::TextUnformatted("ECS Object Tree側でcmp_CollisionNode2Dを追加してから、NodeGraphの「登録関数 > Collision2D」から作成してください。");
			return;
		}

		if (node2d->cues.empty())
		{
			ImGui::TextDisabled("cmp_CollisionNode2DにCollision2D Cueがありません。");
			if (ImGui::Button("+ SceneButtonを作成"))
			{
				auto& cue = node2d->AddCue("SceneButton");
				graphNode.collisionCueName = cue.name;
				graphNode.title = "If Mouse In " + graphNode.collisionCueName;
			}
		}

		const bool changedByCombo = DrawCueCombo(*node2d, graphNode);
		ImGui::InputText("Cue名", &graphNode.collisionCueName);
		if (changedByCombo)
		{
			if (graphNode.functionKey == "Collision2D.StopCue" || graphNode.functionKey == "Collision2D.StopNode") graphNode.title = "Stop " + graphNode.collisionCueName;
			else if (graphNode.functionKey == "Collision2D.RequireCueOverlap" || graphNode.functionKey == "Collision2D.RequireOverlap") graphNode.title = "If " + graphNode.collisionCueName + " Overlap";
			else if (graphNode.functionKey == "Collision2D.RequireCueHover" || graphNode.functionKey == "Collision2D.RequireHover") graphNode.title = "If Mouse In " + graphNode.collisionCueName;
			else graphNode.title = "Start " + graphNode.collisionCueName;
		}

		ImGui::DragFloat("ノード側クールダウン", &graphNode.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");

		if (!graphNode.collisionCueName.empty() && !node2d->FindCue(graphNode.collisionCueName))
		{
			if (ImGui::Button("入力したCue名で新規作成"))
			{
				node2d->EnsureCue(graphNode.collisionCueName);
			}
		}

		DrawSelectedCueSummary(*node2d, graphNode);
	}

	static void ExecuteStartCue(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto* node2d = FindNode(context);
		if (!node2d)
		{
			Debug::Logger::Instance().Info("NodeGraph", "Start Collision2D Cue failed: cmp_CollisionNode2D is missing.");
			return;
		}
		const std::string cueName = ResolveCueName(*node2d, *context.node);
		if (cueName.empty())
		{
			Debug::Logger::Instance().Info("NodeGraph", "Start Collision2D Cue failed: Cue is not selected.");
			return;
		}
		node2d->RequestStart(cueName);
	}

	static void ExecuteStopCue(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto* node2d = FindNode(context);
		if (!node2d)
		{
			Debug::Logger::Instance().Info("NodeGraph", "Stop Collision2D Cue failed: cmp_CollisionNode2D is missing.");
			return;
		}
		const std::string cueName = ResolveCueName(*node2d, *context.node);
		if (cueName.empty())
		{
			Debug::Logger::Instance().Info("NodeGraph", "Stop Collision2D Cue failed: Cue is not selected.");
			return;
		}
		node2d->RequestStop(cueName);
	}

	static bool IsUsable(const ECS::cmp_CollisionNode2D* node2d, const ECS::cmp_CollisionNode2D::CollisionCue2D* cue)
	{
		return node2d && node2d->enabled && cue && cue->enabled && cue->active;
	}

	static void ExecuteRequireHover(Debug::NodeGraph::FunctionContext& context)
	{
		const auto* node2d = FindNode(context);
		const auto* cue = (node2d && context.node) ? ResolveCue(*node2d, *context.node) : nullptr;
		context.continueExecution = IsUsable(node2d, cue) && cue->runtimePointerHover;
	}

	static void ExecuteRequireOverlap(Debug::NodeGraph::FunctionContext& context)
	{
		const auto* node2d = FindNode(context);
		const auto* cue = (node2d && context.node) ? ResolveCue(*node2d, *context.node) : nullptr;
		context.continueExecution = IsUsable(node2d, cue) && cue->runtimeOverlapping;
	}

	static void RegisterNodeGraphFunctions(uint64_t ownerId, HotReload::HostContext& host)
	{
		auto& registry = Debug::NodeGraph::NodeGraphFunctionRegistry::Instance();

		registry.RegisterRaw(
			"Collision2D.StartCue",
			"Start Collision2D Cue",
			"Collision2D",
			"cmp_CollisionNode2Dの指定Collision2D Cueを有効化します。",
			10,
			ownerId,
			&ConfigureStartCue,
			&DrawCueInspector,
			&ExecuteStartCue,
			nullptr,
			HRGen_cmp_CollisionNode2D::kTypeKey);

		registry.RegisterRaw(
			"Collision2D.StopCue",
			"Stop Collision2D Cue",
			"Collision2D",
			"cmp_CollisionNode2Dの指定Collision2D Cueを停止します。",
			20,
			ownerId,
			&ConfigureStopCue,
			&DrawCueInspector,
			&ExecuteStopCue,
			nullptr,
			HRGen_cmp_CollisionNode2D::kTypeKey);

		registry.RegisterRaw(
			"Collision2D.RequireCueHover",
			"If Mouse In Collision2D",
			"Collision2D",
			"指定Collision2D Cueにマウスが重なっている時だけOUTへ進みます。Mouse.Right.Pressedなどの入力ノードと組み合わせるためのGateノードです。",
			30,
			ownerId,
			&ConfigureRequireHover,
			&DrawCueInspector,
			&ExecuteRequireHover,
			nullptr,
			HRGen_cmp_CollisionNode2D::kTypeKey);

		registry.RegisterRaw(
			"Collision2D.RequireCueOverlap",
			"If Collision2D Cue Overlap",
			"Collision2D",
			"指定Collision2D Cueが通常のcmp_Collider2Dに重なっている時だけOUTへ進みます。",
			40,
			ownerId,
			&ConfigureRequireOverlap,
			&DrawCueInspector,
			&ExecuteRequireOverlap,
			nullptr,
			HRGen_cmp_CollisionNode2D::kTypeKey);

		// 旧ノード互換。保存済みSceneのCollision2D.StartNode/RequireHoverも、先頭Cueまたは選択Cueとして動かす。
		registry.RegisterRaw(
			"Collision2D.StartNode",
			"Start CollisionNode2D (Legacy)",
			"Collision2D/Legacy",
			"旧形式互換。先頭または選択中のCollision2D Cueを有効化します。新規作成ではStart Collision2D Cueを使ってください。",
			100,
			ownerId,
			&ConfigureStartCue,
			&DrawCueInspector,
			&ExecuteStartCue,
			nullptr,
			HRGen_cmp_CollisionNode2D::kTypeKey);

		registry.RegisterRaw(
			"Collision2D.StopNode",
			"Stop CollisionNode2D (Legacy)",
			"Collision2D/Legacy",
			"旧形式互換。先頭または選択中のCollision2D Cueを停止します。",
			110,
			ownerId,
			&ConfigureStopCue,
			&DrawCueInspector,
			&ExecuteStopCue,
			nullptr,
			HRGen_cmp_CollisionNode2D::kTypeKey);

		registry.RegisterRaw(
			"Collision2D.RequireHover",
			"If CollisionNode2D Hover (Legacy)",
			"Collision2D/Legacy",
			"旧形式互換。先頭または選択中のCollision2D CueがHover中の時だけOUTへ進みます。",
			120,
			ownerId,
			&ConfigureRequireHover,
			&DrawCueInspector,
			&ExecuteRequireHover,
			nullptr,
			HRGen_cmp_CollisionNode2D::kTypeKey);

		registry.RegisterRaw(
			"Collision2D.RequireOverlap",
			"If CollisionNode2D Overlap (Legacy)",
			"Collision2D/Legacy",
			"旧形式互換。先頭または選択中のCollision2D CueがOverlap中の時だけOUTへ進みます。",
			130,
			ownerId,
			&ConfigureRequireOverlap,
			&DrawCueInspector,
			&ExecuteRequireOverlap,
			nullptr,
			HRGen_cmp_CollisionNode2D::kTypeKey);

		if (host.Log)
		{
			host.Log("Registered cmp_CollisionNode2D NodeGraph collision cue nodes.");
		}
	}
}

void Register_cmp_CollisionNode2D(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_CollisionNode2D,
		HRGen_cmp_CollisionNode2D::kCategory,
		HRGen_cmp_CollisionNode2D::kOrder,
		&HRGen_cmp_CollisionNode2D::Has,
		&HRGen_cmp_CollisionNode2D::Add,
		&HRGen_cmp_CollisionNode2D::Remove,
		&HRGen_cmp_CollisionNode2D::Draw);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_CollisionNode2D::kTypeKey,
		HRGen_cmp_CollisionNode2D::kOrder,
		ownerId,
		&HRGen_cmp_CollisionNode2D::Has,
		&HRGen_cmp_CollisionNode2D::Add,
		&HRGen_cmp_CollisionNode2D::SaveMain,
		&HRGen_cmp_CollisionNode2D::Load);

	HRGen_cmp_CollisionNode2DGraph::RegisterNodeGraphFunctions(ownerId, host);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_CollisionNode2D::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_CollisionNode2D::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
