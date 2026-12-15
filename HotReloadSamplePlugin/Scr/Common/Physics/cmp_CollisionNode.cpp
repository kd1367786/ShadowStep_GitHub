#include "Pch.h"
#include "Scr/Common/Physics/cmp_CollisionNode.h"

#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Core/Logger.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"

namespace HRGen_cmp_CollisionNode
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_CollisionNode);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 410;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Physics;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_CollisionNode>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e))
		{
			w.Emplace<ECS::TransformComponent>(e);
		}
		if (!w.Has<ECS::cmp_CollisionNode>(e))
		{
			auto* c = w.Emplace<ECS::cmp_CollisionNode>(e);
			if (c && c->cues.empty())
			{
				c->AddCue("AttackHitBox");
			}
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<ECS::cmp_CollisionNode>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_CollisionNode>(e))
		{
			c->ExposeToEditorWithContext(w, e);
		}
	}

	static bool SaveMain(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_CollisionNode>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_CollisionNode>(e);
		if (!c) c = w.Emplace<ECS::cmp_CollisionNode>(e);
		if (c) c->LoadData(in);
	}
}

namespace HRGen_cmp_CollisionNodeGraph
{
	static ECS::cmp_CollisionNode* FindCollisionNode(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.world || !context.entity.IsValid()) return nullptr;
		return context.world->Get<ECS::cmp_CollisionNode>(context.entity);
	}

	static std::string ResolveCueName(const Debug::NodeGraph::NodeGraphNode& node)
	{
		return node.collisionCueName;
	}

	static void ConfigureStartCue(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Start Collision Cue";
		node.collisionCueName.clear();
		node.waitSeconds = 0.20f;
		node.cooldownSeconds = 0.0f;
	}

	static void ConfigureStopCue(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Stop Collision Cue";
		node.collisionCueName.clear();
		node.cooldownSeconds = 0.0f;
	}

	static void ConfigureClearHistory(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Clear Collision Hit History";
		node.collisionCueName.clear();
		node.cooldownSeconds = 0.0f;
	}

	static bool DrawCueCombo(ECS::cmp_CollisionNode& collisionNode, Debug::NodeGraph::NodeGraphNode& node)
	{
		const std::string preview = node.collisionCueName.empty() ? std::string("未設定") : node.collisionCueName;
		bool changed = false;

		if (collisionNode.cues.empty())
		{
			ImGui::TextDisabled("cmp_CollisionNodeにCollision Cueがありません。");
			return false;
		}

		if (ImGui::BeginCombo("Cue選択", preview.c_str()))
		{
			for (const auto& cue : collisionNode.cues)
			{
				if (cue.name.empty()) continue;
				const bool selected = (node.collisionCueName == cue.name);
				std::string label = cue.name;
				if (!cue.enabled) label += "  [無効]";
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

	static void DrawSelectedCueSummary(ECS::cmp_CollisionNode& collisionNode, Debug::NodeGraph::NodeGraphNode& node)
	{
		if (node.collisionCueName.empty())
		{
			ImGui::TextDisabled("Cueが未選択です。");
			return;
		}

		ECS::cmp_CollisionNode::CollisionCue* cue = collisionNode.FindCue(node.collisionCueName);
		if (!cue)
		{
			ImGui::TextWrapped("選択中のCueはcmp_CollisionNodeに存在しません。");
			if (ImGui::Button("このCueをcmp_CollisionNodeに作成"))
			{
				collisionNode.EnsureCue(node.collisionCueName);
			}
			return;
		}

		ImGui::SeparatorText("選択中の衝突Cue");
		ImGui::Text("有効: %s / StartActive: %s / 有効: %s / Duration: %.2f / ヒット数: %d / 重なり数: %d",
			cue->enabled ? "On" : "Off",
			cue->startActive ? "On" : "Off",
			cue->active ? "On" : "Off",
			cue->durationSeconds,
			cue->runtimeHitCount,
			cue->runtimeOverlapCount);
		ImGui::Text("形状 type: %u / TargetType: 0x%08X",
			static_cast<unsigned>(cue->shape.type),
			static_cast<unsigned>(cue->targetTypeMask));

		if (ImGui::SmallButton("このCueをテスト開始")) cue->requestStart = true;
		ImGui::SameLine();
		if (ImGui::SmallButton("このCueを停止")) cue->requestStop = true;
	}

	static void DrawCueInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;

		ImGui::TextWrapped("同じECSオブジェクトのcmp_CollisionNodeにあるCollision Cueを呼びます。Cueは1つのEntityに複数持て、他のCollision Cue同士、またはPlayerなどプログラム側Colliderとの当たり判定に使えます。");

		if (!context.world || !context.entity.IsValid())
		{
			ImGui::InputText("Cue名", &node.collisionCueName);
			ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
			return;
		}

		ECS::cmp_CollisionNode* collisionNode = FindCollisionNode(context);
		if (!collisionNode)
		{
			ImGui::TextWrapped("このECSオブジェクトにはcmp_CollisionNodeがありません。");
			ImGui::TextUnformatted("ECS Object Tree側でcmp_CollisionNodeを追加してから、NodeGraphの「登録関数 > Collision」から作成してください。");
			return;
		}

		if (collisionNode->cues.empty())
		{
			ImGui::TextDisabled("cmp_CollisionNodeにCollision Cueがありません。");
			if (ImGui::Button("+ AttackHitBoxを作成"))
			{
				auto& cue = collisionNode->AddCue("AttackHitBox");
				node.collisionCueName = cue.name;
				node.title = "Start " + node.collisionCueName;
			}
		}

		const bool changedByCombo = DrawCueCombo(*collisionNode, node);
		ImGui::InputText("Cue名", &node.collisionCueName);
		if (changedByCombo)
		{
			if (node.functionKey == "Collision.StopCue") node.title = "Stop " + node.collisionCueName;
			else if (node.functionKey == "Collision.ClearHitHistory") node.title = "Clear Hit " + node.collisionCueName;
			else node.title = "Start " + node.collisionCueName;
		}

		if (node.functionKey == "Collision.StartCueForSeconds")
		{
			ImGui::DragFloat("このノードの有効秒数", &node.waitSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
			ImGui::TextDisabled("0以下にすると、cmp_CollisionNode側のCue有効秒数を使います。");
		}

		ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");

		if (!node.collisionCueName.empty() && !collisionNode->FindCue(node.collisionCueName))
		{
			if (ImGui::Button("入力したCue名で新規作成"))
			{
				collisionNode->EnsureCue(node.collisionCueName);
			}
		}

		DrawSelectedCueSummary(*collisionNode, node);
	}

	static void ExecuteStartCue(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto* collisionNode = FindCollisionNode(context);
		if (!collisionNode)
		{
			Debug::Logger::Instance().Info("NodeGraph", "Start Collision Cue failed: cmp_CollisionNode is missing.");
			return;
		}
		const std::string cueName = ResolveCueName(*context.node);
		if (cueName.empty())
		{
			Debug::Logger::Instance().Info("NodeGraph", "Start Collision Cue failed: Cue is not selected.");
			return;
		}
		collisionNode->RequestStart(cueName);
	}

	static void ExecuteStartCueForSeconds(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto* collisionNode = FindCollisionNode(context);
		if (!collisionNode)
		{
			Debug::Logger::Instance().Info("NodeGraph", "Start Collision Cue For Seconds failed: cmp_CollisionNode is missing.");
			return;
		}
		const std::string cueName = ResolveCueName(*context.node);
		if (cueName.empty())
		{
			Debug::Logger::Instance().Info("NodeGraph", "Start Collision Cue For Seconds failed: Cue is not selected.");
			return;
		}
		collisionNode->RequestStart(cueName, context.node->waitSeconds);
	}

	static void ExecuteStopCue(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto* collisionNode = FindCollisionNode(context);
		if (!collisionNode)
		{
			Debug::Logger::Instance().Info("NodeGraph", "Stop Collision Cue failed: cmp_CollisionNode is missing.");
			return;
		}
		const std::string cueName = ResolveCueName(*context.node);
		if (cueName.empty())
		{
			Debug::Logger::Instance().Info("NodeGraph", "Stop Collision Cue failed: Cue is not selected.");
			return;
		}
		collisionNode->RequestStop(cueName);
	}

	static void ExecuteClearHitHistory(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto* collisionNode = FindCollisionNode(context);
		if (!collisionNode)
		{
			Debug::Logger::Instance().Info("NodeGraph", "Clear Collision Hit History failed: cmp_CollisionNode is missing.");
			return;
		}
		const std::string cueName = ResolveCueName(*context.node);
		if (cueName.empty())
		{
			Debug::Logger::Instance().Info("NodeGraph", "Clear Collision Hit History failed: Cue is not selected.");
			return;
		}
		collisionNode->RequestClearHitHistory(cueName);
	}

	static void RegisterNodeGraphFunctions(uint64_t ownerId, HotReload::HostContext& host)
	{
		auto& registry = Debug::NodeGraph::NodeGraphFunctionRegistry::Instance();

		registry.RegisterRaw(
			"Collision.StartCue",
			"Start Collision Cue",
			"Collision",
			"cmp_CollisionNodeのCollision Cueを開始します。Cue同士、またはPlayerなどプログラム側Colliderとの当たり判定に使えます。",
			10,
			ownerId,
			&ConfigureStartCue,
			&DrawCueInspector,
			&ExecuteStartCue,
			nullptr,
			HRGen_cmp_CollisionNode::kTypeKey);

		registry.RegisterRaw(
			"Collision.StartCueForSeconds",
			"Start Collision Cue For Seconds",
			"Collision",
			"指定秒数だけCollision Cueを開始します。Cue側の有効秒数をノード側で一時上書きできます。0以下のCueはStopまで常時判定できます。",
			20,
			ownerId,
			&ConfigureStartCue,
			&DrawCueInspector,
			&ExecuteStartCueForSeconds,
			nullptr,
			HRGen_cmp_CollisionNode::kTypeKey);

		registry.RegisterRaw(
			"Collision.StopCue",
			"Stop Collision Cue",
			"Collision",
			"cmp_CollisionNodeの指定Collision Cueを停止します。",
			30,
			ownerId,
			&ConfigureStopCue,
			&DrawCueInspector,
			&ExecuteStopCue,
			nullptr,
			HRGen_cmp_CollisionNode::kTypeKey);

		registry.RegisterRaw(
			"Collision.ClearHitHistory",
			"Clear Collision Hit History",
			"Collision",
			"repeatHit OFFのCollision Cueで、同じ相手に再ヒットさせたい時にHit履歴をクリアします。",
			40,
			ownerId,
			&ConfigureClearHistory,
			&DrawCueInspector,
			&ExecuteClearHitHistory,
			nullptr,
			HRGen_cmp_CollisionNode::kTypeKey);

		if (host.Log)
		{
			host.Log("Registered cmp_CollisionNode NodeGraph collision cue nodes.");
		}
	}
}

void Register_cmp_CollisionNode(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_CollisionNode,
		HRGen_cmp_CollisionNode::kCategory,
		HRGen_cmp_CollisionNode::kOrder,
		&HRGen_cmp_CollisionNode::Has,
		&HRGen_cmp_CollisionNode::Add,
		&HRGen_cmp_CollisionNode::Remove,
		&HRGen_cmp_CollisionNode::Draw);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_CollisionNode::kTypeKey,
		HRGen_cmp_CollisionNode::kOrder,
		ownerId,
		&HRGen_cmp_CollisionNode::Has,
		&HRGen_cmp_CollisionNode::Add,
		&HRGen_cmp_CollisionNode::SaveMain,
		&HRGen_cmp_CollisionNode::Load);

	HRGen_cmp_CollisionNodeGraph::RegisterNodeGraphFunctions(ownerId, host);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_CollisionNode::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_CollisionNode::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}


namespace ECS
{
	void cmp_CollisionNode::SaveData(Json& json) const
	{
				json["enabled"] = enabled;
				json["cues"] = Json::array();
				for (const auto& cue : cues)
				{
					Json c = Json::object();
					c["name"] = cue.name;
					c["enabled"] = cue.enabled;
					c["startActive"] = cue.startActive;
					c["shape"] = {
						{ "type", static_cast<uint32_t>(cue.shape.type) },
						{ "halfExtents", Json::array({ cue.shape.halfExtents.x, cue.shape.halfExtents.y, cue.shape.halfExtents.z }) },
						{ "radius", cue.shape.radius },
						{ "height", cue.shape.height }
					};
					c["localOffset"] = Json::array({ cue.localOffset.x, cue.localOffset.y, cue.localOffset.z });
					c["localEuler"] = Json::array({ cue.localEuler.x, cue.localEuler.y, cue.localEuler.z });
					c["localScale"] = Json::array({ cue.localScale.x, cue.localScale.y, cue.localScale.z });
					c["followModelNode"] = cue.followModelNode;
					c["modelNodeName"] = cue.modelNodeName;
					c["group"] = static_cast<uint16_t>(cue.group);
					c["mask"] = static_cast<uint16_t>(cue.mask);
					c["typeMask"] = cue.typeMask;
					c["targetTypeMask"] = cue.targetTypeMask;
					c["hitProgramColliders"] = cue.hitProgramColliders;
					c["hitCollisionCues"] = cue.hitCollisionCues;
					c["durationSeconds"] = cue.durationSeconds;
					c["cooldownSeconds"] = cue.cooldownSeconds;
					c["repeatHit"] = cue.repeatHit;
					c["emitSignals"] = cue.emitSignals;
					c["debugDraw"] = cue.debugDraw;
					c["version"] = cue.version;
					json["cues"].push_back(std::move(c));
				}
			}
}


namespace ECS
{
	void cmp_CollisionNode::LoadData(const Json& json)
	{
				enabled = json.value("enabled", enabled);
				cues.clear();
				if (json.contains("cues") && json["cues"].is_array())
				{
					for (const auto& c : json["cues"])
					{
						if (!c.is_object()) continue;
						CollisionCue cue;
						cue.name = c.value("name", cue.name);
						cue.enabled = c.value("enabled", cue.enabled);
						cue.startActive = c.value("startActive", cue.startActive);
						if (c.contains("shape") && c["shape"].is_object())
						{
							const auto& s = c["shape"];
							cue.shape.type = static_cast<Physics::ShapeType>(s.value("type", static_cast<uint32_t>(cue.shape.type)));
							if (s.contains("halfExtents") && s["halfExtents"].is_array() && s["halfExtents"].size() >= 3)
							{
								cue.shape.halfExtents.x = s["halfExtents"][0].get<float>();
								cue.shape.halfExtents.y = s["halfExtents"][1].get<float>();
								cue.shape.halfExtents.z = s["halfExtents"][2].get<float>();
							}
							cue.shape.radius = s.value("radius", cue.shape.radius);
							cue.shape.height = s.value("height", cue.shape.height);
						}
						LoadVec3(c, "localOffset", cue.localOffset);
						LoadVec3(c, "localEuler", cue.localEuler);
						LoadVec3(c, "localScale", cue.localScale);
						cue.followModelNode = c.value("followModelNode", cue.followModelNode);
						cue.modelNodeName = c.value("modelNodeName", cue.modelNodeName);
						cue.group = static_cast<Physics::CollisionGroup>(c.value("group", static_cast<uint16_t>(cue.group)));
						cue.mask = static_cast<Physics::CollisionGroup>(c.value("mask", static_cast<uint16_t>(cue.mask)));
						cue.typeMask = c.value("typeMask", cue.typeMask);
						cue.targetTypeMask = c.value("targetTypeMask", cue.targetTypeMask);
						cue.hitProgramColliders = c.value("hitProgramColliders", cue.hitProgramColliders);
						cue.hitCollisionCues = c.value("hitCollisionCues", cue.hitCollisionCues);
						cue.durationSeconds = c.value("durationSeconds", cue.durationSeconds);
						cue.cooldownSeconds = c.value("cooldownSeconds", cue.cooldownSeconds);
						cue.repeatHit = c.value("repeatHit", cue.repeatHit);
						cue.emitSignals = c.value("emitSignals", cue.emitSignals);
						cue.debugDraw = c.value("debugDraw", cue.debugDraw);
						cue.version = c.value("version", cue.version);
						SanitizeCue(cue);
						cue.active = cue.startActive;
						cues.push_back(std::move(cue));
					}
				}
			}
}


namespace ECS
{
	void cmp_CollisionNode::ExposeToEditor()
	{
				ImGui::TextDisabled("ノード連動 / Cue: cmp_Colliderとは別の一時判定です");
				ImGui::TextWrapped("1つのEntityに複数の3Dイベント判定を持てます。StartActiveをONにすると2D CollisionNodeのように常時判定、OFFならCollision.StartCue / StopCueで一時判定として使います。");
				DrawEditor(nullptr, {});
			}
}


namespace ECS
{
	void cmp_CollisionNode::ExposeToEditorWithContext(World& world, Entity entity)
	{
				ImGui::TextDisabled("ノード連動 / Cue: cmp_Colliderとは別の一時判定です");
				ImGui::TextWrapped("1つのEntityに複数の3Dイベント判定を持てます。StartActiveをONにすると2D CollisionNodeのように常時判定、OFFならCollision.StartCue / StopCueで一時判定として使います。");
				DrawEditor(&world, entity);
			}
}


namespace ECS
{
	void cmp_CollisionNode::DrawEditor(World* world, Entity entity)
	{
				ImGui::Checkbox("有効", &enabled);
				ImGui::TextWrapped("Collision Cueは、他のCollision Cueにも、Playerなどプログラム側のcmp_Colliderにも当たれます。床・壁・押し出し本体はcmp_Collider、イベント範囲や攻撃範囲はCollision Cueに分けると軽く整理できます。");

				if (ImGui::Button("+ Collision Cue追加"))
				{
					AddCue("AttackHitBox");
				}
				ImGui::SameLine();
				if (ImGui::Button("+ 手攻撃プリセット"))
				{
					auto& cue = AddCue("Attack_Hand_R");
					cue.followModelNode = true;
					cue.modelNodeName = "Hand.R";
					cue.localOffset = { 0.0f, 0.0f, 0.0f };
					cue.localEuler = { 0.0f, 0.0f, 0.0f };
					cue.localScale = { 1.0f, 1.0f, 1.0f };
					cue.shape = Physics::ShapeDesc::MakeSphere(0.35f);
					cue.durationSeconds = 0.18f;
					cue.typeMask = static_cast<uint32_t>(Physics::CollisionType::Damage);
				}
				ImGui::SameLine();
				if (ImGui::Button("+ 常時イベント判定プリセット"))
				{
					auto& cue = AddCue("EventArea");
					cue.startActive = true;
					cue.active = true;
					cue.shape = Physics::ShapeDesc::MakeBox(0.75f, 0.75f, 0.75f);
					cue.localOffset = { 0.0f, 0.75f, 0.0f };
					cue.durationSeconds = 0.0f;
					cue.typeMask = static_cast<uint32_t>(Physics::CollisionType::Event);
					cue.targetTypeMask = static_cast<uint32_t>(Physics::CollisionType::Player);
					cue.hitProgramColliders = true;
					cue.hitCollisionCues = true;
					cue.repeatHit = true;
				}

				for (size_t i = 0; i < cues.size();)
				{
					cmp_CollisionNode::CollisionCue& cue = cues[i];
					ImGui::PushID(static_cast<int>(i));
					bool remove = false;
					bool cueChanged = false;
					const std::string header = cue.name.empty() ? ("Collision Cue " + std::to_string(i)) : cue.name;
					if (ImGui::TreeNodeEx(header.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
					{
						cueChanged |= ImGui::Checkbox("有効", &cue.enabled);
						if (ImGui::Checkbox("開始時から有効 / 開始時から有効", &cue.startActive))
						{
							cueChanged = true;
							if (cue.startActive)
							{
								cue.durationSeconds = 0.0f;
								cue.requestStart = true;
							}
							else
							{
								cue.requestStop = true;
							}
						}
						if (ImGui::InputText("Cue名", &cue.name)) cueChanged = true;

						if (ImGui::Button("Startテスト")) cue.requestStart = true;
						ImGui::SameLine();
						if (ImGui::Button("Stopテスト")) cue.requestStop = true;
						ImGui::SameLine();
						if (ImGui::Button("Hit履歴クリア")) cue.requestClearHitHistory = true;

						DrawShapeEditor(cue, cueChanged);

						if (ImGui::TreeNodeEx("変換 / モデルノード###Transform / Model Node", ImGuiTreeNodeFlags_DefaultOpen))
						{
							DrawModelNodeTools(world, entity, cue, cueChanged);
							cueChanged |= ImGui::DragFloat3("ローカル位置", &cue.localOffset.x, 0.01f);
							cueChanged |= ImGui::DragFloat3("ローカル回転", &cue.localEuler.x, 0.01f, -6.28318f, 6.28318f);
							cueChanged |= ImGui::DragFloat3("ローカルスケール", &cue.localScale.x, 0.01f, 0.01f, 100.0f);
							ImGui::TreePop();
						}

						cueChanged |= ImGui::DragFloat("有効秒数", &cue.durationSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
						cueChanged |= ImGui::DragFloat("クールダウン", &cue.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
						cueChanged |= ImGui::Checkbox("同じ相手に連続Hit", &cue.repeatHit);
						cueChanged |= ImGui::Checkbox("NodeGraphイベントを出す", &cue.emitSignals);
						cueChanged |= ImGui::Checkbox("プログラム側Colliderを対象にする", &cue.hitProgramColliders);
						cueChanged |= ImGui::Checkbox("Collision Cue同士も対象にする", &cue.hitCollisionCues);
						cueChanged |= ImGui::Checkbox("デバッグ表示用", &cue.debugDraw);

						if (ImGui::TreeNode("衝突フィルター###Collision Filter"))
						{
							DrawFilterEditor(cue, cueChanged);
							ImGui::TreePop();
						}

						ImGui::Text("実行時: %s / remaining %.2f / hits %d / overlaps %d / cooldown %.2f",
							cue.active ? "Active" : "Inactive",
							cue.runtimeRemaining,
							cue.runtimeHitCount,
							cue.runtimeOverlapCount,
							cue.runtimeCooldown);
						if (!cue.runtimeOverlapLabels.empty())
						{
							std::string labels;
							for (size_t labelIndex = 0; labelIndex < cue.runtimeOverlapLabels.size() && labelIndex < 6; ++labelIndex)
							{
								if (!labels.empty()) labels += ", ";
								labels += cue.runtimeOverlapLabels[labelIndex];
							}
							if (cue.runtimeOverlapLabels.size() > 6) labels += ", ...";
							ImGui::TextWrapped("現在ヒット中: %s", labels.c_str());
						}
						ImGui::Text("バージョン: %u", cue.version);

						if (ImGui::Button("このCueを削除")) remove = true;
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

				ImGui::SeparatorText("実行時の状態");
				ImGui::TextWrapped("%s", runtimeStatus.c_str());
			}
}


namespace ECS
{
	int cmp_CollisionNode::FindModelNodeIndex(const ModelData& data, const std::string& nodeName)
	{
				if (nodeName.empty()) return -1;
				const auto& nodes = data.GetNodes();
				for (size_t i = 0; i < nodes.size(); ++i)
				{
					if (nodes[i].name == nodeName) return static_cast<int>(i);
				}
				return -1;
			}
}


namespace ECS
{
	void cmp_CollisionNode::DrawModelNodeTools(World* world, Entity entity, cmp_CollisionNode::CollisionCue& cue, bool& changed)
	{
				if (ImGui::Checkbox("Model nodeに追従", &cue.followModelNode)) changed = true;

				if (!world || !entity.IsValid())
				{
					if (ImGui::InputText("Node名", &cue.modelNodeName)) changed = true;
					ImGui::TextDisabled("ECSの編集コンテキストが無いので、Model node一覧は表示できません。");
					return;
				}

				auto* renderer = world->Get<cmp_ModelRenderer>(entity);
				if (!renderer)
				{
					if (ImGui::InputText("Node名", &cue.modelNodeName)) changed = true;
					ImGui::TextDisabled("同じECSオブジェクトにcmp_ModelRendererが無いため、Model node位置を取得できません。");
					return;
				}

				std::shared_ptr<ModelWork> work = renderer->GetModelWorkShared();
				std::shared_ptr<ModelData> data = work ? work->GetData() : renderer->GetModelDataShared();
				if (!data || data->GetNodes().empty())
				{
					if (ImGui::InputText("Node名", &cue.modelNodeName)) changed = true;
					ImGui::TextDisabled("読み込み済みモデル、またはModel nodeがありません。");
					return;
				}

				const auto& nodes = data->GetNodes();
				int selected = FindModelNodeIndex(*data, cue.modelNodeName);
				std::string preview;
				if (selected >= 0)
				{
					preview = nodes[static_cast<size_t>(selected)].name;
				}
				else
				{
					preview = cue.modelNodeName.empty() ? std::string("未選択") : (cue.modelNodeName + "  [未検出]");
				}

				if (ImGui::BeginCombo("モデルノード###Model node", preview.c_str()))
				{
					for (size_t i = 0; i < nodes.size(); ++i)
					{
						const auto& modelNode = nodes[i];
						if (modelNode.name.empty()) continue;
						const bool isSelected = (static_cast<int>(i) == selected);
						std::string label = modelNode.name + "##ModelNode" + std::to_string(i);
						if (ImGui::Selectable(label.c_str(), isSelected))
						{
							cue.modelNodeName = modelNode.name;
							cue.followModelNode = true;
							cue.localOffset = { 0.0f, 0.0f, 0.0f };
							changed = true;
						}
						if (isSelected) ImGui::SetItemDefaultFocus();
					}
					ImGui::EndCombo();
				}

				if (ImGui::InputText("Node名", &cue.modelNodeName))
				{
					selected = FindModelNodeIndex(*data, cue.modelNodeName);
					changed = true;
				}

				if (selected >= 0)
				{
					ImGui::TextDisabled("選択Nodeを基準にすると、手・武器・足などのモーション位置へ当たり判定を置けます。");

					if (ImGui::Button("選択Node位置に追従配置"))
					{
						cue.followModelNode = true;
						cue.localOffset = { 0.0f, 0.0f, 0.0f };
						cue.localEuler = { 0.0f, 0.0f, 0.0f };
						changed = true;
					}
					ImGui::SameLine();
					if (ImGui::Button("選択Nodeの現在位置をローカル位置へコピー"))
					{
						cue.followModelNode = false;
						cue.localOffset = ExtractNodeTranslation(*data, work, selected);
						changed = true;
					}
					ImGui::SameLine();
					if (ImGui::Button("Offsetリセット"))
					{
						cue.localOffset = { 0.0f, 0.0f, 0.0f };
						changed = true;
					}

					const DirectX::XMFLOAT3 nodePos = ExtractNodeTranslation(*data, work, selected);
					ImGui::Text("Node現在位置: %.3f, %.3f, %.3f", nodePos.x, nodePos.y, nodePos.z);
				}
				else
				{
					ImGui::TextDisabled("Model nodeを選択すると、Cueをその位置へ追従配置、または現在位置へコピーできます。");
				}
			}
}


namespace ECS
{
	void cmp_CollisionNode::DrawShapeEditor(cmp_CollisionNode::CollisionCue& cue, bool& changed)
	{
				const char* names[] = { "球", "箱", "カプセル(Y)", "円柱(Y)", "円すい(Y)" };
				int cur = static_cast<int>(cue.shape.type);
				cur = std::clamp(cur, 0, 4);
				if (ImGui::Combo("形状", &cur, names, IM_ARRAYSIZE(names)))
				{
					cue.shape.type = static_cast<Physics::ShapeType>(cur);
					changed = true;
				}

				switch (cue.shape.type)
				{
				case Physics::ShapeType::Sphere:
					changed |= ImGui::DragFloat("半径", &cue.shape.radius, 0.01f, 0.001f, 100.0f);
					break;
				case Physics::ShapeType::Box:
					changed |= ImGui::DragFloat3("半サイズ", &cue.shape.halfExtents.x, 0.01f, 0.001f, 100.0f);
					break;
				case Physics::ShapeType::Capsule:
				case Physics::ShapeType::CylinderY:
				case Physics::ShapeType::ConeY:
					changed |= ImGui::DragFloat("半径", &cue.shape.radius, 0.01f, 0.001f, 100.0f);
					changed |= ImGui::DragFloat("高さ", &cue.shape.height, 0.01f, 0.001f, 100.0f);
					break;
				default:
					cue.shape.type = Physics::ShapeType::Box;
					changed = true;
					break;
				}
			}
}


namespace ECS
{
	void cmp_CollisionNode::DrawFilterEditor(cmp_CollisionNode::CollisionCue& cue, bool& changed)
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
				if (ImGui::SmallButton("全部##CueMask")) { cue.mask = Physics::CollisionGroup::All; changed = true; }
				ImGui::SameLine();
				if (ImGui::SmallButton("なし##CueMask")) { cue.mask = static_cast<Physics::CollisionGroup>(0); changed = true; }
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

				auto drawTypeMask = [&](const char* label, uint32_t& value, const char* suffix)
				{
					ImGui::SeparatorText(label);
					if (ImGui::SmallButton((std::string("全部##") + suffix).c_str())) { value = static_cast<uint32_t>(Physics::CollisionType::All); changed = true; }
					ImGui::SameLine();
					if (ImGui::SmallButton((std::string("Damage##") + suffix).c_str())) { value = static_cast<uint32_t>(Physics::CollisionType::Damage); changed = true; }
					ImGui::SameLine();
					if (ImGui::SmallButton((std::string("Player/Enemy##") + suffix).c_str()))
					{
						value = static_cast<uint32_t>(Physics::CollisionType::Player) | static_cast<uint32_t>(Physics::CollisionType::Enemy);
						changed = true;
					}
					auto drawType = [&](const char* tlabel, Physics::CollisionType bit)
					{
						const uint32_t b = static_cast<uint32_t>(bit);
						bool on = (value & b) != 0u;
						if (ImGui::Checkbox((std::string(tlabel) + "##" + suffix).c_str(), &on))
						{
							value = on ? (value | b) : (value & ~b);
							changed = true;
						}
					};
					drawType("Default", Physics::CollisionType::Default);
					drawType("Ground", Physics::CollisionType::Ground);
					drawType("Damage", Physics::CollisionType::Damage);
					drawType("Event", Physics::CollisionType::Event);
					drawType("Player", Physics::CollisionType::Player);
					drawType("Enemy", Physics::CollisionType::Enemy);
					drawType("NPC", Physics::CollisionType::NPC);
					drawType("Item", Physics::CollisionType::Item);
					drawType("Sensor", Physics::CollisionType::Sensor);
				};

				drawTypeMask("自分のType", cue.typeMask, "CueType");
				drawTypeMask("Hit対象Type", cue.targetTypeMask, "CueTargetType");
			}
}
