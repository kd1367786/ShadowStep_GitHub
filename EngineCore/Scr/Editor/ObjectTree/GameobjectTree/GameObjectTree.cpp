#include "GameObjectTree.h"

#include <typeinfo>

#include "Editor/ImGuiManager.h"
#include "Editor/Selection/EditorSelection.h"
#include "Editor/UndoRedo/EditorUndoRedo.h"

namespace
{
	struct GameObjectDragPayload_ObjectTree
	{
		GameObject* object = nullptr;
		BaseScene* scene = nullptr;
		uint64_t sceneSerial = 0;
	};

	static bool IsCurrentDragPayload_ObjectTree(const GameObjectDragPayload_ObjectTree& payload, BaseScene* scene)
	{
		return payload.object && payload.scene == scene &&
			payload.sceneSerial == SceneManager::Instance().GetSceneChangeSerial();
	}

	static std::string_view StripTypePrefix(std::string_view name)
	{
		constexpr std::string_view kClass = "class ";
		constexpr std::string_view kStruct = "struct ";
		if (name.rfind(kClass, 0) == 0) return name.substr(kClass.size());
		if (name.rfind(kStruct, 0) == 0) return name.substr(kStruct.size());
		return name;
	}

	static std::string GetTypeLabel(GameObject* obj)
	{
		if (!obj) return "(null)";
		std::string_view tn = StripTypePrefix(typeid(*obj).name());

		GameObjectFactory::Entry e;
		// Register は (key, category) の2つ。
		// エディタ表示は「カテゴリ/型名」にして分類が分かるようにする。
		if (GameObjectFactory::Get().TryGet(tn, e) && !e.category.empty() && e.category != e.key)
		{
			return e.category + std::string("/") + e.key;
		}
		return std::string(tn);
	}


	static std::string GetDisplayName(GameObject* obj, int index)
	{
		(void)index;
		return GetTypeLabel(obj);
	}

	static bool ContainsCaseInsensitive_ObjectTree(const std::string& text, const char* needle)
	{
		if (!needle || !needle[0]) return true;
		std::string hay = text;
		std::string nd = needle;
		std::transform(hay.begin(), hay.end(), hay.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		std::transform(nd.begin(), nd.end(), nd.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return hay.find(nd) != std::string::npos;
	}

	static bool IsDeleteShortcutPressed_ObjectTree()
	{
		const ImGuiIO& io = ImGui::GetIO();
		if (io.WantTextInput) return false;
		if (ImGui::IsAnyItemActive()) return false;
		if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) return false;
		return ImGui::IsKeyPressed(ImGuiKey_Delete);
	}

	static bool IsGameObjectAliveInScene_ObjectTree(BaseScene* scene, GameObject* obj)
	{
		if (!scene || !obj) return false;
		for (const auto& current : scene->GetGameObjects())
		{
			if (current && current.get() == obj) return !current->IsDestroyed();
		}
		return scene->IsPendingObject(obj) && !obj->IsDestroyed();
	}

	static bool DeleteSelectedGameObject_ObjectTree(GameObjectTree* self, BaseScene* scene, std::string& status)
	{
		if (!self || !scene || EditorSelection::GetSelectionCount() == 0) return false;

		const EditorSelection::DeleteResult result = EditorSelection::DeleteAllSelected(scene, false);
		if (result.TotalDeleted() <= 0)
		{
			status = "Delete failed: selected objects could not be deleted.";
			return false;
		}

		self->SetSelected(nullptr);
		self->MarkHierarchyDirty();
		status =
			"Deleted " + std::to_string(result.TotalDeleted()) +
			" selected object(s). Undo: Ctrl+Z";
		return true;
	}

	static const std::vector<GameObject*>* FindGameObjectRangeOrder_ObjectTree(
		GameObject* anchor,
		GameObject* clicked,
		const std::vector<GameObject*>& currentOrder,
		const std::vector<GameObject*>& previousOrder)
	{
		auto containsBoth = [anchor, clicked](const std::vector<GameObject*>& order)
		{
			return std::find(order.begin(), order.end(), anchor) != order.end() &&
				std::find(order.begin(), order.end(), clicked) != order.end();
		};

		if (containsBoth(currentOrder)) return &currentOrder;
		if (containsBoth(previousOrder)) return &previousOrder;
		return nullptr;
	}

	static bool SelectGameObjectRange_ObjectTree(
		GameObject* anchor,
		GameObject* clicked,
		bool additive,
		const std::vector<GameObject*>& currentOrder,
		const std::vector<GameObject*>& previousOrder)
	{
		const auto* order = FindGameObjectRangeOrder_ObjectTree(anchor, clicked, currentOrder, previousOrder);
		if (!order) return false;

		auto anchorIt = std::find(order->begin(), order->end(), anchor);
		auto clickedIt = std::find(order->begin(), order->end(), clicked);
		if (anchorIt == order->end() || clickedIt == order->end()) return false;

		size_t first = static_cast<size_t>(std::distance(order->begin(), anchorIt));
		size_t last = static_cast<size_t>(std::distance(order->begin(), clickedIt));
		if (first > last) std::swap(first, last);

		std::vector<GameObject*> range;
		range.reserve(last - first + 1);
		for (size_t i = first; i <= last; ++i)
		{
			if ((*order)[i]) range.push_back((*order)[i]);
		}
		EditorSelection::SetGameObjectSelection(range, clicked, additive);
		return true;
	}

	static void SelectGameObjectFromTree(
		GameObjectTree* self,
		GameObject* obj,
		GameObject*& anchor,
		const std::vector<GameObject*>& currentOrder,
		const std::vector<GameObject*>& previousOrder)
	{
		if (!self || !obj) return;

		const ImGuiIO& io = ImGui::GetIO();
		if (io.KeyShift && anchor)
		{
			if (!SelectGameObjectRange_ObjectTree(anchor, obj, io.KeyCtrl, currentOrder, previousOrder))
			{
				EditorSelection::SelectGameObject(obj);
				anchor = obj;
			}
		}
		else if (io.KeyCtrl)
		{
			EditorSelection::ToggleGameObject(obj);
			anchor = obj;
		}
		else
		{
			EditorSelection::SelectGameObject(obj);
			anchor = obj;
		}

		if (EditorSelection::IsGameObjectSelected(obj))
		{
			self->SetSelected(obj);
		}
		else if (EditorSelection::GetKind() == EditorSelection::Kind::GameObject)
		{
			self->SetSelected(EditorSelection::GetGameObject());
		}
		else
		{
			self->SetSelected(nullptr);
		}
	}

	static bool WouldMakeCycle(GameObject* child, GameObject* newParent)
	{
		if (!child || !newParent) return false;
		if (child == newParent) return true;

		Transform* c = &child->GetTransform();
		for (Transform* p = &newParent->GetTransform(); p; p = p->parent)
		{
			if (p == c) return true;
		}
		return false;
	}

	static void ReparentKeepWorld(GameObject* child, GameObject* newParent)
	{
		if (!child) return;
		if (child == newParent) return;
		if (WouldMakeCycle(child, newParent)) return;

		auto& tr = child->GetTransform();
		const DirectX::SimpleMath::Matrix keepWorld = tr.GetWorldMatrixSM();
		tr.SetParent(newParent ? &newParent->GetTransform() : nullptr);
		tr.SetWorldMatrix(keepWorld);
	}


	static GameObject* FindOwnerOfTransform_ObjectTree(
		const std::vector<std::shared_ptr<GameObject>>& all,
		Transform* transform)
	{
		if (!transform) return nullptr;
		for (const auto& sp : all)
		{
			GameObject* obj = sp.get();
			if (obj && !obj->IsDestroyed() && &obj->GetTransform() == transform) return obj;
		}
		return nullptr;
	}

	static void CollectDirectChildren_ObjectTree(
		const std::vector<std::shared_ptr<GameObject>>& all,
		GameObject* parent,
		std::vector<GameObject*>& out)
	{
		out.clear();
		if (!parent || parent->IsDestroyed()) return;
		Transform* parentTransform = &parent->GetTransform();
		for (const auto& sp : all)
		{
			GameObject* obj = sp.get();
			if (!obj || obj->IsDestroyed() || obj == parent) continue;
			if (obj->GetTransform().parent == parentTransform) out.push_back(obj);
		}
	}

	static bool CenterUndrawnParentOnChildList_ObjectTree(
		GameObject* parent,
		const std::vector<GameObject*>& children)
	{
		if (!parent || parent->IsDestroyed() || children.empty()) return false;
		if (parent->GetDrawPhase() != None) return false;

		std::vector<std::pair<GameObject*, DirectX::SimpleMath::Matrix>> childWorlds;
		childWorlds.reserve(children.size());
		DirectX::SimpleMath::Vector3 minPos(FLT_MAX, FLT_MAX, FLT_MAX);
		DirectX::SimpleMath::Vector3 maxPos(-FLT_MAX, -FLT_MAX, -FLT_MAX);
		for (GameObject* child : children)
		{
			if (!child || child->IsDestroyed()) continue;
			const auto world = child->GetTransform().GetWorldMatrixSM();
			const DirectX::SimpleMath::Vector3 pos(world._41, world._42, world._43);
			minPos.x = std::min(minPos.x, pos.x);
			minPos.y = std::min(minPos.y, pos.y);
			minPos.z = std::min(minPos.z, pos.z);
			maxPos.x = std::max(maxPos.x, pos.x);
			maxPos.y = std::max(maxPos.y, pos.y);
			maxPos.z = std::max(maxPos.z, pos.z);
			childWorlds.emplace_back(child, world);
		}
		if (childWorlds.empty()) return false;

		const auto center = (minPos + maxPos) * 0.5f;
		auto parentWorld = parent->GetTransform().GetWorldMatrixSM();
		const DirectX::SimpleMath::Vector3 oldPos(parentWorld._41, parentWorld._42, parentWorld._43);
		if ((center - oldPos).LengthSquared() <= 0.00000001f) return false;

		parentWorld._41 = center.x;
		parentWorld._42 = center.y;
		parentWorld._43 = center.z;
		parent->GetTransform().SetWorldMatrix(parentWorld);
		for (const auto& pair : childWorlds)
		{
			pair.first->GetTransform().SetWorldMatrix(pair.second);
		}
		return true;
	}

	static bool CenterUndrawnParentOnChildren_ObjectTree(
		const std::vector<std::shared_ptr<GameObject>>& all,
		GameObject* parent)
	{
		std::vector<GameObject*> children;
		CollectDirectChildren_ObjectTree(all, parent, children);
		return CenterUndrawnParentOnChildList_ObjectTree(parent, children);
	}

	static int GameObjectHierarchyDepth_ObjectTree(GameObject* obj)
	{
		int depth = 0;
		for (Transform* parent = obj ? obj->GetTransform().parent : nullptr;
			parent && depth < 4096;
			parent = parent->parent)
		{
			++depth;
		}
		return depth;
	}

	static void CenterExistingUndrawnParents_ObjectTree(
		const std::vector<std::shared_ptr<GameObject>>& all)
	{
		std::unordered_map<Transform*, GameObject*> ownerByTransform;
		ownerByTransform.reserve(all.size());
		for (const auto& sp : all)
		{
			GameObject* obj = sp.get();
			if (obj && !obj->IsDestroyed()) ownerByTransform.emplace(&obj->GetTransform(), obj);
		}

		std::unordered_map<GameObject*, std::vector<GameObject*>> childrenByParent;
		childrenByParent.reserve(all.size());
		for (const auto& sp : all)
		{
			GameObject* child = sp.get();
			if (!child || child->IsDestroyed()) continue;
			auto owner = ownerByTransform.find(child->GetTransform().parent);
			if (owner != ownerByTransform.end()) childrenByParent[owner->second].push_back(child);
		}

		std::vector<std::pair<int, GameObject*>> parents;
		parents.reserve(childrenByParent.size());
		for (const auto& entry : childrenByParent)
		{
			GameObject* parent = entry.first;
			if (parent && parent->GetDrawPhase() == None)
			{
				parents.emplace_back(GameObjectHierarchyDepth_ObjectTree(parent), parent);
			}
		}

		std::stable_sort(parents.begin(), parents.end(), [](const auto& a, const auto& b)
		{
			return a.first > b.first;
		});
		for (const auto& pair : parents)
		{
			auto it = childrenByParent.find(pair.second);
			if (it != childrenByParent.end())
			{
				CenterUndrawnParentOnChildList_ObjectTree(pair.second, it->second);
			}
		}
	}

	static void AppendAffected_ObjectTree(
		const std::vector<std::shared_ptr<GameObject>>& all,
		GameObject* parent,
		std::vector<GameObject*>& affected)
	{
		if (!parent || parent->IsDestroyed()) return;
		if (std::find(affected.begin(), affected.end(), parent) == affected.end()) affected.push_back(parent);
		std::vector<GameObject*> children;
		CollectDirectChildren_ObjectTree(all, parent, children);
		for (GameObject* child : children)
		{
			if (std::find(affected.begin(), affected.end(), child) == affected.end()) affected.push_back(child);
		}
	}

	static void AppendAffectedParentChain_ObjectTree(
		const std::vector<std::shared_ptr<GameObject>>& all,
		GameObject* startParent,
		std::vector<GameObject*>& affected)
	{
		std::unordered_set<GameObject*> visited;
		GameObject* current = startParent;
		while (current && !current->IsDestroyed() && visited.insert(current).second)
		{
			AppendAffected_ObjectTree(all, current, affected);
			current = FindOwnerOfTransform_ObjectTree(all, current->GetTransform().parent);
		}
	}

	static void CenterUndrawnParentChain_ObjectTree(
		const std::vector<std::shared_ptr<GameObject>>& all,
		GameObject* startParent)
	{
		std::unordered_set<GameObject*> visited;
		GameObject* current = startParent;
		while (current && !current->IsDestroyed() && visited.insert(current).second)
		{
			GameObject* nextParent = FindOwnerOfTransform_ObjectTree(all, current->GetTransform().parent);
			if (!CenterUndrawnParentOnChildren_ObjectTree(all, current)) break;
			current = nextParent;
		}
	}

	static bool ReparentKeepWorldAndCenter_ObjectTree(
		BaseScene* scene,
		const std::vector<std::shared_ptr<GameObject>>& all,
		GameObject* child,
		GameObject* newParent,
		const char* undoLabel)
	{
		if (!child) return false;

		auto findOwned = [&](GameObject* target) -> std::shared_ptr<GameObject>
		{
			if (!target) return {};
			for (const auto& current : all)
			{
				if (current && current.get() == target) return current;
			}
			return {};
		};

		const std::shared_ptr<GameObject> childOwner = findOwned(child);
		if (!childOwner || childOwner->IsDestroyed()) return false;
		if (newParent)
		{
			const std::shared_ptr<GameObject> parentOwner = findOwned(newParent);
			if (!parentOwner || parentOwner->IsDestroyed()) return false;
		}

		if (child == newParent || WouldMakeCycle(child, newParent)) return false;
		GameObject* oldParent = FindOwnerOfTransform_ObjectTree(all, child->GetTransform().parent);
		if (oldParent == newParent) return false;

		std::vector<GameObject*> affected{ child };
		AppendAffectedParentChain_ObjectTree(all, oldParent, affected);
		AppendAffectedParentChain_ObjectTree(all, newParent, affected);

		std::unordered_map<GameObject*, Json> before;
		if (scene)
		{
			for (GameObject* obj : affected) before.emplace(obj, scene->CaptureEditorGameObjectSnapshot(obj));
		}

		ReparentKeepWorld(child, newParent);
		CenterUndrawnParentChain_ObjectTree(all, oldParent);
		CenterUndrawnParentChain_ObjectTree(all, newParent);
		AppendAffectedParentChain_ObjectTree(all, oldParent, affected);
		AppendAffectedParentChain_ObjectTree(all, newParent, affected);

		if (scene)
		{
			auto& undo = EditorUndoRedo::Instance();
			const bool grouped = undo.BeginGroup(undoLabel ? undoLabel : "Reparent GameObject");
			for (GameObject* obj : affected)
			{
				auto it = before.find(obj);
				if (it == before.end()) continue;
				const Json after = scene->CaptureEditorGameObjectSnapshot(obj);
				if (it->second != after) undo.RecordGameObjectEdited(scene, obj, it->second, after, undoLabel);
			}
			if (grouped) undo.EndGroup();
		}
		return true;
	}

	static void BuildHierarchy(
		const std::vector<std::shared_ptr<GameObject>>& all,
		std::vector<GameObjectTree::Node>& roots,
		std::unordered_map<GameObject*, std::vector<GameObjectTree::Node>>& children)
	{
		roots.clear();
		children.clear();

		std::unordered_map<Transform*, GameObjectTree::Node> byTransform;
		byTransform.reserve(all.size());

		for (int i = 0; i < static_cast<int>(all.size()); ++i)
		{
			GameObject* o = all[i].get();
			if (!o || o->IsDestroyed()) continue;
			byTransform.emplace(&o->GetTransform(), GameObjectTree::Node{ o, i });
		}

		for (int i = 0; i < static_cast<int>(all.size()); ++i)
		{
			GameObject* o = all[i].get();
			if (!o || o->IsDestroyed()) continue;

			Transform* p = o->GetTransform().parent;
			auto it = byTransform.find(p);
			if (p && it != byTransform.end())
			{
				children[it->second.obj].push_back(GameObjectTree::Node{ o, i });
			}
			else
			{
				roots.push_back(GameObjectTree::Node{ o, i });
			}
		}
	}

	static float MeasureTreeNodeWidth_ObjectTree(
		GameObjectTree::Node node,
		const std::unordered_map<GameObject*, std::vector<GameObjectTree::Node>>& children,
		int depth)
	{
		if (!node.obj) return 0.0f;

		const ImGuiStyle& style = ImGui::GetStyle();
		const std::string label = GetDisplayName(node.obj, node.index);
		const float indentWidth = style.IndentSpacing * static_cast<float>((std::max)(0, depth));
		const float nodeDecorationWidth =
			ImGui::GetTreeNodeToLabelSpacing() + style.FramePadding.x * 2.0f + 24.0f;
		float width = indentWidth + nodeDecorationWidth + ImGui::CalcTextSize(label.c_str()).x;

		auto it = children.find(node.obj);
		if (it != children.end())
		{
			for (const auto& child : it->second)
			{
				width = (std::max)(width, MeasureTreeNodeWidth_ObjectTree(child, children, depth + 1));
			}
		}
		return width;
	}

	static float MeasureTreeContentWidth_ObjectTree(
		const std::vector<std::shared_ptr<GameObject>>& all,
		const std::vector<GameObjectTree::Node>& roots,
		const std::unordered_map<GameObject*, std::vector<GameObjectTree::Node>>& children,
		const char* filter)
	{
		float width = 0.0f;
		const ImGuiStyle& style = ImGui::GetStyle();
		const float flatDecorationWidth = style.FramePadding.x * 2.0f + 24.0f;

		if (filter && filter[0] != '\0')
		{
			for (const auto& current : all)
			{
				GameObject* obj = current.get();
				if (!obj || obj->IsDestroyed()) continue;
				const std::string label = GetTypeLabel(obj);
				if (!ContainsCaseInsensitive_ObjectTree(label, filter)) continue;
				width = (std::max)(width, flatDecorationWidth + ImGui::CalcTextSize(label.c_str()).x);
			}
		}
		else
		{
			for (const auto& root : roots)
			{
				width = (std::max)(width, MeasureTreeNodeWidth_ObjectTree(root, children, 0));
			}
		}

		// 末尾がスクロールバーや枠へ密着しないための余白。
		return width + 20.0f;
	}

	static void DrawClippedTreeLabelTooltip_ObjectTree(const std::string& label)
	{
		constexpr float tooltipTextWidth = 420.0f;
		ImGui::BeginTooltip();
		const ImVec2 cursor = ImGui::GetCursorPos();
		ImGui::Dummy(ImVec2(tooltipTextWidth, 0.0f));
		ImGui::SetCursorPos(cursor);
		ImGui::PushTextWrapPos(cursor.x + tooltipTextWidth);
		ImGui::TextUnformatted(label.c_str());
		ImGui::PopTextWrapPos();
		ImGui::EndTooltip();
	}

	static void DrawNodeRecursive(
		BaseScene* scene,
		GameObjectTree::Node n,
		GameObjectTree* self,
		std::unordered_map<GameObject*, std::vector<GameObjectTree::Node>>& children,
		GameObject*& selectionAnchor,
		std::vector<GameObject*>& visibleOrderCurrent,
		const std::vector<GameObject*>& visibleOrderPrevious)
	{
		auto itChild = children.find(n.obj);
		const bool hasChild = (itChild != children.end() && !itChild->second.empty());

		ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanFullWidth;
		flags |= hasChild ? 0 : ImGuiTreeNodeFlags_Leaf;
		flags |= ImGuiTreeNodeFlags_OpenOnArrow;
		if (EditorSelection::IsGameObjectSelected(n.obj)) flags |= ImGuiTreeNodeFlags_Selected;

		visibleOrderCurrent.push_back(n.obj);
		std::string label = GetDisplayName(n.obj, n.index);
		const float labelAvailable = (std::max)(
			32.0f,
			ImGui::GetContentRegionAvail().x - ImGui::GetTreeNodeToLabelSpacing() - ImGui::GetStyle().FramePadding.x * 2.0f);
		const bool labelClipped = ImGui::CalcTextSize(label.c_str()).x > labelAvailable;
		const bool opened = ImGui::TreeNodeEx((void*)n.obj, flags, "%s", label.c_str());
		const bool nodeHovered = ImGui::IsItemHovered();

		if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && self)
		{
			SelectGameObjectFromTree(self, n.obj, selectionAnchor, visibleOrderCurrent, visibleOrderPrevious);
		}

		// ツリー表示用の補助処理。
		if (ImGui::BeginDragDropSource())
		{
			GameObjectDragPayload_ObjectTree payload{};
			payload.object = n.obj;
			payload.scene = scene;
			payload.sceneSerial = SceneManager::Instance().GetSceneChangeSerial();
			ImGui::SetDragDropPayload("DND_GO", &payload, sizeof(payload));
			std::string ddLabel = GetTypeLabel(n.obj);
			ImGui::Text("%s", ddLabel.c_str());
			ImGui::EndDragDropSource();
		}

		if (ImGui::BeginDragDropTarget())
		{
			if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("DND_GO"))
			{
				if (payload->DataSize == static_cast<int>(sizeof(GameObjectDragPayload_ObjectTree)))
				{
					const auto& drag = *static_cast<const GameObjectDragPayload_ObjectTree*>(payload->Data);
					if (IsCurrentDragPayload_ObjectTree(drag, scene) &&
						ReparentKeepWorldAndCenter_ObjectTree(scene, SceneManager::Instance().GetGameObjects(), drag.object, n.obj, "Reparent GameObject"))
					{
						if (self) self->MarkHierarchyDirty();
					}
				}
			}
			ImGui::EndDragDropTarget();
		}

		if (nodeHovered && labelClipped && !ImGui::IsMouseDragging(ImGuiMouseButton_Left))
		{
			DrawClippedTreeLabelTooltip_ObjectTree(label);
		}

		if (opened)
		{
			if (hasChild)
			{
				for (auto& c : itChild->second)
				{
					DrawNodeRecursive(scene, c, self, children, selectionAnchor, visibleOrderCurrent, visibleOrderPrevious);
				}
			}
			ImGui::TreePop();
		}
	}
}

void GameObjectTree::Init()
{
}

void GameObjectTree::PreDraw()
{
}

void GameObjectTree::DrawContextMenuContents(GameObject* obj)
{
	BaseScene* scene = SceneManager::Instance().GetCurrentScene();
	if (!IsGameObjectAliveInScene_ObjectTree(scene, obj))
	{
		ImGui::TextDisabled("選択中のGameObjectは利用できません。");
		return;
	}

	SetSelected(obj);
	ImGui::TextUnformatted(GetTypeLabel(obj).c_str());
	ImGui::Separator();

	const bool hasParent = obj->GetTransform().parent != nullptr;
	if (ImGui::MenuItem("親から切り離す###Detach From Parent", nullptr, false, hasParent))
	{
		ReparentKeepWorldAndCenter_ObjectTree(scene, SceneManager::Instance().GetGameObjects(), obj, nullptr, "Detach GameObject Parent");
		MarkHierarchyDirty();
	}

	if (ImGui::MenuItem("削除###Delete"))
	{
		const Json before = scene->CaptureEditorGameObjectSnapshot(obj);
		if (scene->DeleteEditorGameObject(obj))
		{
			EditorUndoRedo::Instance().RecordGameObjectDeleted(scene, obj, before, "Delete GameObject");
			EditorSelection::ClearIfSelected(obj);
			SetSelected(nullptr);
			MarkHierarchyDirty();
		}
	}
}

namespace
{
	// Object Tree ウィンドウの入力状態 (ウィンドウは1つなのでファイル内で持つ)。
	std::string g_objectTreeStatus;
	char g_objectTreeFilter[128] = {};
}

void GameObjectTree::DrawUI()
{
	auto& all = SceneManager::Instance().GetGameObjects();
	BaseScene* scene = SceneManager::Instance().GetCurrentScene();
	SyncSelectionWithScene(scene, all);

	ImGui::SetNextWindowSize(ImVec2(520.0f, 680.0f), ImGuiCond_FirstUseEver);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(420.0f, 260.0f));
	const bool windowVisible = ImGui::Begin("オブジェクトツリー（GameObject）###Object Tree (GameObject)");
	ImGui::PopStyleVar();
	if (!windowVisible)
	{
		ImGui::End();
		return;
	}

	DropStaleSelection(all);
	ImGui::TextDisabled("GameObject数: %d", static_cast<int>(all.size()));

	if (scene && EditorSelection::GetSelectionCount() > 0 && IsDeleteShortcutPressed_ObjectTree())
		DeleteSelectedGameObject_ObjectTree(this, scene, g_objectTreeStatus);
	if (!g_objectTreeStatus.empty())
		ImGui::TextDisabled("%s", g_objectTreeStatus.c_str());

	if (scene && ImGui::CollapsingHeader("作成・削除###Create / Delete", ImGuiTreeNodeFlags_DefaultOpen))
		DrawCreateDeleteSection(scene);

	ImGui::Separator();
	ImGui::SetNextItemWidth(-1.0f);
	if (ImGui::InputTextWithHint("##go_tree_filter", "Search GameObject", g_objectTreeFilter, IM_ARRAYSIZE(g_objectTreeFilter)))
	{
		// Filter変更前の表示順をShift範囲へ使わない。
		m_selectionAnchor = nullptr;
		m_visibleOrderCurrent.clear();
		m_visibleOrderPrevious.clear();
	}

	std::vector<GameObjectTree::Node> roots;
	std::unordered_map<GameObject*, std::vector<GameObjectTree::Node>> children;
	BuildHierarchy(all, roots, children);
	DrawSelectionSummary();

	m_visibleOrderCurrent.clear();
	const float treeAvailableWidth = ImGui::GetContentRegionAvail().x;
	const float treeRequiredWidth = MeasureTreeContentWidth_ObjectTree(all, roots, children, g_objectTreeFilter);
	if (treeRequiredWidth > treeAvailableWidth)
		ImGui::SetNextWindowContentSize(ImVec2(treeRequiredWidth, 0.0f));
	ImGui::BeginChild("##gameobject_tree_body", ImVec2(0.0f, 0.0f), true, ImGuiWindowFlags_HorizontalScrollbar);
	// 横スクロール位置はImGuiへ任せる。BeginChild直後はScrollMaxXがまだ
	// 前フレームの内容を反映していない場合があり、ここで補正すると左端へ戻る。
	if (g_objectTreeFilter[0] != '\0')
		DrawFilteredList(all);
	else
		DrawHierarchyTree(scene, all, roots, children);
	ImGui::EndChild();
	m_visibleOrderPrevious = m_visibleOrderCurrent;

	ImGui::End();
}

// Scene が切り替わったら選択状態を捨て、初めて扱う Scene では描画を持たない親のピボットを合わせる。
void GameObjectTree::SyncSelectionWithScene(BaseScene* scene, std::vector<std::shared_ptr<GameObject>>& all)
{
	const uint64_t sceneSerial = SceneManager::Instance().GetSceneChangeSerial();
	if (m_selectionScene != scene || m_selectionSceneSerial != sceneSerial)
	{
		m_selectionScene = scene;
		m_selectionSceneSerial = sceneSerial;
		m_selectionAnchor = nullptr;
		m_visibleOrderCurrent.clear();
		m_visibleOrderPrevious.clear();
		m_selected = nullptr;
		m_parentPivotScene = nullptr;
	}
	// ウィンドウを折りたたんでいても、EditorでSceneを初めて扱う時に
	// 描画を持たない親のピボットを子の中央へ一度だけ合わせる。
	if (scene && !ImGuiManager::Instance().GetPlayMode() && m_parentPivotScene != scene)
	{
		CenterExistingUndrawnParents_ObjectTree(all);
		m_parentPivotScene = scene;
	}
}

// 消えた・破棄された GameObject を選択と範囲選択の起点から外す。
void GameObjectTree::DropStaleSelection(const std::vector<std::shared_ptr<GameObject>>& all)
{
	const auto findObject = [&](const GameObject* target)
	{
		return std::find_if(all.begin(), all.end(), [&](const std::shared_ptr<GameObject>& sp) { return sp && sp.get() == target; });
	};
	if (m_selected)
	{
		const auto it = findObject(m_selected);
		bool stale = false;
		if (it == all.end())
		{
			// 生成待ちの GameObject はまだ一覧に無いだけなので残す。
			BaseScene* curScene = SceneManager::Instance().GetCurrentScene();
			stale = !curScene || !curScene->IsPendingObject(m_selected);
		}
		else
		{
			stale = (*it)->IsDestroyed();
		}
		if (stale)
		{
			EditorSelection::ClearIfSelected(m_selected);
			m_selected = nullptr;
		}
	}
	if (m_selectionAnchor)
	{
		const auto anchorIt = findObject(m_selectionAnchor);
		if (anchorIt == all.end() || (*anchorIt)->IsDestroyed()) m_selectionAnchor = nullptr;
	}
}

// 登録済み GameObject の種類を Category で絞って生成する。選択中があれば削除ボタンも出す。
void GameObjectTree::DrawCreateDeleteSection(BaseScene* scene)
{
	static int s_categoryIndex = 0;
	static int s_typeIndex = 0;
	static std::string s_prevCat;

	const auto allEntries = GameObjectFactory::Get().List();
	if (allEntries.empty())
	{
		ImGui::TextDisabled("作成不可: 登録済みGameObjectがありません。");
	}
	else
	{
		const bool hasEmptyCategory = std::any_of(allEntries.begin(), allEntries.end(),
			[](const GameObjectFactory::Entry& e) { return e.category.empty(); });
		std::vector<std::string> catUI;
		catUI.emplace_back("(all)");
		for (auto& c : GameObjectFactory::Get().Categories()) catUI.emplace_back(c);
		if (hasEmptyCategory) catUI.emplace_back("(none)");
		s_categoryIndex = std::clamp(s_categoryIndex, 0, static_cast<int>(catUI.size()) - 1);

		std::vector<const char*> catNames;
		catNames.reserve(catUI.size());
		for (auto& s : catUI) catNames.push_back(s.c_str());
		ImGui::SetNextItemWidth(180.0f);
		ImGui::Combo("カテゴリ###Category", &s_categoryIndex, catNames.data(), static_cast<int>(catNames.size()));
		ImGui::SameLine();

		const std::string& selectedCat = catUI[static_cast<size_t>(s_categoryIndex)];
		if (selectedCat != s_prevCat)
		{
			s_typeIndex = 0;
			s_prevCat = selectedCat;
		}

		std::vector<const GameObjectFactory::Entry*> types;
		types.reserve(allEntries.size());
		for (const auto& e : allEntries)
		{
			const bool catMatch = selectedCat == "(all)" ||
				(selectedCat == "(none)" ? e.category.empty() : e.category == selectedCat);
			if (catMatch) types.push_back(&e);
		}
		std::sort(types.begin(), types.end(), [](const auto* a, const auto* b) { return a->key < b->key; });

		if (types.empty())
		{
			ImGui::TextDisabled("種類: empty");
		}
		else
		{
			s_typeIndex = std::clamp(s_typeIndex, 0, static_cast<int>(types.size()) - 1);
			std::vector<const char*> typeNames;
			typeNames.reserve(types.size());
			for (const auto* e : types) typeNames.push_back(e->key.c_str());
			ImGui::SetNextItemWidth(220.0f);
			ImGui::Combo("種類###Type", &s_typeIndex, typeNames.data(), static_cast<int>(typeNames.size()));
			ImGui::SameLine();
			if (ImGui::Button("追加###Add"))
			{
				if (GameObject* created = scene->CreateEditorGameObject(types[static_cast<size_t>(s_typeIndex)]->key))
				{
					m_selected = created;
					EditorSelection::SelectGameObject(m_selected);
					EditorUndoRedo::Instance().RecordGameObjectCreated(m_selected);
				}
			}
		}
	}

	if (EditorSelection::GetSelectionCount() > 0)
	{
		ImGui::SameLine();
		if (ImGui::Button("選択項目を削除###Delete Selected"))
			DeleteSelectedGameObject_ObjectTree(this, scene, g_objectTreeStatus);
	}
}

// 下部の選択表示で大きな空白を予約しない。必要な情報はツリー上部にまとめる。
void GameObjectTree::DrawSelectionSummary()
{
	const size_t selectedCount = EditorSelection::GetSelectionCount();
	if (selectedCount == 0)
	{
		ImGui::TextDisabled("選択なし");
		return;
	}
	ImGui::Text("選択中: %dオブジェクト", static_cast<int>(selectedCount));
	if (m_selected && EditorSelection::IsGameObjectSelected(m_selected))
	{
		const auto wp = m_selected->GetTransform().GetWorldPosition();
		const std::string selLabel = GetTypeLabel(m_selected);
		const bool isPrimary =
			EditorSelection::GetKind() == EditorSelection::Kind::GameObject &&
			EditorSelection::GetGameObject() == m_selected;
		ImGui::SameLine();
		ImGui::TextDisabled("%s: %s / 位置: %.2f, %.2f, %.2f",
			isPrimary ? "Primary" : "Selected GO", selLabel.c_str(), wp.x, wp.y, wp.z);
	}
	ImGui::TextDisabled("Shift＋クリック: 範囲選択 / Ctrl＋クリック: 追加・解除");
}

// 検索中は階層を崩して、名前が一致した GameObject を平らに並べる。
void GameObjectTree::DrawFilteredList(const std::vector<std::shared_ptr<GameObject>>& all)
{
	int visible = 0;
	for (const auto& sp : all)
	{
		GameObject* obj = sp.get();
		if (!obj || obj->IsDestroyed()) continue;
		const std::string typeLabel = GetTypeLabel(obj);
		if (!ContainsCaseInsensitive_ObjectTree(typeLabel, g_objectTreeFilter)) continue;
		++visible;
		m_visibleOrderCurrent.push_back(obj);
		ImGui::PushID(obj);
		if (ImGui::Selectable(typeLabel.c_str(), EditorSelection::IsGameObjectSelected(obj)))
		{
			SelectGameObjectFromTree(this, obj, m_selectionAnchor, m_visibleOrderCurrent, m_visibleOrderPrevious);
		}
		const bool clipped = ImGui::CalcTextSize(typeLabel.c_str()).x >
			(ImGui::GetItemRectSize().x - ImGui::GetStyle().FramePadding.x * 2.0f);
		if (clipped && ImGui::IsItemHovered() && !ImGui::IsMouseDragging(ImGuiMouseButton_Left))
		{
			DrawClippedTreeLabelTooltip_ObjectTree(typeLabel);
		}
		ImGui::PopID();
	}
	if (visible == 0) ImGui::TextDisabled("一致するGameObjectはありません。");
}

// 親子階層のツリー。何も無い所へドロップすると親から外す。
void GameObjectTree::DrawHierarchyTree(BaseScene* scene, std::vector<std::shared_ptr<GameObject>>& all,
	std::vector<Node>& roots, std::unordered_map<GameObject*, std::vector<Node>>& children)
{
	if (ImGui::BeginDragDropTarget())
	{
		if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("DND_GO"))
		{
			if (payload->DataSize == static_cast<int>(sizeof(GameObjectDragPayload_ObjectTree)))
			{
				const auto& drag = *static_cast<const GameObjectDragPayload_ObjectTree*>(payload->Data);
				if (IsCurrentDragPayload_ObjectTree(drag, scene) &&
					ReparentKeepWorldAndCenter_ObjectTree(scene, all, drag.object, nullptr, "Detach GameObject Parent"))
				{
					MarkHierarchyDirty();
				}
			}
		}
		ImGui::EndDragDropTarget();
	}

	for (auto& r : roots)
	{
		DrawNodeRecursive(scene, r, this, children, m_selectionAnchor, m_visibleOrderCurrent, m_visibleOrderPrevious);
	}
}
