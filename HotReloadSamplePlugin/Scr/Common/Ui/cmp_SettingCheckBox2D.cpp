#include "Pch.h"
#include "Scr/Common/Ui/cmp_SettingCheckBox2D.h"
#include <imgui_stdlib.h>

#include "Framework/ECS/Components/Move/TransformComponent.h"

// ---- ヘッダーから移動したInspector補助処理 ----

void ECS::cmp_SettingCheckBox2D::DrawTexturePicker(const char* label, std::string& path, std::shared_ptr<Texture>& texture, bool& failed)
{
	ImGui::SeparatorText(label);
	ImGui::Text("テクスチャ: %s", texture ? "(set)" : "(none)");
	if (path.empty()) ImGui::TextDisabled("パス: 未指定");
	else ImGui::TextWrapped("パス: %s", path.c_str());

	std::string selectLabel = std::string("Select##") + label;
	if (ImGui::Button(selectLabel.c_str()))
	{
		std::string pick = path.empty() ? std::string("Asset/Texture/") : path;
		if (PickTexture(pick)) LoadTexturePath(pick, texture, failed), path = pick;
	}
	ImGui::SameLine();
	std::string reloadLabel = std::string("Reload##") + label;
	if (ImGui::Button(reloadLabel.c_str()))
	{
		if (!path.empty()) LoadTexturePath(path, texture, failed);
	}
	ImGui::SameLine();
	std::string clearLabel = std::string("Clear##") + label;
	if (ImGui::Button(clearLabel.c_str()))
	{
		texture.reset();
		path.clear();
		failed = false;
	}
	if (failed)
	{
		ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "Texture load failed");
	}
}



// ---- エディタ表示・保存/読込 ----

void ECS::cmp_SettingCheckBox2D::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["layer"] = layer;
	json["size"] = Json::array({ size.x, size.y });
	json["markSize"] = Json::array({ markSize.x, markSize.y });
	json["markOffset"] = Json::array({ markOffset.x, markOffset.y });
	json["frameColor"] = Json::array({ frameColor.x, frameColor.y, frameColor.z, frameColor.w });
	json["markColor"] = Json::array({ markColor.x, markColor.y, markColor.z, markColor.w });
	json["frameTexturePath"] = frameTexturePath;
	json["markTexturePath"] = markTexturePath;
	json["value"] = value;
	json["toggleOnClick"] = toggleOnClick;
	json["requireMouseInsideGameView"] = requireMouseInsideGameView;
	json["autoCollision2D"] = autoCollision2D;
	json["useCollision2DAsHitArea"] = useCollision2DAsHitArea;
	json["syncCollisionShapeFromVisual"] = syncCollisionShapeFromVisual;
	json["collisionCueName"] = collisionCueName;
	json["debugCollision2D"] = debugCollision2D;
	json["variableName"] = variableName;
	json["applyToAllNodeGraphs"] = applyToAllNodeGraphs;
	json["createVariableIfMissing"] = createVariableIfMissing;
	json["writeVariableEveryFrame"] = writeVariableEveryFrame;
}

void ECS::cmp_SettingCheckBox2D::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	layer = json.value("layer", layer);
	LoadVec2(json, "size", size);
	LoadVec2(json, "markSize", markSize);
	LoadVec2(json, "markOffset", markOffset);
	LoadVec4(json, "frameColor", frameColor);
	LoadVec4(json, "markColor", markColor);
	frameTexturePath = json.value("frameTexturePath", frameTexturePath);
	markTexturePath = json.value("markTexturePath", markTexturePath);
	value = json.value("value", value);
	toggleOnClick = json.value("toggleOnClick", toggleOnClick);
	requireMouseInsideGameView = json.value("requireMouseInsideGameView", requireMouseInsideGameView);
	autoCollision2D = json.value("autoCollision2D", autoCollision2D);
	useCollision2DAsHitArea = json.value("useCollision2DAsHitArea", useCollision2DAsHitArea);
	syncCollisionShapeFromVisual = json.value("syncCollisionShapeFromVisual", syncCollisionShapeFromVisual);
	collisionCueName = json.value("collisionCueName", collisionCueName);
	debugCollision2D = json.value("debugCollision2D", debugCollision2D);
	variableName = json.value("variableName", variableName);
	applyToAllNodeGraphs = json.value("applyToAllNodeGraphs", applyToAllNodeGraphs);
	createVariableIfMissing = json.value("createVariableIfMissing", createVariableIfMissing);
	writeVariableEveryFrame = json.value("writeVariableEveryFrame", writeVariableEveryFrame);
	Sanitize();
	if (!frameTexturePath.empty()) LoadTexturePath(frameTexturePath, frameTexture, editorLastFrameLoadFailed);
	if (!markTexturePath.empty()) LoadTexturePath(markTexturePath, markTexture, editorLastMarkLoadFailed);
	ClearRuntime();
}

void ECS::cmp_SettingCheckBox2D::ExposeToEditor()
{
	if (!frameTexture && !frameTexturePath.empty() && !editorLastFrameLoadFailed) LoadTexturePath(frameTexturePath, frameTexture, editorLastFrameLoadFailed);
	if (!markTexture && !markTexturePath.empty() && !editorLastMarkLoadFailed) LoadTexturePath(markTexturePath, markTexture, editorLastMarkLoadFailed);

	ImGui::Checkbox("有効", &enabled);
	ImGui::Checkbox("値 / ON###Value / ON", &value);
	ImGui::Checkbox("クリックでON/OFF", &toggleOnClick);
	ImGui::Checkbox("GameView内のマウスだけ反応", &requireMouseInsideGameView);
	ImGui::DragInt("レイヤー###Layer", &layer, 1.0f, -10000, 10000);
	ImGui::DragFloat2("枠サイズ", &size.x, 0.5f, 1.0f, 100000.0f);
	ImGui::DragFloat2("マークサイズ", &markSize.x, 0.5f, 0.0f, 100000.0f);
	ImGui::DragFloat2("マーク位置Offset", &markOffset.x, 0.5f);
	ImGui::ColorEdit4("枠Color", &frameColor.x);
	ImGui::ColorEdit4("マークColor", &markColor.x);

	DrawTexturePicker("Frame Texture / 枠", frameTexturePath, frameTexture, editorLastFrameLoadFailed);
	DrawTexturePicker("Mark Texture / チェック", markTexturePath, markTexture, editorLastMarkLoadFailed);

	if (ImGui::Button("デフォルト画像を使う"))
	{
		frameTexturePath = "Asset/Texture/UI/setting_checkbox_frame.png";
		markTexturePath = "Asset/Texture/UI/setting_checkbox_check.png";
		LoadTexturePath(frameTexturePath, frameTexture, editorLastFrameLoadFailed);
		LoadTexturePath(markTexturePath, markTexture, editorLastMarkLoadFailed);
		size = { 64.0f, 64.0f };
		markSize = { 42.0f, 42.0f };
		markOffset = { 0.0f, 0.0f };
	}
	ImGui::SameLine();
	if (ImGui::Button("この画像サイズを使う"))
	{
		ApplyFrameTextureSize();
	}

	ImGui::SeparatorText("当たり判定 / NodeGraph変数");
	ImGui::Checkbox("Collision2D Cueを自動作成", &autoCollision2D);
	ImGui::Checkbox("Collision2D Cueを入力範囲に使う", &useCollision2DAsHitArea);
	ImGui::Checkbox("見た目サイズをCollision2Dへ同期", &syncCollisionShapeFromVisual);
	if (syncCollisionShapeFromVisual)
	{
		ImGui::TextDisabled("ONの間はCollisionNode2D側のShape/Offsetを見た目サイズで上書きします。");
	}
	else
	{
		ImGui::TextDisabled("OFFならCollisionNode2D側で編集したShape/Offsetを保持します。");
	}
	ImGui::InputText("Collision2D Cue名", &collisionCueName);
	ImGui::Checkbox("Collision2D Debug表示", &debugCollision2D);
	ImGui::InputText("反映する変数名", &variableName);
	ImGui::Checkbox("すべてのNodeGraphへ反映", &applyToAllNodeGraphs);
	ImGui::Checkbox("変数が無い時は作成", &createVariableIfMissing);
	ImGui::Checkbox("毎フレーム変数へ書く", &writeVariableEveryFrame);

	Sanitize();
	ImGui::SeparatorText("実行時");
	ImGui::Text("ホバー:%s 押下:%s クリック:%s 変更:%s",
		runtimeHover ? "true" : "false",
		runtimePressed ? "true" : "false",
		runtimeClicked ? "true" : "false",
		runtimeChanged ? "true" : "false");
	ImGui::TextWrapped("%s", runtimeStatus.c_str());
	ImGui::TextWrapped("このComponentだけで、枠/チェック画像の描画、クリックON/OFF、Collision2D同期、NodeGraph bool変数反映をまとめます。");
}

namespace HRGen_cmp_SettingCheckBox2D
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_SettingCheckBox2D);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 617;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Other;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_SettingCheckBox2D>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e))
		{
			w.Emplace<ECS::TransformComponent>(e);
		}
		if (!w.Has<ECS::cmp_SettingCheckBox2D>(e))
		{
			w.Emplace<ECS::cmp_SettingCheckBox2D>(e);
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<ECS::cmp_SettingCheckBox2D>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_SettingCheckBox2D>(e))
		{
			c->ExposeToEditor();
		}
	}

	static bool SaveMain(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_SettingCheckBox2D>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_SettingCheckBox2D>(e);
		if (!c) c = w.Emplace<ECS::cmp_SettingCheckBox2D>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_SettingCheckBox2D(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_SettingCheckBox2D,
		HRGen_cmp_SettingCheckBox2D::kCategory,
		HRGen_cmp_SettingCheckBox2D::kOrder,
		&HRGen_cmp_SettingCheckBox2D::Has,
		&HRGen_cmp_SettingCheckBox2D::Add,
		&HRGen_cmp_SettingCheckBox2D::Remove,
		&HRGen_cmp_SettingCheckBox2D::Draw);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_SettingCheckBox2D::kTypeKey,
		HRGen_cmp_SettingCheckBox2D::kOrder,
		ownerId,
		&HRGen_cmp_SettingCheckBox2D::Has,
		&HRGen_cmp_SettingCheckBox2D::Add,
		&HRGen_cmp_SettingCheckBox2D::SaveMain,
		&HRGen_cmp_SettingCheckBox2D::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_SettingCheckBox2D::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_SettingCheckBox2D::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
