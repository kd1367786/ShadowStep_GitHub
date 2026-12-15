#include "Inspector.h"

#include <typeinfo>
#include <variant>

#include "Editor/Selection/EditorSelection.h"
#include "Editor/UndoRedo/EditorUndoRedo.h"
#include "Framework/Core/Utf8StringUtil.h"
#include "Framework/Platform/Win32PathUtils.h"

#include "Framework/ECS/ECSObject.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"

namespace
{
	static bool ContainsCaseInsensitive(const char* haystack, const char* needle)
	{
		if (!haystack || !needle) return false;
		if (*needle == 0) return true;

		const auto lower = [](unsigned char c) { return (unsigned char)std::tolower(c); };
		for (const char* h = haystack; *h; ++h)
		{
			const char* hIt = h;
			const char* nIt = needle;
			while (*hIt && *nIt && lower((unsigned char)*hIt) == lower((unsigned char)*nIt))
			{
				++hIt;
				++nIt;
			}
			if (*nIt == 0) return true;
		}
		return false;
	}

	static constexpr ECS::Editor::ComponentCategory kComponentCategoryDisplayOrder[] =
	{
		ECS::Editor::ComponentCategory::Transform,
		ECS::Editor::ComponentCategory::Render,
		ECS::Editor::ComponentCategory::Light,
		ECS::Editor::ComponentCategory::Physics,
		ECS::Editor::ComponentCategory::Audio,
		ECS::Editor::ComponentCategory::Effect,
		ECS::Editor::ComponentCategory::Camera,
		ECS::Editor::ComponentCategory::Node,
		ECS::Editor::ComponentCategory::NodeRuntime,
		ECS::Editor::ComponentCategory::Gameplay,
		ECS::Editor::ComponentCategory::Basic,
		ECS::Editor::ComponentCategory::Other,
	};

	static bool MatchesComponentFilter(const ECS::Editor::ComponentEntry& entry, const char* filter)
	{
		if (!filter || filter[0] == 0) return true;
		return ContainsCaseInsensitive(entry.name.c_str(), filter)
			|| ContainsCaseInsensitive(ECS::Editor::ComponentCategoryLabel(entry.category), filter);
	}

	static void DrawInlineClearButton(const char* id, char* buf, size_t bufSize)
	{
		ImGui::SameLine();
		ImGui::PushID(id);
		if (ImGui::SmallButton("クリア###Clear"))
		{
			if (buf && bufSize > 0) buf[0] = 0;
		}
		ImGui::PopID();
	}

	static bool EndsWithIgnoreCase(const std::string& value, const std::string& suffix)
	{
		if (value.size() < suffix.size()) return false;
		const size_t off = value.size() - suffix.size();
		for (size_t i = 0; i < suffix.size(); ++i)
		{
			unsigned char a = static_cast<unsigned char>(value[off + i]);
			unsigned char b = static_cast<unsigned char>(suffix[i]);
			if (std::tolower(a) != std::tolower(b)) return false;
		}
		return true;
	}

	// std::filesystem::path を narrow string で直接作ったり .string() で取り出したりすると、
	// Windowsでは UTF-8 ではなくシステムのANSIコードページ(日本語環境ならCP932)で
	// 変換される。UTF-8のままのファイル名を渡すと、そこで文字化けした名前の
	// ファイルが実際に作られてしまう。パスの出入りは必ずこの2つを通す。
	static std::filesystem::path MakeFilesystemPath_Inspector(const std::string& text)
	{
		return Win32PathUtils::Utf8ToFsPath(Utf8StringUtil::NormalizeUtf8(text));
	}

	static std::string PathToUtf8String_Inspector(const std::filesystem::path& path)
	{
		return Win32PathUtils::NormalizeSlashes(Win32PathUtils::FsPathToUtf8Generic(path));
	}

	static std::string SanitizeEcsObjectFileStem(std::string name)
	{
		for (char& c : name)
		{
			const unsigned char uc = static_cast<unsigned char>(c);
			if (uc < 32)
			{
				c = '_';
				continue;
			}
			switch (c)
			{
			case '<': case '>': case ':': case '"':
			case '/': case '\\': case '|': case '?': case '*':
				c = '_';
				break;
			default:
				break;
			}
		}
		while (!name.empty() && (name.back() == ' ' || name.back() == '.'))
		{
			name.pop_back();
		}
		if (name.empty()) name = "ECSObject";
		return name;
	}

	static std::string EnsureEcsObjectJsonFilename(std::string name)
	{
		name = SanitizeEcsObjectFileStem(name);
		if (!EndsWithIgnoreCase(name, ".json"))
		{
			name += ".ecsobj.json";
		}
		return name;
	}

	static std::string BuildEcsObjectLibraryPath(const char* folder, const char* saveName)
	{
		std::string dir = (folder && folder[0]) ? folder : "Data/Save/ECSObjects";
		std::string file = EnsureEcsObjectJsonFilename((saveName && saveName[0]) ? saveName : "ECSObject");
		std::filesystem::path p = MakeFilesystemPath_Inspector(dir) / MakeFilesystemPath_Inspector(file);
		return PathToUtf8String_Inspector(p);
	}

	static void RefreshEcsObjectJsonFileList(
		const char* folder,
		std::vector<std::string>& outLabels,
		std::vector<std::string>& outPaths)
	{
		outLabels.clear();
		outPaths.clear();

		const std::filesystem::path dir =
			MakeFilesystemPath_Inspector((folder && folder[0]) ? folder : "Data/Save/ECSObjects");
		std::error_code ec;
		if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec))
		{
			return;
		}

		std::vector<std::pair<std::string, std::string>> tmp;
		for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
		{
			const auto& entry = *it;
			if (!entry.is_regular_file(ec)) continue;

			const std::filesystem::path path = entry.path();
			std::string filename = PathToUtf8String_Inspector(path.filename());
			if (!EndsWithIgnoreCase(filename, ".json")) continue;

			tmp.emplace_back(filename, PathToUtf8String_Inspector(path));
		}
		std::sort(tmp.begin(), tmp.end(),
			[](const auto& a, const auto& b) { return a.first < b.first; });

		outLabels.reserve(tmp.size());
		outPaths.reserve(tmp.size());
		for (const auto& item : tmp)
		{
			outLabels.push_back(item.first);
			outPaths.push_back(item.second);
		}
	}

	static bool BeginFramedComponentHeader(const char* label, bool forceExpand, bool forceCollapse)
	{
		ImGuiTreeNodeFlags flags =
			ImGuiTreeNodeFlags_Framed |
			ImGuiTreeNodeFlags_FramePadding |
			ImGuiTreeNodeFlags_OpenOnArrow |
			ImGuiTreeNodeFlags_OpenOnDoubleClick;

		if (forceExpand) ImGui::SetNextItemOpen(true, ImGuiCond_Always);
		if (forceCollapse) ImGui::SetNextItemOpen(false, ImGuiCond_Always);

		return ImGui::TreeNodeEx("##comp", flags, "%s", label);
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
}

void InspectorEditor::Init()
{
	// ここでは処理しない。
}

void InspectorEditor::DrawUI()
{
	ImGui::Begin("インスペクター###Inspector");

	switch (EditorSelection::GetKind())
	{
	case EditorSelection::Kind::GameObject:
		DrawGameObjectInspector();
		break;
	case EditorSelection::Kind::ECS:
	case EditorSelection::Kind::ECSBatchInstance:
		DrawEcsInspector();
		break;
	default:
		ImGui::TextUnformatted("オブジェクトツリーから対象を選択してください。");
		break;
	}

	ImGui::End();
}

void InspectorEditor::DrawGameObjectInspector()
{
	GameObject* go = EditorSelection::GetGameObject();
	if (!IsGameObjectAliveInCurrentScene(go))
	{
		EditorSelection::ClearIfSelected(go);
		ImGui::TextUnformatted("（選択が無効です）");
		return;
	}

	ImGui::Text("GameObject: %p", static_cast<void*>(go));
	const size_t selectedCount = EditorSelection::GetSelectionCount();
	if (selectedCount > 1)
	{
		ImGui::TextDisabled("%dオブジェクトを複数選択しています。Inspectorは主選択のみ編集し、Transformギズモでは全選択を移動します。", static_cast<int>(selectedCount));
	}

	go->ExposeToEditor();


	ImGui::Separator();
	const std::string destroyLabel = selectedCount > 1
		? "Destroy Selected (" + std::to_string(selectedCount) + ")"
		: "Destroy GameObject";
	if (ImGui::Button(destroyLabel.c_str()))
	{
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (scene)
		{
			EditorSelection::DeleteAllSelected(scene, false);
		}
		return;
	}
	ImGui::SameLine();
	if (ImGui::Button("選択解除###Clear Selection"))
	{
		EditorSelection::Clear();
	}
}

namespace
{
	// Component 一覧の表示状態。Inspector を閉じても次に開いた時に同じ状態にする。
	struct ComponentListUiState
	{
		char filter[128]{};
		bool forceExpandAll = false;
		bool forceCollapseAll = false;
	};
	ComponentListUiState g_componentListUi;

	// Entity 番号・削除ボタン・名前。Entity を消したら false (このフレームの Inspector はここで終える)。
	bool DrawEcsEntityHeader(BaseScene* scene, ECS::Entity e, ECS::ECSObject* sceneObject)
	{
		ImGui::Text("Entity: (%u,%u)", e.index, e.generation);
		const size_t selectedCount = EditorSelection::GetSelectionCount();
		const bool batchInstanceSelected = EditorSelection::HasEcsBatchInstance();
		if (selectedCount > 1)
		{
			ImGui::TextDisabled("%dオブジェクトを複数選択しています。Inspectorは主選択のみ編集し、Transformギズモでは全選択を移動します。", static_cast<int>(selectedCount));
		}
		if (batchInstanceSelected)
		{
			ImGui::TextDisabled("選択中のバッチインスタンス: %d", EditorSelection::GetEcsBatchInstanceIndex());
			ImGui::TextDisabled("バッチインスタンス選択中はルートTransformギズモを無効にします。Game画面のインスタンス用ギズモを使ってください。");
			if (ImGui::SmallButton("選択中のバッチインスタンスを削除###Delete Selected Batch Instance") && EditorSelection::DeleteSelectedEcsBatchInstance(scene))
			{
				ImGui::TextUnformatted("（バッチインスタンスは削除済みです）");
				return false;
			}
			ImGui::SameLine();
			ImGui::TextDisabled("Game画面ではDeleteキーでも同じ操作を実行できます。");
		}

		// 1つの Entity を (子ごと) 消して Undo に積む。
		auto deleteEntity = [&](bool withChildren, const char* undoLabel)
			{
				Json before;
				if (scene->DeleteEditorECSObject(e, withChildren, &before))
				{
					EditorUndoRedo::Instance().RecordECSObjectDeleted(scene, e, before, undoLabel);
				}
				EditorSelection::Clear();
			};

		ImGui::SameLine();
		const std::string deleteLabel = selectedCount > 1
			? "Delete Selected (" + std::to_string(selectedCount) + ")"
			: (batchInstanceSelected ? "Delete Root Entity" : "Delete Entity");
		if (ImGui::SmallButton(deleteLabel.c_str()))
		{
			if (batchInstanceSelected) deleteEntity(false, "Delete ECS Entity");
			else EditorSelection::DeleteAllSelected(scene, false);
			ImGui::TextUnformatted("（選択オブジェクトは削除済みです）");
			return false;
		}
		ImGui::SameLine();
		ImGui::BeginDisabled(selectedCount > 1);
		const bool deleteWithChildren = ImGui::SmallButton("子を含めてEntityを削除###Delete Entity With Children");
		ImGui::EndDisabled();
		if (deleteWithChildren)
		{
			deleteEntity(true, "Delete ECS Entity With Children");
			ImGui::TextUnformatted("（Entityの子階層は削除済みです）");
			return false;
		}

		if (sceneObject)
		{
			char buf[512]{};
			Utf8StringUtil::CopyUtf8ToBuffer(buf, sizeof(buf), sceneObject->GetName());
			const std::string entityId = std::to_string(e.index) + ":" + std::to_string(e.generation);
			const std::string nameHint = "Entity(" + std::to_string(e.index) + "," + std::to_string(e.generation) + ")";
			const std::string nameInputLabel = "Name##EcsEntityName_" + entityId;
			if (ImGui::InputTextWithHint(nameInputLabel.c_str(), nameHint.c_str(), buf, sizeof(buf)))
			{
				sceneObject->SetName(Utf8StringUtil::NormalizeUtf8(buf));
			}
		}
		return true;
	}

	// Entity 単位で PreUpdate / Update / PostUpdate を止める・再開する。
	void DrawEcsUpdateControl(BaseScene* scene, ECS::World& world, ECS::Entity e)
	{
		if (!ImGui::CollapsingHeader("更新制御###Update Control", ImGuiTreeNodeFlags_DefaultOpen)) return;

		const ECS::SystemPhaseMask mask = world.GetEntityUpdateMask(e);
		auto phaseCheckbox = [&](const char* label, ECS::SystemPhase phase)
			{
				const ECS::SystemPhaseMask bit = ECS::PhaseBit(phase);
				bool running = (mask & bit) != 0;
				if (!ImGui::Checkbox(label, &running)) return;
				if (running) scene->ResumeEntity(e, bit);
				else scene->StopEntity(e, bit);
			};
		phaseCheckbox("PreUpdate##ecsUpdateControl", ECS::SystemPhase::PreUpdate);
		ImGui::SameLine();
		phaseCheckbox("Update##ecsUpdateControl", ECS::SystemPhase::Update);
		ImGui::SameLine();
		phaseCheckbox("PostUpdate##ecsUpdateControl", ECS::SystemPhase::PostUpdate);
		if (ImGui::SmallButton("すべての更新フェーズを停止##ecsUpdateControl")) scene->StopEntity(e);
		ImGui::SameLine();
		if (ImGui::SmallButton("すべての更新フェーズを再開##ecsUpdateControl")) scene->ResumeEntity(e);
		ImGui::TextDisabled("Entity単位でPreUpdate / Update / PostUpdateだけを停止・再開します。DrawとInspectorは止めません。");
		if (scene->GetGloballyStoppedUpdatePhases() != ECS::SystemPhaseMask_None)
		{
			ImGui::TextDisabled("Scene一括停止中です。Resumeしたフェーズだけ例外として動作します。");
		}
	}

	bool HasEntryInCategory(const std::vector<const ECS::Editor::ComponentEntry*>& entries, ECS::Editor::ComponentCategory category)
	{
		return std::any_of(entries.begin(), entries.end(),
			[&](const ECS::Editor::ComponentEntry* entry) { return entry->category == category; });
	}

	// まだ付いていない Component をカテゴリ別メニューから追加する。
	void DrawAddComponentMenu(ECS::World& world, ECS::Entity e, const std::vector<const ECS::Editor::ComponentEntry*>& addable)
	{
		if (addable.empty())
		{
			ImGui::TextUnformatted("コンポーネント追加: 登録済みのコンポーネントはすべて付与済みです。");
			return;
		}
		if (ImGui::Button("Componentを追加###Add Component")) ImGui::OpenPopup("AddComponentPopup");
		ImGui::SameLine();
		ImGui::TextDisabled("追加可能: %d件", static_cast<int>(addable.size()));
		if (!ImGui::BeginPopup("AddComponentPopup")) return;

		ImGui::TextUnformatted("コンポーネント追加");
		ImGui::Separator();
		std::vector<const ECS::Editor::ComponentEntry*> visible;
		for (const auto* entry : addable)
		{
			if (MatchesComponentFilter(*entry, g_componentListUi.filter)) visible.push_back(entry);
		}
		for (const auto category : kComponentCategoryDisplayOrder)
		{
			if (!HasEntryInCategory(visible, category)) continue;
			if (!ImGui::BeginMenu(ECS::Editor::ComponentCategoryLabel(category))) continue;
			for (const auto* entry : visible)
			{
				if (entry->category == category && ImGui::MenuItem(entry->name.c_str()) && entry->add)
				{
					entry->add(world, e);
				}
			}
			ImGui::EndMenu();
		}
		ImGui::EndPopup();
	}

	// 付いている Component 1つ分。見出し・右クリックメニュー・右端の削除ボタン・中身。
	void DrawAttachedComponent(ECS::World& world, ECS::Entity e, const ECS::Editor::ComponentEntry& entry, bool forceExpand, bool forceCollapse)
	{
		ImGui::PushID(entry.name.c_str());
		const ImGuiStyle& style = ImGui::GetStyle();
		const char* removeLabel = "X";
		const float removeBtnW = ImGui::CalcTextSize(removeLabel).x + style.FramePadding.x * 2.0f;
		ImGui::Columns(2, "comp_cols", false);
		ImGui::SetColumnWidth(1, removeBtnW + style.ItemInnerSpacing.x * 2.0f);

		const bool open = BeginFramedComponentHeader(entry.name.c_str(), forceExpand, forceCollapse);
		const float headerMinY = ImGui::GetItemRectMin().y;
		const float headerMaxY = ImGui::GetItemRectMax().y;

		bool removed = false;
		if (ImGui::BeginPopupContextItem("comp_ctx"))
		{
			if (entry.remove && ImGui::MenuItem("Componentを削除###Remove component"))
			{
				entry.remove(world, e);
				removed = true;
			}
			ImGui::EndPopup();
		}

		ImGui::NextColumn();
		if (!removed && entry.remove)
		{
			// 削除ボタンは見出しの高さの中央へ置く。
			ImVec2 cur = ImGui::GetCursorScreenPos();
			cur.y = headerMinY + (headerMaxY - headerMinY - ImGui::GetFrameHeight()) * 0.5f;
			ImGui::SetCursorScreenPos(cur);
			if (ImGui::SmallButton(removeLabel))
			{
				entry.remove(world, e);
				removed = true;
			}
			else if (ImGui::IsItemHovered())
			{
				ImGui::SetTooltip("コンポーネントを削除");
			}
		}
		ImGui::Columns(1);

		if (open)
		{
			if (!removed)
			{
				ImGui::Spacing();
				if (entry.draw) entry.draw(world, e);
				ImGui::Spacing();
			}
			ImGui::TreePop();
		}
		ImGui::PopID();
	}
}

void InspectorEditor::DrawEcsInspector()
{
	BaseScene* scene = SceneManager::Instance().GetCurrentScene();
	if (!scene)
	{
		ImGui::TextUnformatted("シーン: なし");
		return;
	}

	ECS::World& world = scene->GetECS();
	const ECS::Entity e = EditorSelection::GetEcs();
	if (!e.IsValid() || !world.IsAlive(e))
	{
		EditorSelection::ClearIfSelected(e);
		ImGui::TextUnformatted("（Entityは既に存在しません）");
		return;
	}

	auto& list = scene->GetECSGameObjects();
	auto it = std::find_if(list.begin(), list.end(), [&](ECS::ECSObject& o) { return o.IsValid() && o.Handle() == e; });
	if (!DrawEcsEntityHeader(scene, e, it != list.end() ? &*it : nullptr)) return;

	ImGui::Separator();
	DrawEcsUpdateControl(scene, world, e);
	ImGui::TextUnformatted("保存・復元・複製はオブジェクトツリー（ECS）から操作できます。");
	ImGui::TextDisabled("ツリー内のECSオブジェクトを右クリックすると操作メニューを開きます。");

	auto& ui = g_componentListUi;
	ImGui::TextUnformatted("コンポーネント");
	ImGui::SameLine();
	if (ImGui::SmallButton("すべて展開###Expand All")) ui.forceExpandAll = true;
	ImGui::SameLine();
	if (ImGui::SmallButton("すべて折りたたむ###Collapse All")) ui.forceCollapseAll = true;
	ImGui::SameLine();
	ImGui::SetNextItemWidth(260.0f);
	ImGui::InputTextWithHint("##compFilter", "Filter (name/category)", ui.filter, sizeof(ui.filter));
	DrawInlineClearButton("compFilterClear", ui.filter, sizeof(ui.filter));

	// 付いている / 付けられる Component を1回だけ調べる (has() をカテゴリごとに何度も呼ばない)。
	ECS::Editor::SortOnce();
	std::vector<const ECS::Editor::ComponentEntry*> attached;
	std::vector<const ECS::Editor::ComponentEntry*> addable;
	for (const auto& entry : ECS::Editor::Components())
	{
		if (!entry.has) continue;
		if (entry.has(world, e))
		{
			if (MatchesComponentFilter(entry, ui.filter)) attached.push_back(&entry);
		}
		else
		{
			addable.push_back(&entry);
		}
	}

	DrawAddComponentMenu(world, e, addable);
	ImGui::Separator();

	const bool forceExpand = ui.forceExpandAll;
	const bool forceCollapse = ui.forceCollapseAll;
	ui.forceExpandAll = false;
	ui.forceCollapseAll = false;
	for (const auto category : kComponentCategoryDisplayOrder)
	{
		if (!HasEntryInCategory(attached, category)) continue;
		const char* categoryLabel = ECS::Editor::ComponentCategoryLabel(category);
		ImGui::PushID(categoryLabel);
		if (ImGui::CollapsingHeader(categoryLabel, ImGuiTreeNodeFlags_DefaultOpen))
		{
			for (const auto* entry : attached)
			{
				if (entry->category == category) DrawAttachedComponent(world, e, *entry, forceExpand, forceCollapse);
			}
		}
		ImGui::PopID();
	}

	ImGui::Separator();
	if (ImGui::Button("選択解除###Clear Selection"))
	{
		EditorSelection::Clear();
	}
}
