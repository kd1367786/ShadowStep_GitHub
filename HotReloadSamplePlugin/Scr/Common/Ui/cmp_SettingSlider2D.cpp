#include "Pch.h"
#include "Scr/Common/Ui/cmp_SettingSlider2D.h"
#include <imgui_stdlib.h>

#include "Framework/ECS/Components/Move/TransformComponent.h"

// ---- ヘッダーから移動したInspector補助処理 ----

void ECS::cmp_SettingSlider2D::DrawTexturePicker(const char* label, std::string& path, std::shared_ptr<Texture>& texture, bool& failed)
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

void ECS::cmp_SettingSlider2D::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["layer"] = layer;
	json["size"] = Json::array({ size.x, size.y });
	json["knobSize"] = Json::array({ knobSize.x, knobSize.y });
	json["knobOffsetY"] = knobOffsetY;
	json["frameColor"] = Json::array({ frameColor.x, frameColor.y, frameColor.z, frameColor.w });
	json["fillColor"] = Json::array({ fillColor.x, fillColor.y, fillColor.z, fillColor.w });
	json["knobColor"] = Json::array({ knobColor.x, knobColor.y, knobColor.z, knobColor.w });
	json["frameTexturePath"] = frameTexturePath;
	json["fillTexturePath"] = fillTexturePath;
	json["knobTexturePath"] = knobTexturePath;
	json["minValue"] = minValue;
	json["maxValue"] = maxValue;
	json["value"] = value;
	json["intValue"] = intValue;
	json["useIntegerValue"] = useIntegerValue;
	json["intStep"] = intStep;
	json["sliderLeftPadding"] = sliderLeftPadding;
	json["sliderRightPadding"] = sliderRightPadding;
	json["fillFromLeft"] = fillFromLeft;
	json["clickToJump"] = clickToJump;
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
	json["directApplyTarget"] = std::clamp(directApplyTarget, 0, 4);
	json["applyDirectEveryFrame"] = applyDirectEveryFrame;
}

void ECS::cmp_SettingSlider2D::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	layer = json.value("layer", layer);
	LoadVec2(json, "size", size);
	LoadVec2(json, "knobSize", knobSize);
	knobOffsetY = json.value("knobOffsetY", knobOffsetY);
	LoadVec4(json, "frameColor", frameColor);
	LoadVec4(json, "fillColor", fillColor);
	LoadVec4(json, "knobColor", knobColor);
	frameTexturePath = json.value("frameTexturePath", frameTexturePath);
	fillTexturePath = json.value("fillTexturePath", fillTexturePath);
	knobTexturePath = json.value("knobTexturePath", knobTexturePath);
	minValue = json.value("minValue", minValue);
	maxValue = json.value("maxValue", maxValue);
	value = json.value("value", value);
	intValue = json.value("intValue", intValue);
	useIntegerValue = json.value("useIntegerValue", useIntegerValue);
	intStep = json.value("intStep", intStep);
	sliderLeftPadding = json.value("sliderLeftPadding", sliderLeftPadding);
	sliderRightPadding = json.value("sliderRightPadding", sliderRightPadding);
	fillFromLeft = json.value("fillFromLeft", fillFromLeft);
	clickToJump = json.value("clickToJump", clickToJump);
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
	directApplyTarget = json.value("directApplyTarget", directApplyTarget);
	applyDirectEveryFrame = json.value("applyDirectEveryFrame", applyDirectEveryFrame);
	Sanitize();
	if (!frameTexturePath.empty()) LoadTexturePath(frameTexturePath, frameTexture, editorLastFrameLoadFailed);
	if (!fillTexturePath.empty()) LoadTexturePath(fillTexturePath, fillTexture, editorLastFillLoadFailed);
	if (!knobTexturePath.empty()) LoadTexturePath(knobTexturePath, knobTexture, editorLastKnobLoadFailed);
	ClearRuntime();
}

void ECS::cmp_SettingSlider2D::ExposeToEditor()
{
	if (!frameTexture && !frameTexturePath.empty() && !editorLastFrameLoadFailed) LoadTexturePath(frameTexturePath, frameTexture, editorLastFrameLoadFailed);
	if (!fillTexture && !fillTexturePath.empty() && !editorLastFillLoadFailed) LoadTexturePath(fillTexturePath, fillTexture, editorLastFillLoadFailed);
	if (!knobTexture && !knobTexturePath.empty() && !editorLastKnobLoadFailed) LoadTexturePath(knobTexturePath, knobTexture, editorLastKnobLoadFailed);

	ImGui::Checkbox("有効", &enabled);
	ImGui::DragInt("レイヤー###Layer", &layer, 1.0f, -10000, 10000);
	ImGui::DragFloat2("サイズ", &size.x, 0.5f, 1.0f, 100000.0f);
	ImGui::DragFloat2("つまみサイズ", &knobSize.x, 0.5f, 1.0f, 100000.0f);
	ImGui::DragFloat("つまみY Offset", &knobOffsetY, 0.25f, -10000.0f, 10000.0f);
	ImGui::ColorEdit4("枠Color", &frameColor.x);
	ImGui::ColorEdit4("塗り色###Fill Color", &fillColor.x);
	ImGui::ColorEdit4("つまみColor", &knobColor.x);

	DrawTexturePicker("Frame Texture / 枠", frameTexturePath, frameTexture, editorLastFrameLoadFailed);
	DrawTexturePicker("Fill Texture / 中身", fillTexturePath, fillTexture, editorLastFillLoadFailed);
	DrawTexturePicker("Knob Texture / つまみ", knobTexturePath, knobTexture, editorLastKnobLoadFailed);

	if (ImGui::Button("デフォルト画像を使う"))
	{
		frameTexturePath = "Asset/Texture/UI/hp_bar.png";
		fillTexturePath = "Asset/Texture/UI/hp_bar_fill.png";
		knobTexturePath = "Asset/Texture/UI/setting_slider_knob.png";
		LoadTexturePath(frameTexturePath, frameTexture, editorLastFrameLoadFailed);
		LoadTexturePath(fillTexturePath, fillTexture, editorLastFillLoadFailed);
		LoadTexturePath(knobTexturePath, knobTexture, editorLastKnobLoadFailed);
		size = { 360.0f, 48.0f };
		knobSize = { 34.0f, 54.0f };
		sliderLeftPadding = 16.0f;
		sliderRightPadding = 16.0f;
	}
	ImGui::SameLine();
	if (ImGui::Button("枠画像サイズを使う"))
	{
		ApplyFrameTextureSize();
	}

	ImGui::SeparatorText("値");
	ImGui::DragFloat("最小###Min", &minValue, 0.05f);
	ImGui::DragFloat("最大###Max", &maxValue, 0.05f);
	if (ImGui::DragFloat("値###Value", &value, 0.05f))
	{
		SetValueClamped(value);
	}
	ImGui::Checkbox("整数スライダー", &useIntegerValue);
	ImGui::DragInt("整数Step", &intStep, 1.0f, 1, 100000);
	ImGui::DragFloat("左Padding", &sliderLeftPadding, 0.25f, 0.0f, 100000.0f);
	ImGui::DragFloat("右Padding", &sliderRightPadding, 0.25f, 0.0f, 100000.0f);
	ImGui::Checkbox("左からFill", &fillFromLeft);
	ImGui::Checkbox("クリック位置へ移動", &clickToJump);
	ImGui::Checkbox("GameView内のマウスだけ反応", &requireMouseInsideGameView);

	ImGui::SeparatorText("当たり判定 / 変数反映");
	ImGui::Checkbox("Collision2D Cueを自動作成", &autoCollision2D);
	ImGui::Checkbox("Collision2D Cueを入力範囲に使う", &useCollision2DAsHitArea);
	ImGui::TextDisabled("ONの場合、Cueの横幅が値0〜1とFill/つまみの移動範囲になります。");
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
	ImGui::InputText("反映するNodeGraph変数名", &variableName);
	ImGui::Checkbox("すべてのNodeGraphへ反映", &applyToAllNodeGraphs);
	ImGui::Checkbox("変数が無い時は作成", &createVariableIfMissing);
	ImGui::Checkbox("毎フレーム変数へ書く", &writeVariableEveryFrame);

	ImGui::SeparatorText("カメラへ直接反映");
	const char* targetLabels[] = {
		"None / 反映しない",
		"TPS感度",
		"FPS感度",
		"TPS＋FPS感度（全視点カメラ）",
		"全カメラのFOV"
	};
	int target = std::clamp(directApplyTarget, 0, 4);
	if (ImGui::Combo("直接対象###Direct Target", &target, targetLabels, IM_ARRAYSIZE(targetLabels)))
	{
		directApplyTarget = target;
	}
	ImGui::Checkbox("カメラへ毎フレーム反映", &applyDirectEveryFrame);
	ImGui::TextDisabled("感度例: Min=0.05 Max=10 / FOV例: Min=30 Max=120");

	Sanitize();
	SetValueClamped(value);

	ImGui::SeparatorText("実行時");
	ImGui::Text("Value: %.4f / 正規化値: %.3f / Int: %d", value, runtimeNormalized, intValue);
	ImGui::Text("ホバー:%s 押下:%s ドラッグ:%s クリック:%s 変更:%s",
		runtimeHover ? "true" : "false",
		runtimePressed ? "true" : "false",
		runtimeDragging ? "true" : "false",
		runtimeClicked ? "true" : "false",
		runtimeChanged ? "true" : "false");
	ImGui::TextWrapped("%s", runtimeStatus.c_str());
	ImGui::TextWrapped("左クリックで値を移動し、そのままドラッグで調整できます。NodeGraph変数またはカメラComponentへ直接反映できます。");
}

namespace HRGen_cmp_SettingSlider2D
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_SettingSlider2D);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 618;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Other;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_SettingSlider2D>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e))
		{
			w.Emplace<ECS::TransformComponent>(e);
		}
		if (!w.Has<ECS::cmp_SettingSlider2D>(e))
		{
			w.Emplace<ECS::cmp_SettingSlider2D>(e);
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<ECS::cmp_SettingSlider2D>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_SettingSlider2D>(e))
		{
			c->ExposeToEditor();
		}
	}

	static bool SaveMain(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_SettingSlider2D>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_SettingSlider2D>(e);
		if (!c) c = w.Emplace<ECS::cmp_SettingSlider2D>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_SettingSlider2D(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_SettingSlider2D,
		HRGen_cmp_SettingSlider2D::kCategory,
		HRGen_cmp_SettingSlider2D::kOrder,
		&HRGen_cmp_SettingSlider2D::Has,
		&HRGen_cmp_SettingSlider2D::Add,
		&HRGen_cmp_SettingSlider2D::Remove,
		&HRGen_cmp_SettingSlider2D::Draw);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_SettingSlider2D::kTypeKey,
		HRGen_cmp_SettingSlider2D::kOrder,
		ownerId,
		&HRGen_cmp_SettingSlider2D::Has,
		&HRGen_cmp_SettingSlider2D::Add,
		&HRGen_cmp_SettingSlider2D::SaveMain,
		&HRGen_cmp_SettingSlider2D::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_SettingSlider2D::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_SettingSlider2D::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
