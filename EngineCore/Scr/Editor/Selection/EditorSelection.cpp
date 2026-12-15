#include "EditorSelection.h"

#include "Editor/UndoRedo/EditorUndoRedo.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"

namespace EditorSelection
{
	namespace
	{
		Kind s_kind = Kind::None;
		GameObject* s_go = nullptr;
		ECS::Entity s_ecs{};
		bool s_hasEcs = false;
		int s_batchInstanceIndex = -1;
		std::vector<GameObject*> s_gameObjects;
		std::vector<ECS::Entity> s_ecsEntities;
		BaseScene* s_selectionOwnerScene = nullptr;
		EcsBatchInstanceDeleteHandler s_batchInstanceDeleteHandler = nullptr;

		enum class ViewportPickDomain
		{
			World3D = 0,
			Overlay2D = 1,
		};

		struct ViewportPickCandidate
		{
			bool valid = false;
			ViewportPickDomain domain = ViewportPickDomain::World3D;
			Kind kind = Kind::None;
			GameObject* gameObject = nullptr;
			ECS::Entity ecs{};
			int batchInstanceIndex = -1;
			float distance = std::numeric_limits<float>::max();
			int overlayGroup = 0;
			int overlayLayer = 0;
			int overlayOrder = 0;
			uint64_t submissionSerial = 0;
		};

		bool s_viewportPickCollecting = false;
		bool s_viewportPickBlocked = false;
		bool s_viewportPickClickObserved = false;
		bool s_viewportPickClearOnEmpty = false;
		bool s_viewportPickContextClickObserved = false;
		bool s_viewportContextMenuRequested = false;
		uint64_t s_viewportPickSerial = 0;
		ViewportPickCandidate s_viewportPickBest{};
		bool s_transformGizmoSuppressed = false;

		bool ContainsGameObject(const GameObject* obj)
		{
			return obj && std::find(s_gameObjects.begin(), s_gameObjects.end(), obj) != s_gameObjects.end();
		}

		bool ContainsEcs(ECS::Entity e)
		{
			return e.IsValid() && std::find(s_ecsEntities.begin(), s_ecsEntities.end(), e) != s_ecsEntities.end();
		}

		void ResetPrimary()
		{
			s_kind = Kind::None;
			s_go = nullptr;
			s_ecs = {};
			s_hasEcs = false;
			s_batchInstanceIndex = -1;
		}


		void BindSelectionToCurrentScene()
		{
			BaseScene* current = SceneManager::Instance().GetCurrentScene();
			if (s_selectionOwnerScene && s_selectionOwnerScene != current)
			{
				s_gameObjects.clear();
				s_ecsEntities.clear();
				ResetPrimary();
			}
			s_selectionOwnerScene = current;
		}

		void ChooseFallbackPrimary(Kind preferredKind)
		{
			ResetPrimary();

			if (preferredKind == Kind::GameObject && !s_gameObjects.empty())
			{
				s_kind = Kind::GameObject;
				s_go = s_gameObjects.back();
				return;
			}
			if (preferredKind == Kind::ECS && !s_ecsEntities.empty())
			{
				s_kind = Kind::ECS;
				s_ecs = s_ecsEntities.back();
				s_hasEcs = true;
				return;
			}
			if (!s_gameObjects.empty())
			{
				s_kind = Kind::GameObject;
				s_go = s_gameObjects.back();
				return;
			}
			if (!s_ecsEntities.empty())
			{
				s_kind = Kind::ECS;
				s_ecs = s_ecsEntities.back();
				s_hasEcs = true;
			}
		}

		bool ShouldReplaceViewportCandidate(const ViewportPickCandidate& candidate)
		{
			if (!candidate.valid) return false;
			if (!s_viewportPickBest.valid) return true;

			if (candidate.domain != s_viewportPickBest.domain)
			{
				// Sprite2D/GameObject DrawSprite are composited after the 3D scene.
				return candidate.domain == ViewportPickDomain::Overlay2D;
			}

			if (candidate.domain == ViewportPickDomain::Overlay2D)
			{
				if (candidate.overlayGroup != s_viewportPickBest.overlayGroup)
					return candidate.overlayGroup > s_viewportPickBest.overlayGroup;
				if (candidate.overlayLayer != s_viewportPickBest.overlayLayer)
					return candidate.overlayLayer > s_viewportPickBest.overlayLayer;
				if (candidate.overlayOrder != s_viewportPickBest.overlayOrder)
					return candidate.overlayOrder > s_viewportPickBest.overlayOrder;
				// Equal layer/order can happen in separately exported worlds. The later
				// submission matches the later draw/export order and is visually on top.
				return candidate.submissionSerial > s_viewportPickBest.submissionSerial;
			}

			return std::isfinite(candidate.distance) && candidate.distance < s_viewportPickBest.distance;
		}

		void SubmitViewportCandidate(const ViewportPickCandidate& candidate)
		{
			if (!s_viewportPickCollecting || !candidate.valid) return;
			s_viewportPickClickObserved = true;
			ViewportPickCandidate ordered = candidate;
			ordered.submissionSerial = ++s_viewportPickSerial;
			if (ShouldReplaceViewportCandidate(ordered))
				s_viewportPickBest = ordered;
		}

		int GameObjectDepth(GameObject* obj)
		{
			if (!obj) return 0;
			int depth = 0;
			for (Transform* p = obj->GetTransform().parent; p && depth < 4096; p = p->parent)
			{
				++depth;
			}
			return depth;
		}

		int EcsDepth(ECS::World& world, ECS::Entity e)
		{
			int depth = 0;
			std::unordered_set<uint64_t> visited;
			while (e.IsValid() && world.IsAlive(e) && depth < 4096)
			{
				const uint64_t key = (static_cast<uint64_t>(e.generation) << 32) | static_cast<uint64_t>(e.index);
				if (!visited.insert(key).second) break;
				const auto* tr = world.Get<ECS::TransformComponent>(e);
				if (!tr || !tr->hasParent || !tr->parent.IsValid() || !world.IsAlive(tr->parent)) break;
				e = tr->parent;
				++depth;
			}
			return depth;
		}
	}

	void SelectGameObject(GameObject* obj)
	{
		Clear();
		BindSelectionToCurrentScene();
		if (!obj) return;
		s_gameObjects.push_back(obj);
		s_kind = Kind::GameObject;
		s_go = obj;
	}

	void SelectEcs(ECS::Entity e)
	{
		Clear();
		BindSelectionToCurrentScene();
		if (!e.IsValid()) return;
		s_ecsEntities.push_back(e);
		s_kind = Kind::ECS;
		s_hasEcs = true;
		s_ecs = e;
	}

	void SelectEcsBatchInstance(ECS::Entity e, int instanceIndex)
	{
		Clear();
		BindSelectionToCurrentScene();
		if (!e.IsValid() || instanceIndex < 0) return;

		s_kind = Kind::ECSBatchInstance;
		s_hasEcs = true;
		s_ecs = e;
		s_batchInstanceIndex = instanceIndex;
	}

	void ToggleGameObject(GameObject* obj)
	{
		BindSelectionToCurrentScene();
		if (!obj) return;
		if (s_kind == Kind::ECSBatchInstance) Clear();

		auto it = std::find(s_gameObjects.begin(), s_gameObjects.end(), obj);
		if (it != s_gameObjects.end())
		{
			const bool wasPrimary = (s_kind == Kind::GameObject && s_go == obj);
			s_gameObjects.erase(it);
			if (wasPrimary) ChooseFallbackPrimary(Kind::GameObject);
			return;
		}

		s_gameObjects.push_back(obj);
		SetPrimaryGameObject(obj);
	}

	void ToggleEcs(ECS::Entity e)
	{
		BindSelectionToCurrentScene();
		if (!e.IsValid()) return;
		if (s_kind == Kind::ECSBatchInstance) Clear();

		auto it = std::find(s_ecsEntities.begin(), s_ecsEntities.end(), e);
		if (it != s_ecsEntities.end())
		{
			const bool wasPrimary = (s_kind == Kind::ECS && s_hasEcs && s_ecs == e);
			s_ecsEntities.erase(it);
			if (wasPrimary) ChooseFallbackPrimary(Kind::ECS);
			return;
		}

		s_ecsEntities.push_back(e);
		SetPrimaryEcs(e);
	}

	void SetGameObjectSelection(const std::vector<GameObject*>& objects, GameObject* primary, bool additive)
	{
		BindSelectionToCurrentScene();
		if (s_kind == Kind::ECSBatchInstance) Clear();
		if (!additive)
		{
			Clear();
			BindSelectionToCurrentScene();
		}

		for (GameObject* obj : objects)
		{
			if (obj && !ContainsGameObject(obj)) s_gameObjects.push_back(obj);
		}

		if (primary && ContainsGameObject(primary))
		{
			SetPrimaryGameObject(primary);
		}
		else if (!additive)
		{
			ChooseFallbackPrimary(Kind::GameObject);
		}
	}

	void SetEcsSelection(const std::vector<ECS::Entity>& entities, ECS::Entity primary, bool additive)
	{
		BindSelectionToCurrentScene();
		if (s_kind == Kind::ECSBatchInstance) Clear();
		if (!additive)
		{
			Clear();
			BindSelectionToCurrentScene();
		}

		for (ECS::Entity e : entities)
		{
			if (e.IsValid() && !ContainsEcs(e)) s_ecsEntities.push_back(e);
		}

		if (primary.IsValid() && ContainsEcs(primary))
		{
			SetPrimaryEcs(primary);
		}
		else if (!additive)
		{
			ChooseFallbackPrimary(Kind::ECS);
		}
	}

	void SetPrimaryGameObject(GameObject* obj)
	{
		BindSelectionToCurrentScene();
		if (!obj) return;
		if (s_kind == Kind::ECSBatchInstance) Clear();
		if (!ContainsGameObject(obj)) s_gameObjects.push_back(obj);
		s_kind = Kind::GameObject;
		s_go = obj;
		s_ecs = {};
		s_hasEcs = false;
		s_batchInstanceIndex = -1;
	}

	void SetPrimaryEcs(ECS::Entity e)
	{
		BindSelectionToCurrentScene();
		if (!e.IsValid()) return;
		if (s_kind == Kind::ECSBatchInstance) Clear();
		if (!ContainsEcs(e)) s_ecsEntities.push_back(e);
		s_kind = Kind::ECS;
		s_go = nullptr;
		s_ecs = e;
		s_hasEcs = true;
		s_batchInstanceIndex = -1;
	}

	bool IsGameObjectSelected(const GameObject* obj)
	{
		return ContainsGameObject(obj);
	}

	bool IsEcsSelected(ECS::Entity e)
	{
		if (s_kind == Kind::ECSBatchInstance && s_hasEcs && s_ecs == e) return true;
		return ContainsEcs(e);
	}

	size_t GetSelectionCount()
	{
		if (s_kind == Kind::ECSBatchInstance) return 1;
		return s_gameObjects.size() + s_ecsEntities.size();
	}

	bool IsMultiSelection()
	{
		return GetSelectionCount() > 1;
	}

	const std::vector<GameObject*>& GetSelectedGameObjects()
	{
		return s_gameObjects;
	}

	const std::vector<ECS::Entity>& GetSelectedEcsEntities()
	{
		return s_ecsEntities;
	}

	DeleteResult DeleteAllSelected(BaseScene* scene, bool includeEcsChildren)
	{
		DeleteResult result{};
		if (!scene) return result;

		if (HasEcsBatchInstance())
		{
			if (DeleteSelectedEcsBatchInstance(scene)) result.batchInstancesDeleted = 1;
			return result;
		}

		std::vector<GameObject*> gameObjects = s_gameObjects;
		std::vector<ECS::Entity> ecsEntities = s_ecsEntities;
		ECS::World& world = scene->GetECS();

		std::unordered_set<GameObject*> ownedGameObjects;
		ownedGameObjects.reserve(scene->GetGameObjects().size() * 2 + 1);
		for (const auto& current : scene->GetGameObjects())
		{
			if (current) ownedGameObjects.insert(current.get());
		}

		gameObjects.erase(
			std::remove_if(gameObjects.begin(), gameObjects.end(), [&](GameObject* obj)
			{
				if (!obj) return true;
				if (ownedGameObjects.find(obj) != ownedGameObjects.end()) return obj->IsDestroyed();
				if (scene->IsPendingObject(obj)) return obj->IsDestroyed();
				return true;
			}),
			gameObjects.end());
		ecsEntities.erase(
			std::remove_if(ecsEntities.begin(), ecsEntities.end(), [&](ECS::Entity e)
			{
				return !e.IsValid() || !world.IsAlive(e);
			}),
			ecsEntities.end());

		// 親から先に削除すると、BaseSceneの削除Snapshotへ直下の子が保存される。
		// Undoは逆順（子→親）で復元されるため、最後に親Snapshotが子を再接続できる。
		std::stable_sort(gameObjects.begin(), gameObjects.end(), [](GameObject* a, GameObject* b)
		{
			return GameObjectDepth(a) < GameObjectDepth(b);
		});
		std::stable_sort(ecsEntities.begin(), ecsEntities.end(), [&](ECS::Entity a, ECS::Entity b)
		{
			return EcsDepth(world, a) < EcsDepth(world, b);
		});

		EditorUndoRedo& undo = EditorUndoRedo::Instance();
		const bool grouped = (gameObjects.size() + ecsEntities.size()) > 1;
		const bool groupStarted = grouped && undo.BeginGroup("Delete Multiple Objects");

		for (GameObject* obj : gameObjects)
		{
			Json before;
			if (!scene->DeleteEditorGameObject(obj, &before)) continue;
			undo.RecordGameObjectDeleted(scene, obj, before, "Delete Selected GameObject");
			ClearIfSelected(obj);
			++result.gameObjectsDeleted;
		}

		for (ECS::Entity e : ecsEntities)
		{
			if (!world.IsAlive(e))
			{
				ClearIfSelected(e);
				continue;
			}
			Json before;
			if (!scene->DeleteEditorECSObject(e, includeEcsChildren, &before)) continue;
			undo.RecordECSObjectDeleted(scene, e, before, "Delete Selected ECS Object");
			ClearIfSelected(e);
			++result.ecsEntitiesDeleted;
		}

		if (groupStarted) undo.EndGroup();
		return result;
	}

	void PruneInvalid(BaseScene* scene)
	{
		if (s_selectionOwnerScene && s_selectionOwnerScene != scene)
		{
			Clear();
			return;
		}
		if (!s_selectionOwnerScene && GetSelectionCount() > 0)
		{
			s_selectionOwnerScene = scene;
		}

		if (!scene)
		{
			Clear();
			return;
		}

		std::unordered_set<GameObject*> aliveGameObjects;
		aliveGameObjects.reserve(scene->GetGameObjects().size() * 2 + 1);
		for (const auto& current : scene->GetGameObjects())
		{
			if (current && !current->IsDestroyed()) aliveGameObjects.insert(current.get());
		}

		auto isAliveGameObject = [&](GameObject* obj)
		{
			if (!obj) return false;

			// Scene reload destroys the old objects before the next Editor frame.
			// Check pointer membership first; calling IsDestroyed() on a pointer that is
			// no longer owned by the Scene is a use-after-free.
			if (aliveGameObjects.find(obj) != aliveGameObjects.end())
			{
				return !obj->IsDestroyed();
			}
			if (scene->IsPendingObject(obj))
			{
				return !obj->IsDestroyed();
			}
			return false;
		};

		const Kind oldKind = s_kind;
		const GameObject* oldGo = s_go;
		const ECS::Entity oldEcs = s_ecs;

		s_gameObjects.erase(
			std::remove_if(s_gameObjects.begin(), s_gameObjects.end(),
				[&](GameObject* obj) { return !isAliveGameObject(obj); }),
			s_gameObjects.end());

		ECS::World& world = scene->GetECS();
		s_ecsEntities.erase(
			std::remove_if(s_ecsEntities.begin(), s_ecsEntities.end(),
				[&](ECS::Entity e) { return !e.IsValid() || !world.IsAlive(e); }),
			s_ecsEntities.end());

		if (s_kind == Kind::ECSBatchInstance)
		{
			if (!s_ecs.IsValid() || !world.IsAlive(s_ecs))
			{
				Clear();
			}
			return;
		}

		const bool primaryStillValid =
			(oldKind == Kind::GameObject && ContainsGameObject(oldGo)) ||
			(oldKind == Kind::ECS && ContainsEcs(oldEcs));
		if (!primaryStillValid)
		{
			ChooseFallbackPrimary(oldKind);
		}
	}

	void RegisterEcsBatchInstanceDeleteHandler(EcsBatchInstanceDeleteHandler handler)
	{
		s_batchInstanceDeleteHandler = handler;
	}

	bool DeleteSelectedEcsBatchInstance(BaseScene* scene)
	{
		if (!scene || !HasEcsBatchInstance() || !s_batchInstanceDeleteHandler) return false;

		ECS::World& world = scene->GetECS();
		const ECS::Entity entity = s_ecs;
		const int instanceIndex = s_batchInstanceIndex;
		if (!entity.IsValid() || !world.IsAlive(entity) || instanceIndex < 0)
		{
			Clear();
			return false;
		}

		const Json before = scene->CaptureEditorECSObjectSnapshot(entity);
		if (!s_batchInstanceDeleteHandler(world, entity, instanceIndex)) return false;

		const Json after = scene->CaptureEditorECSObjectSnapshot(entity);
		EditorUndoRedo::Instance().RecordECSObjectEdited(
			scene, entity, before, after, "Delete Model Batch Instance");

		Clear();
		return true;
	}

	void BeginViewportPickFrame()
	{
		// HotReload DLLのreload後に古い関数pointerを保持しない。
		// 現在frameのExportToEditorでBatch systemが再登録する。
		s_batchInstanceDeleteHandler = nullptr;
		s_viewportPickCollecting = true;
		s_viewportPickBlocked = false;
		s_viewportPickClickObserved = false;
		s_viewportPickClearOnEmpty = false;
		s_viewportPickContextClickObserved = false;
		s_viewportContextMenuRequested = false;
		s_viewportPickSerial = 0;
		s_viewportPickBest = {};
	}

	void BlockViewportPickForCurrentFrame()
	{
		if (!s_viewportPickCollecting) return;
		s_viewportPickBlocked = true;
	}

	void NotifyViewportPickClick(bool clearOnEmpty, bool contextClick)
	{
		if (!s_viewportPickCollecting) return;
		s_viewportPickClickObserved = true;
		s_viewportPickClearOnEmpty = s_viewportPickClearOnEmpty || clearOnEmpty;
		s_viewportPickContextClickObserved = s_viewportPickContextClickObserved || contextClick;
	}

	bool ConsumeViewportContextMenuRequest()
	{
		const bool requested = s_viewportContextMenuRequested;
		s_viewportContextMenuRequested = false;
		return requested;
	}

	void SubmitEcsWorldPick(ECS::Entity e, float distance)
	{
		if (!e.IsValid() || !std::isfinite(distance) || distance < 0.0f) return;
		ViewportPickCandidate c{};
		c.valid = true;
		c.domain = ViewportPickDomain::World3D;
		c.kind = Kind::ECS;
		c.ecs = e;
		c.distance = distance;
		SubmitViewportCandidate(c);
	}

	void SubmitGameObjectWorldPick(GameObject* obj, float distance)
	{
		if (!obj || !std::isfinite(distance) || distance < 0.0f) return;
		ViewportPickCandidate c{};
		c.valid = true;
		c.domain = ViewportPickDomain::World3D;
		c.kind = Kind::GameObject;
		c.gameObject = obj;
		c.distance = distance;
		SubmitViewportCandidate(c);
	}

	void SubmitEcsBatchWorldPick(ECS::Entity e, int instanceIndex, float distance)
	{
		if (!e.IsValid() || instanceIndex < 0 || !std::isfinite(distance) || distance < 0.0f) return;
		ViewportPickCandidate c{};
		c.valid = true;
		c.domain = ViewportPickDomain::World3D;
		c.kind = Kind::ECSBatchInstance;
		c.ecs = e;
		c.batchInstanceIndex = instanceIndex;
		c.distance = distance;
		SubmitViewportCandidate(c);
	}

	void SubmitEcsOverlayPick(ECS::Entity e, int layer, int drawOrder)
	{
		if (!e.IsValid()) return;
		ViewportPickCandidate c{};
		c.valid = true;
		c.domain = ViewportPickDomain::Overlay2D;
		c.kind = Kind::ECS;
		c.ecs = e;
		c.overlayGroup = 1;
		c.overlayLayer = layer;
		c.overlayOrder = drawOrder;
		SubmitViewportCandidate(c);
	}

	void SubmitGameObjectOverlayPick(GameObject* obj, int drawOrder)
	{
		if (!obj) return;
		ViewportPickCandidate c{};
		c.valid = true;
		c.domain = ViewportPickDomain::Overlay2D;
		c.kind = Kind::GameObject;
		c.gameObject = obj;
		c.overlayGroup = 0;
		c.overlayLayer = 0;
		c.overlayOrder = drawOrder;
		SubmitViewportCandidate(c);
	}

	void FinalizeViewportPickFrame()
	{
		if (!s_viewportPickCollecting) return;
		s_viewportPickCollecting = false;

		const ViewportPickCandidate best = s_viewportPickBest;
		const bool blocked = s_viewportPickBlocked;
		const bool clearOnEmpty = s_viewportPickClickObserved && s_viewportPickClearOnEmpty;
		const bool contextClick = s_viewportPickContextClickObserved;
		const bool shiftHeld = ImGui::GetCurrentContext() && ImGui::GetIO().KeyShift;
		s_viewportPickBlocked = false;
		s_viewportPickContextClickObserved = false;
		s_viewportPickBest = {};

		if (blocked) return;

		if (best.valid)
		{
			if (contextClick)
			{
				// Object Treeの右クリックと同じく、既に複数選択へ含まれる対象なら
				// 選択一覧を維持して主対象だけを切り替える。
				switch (best.kind)
				{
				case Kind::GameObject:
					if (IsGameObjectSelected(best.gameObject)) SetPrimaryGameObject(best.gameObject);
					else SelectGameObject(best.gameObject);
					break;
				case Kind::ECS:
					if (IsEcsSelected(best.ecs)) SetPrimaryEcs(best.ecs);
					else SelectEcs(best.ecs);
					break;
				case Kind::ECSBatchInstance: SelectEcsBatchInstance(best.ecs, best.batchInstanceIndex); break;
				default: break;
				}
			}
			else if (shiftHeld)
			{
				switch (best.kind)
				{
				case Kind::GameObject: ToggleGameObject(best.gameObject); break;
				case Kind::ECS: ToggleEcs(best.ecs); break;
				// Batchの1インスタンスは通常Objectとの複数選択対象外。
				case Kind::ECSBatchInstance: SelectEcsBatchInstance(best.ecs, best.batchInstanceIndex); break;
				default: break;
				}
			}
			else
			{
				switch (best.kind)
				{
				case Kind::GameObject: SelectGameObject(best.gameObject); break;
				case Kind::ECS: SelectEcs(best.ecs); break;
				case Kind::ECSBatchInstance: SelectEcsBatchInstance(best.ecs, best.batchInstanceIndex); break;
				default: break;
				}
			}
		}
		else if (clearOnEmpty && !shiftHeld)
		{
			Clear();
		}

		// 右クリックは、同じ当たり判定で対象を確定した後にGameビュー側へ
		// コンテキストメニュー表示を依頼する。空クリックでは以前の選択を開かない。
		if (contextClick && best.valid)
		{
			s_viewportContextMenuRequested = true;
		}
	}

	void SetTransformGizmoSuppressed(bool suppressed) { s_transformGizmoSuppressed = suppressed; }
	bool IsTransformGizmoSuppressed() { return s_transformGizmoSuppressed; }

	Kind GetKind() { return s_kind; }
	GameObject* GetGameObject() { return s_go; }
	bool HasEcs() { return s_hasEcs; }
	ECS::Entity GetEcs() { return s_ecs; }
	bool HasEcsBatchInstance() { return s_kind == Kind::ECSBatchInstance && s_hasEcs && s_batchInstanceIndex >= 0; }
	int GetEcsBatchInstanceIndex() { return s_batchInstanceIndex; }

	void Clear()
	{
		s_transformGizmoSuppressed = false;
		s_gameObjects.clear();
		s_ecsEntities.clear();
		s_selectionOwnerScene = nullptr;
		ResetPrimary();
	}

	void ResetForSceneReload()
	{
		Clear();
		s_batchInstanceDeleteHandler = nullptr;
		s_viewportPickCollecting = false;
		s_viewportPickBlocked = false;
		s_viewportPickClickObserved = false;
		s_viewportPickClearOnEmpty = false;
		s_viewportPickContextClickObserved = false;
		s_viewportContextMenuRequested = false;
		s_viewportPickSerial = 0;
		s_viewportPickBest = {};
	}

	void ClearIfSelected(GameObject* obj)
	{
		if (!obj) return;
		auto it = std::remove(s_gameObjects.begin(), s_gameObjects.end(), obj);
		const bool removed = it != s_gameObjects.end();
		s_gameObjects.erase(it, s_gameObjects.end());
		if (removed && s_kind == Kind::GameObject && s_go == obj)
		{
			ChooseFallbackPrimary(Kind::GameObject);
		}
	}

	void ClearIfSelected(ECS::Entity e)
	{
		if (!e.IsValid()) return;
		if (s_kind == Kind::ECSBatchInstance && s_hasEcs && s_ecs == e)
		{
			Clear();
			return;
		}

		auto it = std::remove(s_ecsEntities.begin(), s_ecsEntities.end(), e);
		const bool removed = it != s_ecsEntities.end();
		s_ecsEntities.erase(it, s_ecsEntities.end());
		if (removed && s_kind == Kind::ECS && s_hasEcs && s_ecs == e)
		{
			ChooseFallbackPrimary(Kind::ECS);
		}
	}
}
