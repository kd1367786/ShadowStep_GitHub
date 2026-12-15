#include "Pch.h"
#include "Scr/Game/Ui/cmp_TitleMenu.h"

#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"


// ---- エディタ表示・保存/読込 ----

void ECS::cmp_TitleMenu::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["logoTexturePath"] = logoTexturePath;
	json["logoPuppetPath"] = logoPuppetPath;
	json["logoWidth"] = logoWidth;
	json["logoY"] = logoY;
	json["titleFontPath"] = titleFontPath;
	json["bodyFontPath"] = bodyFontPath;
	json["textureFolder"] = textureFolder;
	json["accentColor"] = Json::array({ accentColor.x, accentColor.y, accentColor.z, accentColor.w });
	json["highlightColor"] = Json::array({ highlightColor.x, highlightColor.y, highlightColor.z, highlightColor.w });
	json["seVolume"] = seVolume;
	json["startSceneKey"] = startSceneKey;
	json["startSceneJsonPath"] = startSceneJsonPath;
	json["settingsSceneKey"] = settingsSceneKey;
	json["flowJsonPath"] = flowJsonPath;
	json["textLayer"] = textLayer;
}

void ECS::cmp_TitleMenu::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	logoTexturePath = json.value("logoTexturePath", logoTexturePath);
	logoPuppetPath = json.value("logoPuppetPath", logoPuppetPath);
	logoWidth = std::clamp(json.value("logoWidth", logoWidth), 100.0f, 1920.0f);
	logoY = json.value("logoY", logoY);
	titleFontPath = json.value("titleFontPath", titleFontPath);
	bodyFontPath = json.value("bodyFontPath", bodyFontPath);
	textureFolder = json.value("textureFolder", textureFolder);
	LoadColor(json, "accentColor", accentColor);
	LoadColor(json, "highlightColor", highlightColor);
	seVolume = std::clamp(json.value("seVolume", seVolume), 0.0f, 2.0f);
	startSceneKey = json.value("startSceneKey", startSceneKey);
	startSceneJsonPath = json.value("startSceneJsonPath", startSceneJsonPath);
	settingsSceneKey = json.value("settingsSceneKey", settingsSceneKey);
	flowJsonPath = json.value("flowJsonPath", flowJsonPath);
	textLayer = json.value("textLayer", textLayer);
}

void ECS::cmp_TitleMenu::ExposeToEditor()
{
	ImGui::Checkbox("有効##TitleMenu", &enabled);
	ImGui::SeparatorText("ロゴ");
	ImGui::InputText("Logo テクスチャ##TitleMenu", &logoTexturePath);
	ImGui::InputText("Logo 2D Live (.riv / .puppet.json)##TitleMenu", &logoPuppetPath);
	ImGui::DragFloat("Logo 幅##TitleMenu", &logoWidth, 2.0f, 100.0f, 1920.0f);
	ImGui::DragFloat("ロゴY位置##TitleMenu", &logoY, 1.0f, -540.0f, 540.0f);
	ImGui::SeparatorText("見た目");
	ImGui::InputText("タイトル用フォント##TitleMenu", &titleFontPath);
	ImGui::InputText("ボディ Font##TitleMenu", &bodyFontPath);
	ImGui::InputText("テクスチャフォルダー##TitleMenu", &textureFolder);
	ImGui::ColorEdit4("アクセント##TitleMenu", &accentColor.x);
	ImGui::ColorEdit4("強調表示##TitleMenu", &highlightColor.x);
	ImGui::InputInt("Text レイヤー##TitleMenu", &textLayer);
	ImGui::SeparatorText("サウンド");
	ImGui::SliderFloat("SE 音量##TitleMenu", &seVolume, 0.0f, 2.0f);
	ImGui::SeparatorText("遷移先");
	ImGui::InputText("開始シーン##TitleMenu", &startSceneKey);
	ImGui::InputText("開始 JSON##TitleMenu", &startSceneJsonPath);
	ImGui::InputText("設定シーン##TitleMenu", &settingsSceneKey);
	ImGui::InputText("フローJSON##TitleMenu", &flowJsonPath);
}

namespace HRGen_cmp_TitleMenu
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_TitleMenu);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 613;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Other;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_TitleMenu>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e))
		{
			w.Emplace<ECS::TransformComponent>(e);
		}
		if (!w.Has<ECS::cmp_TitleMenu>(e))
		{
			w.Emplace<ECS::cmp_TitleMenu>(e);
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<ECS::cmp_TitleMenu>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_TitleMenu>(e))
		{
			c->ExposeToEditor();
		}
	}

	static bool SaveMain(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_TitleMenu>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_TitleMenu>(e);
		if (!c) c = w.Emplace<ECS::cmp_TitleMenu>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_TitleMenu(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_TitleMenu,
		HRGen_cmp_TitleMenu::kCategory,
		HRGen_cmp_TitleMenu::kOrder,
		&HRGen_cmp_TitleMenu::Has,
		&HRGen_cmp_TitleMenu::Add,
		&HRGen_cmp_TitleMenu::Remove,
		&HRGen_cmp_TitleMenu::Draw);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_TitleMenu::kTypeKey,
		HRGen_cmp_TitleMenu::kOrder,
		ownerId,
		&HRGen_cmp_TitleMenu::Has,
		&HRGen_cmp_TitleMenu::Add,
		&HRGen_cmp_TitleMenu::SaveMain,
		&HRGen_cmp_TitleMenu::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_TitleMenu::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_TitleMenu::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
