#pragma once

#include <cstddef>
#include <vector>

#include "Framework/Core/EngineCoreAPI.h"
#include "Framework/ECS/ECSWorld.h"

class GameObject;
class BaseScene;

namespace EditorSelection
{
	enum class Kind
	{
		None = 0,
		GameObject,
		ECS,
		ECSBatchInstance,
	};

	struct DeleteResult
	{
		int gameObjectsDeleted = 0;
		int ecsEntitiesDeleted = 0;
		int batchInstancesDeleted = 0;

		int TotalDeleted() const
		{
			return gameObjectsDeleted + ecsEntitiesDeleted + batchInstancesDeleted;
		}
	};

	// 通常の選択は既存選択を置き換える。
	ENGINECORE_API void SelectGameObject(GameObject* obj);
	ENGINECORE_API void SelectEcs(ECS::Entity e);
	ENGINECORE_API void SelectEcsBatchInstance(ECS::Entity e, int instanceIndex);

	// 単体の追加/解除用。既に選択中なら解除し、未選択なら追加して主選択にする。
	ENGINECORE_API void ToggleGameObject(GameObject* obj);
	ENGINECORE_API void ToggleEcs(ECS::Entity e);

	// ツリーのShift範囲選択用。additive=falseなら既存選択を置き換え、
	// trueなら現在の選択へ重複なく追加する。primaryが主選択になる。
	ENGINECORE_API void SetGameObjectSelection(const std::vector<GameObject*>& objects, GameObject* primary, bool additive);
	ENGINECORE_API void SetEcsSelection(const std::vector<ECS::Entity>& entities, ECS::Entity primary, bool additive);

	// 複数選択を保ったまま、Inspector/Gizmoが参照する主選択だけを切り替える。
	ENGINECORE_API void SetPrimaryGameObject(GameObject* obj);
	ENGINECORE_API void SetPrimaryEcs(ECS::Entity e);

	ENGINECORE_API bool IsGameObjectSelected(const GameObject* obj);
	ENGINECORE_API bool IsEcsSelected(ECS::Entity e);
	ENGINECORE_API size_t GetSelectionCount();
	ENGINECORE_API bool IsMultiSelection();
	ENGINECORE_API const std::vector<GameObject*>& GetSelectedGameObjects();
	ENGINECORE_API const std::vector<ECS::Entity>& GetSelectedEcsEntities();

	// 選択中の通常GameObject/ECSをまとめて削除する。
	// ECSBatchInstance選択だけの場合は、その1インスタンスを削除する。
	ENGINECORE_API DeleteResult DeleteAllSelected(BaseScene* scene, bool includeEcsChildren = false);
	ENGINECORE_API void PruneInvalid(BaseScene* scene);

	// HotReload側の大量描画Systemが、選択中インスタンスの個別削除処理を登録する。
	// EngineCoreは具体的なBatch component型を知らないため、削除だけをcallbackで委譲する。
	using EcsBatchInstanceDeleteHandler = bool(*)(ECS::World& world, ECS::Entity entity, int instanceIndex);
	ENGINECORE_API void RegisterEcsBatchInstanceDeleteHandler(EcsBatchInstanceDeleteHandler handler);
	ENGINECORE_API bool DeleteSelectedEcsBatchInstance(BaseScene* scene);

	// A single Game viewport click is collected across every ExportToEditor system.
	// This prevents a later Sprite/Batch system from overwriting an earlier, closer hit.
	ENGINECORE_API void BeginViewportPickFrame();
	// Gizmoなど、Game viewport上のEditor操作が左クリックを所有したフレームは
	// 直接選択を破棄する。現在の選択は維持し、空クリック扱いにも変換しない。
	ENGINECORE_API void BlockViewportPickForCurrentFrame();
	ENGINECORE_API void NotifyViewportPickClick(bool clearOnEmpty, bool contextClick = false);
	ENGINECORE_API bool ConsumeViewportContextMenuRequest();
	ENGINECORE_API void SubmitEcsWorldPick(ECS::Entity e, float distance);
	ENGINECORE_API void SubmitGameObjectWorldPick(GameObject* obj, float distance);
	ENGINECORE_API void SubmitEcsBatchWorldPick(ECS::Entity e, int instanceIndex, float distance);
	ENGINECORE_API void SubmitEcsOverlayPick(ECS::Entity e, int layer, int drawOrder);
	ENGINECORE_API void SubmitGameObjectOverlayPick(GameObject* obj, int drawOrder);
	ENGINECORE_API void FinalizeViewportPickFrame();

	// Heavy editor-specific components can suppress the generic transform gizmo while
	// they own viewport interaction. This is persistent state refreshed every editor frame.
	ENGINECORE_API void SetTransformGizmoSuppressed(bool suppressed);
	ENGINECORE_API bool IsTransformGizmoSuppressed();

	// 既存コード互換: 複数選択時は最後に選んだ主選択を返す。
	ENGINECORE_API Kind GetKind();
	ENGINECORE_API GameObject* GetGameObject();
	ENGINECORE_API bool HasEcs();
	ENGINECORE_API ECS::Entity GetEcs();
	ENGINECORE_API bool HasEcsBatchInstance();
	ENGINECORE_API int GetEcsBatchInstanceIndex();

	ENGINECORE_API void Clear();

	// Scene全体の再ロード前に、選択だけでなく同フレーム中のViewport pickや
	// 右クリック要求も破棄する。古いEntity handle/raw pointerの再適用を防ぐ。
	ENGINECORE_API void ResetForSceneReload();

	// 対象1件だけを選択一覧から除く。ほかの選択は維持する。
	ENGINECORE_API void ClearIfSelected(GameObject* obj);
	ENGINECORE_API void ClearIfSelected(ECS::Entity e);
}
