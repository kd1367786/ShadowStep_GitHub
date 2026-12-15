#include "Pch.h"
#include "Scr/Game/Ui/cmp_SettingsMenu.h"

#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"


// ---- エディタ表示・保存/読込 ----

void ECS::cmp_SettingsMenu::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["titleFontPath"] = titleFontPath;
	json["bodyFontPath"] = bodyFontPath;
	json["textureFolder"] = textureFolder;
	json["accentColor"] = Json::array({ accentColor.x, accentColor.y, accentColor.z, accentColor.w });
	json["highlightColor"] = Json::array({ highlightColor.x, highlightColor.y, highlightColor.z, highlightColor.w });
	json["panelColor"] = Json::array({ panelColor.x, panelColor.y, panelColor.z, panelColor.w });
	json["backgroundDim"] = backgroundDim;
	json["seVolume"] = seVolume;
	json["returnSceneKey"] = returnSceneKey;
	json["returnFlowJsonPath"] = returnFlowJsonPath;
	json["initialTab"] = initialTab;
	json["textLayer"] = textLayer;
}

void ECS::cmp_SettingsMenu::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	titleFontPath = json.value("titleFontPath", titleFontPath);
	bodyFontPath = json.value("bodyFontPath", bodyFontPath);
	textureFolder = json.value("textureFolder", textureFolder);
	LoadColor(json, "accentColor", accentColor);
	LoadColor(json, "highlightColor", highlightColor);
	LoadColor(json, "panelColor", panelColor);
	backgroundDim = std::clamp(json.value("backgroundDim", backgroundDim), 0.0f, 1.0f);
	seVolume = std::clamp(json.value("seVolume", seVolume), 0.0f, 2.0f);
	returnSceneKey = json.value("returnSceneKey", returnSceneKey);
	returnFlowJsonPath = json.value("returnFlowJsonPath", returnFlowJsonPath);
	initialTab = std::clamp(json.value("initialTab", initialTab), 0, 4);
	textLayer = json.value("textLayer", textLayer);
}

void ECS::cmp_SettingsMenu::ExposeToEditor()
{
	ImGui::Checkbox("有効##SettingsMenu", &enabled);
	ImGui::TextDisabled("項目の内容は UserSettings（Data/Save/UserSettings.json）に保存されます。");
	ImGui::SeparatorText("見た目");
	ImGui::InputText("タイトル用フォント##SettingsMenu", &titleFontPath);
	ImGui::InputText("ボディ Font##SettingsMenu", &bodyFontPath);
	ImGui::InputText("テクスチャフォルダー##SettingsMenu", &textureFolder);
	ImGui::ColorEdit4("アクセント##SettingsMenu", &accentColor.x);
	ImGui::ColorEdit4("テキストの強調表示##SettingsMenu", &highlightColor.x);
	ImGui::ColorEdit4("パネル##SettingsMenu", &panelColor.x);
	ImGui::SliderFloat("背景を暗くする##SettingsMenu", &backgroundDim, 0.0f, 1.0f);
	ImGui::InputInt("Text レイヤー##SettingsMenu", &textLayer);
	ImGui::SliderInt("最初に開くタブ##SettingsMenu", &initialTab, 0, 4);
	ImGui::SeparatorText("サウンド");
	ImGui::SliderFloat("SE 音量##SettingsMenu", &seVolume, 0.0f, 2.0f);
	ImGui::SeparatorText("戻る");
	ImGui::InputText("Return シーン##SettingsMenu", &returnSceneKey);
	ImGui::InputText("戻りフローJSON##SettingsMenu", &returnFlowJsonPath);
}

namespace HRGen_cmp_SettingsMenu
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_SettingsMenu);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 612;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Other;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_SettingsMenu>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e))
		{
			w.Emplace<ECS::TransformComponent>(e);
		}
		if (!w.Has<ECS::cmp_SettingsMenu>(e))
		{
			w.Emplace<ECS::cmp_SettingsMenu>(e);
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<ECS::cmp_SettingsMenu>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_SettingsMenu>(e))
		{
			c->ExposeToEditor();
		}
	}

	static bool SaveMain(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_SettingsMenu>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_SettingsMenu>(e);
		if (!c) c = w.Emplace<ECS::cmp_SettingsMenu>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_SettingsMenu(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_SettingsMenu,
		HRGen_cmp_SettingsMenu::kCategory,
		HRGen_cmp_SettingsMenu::kOrder,
		&HRGen_cmp_SettingsMenu::Has,
		&HRGen_cmp_SettingsMenu::Add,
		&HRGen_cmp_SettingsMenu::Remove,
		&HRGen_cmp_SettingsMenu::Draw);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_SettingsMenu::kTypeKey,
		HRGen_cmp_SettingsMenu::kOrder,
		ownerId,
		&HRGen_cmp_SettingsMenu::Has,
		&HRGen_cmp_SettingsMenu::Add,
		&HRGen_cmp_SettingsMenu::SaveMain,
		&HRGen_cmp_SettingsMenu::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_SettingsMenu::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_SettingsMenu::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
