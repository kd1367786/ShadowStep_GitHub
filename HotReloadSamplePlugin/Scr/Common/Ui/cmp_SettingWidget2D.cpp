#include "Pch.h"
#include "Scr/Common/Ui/cmp_SettingWidget2D.h"
#include <imgui_stdlib.h>

#include "Framework/ECS/Components/Move/TransformComponent.h"

// ---- ヘッダーから移動したInspector補助処理 ----

void ECS::cmp_SettingWidget2D::DrawTexturePicker(const char* label, std::string& path, std::shared_ptr<Texture>& texture, bool& failed)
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

void ECS::cmp_SettingWidget2D::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["widgetType"] = std::clamp(widgetType, 0, 2);
	json["layer"] = layer;
	json["size"] = Json::array({ size.x, size.y });
	json["markSize"] = Json::array({ markSize.x, markSize.y });
	json["markOffset"] = Json::array({ markOffset.x, markOffset.y });
	json["color"] = Json::array({ color.x, color.y, color.z, color.w });
	json["fillColor"] = Json::array({ fillColor.x, fillColor.y, fillColor.z, fillColor.w });
	json["markColor"] = Json::array({ markColor.x, markColor.y, markColor.z, markColor.w });
	json["frameTexturePath"] = frameTexturePath;
	json["fillTexturePath"] = fillTexturePath;
	json["markTexturePath"] = markTexturePath;
	json["autoCollision2D"] = autoCollision2D;
	json["collisionCueName"] = collisionCueName;
	json["debugCollision2D"] = debugCollision2D;
	json["variableName"] = variableName;
	json["applyToAllNodeGraphs"] = applyToAllNodeGraphs;
	json["createVariableIfMissing"] = createVariableIfMissing;
	json["writeVariableEveryFrame"] = writeVariableEveryFrame;
	json["minValue"] = minValue;
	json["maxValue"] = maxValue;
	json["floatValue"] = floatValue;
	json["intValue"] = intValue;
	json["boolValue"] = boolValue;
	json["useIntegerSlider"] = useIntegerSlider;
	json["intStep"] = intStep;
	json["sliderLeftPadding"] = sliderLeftPadding;
	json["sliderRightPadding"] = sliderRightPadding;
	json["sliderFillFromLeft"] = sliderFillFromLeft;
	json["buttonMomentary"] = buttonMomentary;
}

void ECS::cmp_SettingWidget2D::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	widgetType = std::clamp(json.value("widgetType", widgetType), 0, 2);
	layer = json.value("layer", layer);
	LoadVec2(json, "size", size);
	LoadVec2(json, "markSize", markSize);
	LoadVec2(json, "markOffset", markOffset);
	LoadVec4(json, "color", color);
	LoadVec4(json, "fillColor", fillColor);
	LoadVec4(json, "markColor", markColor);
	frameTexturePath = json.value("frameTexturePath", frameTexturePath);
	fillTexturePath = json.value("fillTexturePath", fillTexturePath);
	markTexturePath = json.value("markTexturePath", markTexturePath);
	autoCollision2D = json.value("autoCollision2D", autoCollision2D);
	collisionCueName = json.value("collisionCueName", collisionCueName);
	debugCollision2D = json.value("debugCollision2D", debugCollision2D);
	variableName = json.value("variableName", variableName);
	applyToAllNodeGraphs = json.value("applyToAllNodeGraphs", applyToAllNodeGraphs);
	createVariableIfMissing = json.value("createVariableIfMissing", createVariableIfMissing);
	writeVariableEveryFrame = json.value("writeVariableEveryFrame", writeVariableEveryFrame);
	minValue = json.value("minValue", minValue);
	maxValue = json.value("maxValue", maxValue);
	floatValue = json.value("floatValue", floatValue);
	intValue = json.value("intValue", intValue);
	boolValue = json.value("boolValue", boolValue);
	useIntegerSlider = json.value("useIntegerSlider", useIntegerSlider);
	intStep = std::max(1, json.value("intStep", intStep));
	sliderLeftPadding = std::max(0.0f, json.value("sliderLeftPadding", sliderLeftPadding));
	sliderRightPadding = std::max(0.0f, json.value("sliderRightPadding", sliderRightPadding));
	sliderFillFromLeft = json.value("sliderFillFromLeft", sliderFillFromLeft);
	buttonMomentary = json.value("buttonMomentary", buttonMomentary);
	Sanitize();
	if (!frameTexturePath.empty()) LoadTexturePath(frameTexturePath, frameTexture, editorLastFrameLoadFailed);
	if (!fillTexturePath.empty()) LoadTexturePath(fillTexturePath, fillTexture, editorLastFillLoadFailed);
	if (!markTexturePath.empty()) LoadTexturePath(markTexturePath, markTexture, editorLastMarkLoadFailed);
	ClearRuntime();
}

void ECS::cmp_SettingWidget2D::ExposeToEditor()
{
	if (!frameTexture && !frameTexturePath.empty() && !editorLastFrameLoadFailed) LoadTexturePath(frameTexturePath, frameTexture, editorLastFrameLoadFailed);
	if (!fillTexture && !fillTexturePath.empty() && !editorLastFillLoadFailed) LoadTexturePath(fillTexturePath, fillTexture, editorLastFillLoadFailed);
	if (!markTexture && !markTexturePath.empty() && !editorLastMarkLoadFailed) LoadTexturePath(markTexturePath, markTexture, editorLastMarkLoadFailed);

	ImGui::Checkbox("有効", &enabled);
	const char* typeNames[] = { "スライダー", "チェックボックス", "ボタン" };
	widgetType = std::clamp(widgetType, 0, 2);
	ImGui::Combo("種類", &widgetType, typeNames, IM_ARRAYSIZE(typeNames));
	ImGui::DragInt("レイヤー###Layer", &layer, 1.0f, -10000, 10000);
	ImGui::DragFloat2("サイズ", &size.x, 0.5f, 1.0f, 100000.0f);
	ImGui::ColorEdit4("枠/本体Color", &color.x);
	ImGui::ColorEdit4("塗り色###Fill Color", &fillColor.x);
	ImGui::ColorEdit4("目印色###Mark Color", &markColor.x);

	DrawTexturePicker("Frame Texture", frameTexturePath, frameTexture, editorLastFrameLoadFailed);
	if (ClampWidgetType(widgetType) == WidgetType::Slider)
	{
		DrawTexturePicker("Fill Texture", fillTexturePath, fillTexture, editorLastFillLoadFailed);
	}
	if (ClampWidgetType(widgetType) != WidgetType::Slider)
	{
		DrawTexturePicker("Mark Texture", markTexturePath, markTexture, editorLastMarkLoadFailed);
		ImGui::DragFloat2("目印サイズ###Mark Size", &markSize.x, 0.5f, 0.0f, 100000.0f);
		ImGui::DragFloat2("目印オフセット###Mark Offset", &markOffset.x, 0.5f);
	}

	ImGui::SeparatorText("当たり判定 / NodeGraph変数");
	ImGui::Checkbox("Collision2D Cueを自動作成/同期", &autoCollision2D);
	ImGui::InputText("Collision2D Cue名", &collisionCueName);
	ImGui::Checkbox("Collision2D Debug表示", &debugCollision2D);
	ImGui::InputText("反映する変数名", &variableName);
	ImGui::Checkbox("すべてのNodeGraphへ反映", &applyToAllNodeGraphs);
	ImGui::Checkbox("変数が無い時は作成", &createVariableIfMissing);
	ImGui::Checkbox("毎フレーム変数へ書く", &writeVariableEveryFrame);

	ImGui::SeparatorText("値");
	const WidgetType type = ClampWidgetType(widgetType);
	if (type == WidgetType::Slider)
	{
		ImGui::DragFloat("最小###Min", &minValue, 0.01f);
		ImGui::DragFloat("最大###Max", &maxValue, 0.01f);
		ImGui::DragFloat("値###Value", &floatValue, 0.01f, std::min(minValue, maxValue), std::max(minValue, maxValue));
		ImGui::Checkbox("整数スライダー###Int Slider", &useIntegerSlider);
		if (useIntegerSlider)
		{
			ImGui::DragInt("Int ステップ###Int Step", &intStep, 1.0f, 1, 100000);
			ImGui::Text("整数値: %d", intValue);
		}
		ImGui::DragFloat("左余白", &sliderLeftPadding, 0.25f, 0.0f, 100000.0f);
		ImGui::DragFloat("右余白", &sliderRightPadding, 0.25f, 0.0f, 100000.0f);
		ImGui::Checkbox("左からFill", &sliderFillFromLeft);
		ImGui::Text("正規化値: %.3f", NormalizedValue());
	}
	else
	{
		ImGui::Checkbox("Bool 値###Bool Value", &boolValue);
		if (type == WidgetType::Button)
		{
			ImGui::Checkbox("押したフレームだけON", &buttonMomentary);
		}
	}

	if (ImGui::Button("この画像サイズを使う"))
	{
		ApplyFrameTextureSize();
	}
	ImGui::SameLine();
	if (ImGui::Button("HPバー例"))
	{
		widgetType = static_cast<int>(WidgetType::Slider);
		size = { 880.0f, 126.0f };
		layer = 100;
		minValue = 0.0f;
		maxValue = 100.0f;
		floatValue = 100.0f;
		intValue = 100;
	}
	ImGui::SameLine();
	if (ImGui::Button("Checkbox例"))
	{
		widgetType = static_cast<int>(WidgetType::CheckBox);
		size = { 64.0f, 64.0f };
		markSize = { 42.0f, 42.0f };
	}

	Sanitize();
	ImGui::SeparatorText("実行時");
	ImGui::Text("ホバー:%s 押下:%s ドラッグ:%s クリック:%s 変更:%s",
		runtimeHover ? "true" : "false",
		runtimePressed ? "true" : "false",
		runtimeDragging ? "true" : "false",
		runtimeClicked ? "true" : "false",
		runtimeChanged ? "true" : "false");
	ImGui::TextWrapped("%s", runtimeStatus.c_str());
	ImGui::TextWrapped("このComponentだけで、画像描画、Collision2D Cue生成、Slider/CheckBox操作、NodeGraph変数反映をまとめます。既存のSpriteRendererやCollisionNode2Dを細かくつなぐ必要を減らすための設定画面用ECSです。");
}

namespace HRGen_cmp_SettingWidget2D
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_SettingWidget2D);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 620;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Gameplay;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_SettingWidget2D>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e))
		{
			w.Emplace<ECS::TransformComponent>(e);
		}
		if (!w.Has<ECS::cmp_SettingWidget2D>(e))
		{
			w.Emplace<ECS::cmp_SettingWidget2D>(e);
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<ECS::cmp_SettingWidget2D>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_SettingWidget2D>(e))
		{
			c->ExposeToEditor();
		}
	}

	static bool SaveMain(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_SettingWidget2D>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_SettingWidget2D>(e);
		if (!c) c = w.Emplace<ECS::cmp_SettingWidget2D>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_SettingWidget2D(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_SettingWidget2D,
		HRGen_cmp_SettingWidget2D::kCategory,
		HRGen_cmp_SettingWidget2D::kOrder,
		&HRGen_cmp_SettingWidget2D::Has,
		&HRGen_cmp_SettingWidget2D::Add,
		&HRGen_cmp_SettingWidget2D::Remove,
		&HRGen_cmp_SettingWidget2D::Draw);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_SettingWidget2D::kTypeKey,
		HRGen_cmp_SettingWidget2D::kOrder,
		ownerId,
		&HRGen_cmp_SettingWidget2D::Has,
		&HRGen_cmp_SettingWidget2D::Add,
		&HRGen_cmp_SettingWidget2D::SaveMain,
		&HRGen_cmp_SettingWidget2D::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_SettingWidget2D::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_SettingWidget2D::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
