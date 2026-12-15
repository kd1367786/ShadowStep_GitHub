#include "Pch.h"
#include "Scr/Common/Ui/cmp_UiGroupMember.h"
#include <imgui_stdlib.h>

#include "Framework/ECS/ECSComponentFactory.h"

// ---- ヘッダーから移動したInspector補助処理 ----

void ECS::cmp_UiGroupMember::DrawPhaseMaskEditor()
{
	bool pre = (entityUpdatePhaseMask & 0x1u) != 0;
	bool update = (entityUpdatePhaseMask & 0x2u) != 0;
	bool post = (entityUpdatePhaseMask & 0x4u) != 0;
	if (ImGui::Checkbox("事前更新###PreUpdate", &pre)) entityUpdatePhaseMask = (entityUpdatePhaseMask & ~0x1u) | (pre ? 0x1u : 0u);
	ImGui::SameLine();
	if (ImGui::Checkbox("更新###Update", &update)) entityUpdatePhaseMask = (entityUpdatePhaseMask & ~0x2u) | (update ? 0x2u : 0u);
	ImGui::SameLine();
	if (ImGui::Checkbox("事後更新###PostUpdate", &post)) entityUpdatePhaseMask = (entityUpdatePhaseMask & ~0x4u) | (post ? 0x4u : 0u);
	entityUpdatePhaseMask &= 0x7u;
}

void ECS::cmp_UiGroupMember::DrawGroupNameEditor(World* world)
{
	std::vector<std::string> groups;
	if (world)
	{
		std::unordered_set<std::string> unique;
		world->ViewAll<cmp_UiGroupMember>([&](Entity, cmp_UiGroupMember& member)
			{
				if (!member.groupName.empty()) unique.insert(member.groupName);
			});
		groups.assign(unique.begin(), unique.end());
		std::sort(groups.begin(), groups.end());
	}

	if (!groups.empty())
	{
		const std::string preview = groupName.empty() ? std::string("<未設定>") : groupName;
		if (ImGui::BeginCombo("Group名リスト", preview.c_str()))
		{
			for (const std::string& group : groups)
			{
				const bool selected = group == groupName;
				if (ImGui::Selectable(group.c_str(), selected)) groupName = group;
				if (selected) ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}
	}

	ImGui::InputText("Group名", &groupName);
	ImGui::TextDisabled("既存Groupは上のリストから選ぶと誤字を防げます。新しいGroupを作る時だけ直接入力してください。");
}

void ECS::cmp_UiGroupMember::ExposeToEditorWithContext(World* world, Entity entity)
{
	(void)entity;
	ImGui::Checkbox("有効", &enabled);
	DrawGroupNameEditor(world);
	ImGui::Checkbox("Scene開始時に初期状態を反映", &applyStartStateOnSceneStart);
	ImGui::Checkbox("現在状態を初期状態にも保存", &syncCurrentStateToStartState);
	ImGui::Checkbox("初期表示", &startVisible);
	if (ImGui::Checkbox("現在表示", &visible) && syncCurrentStateToStartState) startVisible = visible;
	ImGui::Checkbox("初期クリック可", &startInteractable);
	if (ImGui::Checkbox("現在クリック可", &interactable) && syncCurrentStateToStartState) startInteractable = interactable;

	ImGui::SeparatorText("Entity動作");
	ImGui::Checkbox("Entity Updateも制御する", &affectEntityUpdateControl);
	ImGui::Checkbox("初期動作", &startActive);
	if (ImGui::Checkbox("現在動作", &active) && syncCurrentStateToStartState) startActive = active;
	DrawPhaseMaskEditor();
	ImGui::TextDisabled("ONにすると、このGroupの表示制御とは別に、EntityのPreUpdate/Update/PostUpdateをStop/Resumeできます。");

	ImGui::SeparatorText("制御対象");
	ImGui::Checkbox("SpriteRenderer", &affectSpriteRenderer);
	ImGui::Checkbox("StringRender", &affectStringRender);
	ImGui::Checkbox("CollisionNode2D", &affectCollisionNode2D);
	ImGui::Checkbox("コライダー2D###Collider2D", &affectCollider2D);
	ImGui::Checkbox("UiTween2D", &affectUiTween2D);
	ImGui::Checkbox("HoverScale2D", &affectHoverScale2D);
	ImGui::Checkbox("SettingWidget2D", &affectSettingWidget2D);
	ImGui::Checkbox("SettingCheckBox2D", &affectSettingCheckBox2D);
	ImGui::Checkbox("SettingSlider2D", &affectSettingSlider2D);
	ImGui::Checkbox("SettingList2D", &affectSettingList2D);
	ImGui::Checkbox("ScrollView2D", &affectScrollView2D);
	ImGui::Checkbox("子Entityも制御", &affectDescendantEntities);
	ImGui::TextDisabled("OFFなら、このcmp_UiGroupMemberが付いたEntity単体だけを制御します。子カメラや子UIを勝手に止めたくない場合はOFFのままにしてください。");

	ImGui::SeparatorText("状態");
	ImGui::TextWrapped("%s", runtimeStatus.c_str());
	ImGui::TextDisabled("同じGroup名を持つUI/Entityを、NodeGraphのGroupノードからまとめて表示/非表示/動作停止できます。");
}



// ---- エディタ表示・保存/読込 ----

void ECS::cmp_UiGroupMember::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["groupName"] = groupName;
	json["startVisible"] = startVisible;
	json["visible"] = visible;
	json["startInteractable"] = startInteractable;
	json["interactable"] = interactable;
	json["applyStartStateOnSceneStart"] = applyStartStateOnSceneStart;
	json["syncCurrentStateToStartState"] = syncCurrentStateToStartState;
	json["startActive"] = startActive;
	json["active"] = active;
	json["affectEntityUpdateControl"] = affectEntityUpdateControl;
	json["entityUpdatePhaseMask"] = entityUpdatePhaseMask;
	json["affectSpriteRenderer"] = affectSpriteRenderer;
	json["affectStringRender"] = affectStringRender;
	json["affectCollisionNode2D"] = affectCollisionNode2D;
	json["affectCollider2D"] = affectCollider2D;
	json["affectUiTween2D"] = affectUiTween2D;
	json["affectHoverScale2D"] = affectHoverScale2D;
	json["affectSettingWidget2D"] = affectSettingWidget2D;
	json["affectSettingCheckBox2D"] = affectSettingCheckBox2D;
	json["affectSettingSlider2D"] = affectSettingSlider2D;
	json["affectSettingList2D"] = affectSettingList2D;
	json["affectScrollView2D"] = affectScrollView2D;
	json["affectDescendantEntities"] = affectDescendantEntities;
}

void ECS::cmp_UiGroupMember::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	groupName = json.value("groupName", groupName);
	startVisible = json.value("startVisible", startVisible);
	visible = json.value("visible", visible);
	startInteractable = json.value("startInteractable", startInteractable);
	interactable = json.value("interactable", interactable);
	applyStartStateOnSceneStart = json.value("applyStartStateOnSceneStart", applyStartStateOnSceneStart);
	syncCurrentStateToStartState = json.value("syncCurrentStateToStartState", syncCurrentStateToStartState);
	if (syncCurrentStateToStartState)
	{
		if (json.contains("visible")) startVisible = visible;
		if (json.contains("interactable")) startInteractable = interactable;
	}
	startActive = json.value("startActive", startActive);
	active = json.value("active", active);
	if (syncCurrentStateToStartState && json.contains("active")) startActive = active;
	affectEntityUpdateControl = json.value("affectEntityUpdateControl", affectEntityUpdateControl);
	entityUpdatePhaseMask = json.value("entityUpdatePhaseMask", entityUpdatePhaseMask);
	entityUpdatePhaseMask &= 0x7u;
	affectSpriteRenderer = json.value("affectSpriteRenderer", affectSpriteRenderer);
	affectStringRender = json.value("affectStringRender", affectStringRender);
	affectCollisionNode2D = json.value("affectCollisionNode2D", affectCollisionNode2D);
	affectCollider2D = json.value("affectCollider2D", affectCollider2D);
	affectUiTween2D = json.value("affectUiTween2D", affectUiTween2D);
	affectHoverScale2D = json.value("affectHoverScale2D", affectHoverScale2D);
	affectSettingWidget2D = json.value("affectSettingWidget2D", affectSettingWidget2D);
	affectSettingCheckBox2D = json.value("affectSettingCheckBox2D", affectSettingCheckBox2D);
	affectSettingSlider2D = json.value("affectSettingSlider2D", affectSettingSlider2D);
	affectSettingList2D = json.value("affectSettingList2D", affectSettingList2D);
	affectScrollView2D = json.value("affectScrollView2D", affectScrollView2D);
	affectDescendantEntities = json.value("affectDescendantEntities", affectDescendantEntities);
	runtimeStartApplied = false;
	runtimeStatus = enabled ? "UI Group待機中" : "UI Group無効";
}

void ECS::cmp_UiGroupMember::ExposeToEditor()
{
	ExposeToEditorWithContext(nullptr, {});
}

namespace HRGen_cmp_UiGroupMember
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_UiGroupMember);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 613;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Other;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_UiGroupMember>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::cmp_UiGroupMember>(e))
		{
			w.Emplace<ECS::cmp_UiGroupMember>(e);
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<ECS::cmp_UiGroupMember>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_UiGroupMember>(e))
		{
			c->ExposeToEditorWithContext(&w, e);
		}
	}

	static bool SaveMain(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_UiGroupMember>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_UiGroupMember>(e);
		if (!c) c = w.Emplace<ECS::cmp_UiGroupMember>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_UiGroupMember(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_UiGroupMember,
		HRGen_cmp_UiGroupMember::kCategory,
		HRGen_cmp_UiGroupMember::kOrder,
		&HRGen_cmp_UiGroupMember::Has,
		&HRGen_cmp_UiGroupMember::Add,
		&HRGen_cmp_UiGroupMember::Remove,
		&HRGen_cmp_UiGroupMember::Draw);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_UiGroupMember::kTypeKey,
		HRGen_cmp_UiGroupMember::kOrder,
		ownerId,
		&HRGen_cmp_UiGroupMember::Has,
		&HRGen_cmp_UiGroupMember::Add,
		&HRGen_cmp_UiGroupMember::SaveMain,
		&HRGen_cmp_UiGroupMember::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_UiGroupMember::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_UiGroupMember::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
