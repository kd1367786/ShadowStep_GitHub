#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "Framework/Core/EngineCoreAPI.h"
#include "Framework/ECS/ECSWorld.h"
#include "Framework/Scene/SceneId.h"

class BaseScene;
class GameObject;

class EditorUndoRedo
{
public:
	static EditorUndoRedo& Instance();

	// EditorManager::Editor_Draw の ImGui BeginFrame 直後 / Editor UI 描画後に呼ぶ。
	// active=false の時は入力監視もスナップショット生成も行わない。
	void BeginFrame(bool active);
	void EndFrame(bool active);

	void DrawDebugUI();

	bool Undo();
	bool Redo();
	bool CanUndo() const { return !m_undo.empty(); }
	bool CanRedo() const { return !m_redo.empty(); }
	uint64_t GetContentRevision() const { return m_contentRevision; }
	uint64_t GetRecordSerial() const { return m_recordSerial; }

	struct EcsTransformEditPatch
	{
		size_t ecsObjectOrdinal = static_cast<size_t>(-1);
		Json transformData = Json::object();
	};
	// Play中にGizmo/Inspectorで明示編集したECS Transformだけを抽出する。
	// GameplayによるPlayer/Enemy移動はUndo entryを作らないため、Stop時の保存対象にはならない。
	std::vector<EcsTransformEditPatch> CaptureEcsTransformEditPatchesSince(uint64_t recordSerial, BaseScene* scene) const;

	bool HasPendingTransaction() const { return m_transactionActive; }
	// UndoRedo外のエディタ操作からwarm restart snapshotを無効化するときに使う。
	void MarkExternalContentChanged();
	void Clear();

	// ボタン側が複数対象の明示Commandを記録するとき、BeginFrameで開始済みの
	// 単一選択Transactionを破棄して二重Undoになるのを防ぐ。
	void CancelPendingTransaction();

	// 複数Objectを1回のCtrl+Z/Ctrl+Yでまとめて扱う。
	// BeginGroupからEndGroupまでにRecordされたEntryを1操作として積む。
	bool BeginGroup(const char* label);
	void EndGroup();

	// 生成/削除/複製は通常の「選択中1件の値変更」と別の軽量Commandとして積む。
	// これによりScene全体JSONを保存せず、削除Undoも復元できる。
	bool RecordGameObjectCreated(GameObject* obj, const char* label = "Create GameObject");
	bool RecordGameObjectDeleted(BaseScene* scene, GameObject* oldObject, const Json& beforeJson, const char* label = "Delete GameObject");
	bool RecordGameObjectEdited(BaseScene* scene, GameObject* obj, const Json& beforeJson, const Json& afterJson, const char* label = "Edit GameObject");
	bool RecordECSObjectCreated(ECS::Entity root, bool includeChildren = true, const char* label = "Create ECS Object");
	bool RecordECSObjectDeleted(BaseScene* scene, ECS::Entity oldRoot, const Json& beforeJson, const char* label = "Delete ECS Object");
	bool RecordECSObjectEdited(BaseScene* scene, ECS::Entity entity, const Json& beforeJson, const Json& afterJson, const char* label = "Edit ECS Object");

	// CSV Editor の変更も通常のエディターUndo/Redo履歴へ積む。
	// CSV専用Undoスタックを使わず、GameObject/ECSの編集と同じ Ctrl+Z / Ctrl+Y で戻せる。
	bool RecordCsvTableEdited(const std::string& pathUtf8,
		const std::vector<std::vector<std::string>>& beforeRows,
		const std::vector<std::vector<std::string>>& afterRows,
		const char* label = "Edit CSV");

	const std::string& GetStatus() const { return m_status; }

private:
	enum class TargetKind
	{
		None = 0,
		GameObject,
		ECSObject,
		CsvTable,
	};

	enum class EntryKind
	{
		Edit = 0,
		Create,
		Delete,
	};

	struct Target
	{
		TargetKind kind = TargetKind::None;
		BaseScene* scenePtr = nullptr;
		SceneId sceneId = kDefaultSceneId;
		GameObject* gameObject = nullptr;
		ECS::Entity entity{};
		std::string csvPath;
	};

	struct Entry
	{
		EntryKind entryKind = EntryKind::Edit;
		Target target;
		std::string label;
		std::string beforeJson;
		std::string afterJson;
		// ECSの削除/作成で「子も対象にしたか」を保持する。
		// これを保存しないと、Delete(親のみ) のRedoで子まで消してしまい、
		// 次のUndo時に親だけ復元される状態になる。
		bool includeChildren = false;
		uint64_t groupId = 0;
		std::string groupLabel;
		size_t bytes = 0;
		uint64_t recordSerial = 0;
	};

	EditorUndoRedo() = default;

	void RefreshSceneIdentity(bool active);
	bool BeginTransaction(const char* label);
	void CancelTransaction();
	void CommitTransactionIfChanged();

	bool ShouldStartTransactionFromInput() const;
	bool ShortcutAllowed() const;
	Target GetCurrentTarget() const;
	bool IsSameTarget(const Target& a, const Target& b) const;
	std::string CaptureTargetDump(const Target& target) const;
	std::string CaptureECSObjectSetDump(BaseScene* scene, ECS::Entity root, bool includeChildren) const;
	std::string CaptureCsvTableDump(const std::string& pathUtf8, const std::vector<std::vector<std::string>>& rows) const;
	bool RestoreCsvTableDump(Entry& entry, const std::string& dump);
	bool RestoreEntryState(Entry& entry, bool toBefore);
	bool RestoreTargetDump(Entry& entry, const std::string& dump);
	bool DeleteCurrentTarget(Entry& entry);
	const char* TargetKindLabel(TargetKind kind) const;
	const char* EntryKindLabel(EntryKind kind) const;
	size_t CountOperations(const std::deque<Entry>& entries) const;
	void PushUndo(Entry entry);
	void TrimHistory();
	bool IsCurrentSceneReady() const;

private:
	// 値変更は1 GameObject / 1 ECS Entity、生成/削除は対象のJSONだけを保存する。
	// Scene全体を毎回保存しないため、大量Object/ECSのシーンでも固まりにくい。
	// groupId付きEntry群は1操作として数える。
	static constexpr size_t kMaxUndoEntries = 128;
	static constexpr size_t kMaxUndoBytes = 40ull * 1024ull * 1024ull;

	std::deque<Entry> m_undo;
	std::deque<Entry> m_redo;
	std::string m_status;

	BaseScene* m_scenePtr = nullptr;
	SceneId m_sceneId = kDefaultSceneId;

	bool m_transactionActive = false;
	Target m_transactionTarget;
	std::string m_transactionLabel;
	std::string m_transactionBefore;

	bool m_restoring = false;
	uint64_t m_activeGroupId = 0;
	uint64_t m_nextGroupId = 1;
	uint64_t m_contentRevision = 1;
	uint64_t m_recordSerial = 0;
	std::string m_activeGroupLabel;
	size_t m_totalBytes = 0;
};

namespace EditorUndoRedoBridge
{
	// HotReload DLLから複数ECS Entityの編集を1回のUndoとして記録するための安定API。
	ENGINECORE_API bool RecordGroupedEcsObjectEdits(
		BaseScene* scene,
		const std::vector<ECS::Entity>& entities,
		const std::vector<Json>& beforeSnapshots,
		const std::vector<Json>& afterSnapshots,
		const char* label);
}
