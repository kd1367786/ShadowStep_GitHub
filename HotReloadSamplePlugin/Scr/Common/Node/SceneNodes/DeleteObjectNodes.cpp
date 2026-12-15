#include "Pch.h"
#include "Scr/Common/Node/SceneNodes/DeleteObjectNodes.h"
#include "Scr/Common/Node/SceneNodes/SceneNodeShared.h"
#include "Scr/Common/Node/SceneNodes/UpdateControlNodes.h"

namespace SceneNodes
{
	enum class DeleteSceneObjectTarget : int
	{
		ThisEntity = 0,
		NamedEntity = 1,
		GameObjectIndex = 2,
	};

	struct PendingSceneObjectDelete
	{
		ECS::World* world = nullptr;
		ECS::Entity caller{};
		DeleteSceneObjectTarget target = DeleteSceneObjectTarget::ThisEntity;
		std::string entityName;
		int gameObjectIndex = -1;
		GameObject* gameObject = nullptr;
		bool includeChildren = true;
	};

	static std::vector<PendingSceneObjectDelete>& PendingSceneObjectDeleteQueue()
	{
		static std::vector<PendingSceneObjectDelete> queue;
		return queue;
	}

	static std::string_view StripGameObjectTypePrefix(std::string_view name)
	{
		constexpr std::string_view kClass = "class ";
		constexpr std::string_view kStruct = "struct ";
		if (name.rfind(kClass, 0) == 0) return name.substr(kClass.size());
		if (name.rfind(kStruct, 0) == 0) return name.substr(kStruct.size());
		return name;
	}

	static std::string GetGameObjectTypeLabelForNode(GameObject* obj)
	{
		if (!obj) return "(null)";
		const std::string_view typeName = StripGameObjectTypePrefix(typeid(*obj).name());
		GameObjectFactory::Entry entry;
		if (GameObjectFactory::Get().TryGet(typeName, entry) && !entry.category.empty() && entry.category != entry.key)
		{
			return entry.category + std::string("/") + entry.key;
		}
		return std::string(typeName);
	}

	static DeleteSceneObjectTarget ResolveDeleteSceneObjectTarget(const Debug::NodeGraph::NodeGraphNode& node)
	{
		const int value = std::clamp(node.GetParam<int>("deleteTarget", 0), 0, 2);
		return static_cast<DeleteSceneObjectTarget>(value);
	}

	static void StoreDeleteSceneObjectTarget(Debug::NodeGraph::NodeGraphNode& node, DeleteSceneObjectTarget target)
	{
		node.SetParam("deleteTarget", static_cast<int>(target));
	}

	static int ResolveDeleteGameObjectIndex(const Debug::NodeGraph::NodeGraphNode& node)
	{
		return node.GetParam<int>("gameObjectIndex", -1);
	}

	static void StoreDeleteGameObjectIndex(Debug::NodeGraph::NodeGraphNode& node, int index)
	{
		node.SetParam("gameObjectIndex", index);
	}

	static bool ResolveDeleteIncludeChildren(const Debug::NodeGraph::NodeGraphNode& node)
	{
		return node.GetParam<bool>("includeChildren", true);
	}

	static void StoreDeleteIncludeChildren(Debug::NodeGraph::NodeGraphNode& node, bool includeChildren)
	{
		node.SetParam("includeChildren", includeChildren);
	}

	static const char* DeleteSceneObjectTargetLabel(DeleteSceneObjectTarget target)
	{
		switch (target)
		{
		case DeleteSceneObjectTarget::NamedEntity:     return "Named ECS Entity";
		case DeleteSceneObjectTarget::GameObjectIndex: return "GameObject Index";
		default:                                      return "This ECS Entity";
		}
	}

	static void RefreshDeleteSceneObjectTitle(Debug::NodeGraph::NodeGraphNode& node)
	{
		const DeleteSceneObjectTarget target = ResolveDeleteSceneObjectTarget(node);
		switch (target)
		{
		case DeleteSceneObjectTarget::NamedEntity:
		{
			const std::string name = TrimSpacesAndQuotes(node.updateControlTargetName);
			node.title = name.empty() ? "Delete Named Entity" : "Delete Entity: " + name;
			break;
		}
		case DeleteSceneObjectTarget::GameObjectIndex:
			node.title = "Delete GameObject #" + std::to_string(ResolveDeleteGameObjectIndex(node));
			break;
		default:
			node.title = "Delete This Entity";
			break;
		}
	}

	static void ConfigureDeleteSceneObject(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.cooldownSeconds = 0.0f;
		StoreDeleteSceneObjectTarget(node, DeleteSceneObjectTarget::ThisEntity);
		StoreDeleteGameObjectIndex(node, -1);
		StoreDeleteIncludeChildren(node, true);
		node.updateControlTargetName.clear();
		RefreshDeleteSceneObjectTitle(node);
	}

	static void DrawDeleteSceneObjectInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;

		int targetIndex = static_cast<int>(ResolveDeleteSceneObjectTarget(node));
		static const char* kTargets[] =
		{
			"このECS Entity",
			"名前で指定したECS Entity",
			"GameObjectインデックス",
		};
		if (ImGui::Combo("対象###Target", &targetIndex, kTargets, IM_ARRAYSIZE(kTargets)))
		{
			targetIndex = std::clamp(targetIndex, 0, 2);
			StoreDeleteSceneObjectTarget(node, static_cast<DeleteSceneObjectTarget>(targetIndex));
		}

		const DeleteSceneObjectTarget target = ResolveDeleteSceneObjectTarget(node);
		if (target == DeleteSceneObjectTarget::NamedEntity)
		{
			DrawUpdateControlTargetSelector(context);
		}
		else if (target == DeleteSceneObjectTarget::GameObjectIndex)
		{
			BaseScene* scene = SceneManager::Instance().GetCurrentScene();
			auto& objects = SceneManager::Instance().GetGameObjects();
			int index = ResolveDeleteGameObjectIndex(node);
			std::string preview = index >= 0 ? ("#" + std::to_string(index)) : std::string("未設定");
			if (index >= 0 && index < static_cast<int>(objects.size()) && objects[static_cast<size_t>(index)])
			{
				preview += " ";
				preview += GetGameObjectTypeLabelForNode(objects[static_cast<size_t>(index)].get());
			}

			if (ImGui::BeginCombo("対象GameObject", preview.c_str()))
			{
				if (objects.empty())
				{
					ImGui::MenuItem("Scene内にGameObjectがありません", nullptr, false, false);
				}
				for (int i = 0; i < static_cast<int>(objects.size()); ++i)
				{
					GameObject* obj = objects[static_cast<size_t>(i)].get();
					if (!obj || obj->IsDestroyed()) continue;
					const std::string label = "#" + std::to_string(i) + " " + GetGameObjectTypeLabelForNode(obj);
					const bool selected = index == i;
					if (ImGui::Selectable(label.c_str(), selected))
					{
						StoreDeleteGameObjectIndex(node, i);
						index = i;
					}
					if (selected) ImGui::SetItemDefaultFocus();
				}
				ImGui::EndCombo();
			}

			ImGui::InputInt("GameObject インデックス###GameObject Index", &index);
			if (ImGui::IsItemDeactivatedAfterEdit())
			{
				StoreDeleteGameObjectIndex(node, index);
			}

			if (!scene)
			{
				ImGui::TextDisabled("現在のSceneがありません。");
			}
			else if (index < 0 || index >= static_cast<int>(objects.size()) || !objects[static_cast<size_t>(index)] || objects[static_cast<size_t>(index)]->IsDestroyed())
			{
				ImGui::TextDisabled("有効なGameObject Indexを選択してください。");
			}
		}
		else
		{
			ImGui::TextWrapped("このNodeGraphを持つECS Entityを削除します。削除はNodeGraphの走査後に安全なタイミングで行います。");
		}

		if (target != DeleteSceneObjectTarget::GameObjectIndex)
		{
			bool includeChildren = ResolveDeleteIncludeChildren(node);
			if (ImGui::Checkbox("子Entityも一緒に削除", &includeChildren))
			{
				StoreDeleteIncludeChildren(node, includeChildren);
			}
			ImGui::TextDisabled("OFFの場合、子Entityは親から外して残します。GameObject削除は既存BaseScene処理と同じく子をルート化します。");
		}

		RefreshDeleteSceneObjectTitle(node);
		ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
		ImGui::TextWrapped("Scene上のECS EntityまたはGameObjectを削除予約します。NodeGraph実行中のコンテナ破壊を避けるため、実際の削除はフレーム内の後段でまとめて処理されます。");
	}

	static void ExecuteDeleteSceneObject(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node || !context.world) return;

		PendingSceneObjectDelete request;
		request.world = context.world;
		request.caller = context.entity;
		request.target = ResolveDeleteSceneObjectTarget(*context.node);
		request.entityName = TrimSpacesAndQuotes(context.node->updateControlTargetName);
		request.gameObjectIndex = ResolveDeleteGameObjectIndex(*context.node);
		if (request.target == DeleteSceneObjectTarget::GameObjectIndex)
		{
			auto& objects = SceneManager::Instance().GetGameObjects();
			if (request.gameObjectIndex >= 0 && request.gameObjectIndex < static_cast<int>(objects.size()))
			{
				request.gameObject = objects[static_cast<size_t>(request.gameObjectIndex)].get();
			}
		}
		request.includeChildren = ResolveDeleteIncludeChildren(*context.node);
		PendingSceneObjectDeleteQueue().push_back(std::move(request));
	}

	static bool DeleteRawEntityIfNeeded(ECS::World& world, ECS::Entity entity)
	{
		if (!entity.IsValid() || !world.IsAlive(entity)) return false;
		Debug::NodeGraph::NodeGraphSignalRegistry::Instance().ClearPending(world, entity);
		world.Destroy(entity);
		return true;
	}

	void FlushPendingSceneObjectDeletes(ECS::World& world)
	{
		auto& queue = PendingSceneObjectDeleteQueue();
		if (queue.empty()) return;

		std::vector<PendingSceneObjectDelete> pending;
		pending.swap(queue);

		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		const bool sceneMatchesWorld = scene && &scene->GetECS() == &world;

		for (const auto& request : pending)
		{
			if (request.world != &world) continue;

			if (request.target == DeleteSceneObjectTarget::GameObjectIndex)
			{
				if (!scene)
				{
					Debug::Logger::Instance().Info("NodeGraph", "Delete GameObject skipped: current scene is not available.");
					continue;
				}

				const int index = request.gameObjectIndex;
				GameObject* target = request.gameObject;
				if (!target)
				{
					auto& objects = scene->GetGameObjects();
					if (index >= 0 && index < static_cast<int>(objects.size()))
					{
						target = objects[static_cast<size_t>(index)].get();
					}
				}

				if (!target || target->IsDestroyed())
				{
					Debug::Logger::Instance().Info("NodeGraph", "Delete GameObject skipped: invalid or destroyed target at index %d.", index);
					continue;
				}

				if (scene->DeleteEditorGameObject(target, nullptr))
				{
					Debug::Logger::Instance().Info("NodeGraph", "Deleted GameObject index %d.", index);
				}
				continue;
			}

			if (!sceneMatchesWorld)
			{
				Debug::Logger::Instance().Info("NodeGraph", "Delete Entity skipped: current scene/world is not available.");
				continue;
			}

			ECS::Entity target{};
			if (request.target == DeleteSceneObjectTarget::ThisEntity)
			{
				target = request.caller;
			}
			else
			{
				// ここでは削除予約時の名前を使って直接検索する。
				int matchCount = 0;
				for (auto& obj : scene->GetECSGameObjects())
				{
					if (!obj.IsAlive() || obj.GetName() != request.entityName) continue;
					if (matchCount == 0) target = obj.Handle();
					++matchCount;
				}
				if (matchCount > 1)
				{
					Debug::Logger::Instance().Info("NodeGraph", "Delete Entity: duplicate ECS Object name '%s'. First match will be deleted.", request.entityName.c_str());
				}
			}

			if (!target.IsValid() || !world.IsAlive(target))
			{
				Debug::Logger::Instance().Info("NodeGraph", "Delete Entity skipped: target is not alive.");
				continue;
			}

			bool deleted = false;
			if (scene)
			{
				deleted = scene->DeleteEditorECSObject(target, request.includeChildren, nullptr);
			}
			if (!deleted)
			{
				deleted = DeleteRawEntityIfNeeded(world, target);
			}

			if (deleted)
			{
				Debug::Logger::Instance().Info("NodeGraph", "Deleted ECS Entity %u:%u.", target.index, target.generation);
			}
		}
	}

	void DeleteObjectNodes::Register(Debug::NodeGraph::NodeGraphFunctionRegistry& registry, uint64_t ownerId)
	{
		registry.RegisterRaw(
			"ECSObject.DeleteSceneObject",
			"Delete Entity / Object",
			"ECS Object",
			"Scene上のECS EntityまたはGameObjectをNodeGraphから安全なタイミングで削除します。",
			11,
			ownerId,
			&ConfigureDeleteSceneObject,
			&DrawDeleteSceneObjectInspector,
			&ExecuteDeleteSceneObject,
			nullptr,
			std::string_view{});
	}
}
