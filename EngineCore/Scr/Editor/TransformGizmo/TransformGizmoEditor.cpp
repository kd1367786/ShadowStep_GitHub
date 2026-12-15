#include "TransformGizmoEditor.h"

#include "Editor/GameScreen/GameScreen.h"
#include "Editor/ImGuiManager.h"
#include "Editor/Selection/EditorSelection.h"
#include "Editor/UndoRedo/EditorUndoRedo.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"

#if defined(_MSC_VER)
#pragma execution_character_set("utf-8")
#endif

namespace
{
	enum class TargetKind
	{
		None,
		GameObject,
		EcsEntity,
	};

	struct GizmoTarget
	{
		TargetKind kind = TargetKind::None;
		GameObject* gameObject = nullptr;
		ECS::World* ecsWorld = nullptr;
		ECS::Entity ecsEntity{};
		ECS::TransformComponent* ecsTransform = nullptr;
		Math::Matrix worldMatrix = Math::Matrix::Identity;
		char label[128]{};
	};

	static void CopyMatrixToFloatArray(const Math::Matrix& m, float out[16])
	{
		out[0] = m._11;  out[1] = m._12;  out[2] = m._13;  out[3] = m._14;
		out[4] = m._21;  out[5] = m._22;  out[6] = m._23;  out[7] = m._24;
		out[8] = m._31;  out[9] = m._32;  out[10] = m._33; out[11] = m._34;
		out[12] = m._41; out[13] = m._42; out[14] = m._43; out[15] = m._44;
	}

	static Math::Matrix MatrixFromFloatArray(const float in[16])
	{
		return Math::Matrix(
			in[0], in[1], in[2], in[3],
			in[4], in[5], in[6], in[7],
			in[8], in[9], in[10], in[11],
			in[12], in[13], in[14], in[15]);
	}

	static bool TryGetEcsParentWorld(ECS::World& world, const ECS::TransformComponent& tr, Math::Matrix& outParentWorld)
	{
		outParentWorld = Math::Matrix::Identity;

		if (!tr.hasParent || !tr.parent.IsValid() || !world.IsAlive(tr.parent))
		{
			return false;
		}

		const auto* parentTr = world.Get<ECS::TransformComponent>(tr.parent);
		if (!parentTr)
		{
			return false;
		}

		outParentWorld = parentTr->world;
		return true;
	}

	static Math::Matrix BuildFreshEcsWorldMatrix(ECS::World& world, const ECS::TransformComponent& tr)
	{
		Math::Matrix parentWorld = Math::Matrix::Identity;
		TryGetEcsParentWorld(world, tr, parentWorld);
		return tr.transform.GetLocalMatrixSM() * parentWorld;
	}

	static void ApplyWorldMatrixToEcs(ECS::World& world, ECS::TransformComponent& tr, const Math::Matrix& desiredWorld)
	{
		Math::Matrix parentWorld = Math::Matrix::Identity;
		const bool hasParent = TryGetEcsParentWorld(world, tr, parentWorld);

		Math::Matrix local = desiredWorld;
		if (hasParent)
		{
			Math::Matrix invParent = parentWorld;
			invParent = invParent.Invert();
			local = desiredWorld * invParent;
		}

		tr.transform.SetLocalMatrix(local);
		tr.world = desiredWorld;
		tr.dirty = true;
	}


	static bool IsGameObjectAliveInCurrentScene(const GameObject* target)
	{
		if (!target) return false;

		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene) return false;

		for (const auto& obj : scene->GetGameObjects())
		{
			if (obj && obj.get() == target)
			{
				return !obj->IsDestroyed();
			}
		}

		// IsPendingObject only compares pointer values and is safe before dereference.
		return scene->IsPendingObject(target) && !target->IsDestroyed();
	}

	static bool ResolveCurrentTarget(GizmoTarget& out)
	{
		out = GizmoTarget{};

		switch (EditorSelection::GetKind())
		{
		case EditorSelection::Kind::GameObject:
		{
			GameObject* go = EditorSelection::GetGameObject();
			if (!IsGameObjectAliveInCurrentScene(go))
			{
				EditorSelection::ClearIfSelected(go);
				return false;
			}

			out.kind = TargetKind::GameObject;
			out.gameObject = go;
			out.worldMatrix = go->GetTransform().GetWorldMatrixSM();
			std::snprintf(out.label, sizeof(out.label), "GameObject %p", static_cast<void*>(go));
			return true;
		}
		case EditorSelection::Kind::ECS:
		{
			BaseScene* scene = SceneManager::Instance().GetCurrentScene();
			if (!scene) return false;

			ECS::World& world = scene->GetECS();
			const ECS::Entity entity = EditorSelection::GetEcs();
			if (!entity.IsValid() || !world.IsAlive(entity))
			{
				EditorSelection::ClearIfSelected(entity);
				return false;
			}

			auto* tr = world.Get<ECS::TransformComponent>(entity);
			if (!tr) return false;

			out.kind = TargetKind::EcsEntity;
			out.ecsWorld = &world;
			out.ecsEntity = entity;
			out.ecsTransform = tr;
			out.worldMatrix = BuildFreshEcsWorldMatrix(world, *tr);
			std::snprintf(out.label, sizeof(out.label), "ECS Entity (%u,%u)", entity.index, entity.generation);
			return true;
		}
		default:
			return false;
		}
	}

	struct GroupTransformTarget
	{
		TargetKind kind = TargetKind::None;
		GameObject* gameObject = nullptr;
		ECS::Entity entity{};
		Math::Matrix worldMatrix = Math::Matrix::Identity;
		Json before = Json::object();
		int hierarchyDepth = 0;
	};

	struct GizmoUndoState
	{
		bool active = false;
		BaseScene* scene = nullptr;
		std::vector<GroupTransformTarget> targets;
	};

	static GizmoUndoState& GetGizmoUndoState()
	{
		static GizmoUndoState s;
		return s;
	}

	static int GameObjectHierarchyDepth(GameObject* obj)
	{
		if (!obj) return 0;
		int depth = 0;
		for (Transform* parent = obj->GetTransform().parent; parent && depth < 4096; parent = parent->parent)
		{
			++depth;
		}
		return depth;
	}

	static int EcsHierarchyDepth(ECS::World& world, ECS::Entity entity)
	{
		int depth = 0;
		std::unordered_set<uint64_t> visited;
		while (entity.IsValid() && world.IsAlive(entity) && depth < 4096)
		{
			const uint64_t key =
				(static_cast<uint64_t>(entity.generation) << 32) |
				static_cast<uint64_t>(entity.index);
			if (!visited.insert(key).second) break;

			const auto* tr = world.Get<ECS::TransformComponent>(entity);
			if (!tr || !tr->hasParent || !tr->parent.IsValid() || !world.IsAlive(tr->parent)) break;
			entity = tr->parent;
			++depth;
		}
		return depth;
	}

	static void CollectSelectedTransformTargets(
		BaseScene& scene,
		std::vector<GroupTransformTarget>& out,
		bool captureUndoSnapshots)
	{
		out.clear();

		for (GameObject* go : EditorSelection::GetSelectedGameObjects())
		{
			if (!IsGameObjectAliveInCurrentScene(go)) continue;

			GroupTransformTarget item;
			item.kind = TargetKind::GameObject;
			item.gameObject = go;
			item.worldMatrix = go->GetTransform().GetWorldMatrixSM();
			item.hierarchyDepth = GameObjectHierarchyDepth(go);
			if (captureUndoSnapshots)
			{
				item.before = scene.CaptureEditorGameObjectSnapshot(go);
			}
			out.push_back(std::move(item));
		}

		ECS::World& world = scene.GetECS();
		for (ECS::Entity entity : EditorSelection::GetSelectedEcsEntities())
		{
			if (!entity.IsValid() || !world.IsAlive(entity)) continue;
			auto* tr = world.Get<ECS::TransformComponent>(entity);
			if (!tr) continue;

			GroupTransformTarget item;
			item.kind = TargetKind::EcsEntity;
			item.entity = entity;
			item.worldMatrix = BuildFreshEcsWorldMatrix(world, *tr);
			item.hierarchyDepth = EcsHierarchyDepth(world, entity);
			if (captureUndoSnapshots)
			{
				item.before = scene.CaptureEditorECSObjectSnapshot(entity);
			}
			out.push_back(std::move(item));
		}
	}

	static float RoundToStep(float value, float step)
	{
		if (!std::isfinite(value)) return 0.0f;
		if (step <= 0.0f) return value;
		return std::round(value / step) * step;
	}

	// ギズモを離した時に、Transform の数値を人が読める値へ丸める。
	//
	// 回転は「世界軸まわりの回転」を合成した結果なので、そのままだと
	// 89.98 / 0.03 のような端数が残る。丸めた TRS から行列を組み直し、
	// **元の姿勢とほぼ同じ時だけ**採用する。組み直すと姿勢が変わってしまう場合
	// （非一様スケール＋回転で行列にシアーが入っている等）は何もしない。
	static bool TidyTransformNumbers(Transform& transform, float rotationStepDeg, float linearStep)
	{
		const Math::Matrix current = transform.GetLocalMatrixSM();

		const Math::Vector3 position(
			RoundToStep(Transform::StabilizeLinearValue(transform.position.x), linearStep),
			RoundToStep(Transform::StabilizeLinearValue(transform.position.y), linearStep),
			RoundToStep(Transform::StabilizeLinearValue(transform.position.z), linearStep));

		auto roundScale = [&](float value)
		{
			const float rounded = RoundToStep(Transform::StabilizeLinearValue(value), linearStep);
			// 0にすると向きも大きさも戻せなくなるので、最小値で止める。
			if (std::fabs(rounded) < 1.0e-4f) return value;
			return rounded;
		};
		const Math::Vector3 scale(roundScale(transform.scale.x), roundScale(transform.scale.y), roundScale(transform.scale.z));

		const Math::Vector3 currentDegrees = transform.GetRotationDegrees360();
		const Math::Vector3 degrees(
			Transform::NormalizeDegrees360(RoundToStep(currentDegrees.x, rotationStepDeg)),
			Transform::NormalizeDegrees360(RoundToStep(currentDegrees.y, rotationStepDeg)),
			Transform::NormalizeDegrees360(RoundToStep(currentDegrees.z, rotationStepDeg)));

		const Math::Matrix rebuilt =
			Math::Matrix::CreateScale(scale.x, scale.y, scale.z) *
			Math::Matrix::CreateFromYawPitchRoll(
				DirectX::XMConvertToRadians(degrees.y),
				DirectX::XMConvertToRadians(degrees.x),
				DirectX::XMConvertToRadians(degrees.z)) *
			Math::Matrix::CreateTranslation(position.x, position.y, position.z);

		const float scaleReference = (std::max)({ std::fabs(scale.x), std::fabs(scale.y), std::fabs(scale.z), 1.0e-3f });
		const float basisTolerance =
			std::sin(DirectX::XMConvertToRadians((std::max)(rotationStepDeg, 0.05f) * 2.0f)) * scaleReference + 1.0e-4f;
		const float translationTolerance = (std::max)(linearStep, 1.0e-4f) * 2.0f + 1.0e-4f;

		for (int row = 0; row < 3; ++row)
		{
			for (int column = 0; column < 3; ++column)
			{
				if (std::fabs(rebuilt.m[row][column] - current.m[row][column]) > basisTolerance) return false;
			}
		}
		for (int column = 0; column < 3; ++column)
		{
			if (std::fabs(rebuilt.m[3][column] - current.m[3][column]) > translationTolerance) return false;
		}

		transform.SetLocalMatrix(rebuilt);
		return true;
	}

	static void TidySelectionNumbers(float rotationStepDeg, float linearStep)
	{
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene) return;

		for (GameObject* go : EditorSelection::GetSelectedGameObjects())
		{
			if (!IsGameObjectAliveInCurrentScene(go)) continue;
			TidyTransformNumbers(go->GetTransform(), rotationStepDeg, linearStep);
		}

		ECS::World& world = scene->GetECS();
		for (ECS::Entity entity : EditorSelection::GetSelectedEcsEntities())
		{
			if (!entity.IsValid() || !world.IsAlive(entity)) continue;
			auto* tr = world.Get<ECS::TransformComponent>(entity);
			if (!tr) continue;
			if (TidyTransformNumbers(tr->transform, rotationStepDeg, linearStep))
			{
				tr->world = BuildFreshEcsWorldMatrix(world, *tr);
				tr->dirty = true;
			}
		}
	}

	static void BeginGizmoUndoIfNeeded(const GizmoTarget&)
	{
		auto& state = GetGizmoUndoState();
		if (state.active) return;

		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene) return;

		state = GizmoUndoState{};
		state.active = true;
		state.scene = scene;
		CollectSelectedTransformTargets(*scene, state.targets, true);
	}

	static void CommitGizmoUndoIfFinished()
	{
		auto& state = GetGizmoUndoState();
		if (!state.active || ImGuizmo::IsUsing()) return;

		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene || scene != state.scene)
		{
			state = GizmoUndoState{};
			return;
		}

		EditorUndoRedo& undo = EditorUndoRedo::Instance();
		const bool grouped = state.targets.size() > 1;
		const bool groupStarted = grouped && undo.BeginGroup("Transform Multiple Objects");

		ECS::World& world = scene->GetECS();
		for (const GroupTransformTarget& item : state.targets)
		{
			if (item.kind == TargetKind::GameObject && IsGameObjectAliveInCurrentScene(item.gameObject))
			{
				const Json after = scene->CaptureEditorGameObjectSnapshot(item.gameObject);
				undo.RecordGameObjectEdited(
					scene,
					item.gameObject,
					item.before,
					after,
					grouped ? "Transform Selected GameObject" : "Transform Gizmo GameObject");
			}
			else if (item.kind == TargetKind::EcsEntity &&
				item.entity.IsValid() &&
				world.IsAlive(item.entity))
			{
				const Json after = scene->CaptureEditorECSObjectSnapshot(item.entity);
				undo.RecordECSObjectEdited(
					scene,
					item.entity,
					item.before,
					after,
					grouped ? "Transform Selected ECS Object" : "Transform Gizmo ECS Object");
			}
		}

		if (groupStarted) undo.EndGroup();
		state = GizmoUndoState{};
	}

	static void ApplyWorldMatrixToTarget(GroupTransformTarget& target, BaseScene& scene, const Math::Matrix& desiredWorld)
	{
		switch (target.kind)
		{
		case TargetKind::GameObject:
			if (target.gameObject && IsGameObjectAliveInCurrentScene(target.gameObject))
			{
				target.gameObject->GetTransform().SetWorldMatrix(desiredWorld);
			}
			break;
		case TargetKind::EcsEntity:
		{
			ECS::World& world = scene.GetECS();
			if (!target.entity.IsValid() || !world.IsAlive(target.entity)) break;
			auto* tr = world.Get<ECS::TransformComponent>(target.entity);
			if (tr)
			{
				ApplyWorldMatrixToEcs(world, *tr, desiredWorld);
			}
			break;
		}
		default:
			break;
		}
	}

	static void ApplyWorldMatrixToSelection(const GizmoTarget& primary, const Math::Matrix& desiredPrimaryWorld)
	{
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene) return;

		std::vector<GroupTransformTarget> targets;
		CollectSelectedTransformTargets(*scene, targets, false);
		if (targets.empty()) return;

		Math::Matrix inversePrimary = primary.worldMatrix;
		inversePrimary = inversePrimary.Invert();

		for (GroupTransformTarget& item : targets)
		{
			// 主選択から見た相対行列を保つため、移動だけでなく回転・拡縮も
			// 選択全体へ同じピボット操作として適用できる。
			item.worldMatrix = item.worldMatrix * inversePrimary * desiredPrimaryWorld;
		}

		// 親を先に更新してから子のWorldを設定すると、子のLocalへ正しく再分解できる。
		std::stable_sort(targets.begin(), targets.end(), [](const GroupTransformTarget& a, const GroupTransformTarget& b)
		{
			return a.hierarchyDepth < b.hierarchyDepth;
		});

		for (GroupTransformTarget& item : targets)
		{
			ApplyWorldMatrixToTarget(item, *scene, item.worldMatrix);
		}
	}

	static bool RadioOperation(const char* label, ImGuizmo::OPERATION value, ImGuizmo::OPERATION& current)
	{
		const bool selected = (current == value);
		if (ImGui::RadioButton(label, selected))
		{
			current = value;
			return true;
		}
		return false;
	}
}

void TransformGizmoEditor::Init()
{
	// ここでは処理しない。
}

void TransformGizmoEditor::DrawUI()
{
	ApplyShortcuts();
	DrawSettingsWindow();
	DrawGizmoOverlay();
}

void TransformGizmoEditor::ApplyShortcuts()
{
	ImGuiIO& io = ImGui::GetIO();
	if (io.WantTextInput || m_dragLockActive || ImGuizmo::IsUsing())
	{
		return;
	}

	if (ImGui::IsKeyPressed(ImGuiKey_W)) m_operation = ImGuizmo::TRANSLATE;
	if (ImGui::IsKeyPressed(ImGuiKey_E)) m_operation = ImGuizmo::ROTATE;
	if (ImGui::IsKeyPressed(ImGuiKey_R)) m_operation = ImGuizmo::SCALE;
	if (ImGui::IsKeyPressed(ImGuiKey_T)) m_operation = ImGuizmo::UNIVERSAL;
	if (ImGui::IsKeyPressed(ImGuiKey_L)) m_mode = ImGuizmo::LOCAL;
	if (ImGui::IsKeyPressed(ImGuiKey_G)) m_mode = ImGuizmo::WORLD;
	// SキーでスナップON/OFFが切り替わると、移動中の誤操作で整数/小数の扱いが変わる。
	// スナップ切り替えはTransform Gizmoウィンドウのチェックボックスだけで行う。
}

void TransformGizmoEditor::DrawSettingsWindow()
{
	ImGui::Begin("Transformギズモ###Transform Gizmo");

	ImGui::Checkbox("有効", &m_enabled);
	ImGui::SameLine();
	if (m_dragLockActive || ImGuizmo::IsUsing())
	{
		ImGui::BeginDisabled();
		ImGui::Checkbox("スナップ（デフォルトON / 操作中ロック）", &m_useSnap);
		ImGui::EndDisabled();
	}
	else
	{
		ImGui::Checkbox("スナップ（デフォルトON / Sキー切替なし）", &m_useSnap);
	}

	ImGui::Checkbox("グリッド表示", &m_drawGrid);
	ImGui::Checkbox("Game画面にマウスがある時だけ操作", &m_requireGameViewportHover);
	ImGui::Checkbox("Game画面内だけに描画", &m_clipToGameViewport);

	ImGui::Separator();

	const bool operationLocked = m_dragLockActive || ImGuizmo::IsUsing();
	if (operationLocked)
	{
		ImGui::TextDisabled("操作中: 操作種類と軸基準をロックしています。");
		ImGui::BeginDisabled();
	}

	ImGui::TextUnformatted("操作");
	RadioOperation("移動 W", ImGuizmo::TRANSLATE, m_operation);
	ImGui::SameLine();
	RadioOperation("回転 E", ImGuizmo::ROTATE, m_operation);
	ImGui::SameLine();
	RadioOperation("拡縮 R", ImGuizmo::SCALE, m_operation);
	ImGui::SameLine();
	RadioOperation("万能 T", ImGuizmo::UNIVERSAL, m_operation);

	if (m_operation != ImGuizmo::SCALE)
	{
		ImGui::TextUnformatted("軸基準");
		if (ImGui::RadioButton("ローカル（L）###Local L", m_mode == ImGuizmo::LOCAL))
		{
			m_mode = ImGuizmo::LOCAL;
		}
		ImGui::SameLine();
		if (ImGui::RadioButton("ワールド（G）###World G", m_mode == ImGuizmo::WORLD))
		{
			m_mode = ImGuizmo::WORLD;
		}
	}

	if (operationLocked)
	{
		ImGui::EndDisabled();
	}

	if (m_useSnap)
	{
		ImGui::Separator();
		if (operationLocked) ImGui::BeginDisabled();
		ImGui::DragFloat3("移動スナップ", m_snapTranslation, 0.1f, 0.0f, 100.0f);
		ImGui::DragFloat3("回転スナップ", m_snapRotation, 1.0f, 0.0f, 180.0f);
		ImGui::DragFloat3("拡縮スナップ", m_snapScale, 0.01f, 0.0f, 10.0f);
		if (operationLocked) ImGui::EndDisabled();
	}

	ImGui::Separator();
	ImGui::Checkbox("離した時に数値を整える", &m_tidyNumbersOnRelease);
	if (m_tidyNumbersOnRelease)
	{
		ImGui::DragFloat("回転の丸め", &m_tidyRotationStepDeg, 0.05f, 0.0f, 15.0f, "%.2f 度");
		ImGui::DragFloat("位置・拡縮の丸め", &m_tidyLinearStep, 0.0005f, 0.0f, 1.0f, "%.4f");
		ImGui::TextDisabled("ギズモを離した時にInspectorの数値を丸めます。0なら丸めません。");
		ImGui::TextDisabled("丸めると姿勢が変わってしまう物（シアーの入った行列など）はそのまま残します。");
	}

	ImGui::Separator();
	ImGui::DragFloat("グリッドサイズ", &m_gridSize, 1.0f, 1.0f, 1000.0f);
	ImGui::SliderFloat("ギズモサイズ", &m_gizmoSizeClipSpace, 0.05f, 0.30f);

	if (EditorSelection::IsTransformGizmoSuppressed())
	{
		ImGui::TextDisabled("Terrainのビューポート編集がポインターを使用中のため、通常ギズモとグリッドを停止しています。");
	}

	GizmoTarget target;
	if (ResolveCurrentTarget(target))
	{
		ImGui::Text("選択: %s / 合計 %d", target.label, static_cast<int>(EditorSelection::GetSelectionCount()));
	}
	else
	{
		ImGui::TextUnformatted("選択: Transformを持つGameObject/ECSを選んでください。");
	}

	const Camera* camera = Camera::GetActiveCamera();
	if (!camera)
	{
		ImGui::TextUnformatted("カメラ: ActiveCameraなし");
	}

	auto gameScreen = ImGuiManager::Instance().GetEditor<GameScreen>();
	if (!gameScreen || !gameScreen->HasValidViewport())
	{
		ImGui::TextUnformatted("Game画面: 未設定");
	}

	ImGui::End();
}

// 操作の種類に合うスナップ量 (回転・拡縮・それ以外は移動)。
const float* TransformGizmoEditor::SnapForOperation(ImGuizmo::OPERATION operation) const
{
	switch (operation)
	{
	case ImGuizmo::ROTATE: return m_snapRotation;
	case ImGuizmo::SCALE:
	case ImGuizmo::SCALEU: return m_snapScale;
	default: return m_snapTranslation;
	}
}

void TransformGizmoEditor::DrawGizmoOverlay()
{
	// ギズモを出せない時はドラッグ状態を解除し、途中の Undo を確定する。
	const auto cancel = [this]()
	{
		m_dragLockActive = false;
		CommitGizmoUndoIfFinished();
	};
	if (EditorSelection::IsTransformGizmoSuppressed() || !m_enabled) return cancel();
	const Camera* camera = Camera::GetActiveCamera();
	if (!camera) return cancel();
	auto gameScreen = ImGuiManager::Instance().GetEditor<GameScreen>();
	if (!gameScreen || !gameScreen->HasValidViewport()) return cancel();
	GizmoTarget target;
	if (!ResolveCurrentTarget(target)) return cancel();
	const auto& viewport = gameScreen->GetViewportRect();
	if (!viewport.drawList || !viewport.window) return cancel();

	const bool allowInput = (!m_requireGameViewportHover || viewport.hovered || ImGuizmo::IsUsing());

	float view[16]{};
	float proj[16]{};
	float model[16]{};
	float identity[16]{};
	CopyMatrixToFloatArray(camera->GetCameraViewMatrix(), view);
	CopyMatrixToFloatArray(camera->GetProjMatrix(), proj);
	CopyMatrixToFloatArray(target.worldMatrix, model);
	CopyMatrixToFloatArray(Math::Matrix::Identity, identity);

	// ドラッグ中は開始時の設定で固定する (途中でショートカットを押しても操作が変わらない)。
	const ImGuizmo::OPERATION activeOperation = m_dragLockActive ? m_lockedOperation : m_operation;
	const ImGuizmo::MODE activeMode = m_dragLockActive ? m_lockedMode : m_mode;
	const bool activeUseSnap = m_dragLockActive ? m_lockedUseSnap : m_useSnap;
	const float* snap = activeUseSnap ? (m_dragLockActive ? m_lockedSnap : SnapForOperation(activeOperation)) : nullptr;

	// 重要:
	// Game 画面は ImGui::Image として表示されているため、ForegroundDrawList だけに描くと
	// ImGuizmo 内部の HoveredWindow 判定が Game ウィンドウに一致せず、表示されても掴めない。
	// そのため描画先は Game ウィンドウの DrawList、入力判定の代替ウィンドウも Game に固定する。
	ImGuizmo::SetDrawlist(viewport.drawList);
	ImGuizmo::SetAlternativeWindow(viewport.window);
	ImGuizmo::SetRect(viewport.x, viewport.y, viewport.width, viewport.height);
	ImGuizmo::SetOrthographic(false);
	ImGuizmo::AllowAxisFlip(false);
	ImGuizmo::SetGizmoSizeClipSpace(m_gizmoSizeClipSpace);
	ImGuizmo::Enable(allowInput);

	if (m_clipToGameViewport)
	{
		viewport.drawList->PushClipRect(
			ImVec2(viewport.x, viewport.y), ImVec2(viewport.x + viewport.width, viewport.y + viewport.height), true);
	}
	if (m_drawGrid) ImGuizmo::DrawGrid(view, proj, identity, m_gridSize);
	const bool manipulated = ImGuizmo::Manipulate(view, proj, activeOperation, activeMode, model, nullptr, snap);

	// 直接選択のRay/Sprite判定はExportToEditorで先に候補を集める。
	// Manipulate後ならImGuizmoが同じクリックを所有したか確定しているため、
	// ギズモ上/操作中はそのフレームのviewport pickを破棄する。
	if (ImGuizmo::IsOver() || ImGuizmo::IsUsing()) EditorSelection::BlockViewportPickForCurrentFrame();
	if (m_clipToGameViewport) viewport.drawList->PopClipRect();
	ImGuizmo::Enable(true);
	ImGuizmo::SetAlternativeWindow(nullptr);

	if (manipulated)
	{
		if (!m_dragLockActive)
		{
			m_dragLockActive = true;
			m_lockedOperation = m_operation;
			m_lockedMode = m_mode;
			m_lockedUseSnap = m_useSnap;
			const float* sourceSnap = SnapForOperation(m_lockedOperation);
			std::copy(sourceSnap, sourceSnap + 3, m_lockedSnap);
		}
		BeginGizmoUndoIfNeeded(target);
		ApplyWorldMatrixToSelection(target, MatrixFromFloatArray(model));
	}
	else if (!ImGuizmo::IsUsing())
	{
		// 離した瞬間に一度だけ整える。Undo の after 記録より前に行う。
		// 触っていない項目は丸めない。移動しただけの物の回転値が動くと戸惑うため。
		if (m_dragLockActive && m_tidyNumbersOnRelease)
		{
			const bool rotated = m_lockedOperation == ImGuizmo::ROTATE || m_lockedOperation == ImGuizmo::UNIVERSAL;
			const bool movedOrScaled =
				m_lockedOperation == ImGuizmo::TRANSLATE || m_lockedOperation == ImGuizmo::SCALE ||
				m_lockedOperation == ImGuizmo::SCALEU || m_lockedOperation == ImGuizmo::UNIVERSAL;
			TidySelectionNumbers(rotated ? m_tidyRotationStepDeg : 0.0f, movedOrScaled ? m_tidyLinearStep : 0.0f);
		}
		m_dragLockActive = false;
	}

	CommitGizmoUndoIfFinished();
}
