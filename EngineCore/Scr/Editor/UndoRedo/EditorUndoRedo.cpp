#include "EditorUndoRedo.h"

#include <exception>

#include "Framework/Core/Logger.h"
#include "Framework/Data/CsvTable.h"
#include "Editor/Selection/EditorSelection.h"
#include "Editor/ImGuiManager.h"
#include "Editor/GameScreen/GameScreen.h"

namespace
{
	static bool IsCtrlDown()
	{
		return KEY.ButtonPush(VK_CONTROL) || KEY.ButtonPush(VK_LCONTROL) || KEY.ButtonPush(VK_RCONTROL);
	}

	static bool IsShiftDown()
	{
		return KEY.ButtonPush(VK_SHIFT) || KEY.ButtonPush(VK_LSHIFT) || KEY.ButtonPush(VK_RSHIFT);
	}

	static bool AnyMouseClicked(const ImGuiIO& io)
	{
		for (int i = 0; i < IM_ARRAYSIZE(io.MouseClicked); ++i)
		{
			if (io.MouseClicked[i]) return true;
		}
		return false;
	}

	static bool AnyMouseDown(const ImGuiIO& io)
	{
		for (int i = 0; i < IM_ARRAYSIZE(io.MouseDown); ++i)
		{
			if (io.MouseDown[i]) return true;
		}
		return false;
	}

	static bool IsMouseInsideGameViewport(const ImGuiIO& io)
	{
		auto gameScreen = ImGuiManager::Instance().GetEditor<GameScreen>();
		if (!gameScreen || !gameScreen->HasValidViewport()) return false;
		const auto& viewport = gameScreen->GetViewportRect();
		const ImVec2 mouse = io.MousePos;
		const bool inside =
			std::isfinite(mouse.x) && std::isfinite(mouse.y) &&
			mouse.x >= viewport.x && mouse.y >= viewport.y &&
			mouse.x <= viewport.x + viewport.width &&
			mouse.y <= viewport.y + viewport.height;
		return viewport.hovered || inside;
	}

	static bool IsGameObjectAliveInScene_Undo(BaseScene* scene, GameObject* target)
	{
		if (!scene || !target) return false;
		for (const auto& current : scene->GetGameObjects())
		{
			if (current && current.get() == target) return !current->IsDestroyed();
		}
		return scene->IsPendingObject(target) && !target->IsDestroyed();
	}

	static bool AnyKeyboardEditKeyPressed()
	{
		return KEY.ButtonOne(VK_BACK) ||
			KEY.ButtonOne(VK_DELETE) ||
			KEY.ButtonOne(VK_RETURN) ||
			KEY.ButtonOne(VK_SPACE) ||
			KEY.ButtonOne(VK_TAB) ||
			(IsCtrlDown() && (KEY.ButtonOne('V') || KEY.ButtonOne('X')));
	}

	static uint64_t PackEntityKey(ECS::Entity entity)
	{
		return (static_cast<uint64_t>(entity.generation) << 32) |
			static_cast<uint64_t>(entity.index);
	}

	static bool ReadEntityJson(const Json& json, ECS::Entity& out)
	{
		out = {};
		if (!json.is_object()) return false;
		out.index = json.value("index", UINT32_MAX);
		out.generation = json.value("generation", 0u);
		return out.IsValid();
	}

	static bool RemapDetachedEcsChildren(
		Json& snapshot,
		const std::unordered_map<uint64_t, ECS::Entity>& restoredEntities)
	{
		if (!snapshot.is_object() || restoredEntities.empty()) return false;
		if (snapshot.value("format", "") != "editorECSObjectSet") return false;
		if (!snapshot.contains("detachedChildren") || !snapshot["detachedChildren"].is_array()) return false;

		bool changed = false;
		for (Json& childSnapshot : snapshot["detachedChildren"])
		{
			if (!childSnapshot.is_object() ||
				!childSnapshot.contains("object") ||
				!childSnapshot["object"].is_object())
			{
				continue;
			}

			Json& objectJson = childSnapshot["object"];
			if (!objectJson.contains("entity")) continue;

			ECS::Entity oldEntity{};
			if (!ReadEntityJson(objectJson["entity"], oldEntity)) continue;

			const auto it = restoredEntities.find(PackEntityKey(oldEntity));
			if (it == restoredEntities.end() || !it->second.IsValid()) continue;

			objectJson["entity"] = {
				{ "index", it->second.index },
				{ "generation", it->second.generation }
			};
			changed = true;
		}

		return changed;
	}

}

EditorUndoRedo& EditorUndoRedo::Instance()
{
	static EditorUndoRedo instance;
	return instance;
}

void EditorUndoRedo::BeginFrame(bool active)
{
	RefreshSceneIdentity(active);

	if (!active || m_restoring || !IsCurrentSceneReady())
	{
		CancelTransaction();
		return;
	}

	// Play中は編集内容の追跡だけ行い、Ctrl+Z/YでRuntime状態へUndoを掛けない。
	if (!ImGuiManager::Instance().GetPlayMode() && ShortcutAllowed() && IsCtrlDown())
	{
		if (KEY.ButtonOne('Z'))
		{
			if (IsShiftDown()) Redo();
			else Undo();
			return;
		}
		if (KEY.ButtonOne('Y'))
		{
			Redo();
			return;
		}
	}

	if (!m_transactionActive && ShouldStartTransactionFromInput())
	{
		BeginTransaction("Edit Object");
	}
}

void EditorUndoRedo::EndFrame(bool active)
{
	if (!active || m_restoring)
	{
		CancelTransaction();
		return;
	}

	if (!m_transactionActive)
	{
		return;
	}

	const ImGuiIO& io = ImGui::GetIO();
	const bool anyItemActive = ImGui::IsAnyItemActive();
	const bool anyMouseDown = AnyMouseDown(io);

	if (!anyItemActive && !anyMouseDown)
	{
		CommitTransactionIfChanged();
	}
}

void EditorUndoRedo::DrawDebugUI()
{
	ImGui::Separator();
	ImGui::Text("元に戻す/やり直す: %d / %d",
		static_cast<int>(CountOperations(m_undo)),
		static_cast<int>(CountOperations(m_redo)));
	ImGui::SameLine();
	ImGui::TextDisabled("Ctrl+Z / Ctrl+Y / Ctrl+Shift+Z");

	if (ImGui::SmallButton("元に戻す###Undo"))
	{
		Undo();
	}
	ImGui::SameLine();
	if (ImGui::SmallButton("やり直し###Redo"))
	{
		Redo();
	}
	ImGui::SameLine();
	if (ImGui::SmallButton("履歴を削除###Clear History"))
	{
		Clear();
		m_status = "Undo history cleared.";
	}

	Target current = GetCurrentTarget();
	ImGui::TextDisabled("対象: %s", TargetKindLabel(current.kind));
	if (!m_undo.empty())
	{
		const Entry& e = m_undo.back();
		const std::string& displayLabel = (e.groupId != 0 && !e.groupLabel.empty()) ? e.groupLabel : e.label;
		ImGui::TextDisabled("次の元に戻す操作: %s / %s", EntryKindLabel(e.entryKind), displayLabel.c_str());
	}

	const double mb = static_cast<double>(m_totalBytes) / (1024.0 * 1024.0);
	ImGui::TextDisabled("履歴メモリ: %.2f MB / %.0f MB", mb, static_cast<double>(kMaxUndoBytes) / (1024.0 * 1024.0));
	if (!m_status.empty())
	{
		ImGui::TextWrapped("%s", m_status.c_str());
	}
}

bool EditorUndoRedo::Undo()
{
	CancelTransaction();

	if (m_undo.empty())
	{
		m_status = "Undo: history is empty.";
		return false;
	}

	const uint64_t groupId = m_undo.back().groupId;
	std::vector<Entry> entries;
	do
	{
		entries.push_back(std::move(m_undo.back()));
		m_totalBytes -= entries.back().bytes;
		m_undo.pop_back();
	}
	while (groupId != 0 && !m_undo.empty() && m_undo.back().groupId == groupId);

	if (groupId != 0)
	{
		// Group操作のUndo結果だけを選択状態へ戻す。
		// 別Objectを後から選んでいても、復元対象へ混ざらないよう最初に空にする。
		EditorSelection::Clear();
	}

	m_restoring = true;
	size_t restoredCount = 0;
	std::unordered_map<uint64_t, ECS::Entity> restoredEcsEntities;
	for (Entry& entry : entries)
	{
		const ECS::Entity oldEcsEntity = entry.target.entity;
		if (groupId != 0 &&
			entry.entryKind == EntryKind::Delete &&
			entry.target.kind == TargetKind::ECSObject &&
			!restoredEcsEntities.empty() &&
			!entry.beforeJson.empty())
		{
			try
			{
				Json snapshot = Json::parse(entry.beforeJson);
				if (RemapDetachedEcsChildren(snapshot, restoredEcsEntities))
				{
					entry.beforeJson = snapshot.dump();
					entry.bytes = entry.beforeJson.size() + entry.afterJson.size();
				}
			}
			catch (...)
			{
				// RestoreEntryState側で元のSnapshotエラーとして扱う。
			}
		}

		if (!RestoreEntryState(entry, true)) break;
		if (groupId != 0 &&
			entry.entryKind == EntryKind::Delete &&
			entry.target.kind == TargetKind::ECSObject &&
			oldEcsEntity.IsValid() &&
			entry.target.entity.IsValid())
		{
			restoredEcsEntities[PackEntityKey(oldEcsEntity)] = entry.target.entity;
		}
		++restoredCount;
	}
	m_restoring = false;

	if (restoredCount != entries.size())
	{
		// 途中失敗時は、適用済み分だけRedo方向へ戻して可能な限り元状態へ復帰する。
		m_restoring = true;
		for (size_t i = restoredCount; i > 0; --i)
		{
			RestoreEntryState(entries[i - 1], false);
		}
		m_restoring = false;

		for (auto it = entries.rbegin(); it != entries.rend(); ++it)
		{
			m_totalBytes += it->bytes;
			m_undo.push_back(std::move(*it));
		}
		m_status = "Undo failed. Target was changed externally, scene changed, or snapshot was invalid.";
		return false;
	}

	for (Entry& entry : entries)
	{
		m_totalBytes += entry.bytes;
		m_redo.push_back(std::move(entry));
	}

	if (groupId != 0 && !m_redo.empty() && !m_redo.back().groupLabel.empty())
	{
		m_status = "Undo applied: " + m_redo.back().groupLabel;
	}
	else
	{
		m_status = "Undo applied.";
	}
	++m_contentRevision;
	return true;
}

bool EditorUndoRedo::Redo()
{
	CancelTransaction();

	if (m_redo.empty())
	{
		m_status = "Redo: history is empty.";
		return false;
	}

	const uint64_t groupId = m_redo.back().groupId;
	std::vector<Entry> entries;
	do
	{
		entries.push_back(std::move(m_redo.back()));
		m_totalBytes -= entries.back().bytes;
		m_redo.pop_back();
	}
	while (groupId != 0 && !m_redo.empty() && m_redo.back().groupId == groupId);

	if (groupId != 0)
	{
		EditorSelection::Clear();
	}

	m_restoring = true;
	size_t restoredCount = 0;
	for (Entry& entry : entries)
	{
		if (!RestoreEntryState(entry, false)) break;
		++restoredCount;
	}
	m_restoring = false;

	if (restoredCount != entries.size())
	{
		// 途中失敗時は、適用済み分だけUndo方向へ戻して可能な限り元状態へ復帰する。
		m_restoring = true;
		for (size_t i = restoredCount; i > 0; --i)
		{
			RestoreEntryState(entries[i - 1], true);
		}
		m_restoring = false;

		for (auto it = entries.rbegin(); it != entries.rend(); ++it)
		{
			m_totalBytes += it->bytes;
			m_redo.push_back(std::move(*it));
		}
		m_status = "Redo failed. Target was changed externally, scene changed, or snapshot was invalid.";
		return false;
	}

	for (Entry& entry : entries)
	{
		m_totalBytes += entry.bytes;
		m_undo.push_back(std::move(entry));
	}
	TrimHistory();

	if (groupId != 0 && !m_undo.empty() && !m_undo.back().groupLabel.empty())
	{
		m_status = "Redo applied: " + m_undo.back().groupLabel;
	}
	else
	{
		m_status = "Redo applied.";
	}
	++m_contentRevision;
	return true;
}

void EditorUndoRedo::MarkExternalContentChanged()
{
	++m_contentRevision;
}

std::vector<EditorUndoRedo::EcsTransformEditPatch>
EditorUndoRedo::CaptureEcsTransformEditPatchesSince(uint64_t recordSerial, BaseScene* scene) const
{
	std::vector<EcsTransformEditPatch> out;
	if (!scene || SceneManager::Instance().GetCurrentScene() != scene) return out;

	const auto& objects = scene->GetECSGameObjects();
	std::unordered_map<size_t, Json> latestByOrdinal;

	for (const Entry& entry : m_undo)
	{
		if (entry.recordSerial <= recordSerial) continue;
		if (entry.entryKind != EntryKind::Edit || entry.target.kind != TargetKind::ECSObject) continue;
		if (entry.target.scenePtr != scene || entry.afterJson.empty()) continue;

		size_t ordinal = static_cast<size_t>(-1);
		for (size_t i = 0; i < objects.size(); ++i)
		{
			if (objects[i].Handle() == entry.target.entity)
			{
				ordinal = i;
				break;
			}
		}
		if (ordinal == static_cast<size_t>(-1)) continue;

		auto extractTransform = [](const std::string& dump, Json& outData) -> bool
		{
			outData = Json::object();
			Json snapshot = Json::parse(dump, nullptr, false);
			if (!snapshot.is_object() || snapshot.value("format", "") != "editorECSObject") return false;
			auto objIt = snapshot.find("object");
			if (objIt == snapshot.end() || !objIt->is_object()) return false;
			auto compsIt = objIt->find("components");
			if (compsIt == objIt->end() || !compsIt->is_array()) return false;
			for (const Json& comp : *compsIt)
			{
				if (!comp.is_object() || comp.value("type", "") != "TransformComponent") continue;
				auto dataIt = comp.find("data");
				if (dataIt == comp.end() || !dataIt->is_object()) return false;
				outData = *dataIt;
				return true;
			}
			return false;
		};

		Json beforeTransform = Json::object();
		Json afterTransform = Json::object();
		if (!extractTransform(entry.beforeJson, beforeTransform) ||
			!extractTransform(entry.afterJson, afterTransform)) continue;
		// Light/Colliderなど別Componentだけを編集したentryでは、Runtime移動中のTransformを
		// 誤ってEditorへ持ち帰らない。Transform自体が明示変更された時だけ保存する。
		if (beforeTransform == afterTransform) continue;
		latestByOrdinal[ordinal] = std::move(afterTransform);
	}

	out.reserve(latestByOrdinal.size());
	for (auto& [ordinal, data] : latestByOrdinal)
	{
		EcsTransformEditPatch patch;
		patch.ecsObjectOrdinal = ordinal;
		patch.transformData = std::move(data);
		out.push_back(std::move(patch));
	}
	std::sort(out.begin(), out.end(), [](const EcsTransformEditPatch& a, const EcsTransformEditPatch& b)
	{
		return a.ecsObjectOrdinal < b.ecsObjectOrdinal;
	});
	return out;
}

void EditorUndoRedo::Clear()
{
	CancelTransaction();
	m_undo.clear();
	m_redo.clear();
	m_activeGroupId = 0;
	m_activeGroupLabel.clear();
	m_totalBytes = 0;
}

void EditorUndoRedo::CancelPendingTransaction()
{
	CancelTransaction();
}

bool EditorUndoRedo::BeginGroup(const char* label)
{
	CancelTransaction();
	if (m_activeGroupId != 0) return false;

	m_activeGroupId = m_nextGroupId++;
	if (m_nextGroupId == 0) m_nextGroupId = 1;
	m_activeGroupLabel = (label && label[0]) ? label : "Grouped Editor Operation";
	return true;
}

void EditorUndoRedo::EndGroup()
{
	m_activeGroupId = 0;
	m_activeGroupLabel.clear();
	TrimHistory();
}

bool EditorUndoRedo::RecordGameObjectCreated(GameObject* obj, const char* label)
{
	CancelTransaction();
	if (!obj || !IsCurrentSceneReady()) return false;

	BaseScene* scene = SceneManager::Instance().GetCurrentScene();
	Target target;
	target.kind = TargetKind::GameObject;
	target.scenePtr = scene;
	target.sceneId = SceneManager::Instance().GetCurrentSceneId();
	target.gameObject = obj;

	std::string after = CaptureTargetDump(target);
	if (after.empty()) return false;

	Entry entry;
	entry.entryKind = EntryKind::Create;
	entry.target = target;
	entry.label = label ? label : "Create GameObject";
	entry.afterJson = std::move(after);
	entry.includeChildren = false;
	entry.bytes = entry.afterJson.size();
	PushUndo(std::move(entry));
	m_status = "Undo point recorded: create GameObject.";
	return true;
}

bool EditorUndoRedo::RecordGameObjectDeleted(BaseScene* scene, GameObject* oldObject, const Json& beforeJson, const char* label)
{
	CancelTransaction();
	if (!scene || beforeJson.is_null() || beforeJson.empty()) return false;
	if (SceneManager::Instance().GetCurrentScene() != scene) return false;

	Entry entry;
	entry.entryKind = EntryKind::Delete;
	entry.target.kind = TargetKind::GameObject;
	entry.target.scenePtr = scene;
	entry.target.sceneId = SceneManager::Instance().GetCurrentSceneId();
	entry.target.gameObject = oldObject;
	entry.label = label ? label : "Delete GameObject";
	entry.beforeJson = beforeJson.dump();
	entry.includeChildren = false;
	entry.bytes = entry.beforeJson.size();
	PushUndo(std::move(entry));
	m_status = "Undo point recorded: delete GameObject.";
	return true;
}

bool EditorUndoRedo::RecordGameObjectEdited(BaseScene* scene, GameObject* obj, const Json& beforeJson, const Json& afterJson, const char* label)
{
	CancelTransaction();
	if (!scene || !obj || beforeJson.is_null() || afterJson.is_null() || beforeJson.empty() || afterJson.empty()) return false;
	if (SceneManager::Instance().GetCurrentScene() != scene) return false;
	std::string beforeDump = beforeJson.dump();
	std::string afterDump = afterJson.dump();
	if (beforeDump == afterDump) return false;

	Entry entry;
	entry.entryKind = EntryKind::Edit;
	entry.target.kind = TargetKind::GameObject;
	entry.target.scenePtr = scene;
	entry.target.sceneId = SceneManager::Instance().GetCurrentSceneId();
	entry.target.gameObject = obj;
	entry.label = label ? label : "Edit GameObject";
	entry.beforeJson = std::move(beforeDump);
	entry.afterJson = std::move(afterDump);
	entry.includeChildren = false;
	entry.bytes = entry.beforeJson.size() + entry.afterJson.size();
	PushUndo(std::move(entry));
	m_status = "Undo point recorded: edit GameObject.";
	return true;
}

bool EditorUndoRedo::RecordECSObjectCreated(ECS::Entity root, bool includeChildren, const char* label)
{
	CancelTransaction();
	if (!root.IsValid() || !IsCurrentSceneReady()) return false;

	BaseScene* scene = SceneManager::Instance().GetCurrentScene();
	std::string after = CaptureECSObjectSetDump(scene, root, includeChildren);
	if (after.empty()) return false;

	Entry entry;
	entry.entryKind = EntryKind::Create;
	entry.target.kind = TargetKind::ECSObject;
	entry.target.scenePtr = scene;
	entry.target.sceneId = SceneManager::Instance().GetCurrentSceneId();
	entry.target.entity = root;
	entry.label = label ? label : "Create ECS Object";
	entry.afterJson = std::move(after);
	entry.includeChildren = includeChildren;
	entry.bytes = entry.afterJson.size();
	PushUndo(std::move(entry));
	m_status = "Undo point recorded: create ECS object.";
	return true;
}

bool EditorUndoRedo::RecordECSObjectDeleted(BaseScene* scene, ECS::Entity oldRoot, const Json& beforeJson, const char* label)
{
	CancelTransaction();
	if (!scene || beforeJson.is_null() || beforeJson.empty()) return false;
	if (SceneManager::Instance().GetCurrentScene() != scene) return false;

	Entry entry;
	entry.entryKind = EntryKind::Delete;
	entry.target.kind = TargetKind::ECSObject;
	entry.target.scenePtr = scene;
	entry.target.sceneId = SceneManager::Instance().GetCurrentSceneId();
	entry.target.entity = oldRoot;
	entry.label = label ? label : "Delete ECS Object";
	entry.beforeJson = beforeJson.dump();
	entry.includeChildren = beforeJson.value("includeChildren", true);
	entry.bytes = entry.beforeJson.size();
	PushUndo(std::move(entry));
	m_status = entry.includeChildren
		? "Undo point recorded: delete ECS object with children."
		: "Undo point recorded: delete ECS object only.";
	return true;
}

bool EditorUndoRedo::RecordECSObjectEdited(BaseScene* scene, ECS::Entity entity, const Json& beforeJson, const Json& afterJson, const char* label)
{
	CancelTransaction();
	if (!scene || !entity.IsValid() || beforeJson.is_null() || afterJson.is_null() || beforeJson.empty() || afterJson.empty()) return false;
	if (SceneManager::Instance().GetCurrentScene() != scene) return false;
	std::string beforeDump = beforeJson.dump();
	std::string afterDump = afterJson.dump();
	if (beforeDump == afterDump) return false;

	Entry entry;
	entry.entryKind = EntryKind::Edit;
	entry.target.kind = TargetKind::ECSObject;
	entry.target.scenePtr = scene;
	entry.target.sceneId = SceneManager::Instance().GetCurrentSceneId();
	entry.target.entity = entity;
	entry.label = label ? label : "Edit ECS Object";
	entry.beforeJson = std::move(beforeDump);
	entry.afterJson = std::move(afterDump);
	entry.includeChildren = false;
	entry.bytes = entry.beforeJson.size() + entry.afterJson.size();
	PushUndo(std::move(entry));
	m_status = "Undo point recorded: edit ECS object.";
	return true;
}

bool EditorUndoRedo::RecordCsvTableEdited(const std::string& pathUtf8,
	const std::vector<std::vector<std::string>>& beforeRows,
	const std::vector<std::vector<std::string>>& afterRows,
	const char* label)
{
	CancelTransaction();
	if (m_restoring) return false;

	const std::string path = GameData::CsvDatabase::NormalizePath(pathUtf8);
	if (path.empty()) return false;
	if (beforeRows == afterRows) return false;

	std::string beforeDump = CaptureCsvTableDump(path, beforeRows);
	std::string afterDump = CaptureCsvTableDump(path, afterRows);
	if (beforeDump.empty() || afterDump.empty() || beforeDump == afterDump) return false;

	Entry entry;
	entry.entryKind = EntryKind::Edit;
	entry.target.kind = TargetKind::CsvTable;
	entry.target.scenePtr = SceneManager::Instance().GetCurrentScene();
	entry.target.sceneId = SceneManager::Instance().GetCurrentSceneId();
	entry.target.csvPath = path;
	entry.label = label ? label : "Edit CSV";
	entry.beforeJson = std::move(beforeDump);
	entry.afterJson = std::move(afterDump);
	entry.includeChildren = false;
	entry.bytes = entry.beforeJson.size() + entry.afterJson.size();
	PushUndo(std::move(entry));
	m_status = "Undo point recorded: edit CSV.";
	return true;
}

void EditorUndoRedo::RefreshSceneIdentity(bool active)
{
	// F1でUIを隠した時やHeavy Windowsを一時OFFにしただけでUndo履歴を消さない。
	// 非アクティブ中にSceneが変わっても、次にactiveになったフレームで差分を検出してClearする。
	if (!active) return;

	BaseScene* scene = SceneManager::Instance().GetCurrentScene();
	const SceneId id = SceneManager::Instance().GetCurrentSceneId();

	if (scene != m_scenePtr || id != m_sceneId)
	{
		Clear();
		m_scenePtr = scene;
		m_sceneId = id;
		if (scene)
		{
			m_status = "Scene changed. Undo history reset.";
		}
	}
}

bool EditorUndoRedo::BeginTransaction(const char* label)
{
	if (m_transactionActive || !IsCurrentSceneReady()) return false;

	Target target = GetCurrentTarget();
	if (target.kind == TargetKind::None) return false;

	std::string before = CaptureTargetDump(target);
	if (before.empty()) return false;

	m_transactionActive = true;
	m_transactionTarget = target;
	m_transactionLabel = label ? label : "Edit Object";
	m_transactionBefore = std::move(before);
	return true;
}

void EditorUndoRedo::CancelTransaction()
{
	m_transactionActive = false;
	m_transactionTarget = Target{};
	m_transactionLabel.clear();
	m_transactionBefore.clear();
}

void EditorUndoRedo::CommitTransactionIfChanged()
{
	if (!m_transactionActive) return;

	if (SceneManager::Instance().IsSwitching() ||
		SceneManager::Instance().GetCurrentScene() != m_transactionTarget.scenePtr ||
		SceneManager::Instance().GetCurrentSceneId() != m_transactionTarget.sceneId)
	{
		CancelTransaction();
		Clear();
		m_status = "Scene changed during edit. Undo history reset.";
		return;
	}

	std::string after = CaptureTargetDump(m_transactionTarget);
	if (after.empty() || after == m_transactionBefore)
	{
		CancelTransaction();
		return;
	}

	Entry entry;
	entry.entryKind = EntryKind::Edit;
	entry.target = m_transactionTarget;
	entry.label = m_transactionLabel;
	entry.beforeJson = std::move(m_transactionBefore);
	entry.afterJson = std::move(after);
	entry.includeChildren = false;
	entry.bytes = entry.beforeJson.size() + entry.afterJson.size();

	CancelTransaction();
	PushUndo(std::move(entry));
	m_status = "Undo point recorded.";
}

bool EditorUndoRedo::ShouldStartTransactionFromInput() const
{
	const ImGuiIO& io = ImGui::GetIO();

	// 値変更だけを自動監視する。生成/削除/複製は各ボタン側で明示的にCommandを積む。
	if (AnyMouseClicked(io))
	{
		// Right/Middle are camera navigation everywhere in the editor. Never start an
		// automatic object snapshot from those buttons; a selected Terrain snapshot can
		// contain hundreds of kilobytes and was being rebuilt on repeated camera drags.
		if (io.MouseClicked[ImGuiMouseButton_Right] ||
			io.MouseClicked[ImGuiMouseButton_Middle])
		{
			return false;
		}

		// Raw clicks not owned by ImGui cannot be value edits. This also protects the
		// first frame after a dock/viewport resize, where the cached Game rect may be stale.
		if (!io.WantCaptureMouse) return false;

		// Game viewport operations (terrain brush, transform gizmo and direct selection)
		// record their own compact Undo commands. Generic ECS serialization is forbidden.
		if (IsMouseInsideGameViewport(io)) return false;
		return io.MouseClicked[ImGuiMouseButton_Left];
	}

	// Keyboard capture is broader than text editing and includes camera/game shortcuts.
	// Only an active text field may start the generic transaction path.
	if (io.WantTextInput)
	{
		if (io.InputQueueCharacters.Size > 0) return true;
		if (AnyKeyboardEditKeyPressed()) return true;
	}

	return false;
}

bool EditorUndoRedo::ShortcutAllowed() const
{
	const ImGuiIO& io = ImGui::GetIO();
	if (m_transactionActive) return false;
	if (ImGui::IsAnyItemActive()) return false;
	if (io.WantTextInput) return false;
	return true;
}

EditorUndoRedo::Target EditorUndoRedo::GetCurrentTarget() const
{
	Target target;
	if (!IsCurrentSceneReady()) return target;

	BaseScene* scene = SceneManager::Instance().GetCurrentScene();
	target.scenePtr = scene;
	target.sceneId = SceneManager::Instance().GetCurrentSceneId();

	switch (EditorSelection::GetKind())
	{
	case EditorSelection::Kind::GameObject:
	{
		GameObject* go = EditorSelection::GetGameObject();
		if (IsGameObjectAliveInScene_Undo(scene, go))
		{
			target.kind = TargetKind::GameObject;
			target.gameObject = go;
		}
		break;
	}
	case EditorSelection::Kind::ECS:
	case EditorSelection::Kind::ECSBatchInstance:
	{
		const ECS::Entity e = EditorSelection::GetEcs();
		if (e.IsValid() && scene && scene->GetECS().IsAlive(e))
		{
			target.kind = TargetKind::ECSObject;
			target.entity = e;
		}
		break;
	}
	default:
		break;
	}

	return target;
}

bool EditorUndoRedo::IsSameTarget(const Target& a, const Target& b) const
{
	if (a.kind != b.kind) return false;
	if (a.scenePtr != b.scenePtr) return false;
	if (a.sceneId != b.sceneId) return false;
	if (a.kind == TargetKind::GameObject) return a.gameObject == b.gameObject;
	if (a.kind == TargetKind::ECSObject) return a.entity == b.entity;
	return true;
}

std::string EditorUndoRedo::CaptureTargetDump(const Target& target) const
{
	if (!target.scenePtr || SceneManager::Instance().IsSwitching()) return std::string();
	if (SceneManager::Instance().GetCurrentScene() != target.scenePtr) return std::string();
	if (SceneManager::Instance().GetCurrentSceneId() != target.sceneId) return std::string();

	try
	{
		Json json;
		switch (target.kind)
		{
		case TargetKind::GameObject:
			json = target.scenePtr->CaptureEditorGameObjectSnapshot(target.gameObject);
			break;
		case TargetKind::ECSObject:
			json = target.scenePtr->CaptureEditorECSObjectSnapshot(target.entity);
			break;
		default:
			return std::string();
		}

		if (json.is_null() || json.empty()) return std::string();
		return json.dump();
	}
	catch (const std::exception& e)
	{
		Debug::Logger::Instance().Error("EditorUndoRedo", "Capture target failed: %s", e.what());
	}
	catch (...)
	{
		Debug::Logger::Instance().Error("EditorUndoRedo", "Capture target failed.");
	}
	return std::string();
}

std::string EditorUndoRedo::CaptureECSObjectSetDump(BaseScene* scene, ECS::Entity root, bool includeChildren) const
{
	if (!scene || !root.IsValid()) return std::string();
	if (SceneManager::Instance().IsSwitching()) return std::string();
	if (SceneManager::Instance().GetCurrentScene() != scene) return std::string();
	try
	{
		Json json = Json::object();
		json["version"] = 1;
		json["format"] = "editorECSObjectSet";
		json["includeChildren"] = includeChildren;
		json["set"] = scene->SaveECSObjectJson(root, includeChildren);
		if (!json["set"].is_object() || json["set"].empty()) return std::string();
		return json.dump();
	}
	catch (const std::exception& e)
	{
		Debug::Logger::Instance().Error("EditorUndoRedo", "Capture ECS set failed: %s", e.what());
	}
	catch (...)
	{
		Debug::Logger::Instance().Error("EditorUndoRedo", "Capture ECS set failed.");
	}
	return std::string();
}

std::string EditorUndoRedo::CaptureCsvTableDump(const std::string& pathUtf8, const std::vector<std::vector<std::string>>& rows) const
{
	try
	{
		Json json = Json::object();
		json["version"] = 1;
		json["format"] = "editorCsvTable";
		json["path"] = GameData::CsvDatabase::NormalizePath(pathUtf8);
		json["rows"] = rows;
		return json.dump();
	}
	catch (const std::exception& e)
	{
		Debug::Logger::Instance().Error("EditorUndoRedo", "Capture CSV failed: %s", e.what());
	}
	catch (...)
	{
		Debug::Logger::Instance().Error("EditorUndoRedo", "Capture CSV failed.");
	}
	return std::string();
}

bool EditorUndoRedo::RestoreEntryState(Entry& entry, bool toBefore)
{
	if (entry.entryKind == EntryKind::Edit)
	{
		if (entry.target.kind == TargetKind::CsvTable)
		{
			return RestoreCsvTableDump(entry, toBefore ? entry.beforeJson : entry.afterJson);
		}
		return RestoreTargetDump(entry, toBefore ? entry.beforeJson : entry.afterJson);
	}

	if (entry.entryKind == EntryKind::Create)
	{
		// Undo: 作ったものを消す / Redo: もう一度作る。
		if (toBefore)
		{
			return DeleteCurrentTarget(entry);
		}
		return RestoreTargetDump(entry, entry.afterJson);
	}

	if (entry.entryKind == EntryKind::Delete)
	{
		// Undo: 消したものを作り直す / Redo: もう一度消す。
		if (toBefore)
		{
			return RestoreTargetDump(entry, entry.beforeJson);
		}
		return DeleteCurrentTarget(entry);
	}

	return false;
}

bool EditorUndoRedo::RestoreCsvTableDump(Entry& entry, const std::string& dump)
{
	try
	{
		Json json = Json::parse(dump);
		if (json.value("format", std::string()) != "editorCsvTable") return false;
		std::string path = json.value("path", entry.target.csvPath);
		path = GameData::CsvDatabase::NormalizePath(path.empty() ? entry.target.csvPath : path);
		if (path.empty()) return false;

		std::vector<std::vector<std::string>> rows;
		if (json.contains("rows") && json["rows"].is_array())
		{
			rows = json["rows"].get<std::vector<std::vector<std::string>>>();
		}

		GameData::CsvTable& table = GameData::CsvDatabase::Instance().GetOrCreate(path);
		table.ReplaceRows(std::move(rows), true);
		table.ClearHistory();
		entry.target.csvPath = path;
		return true;
	}
	catch (const std::exception& e)
	{
		Debug::Logger::Instance().Error("EditorUndoRedo", "Restore CSV failed: %s", e.what());
	}
	catch (...)
	{
		Debug::Logger::Instance().Error("EditorUndoRedo", "Restore CSV failed.");
	}
	return false;
}

bool EditorUndoRedo::RestoreTargetDump(Entry& entry, const std::string& dump)
{
	BaseScene* scene = SceneManager::Instance().GetCurrentScene();
	if (!scene || SceneManager::Instance().IsSwitching()) return false;
	if (SceneManager::Instance().GetCurrentSceneId() != entry.target.sceneId) return false;
	if (scene != entry.target.scenePtr) return false;

	try
	{
		Json json = Json::parse(dump);
		bool ok = false;
		switch (entry.target.kind)
		{
		case TargetKind::GameObject:
			if (entry.entryKind == EntryKind::Edit)
			{
				ok = scene->RestoreEditorGameObjectSnapshot(entry.target.gameObject, json);
				if (ok) { if (entry.groupId != 0) EditorSelection::SetPrimaryGameObject(entry.target.gameObject); else EditorSelection::SelectGameObject(entry.target.gameObject); }
			}
			else
			{
				GameObject* restored = scene->RestoreEditorGameObjectSnapshotAsNew(json);
				ok = (restored != nullptr);
				if (ok)
				{
					entry.target.gameObject = restored;
					if (entry.groupId != 0) EditorSelection::SetPrimaryGameObject(restored); else EditorSelection::SelectGameObject(restored);
				}
			}
			break;
		case TargetKind::ECSObject:
			if (entry.entryKind == EntryKind::Edit)
			{
				ok = scene->RestoreEditorECSObjectSnapshot(entry.target.entity, json);
				if (ok) { if (entry.groupId != 0) EditorSelection::SetPrimaryEcs(entry.target.entity); else EditorSelection::SelectEcs(entry.target.entity); }
			}
			else
			{
				ECS::Entity newRoot{};
				ECS::ECSObject* restored = scene->RestoreEditorECSObjectSetSnapshot(json, &newRoot);
				ok = (restored != nullptr && newRoot.IsValid());
				if (ok)
				{
					entry.target.entity = newRoot;
					if (entry.groupId != 0) EditorSelection::SetPrimaryEcs(newRoot); else EditorSelection::SelectEcs(newRoot);
				}
			}
			break;
		default:
			break;
		}
		return ok;
	}
	catch (const std::exception& e)
	{
		Debug::Logger::Instance().Error("EditorUndoRedo", "Restore target failed: %s", e.what());
	}
	catch (...)
	{
		Debug::Logger::Instance().Error("EditorUndoRedo", "Restore target failed.");
	}
	return false;
}

bool EditorUndoRedo::DeleteCurrentTarget(Entry& entry)
{
	BaseScene* scene = SceneManager::Instance().GetCurrentScene();
	if (!scene || SceneManager::Instance().IsSwitching()) return false;
	if (SceneManager::Instance().GetCurrentSceneId() != entry.target.sceneId) return false;
	if (scene != entry.target.scenePtr) return false;

	switch (entry.target.kind)
	{
	case TargetKind::GameObject:
	{
		GameObject* obj = entry.target.gameObject;
		const bool ok = scene->DeleteEditorGameObject(obj, nullptr);
		if (ok) EditorSelection::ClearIfSelected(obj);
		entry.target.gameObject = nullptr;
		return ok;
	}
	case TargetKind::ECSObject:
	{
		const ECS::Entity e = entry.target.entity;
		const bool ok = scene->DeleteEditorECSObject(e, entry.includeChildren, nullptr);
		if (ok) EditorSelection::ClearIfSelected(e);
		// Entity値はdeadになっても世代込みの安定した識別子として保持する。
		// 複数削除を再Undoした時、親Snapshot内のdetached childを新Entityへ
		// 再マップするために「直前に削除したID」が必要になる。
		return ok;
	}
	default:
		break;
	}
	return false;
}

const char* EditorUndoRedo::TargetKindLabel(TargetKind kind) const
{
	switch (kind)
	{
	case TargetKind::GameObject: return "GameObject only";
	case TargetKind::ECSObject: return "ECS Entity only";
	case TargetKind::CsvTable: return "CSV Table";
	default: return "None";
	}
}

const char* EditorUndoRedo::EntryKindLabel(EntryKind kind) const
{
	switch (kind)
	{
	case EntryKind::Edit: return "Edit";
	case EntryKind::Create: return "Create";
	case EntryKind::Delete: return "Delete";
	default: return "Unknown";
	}
}

size_t EditorUndoRedo::CountOperations(const std::deque<Entry>& entries) const
{
	size_t count = 0;
	uint64_t previousGroup = 0;
	for (const Entry& entry : entries)
	{
		if (entry.groupId == 0 || entry.groupId != previousGroup)
		{
			++count;
		}
		previousGroup = entry.groupId;
	}
	return count;
}

void EditorUndoRedo::PushUndo(Entry entry)
{
	entry.recordSerial = ++m_recordSerial;
	if (m_activeGroupId != 0)
	{
		entry.groupId = m_activeGroupId;
		entry.groupLabel = m_activeGroupLabel;
	}

	for (const Entry& redo : m_redo)
	{
		m_totalBytes -= redo.bytes;
	}
	m_redo.clear();

	m_totalBytes += entry.bytes;
	m_undo.push_back(std::move(entry));
	++m_contentRevision;
	if (m_activeGroupId == 0) TrimHistory();
}

void EditorUndoRedo::TrimHistory()
{
	while (!m_undo.empty())
	{
		const size_t operationCount = CountOperations(m_undo);
		const bool tooManyOperations = operationCount > kMaxUndoEntries;
		const bool tooManyBytes = m_totalBytes > kMaxUndoBytes;
		if (!tooManyOperations && !tooManyBytes) break;

		// 最新の1操作は、複数選択数が多い場合でもUndo可能なまま残す。
		if (operationCount <= 1) break;

		const uint64_t groupId = m_undo.front().groupId;
		do
		{
			m_totalBytes -= m_undo.front().bytes;
			m_undo.pop_front();
		}
		while (groupId != 0 && !m_undo.empty() && m_undo.front().groupId == groupId);
	}
}

bool EditorUndoRedo::IsCurrentSceneReady() const
{
	return SceneManager::Instance().GetCurrentScene() != nullptr &&
		!SceneManager::Instance().IsSwitching();
}

namespace EditorUndoRedoBridge
{
	bool RecordGroupedEcsObjectEdits(
		BaseScene* scene,
		const std::vector<ECS::Entity>& entities,
		const std::vector<Json>& beforeSnapshots,
		const std::vector<Json>& afterSnapshots,
		const char* label)
	{
		if (!scene || entities.empty()) return false;
		if (entities.size() != beforeSnapshots.size() || entities.size() != afterSnapshots.size()) return false;

		auto& undo = EditorUndoRedo::Instance();
		undo.CancelPendingTransaction();

		if (!undo.BeginGroup(label ? label : "Apply Shared POM")) return false;
		bool recordedAny = false;
		for (size_t i = 0; i < entities.size(); ++i)
		{
			if (!entities[i].IsValid()) continue;
			if (beforeSnapshots[i] == afterSnapshots[i]) continue;
			recordedAny = undo.RecordECSObjectEdited(
				scene, entities[i], beforeSnapshots[i], afterSnapshots[i],
				label ? label : "Apply Shared POM") || recordedAny;
		}
		undo.EndGroup();
		return recordedAny;
	}
}
