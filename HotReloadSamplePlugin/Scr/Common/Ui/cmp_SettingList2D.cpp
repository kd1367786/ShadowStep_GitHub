#include "Pch.h"
#include "Scr/Common/Ui/cmp_SettingList2D.h"
#include <imgui_stdlib.h>

#include "Framework/ECS/Components/Move/TransformComponent.h"

// ---- ヘッダーから移動したInspector補助処理 ----

void ECS::cmp_SettingList2D::DrawFontPicker(const char* label, std::string& path, bool& failed)
{
	ImGui::SeparatorText(label);
	if (path.empty()) ImGui::TextDisabled("フォント: ImGui既定フォント");
	else ImGui::TextWrapped("フォント: %s", path.c_str());

	std::string selectLabel = std::string("Select##") + label;
	if (ImGui::Button(selectLabel.c_str()))
	{
		std::string pick = path.empty() ? std::string("Asset/Font/") : path;
		if (PickFont(pick))
		{
			pick = NormalizeSlashes(pick);
			if (IsSupportedFontPath(pick))
			{
				path = pick;
				failed = false;
			}
			else
			{
				failed = true;
			}
		}
	}
	ImGui::SameLine();
	std::string clearLabel = std::string("Clear##") + label;
	if (ImGui::Button(clearLabel.c_str()))
	{
		path.clear();
		failed = false;
	}
	if (failed)
	{
		ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "Font load failed / unsupported font path");
	}
}

void ECS::cmp_SettingList2D::DrawTexturePicker(const char* label, std::string& path, std::shared_ptr<Texture>& texture, bool& failed)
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

// 共通の画像6枠 (Inspector の表示名, パス, 読み込んだ画像, 読み込み失敗フラグ)。
template <class Visitor>
void ECS::cmp_SettingList2D::ForEachTextureSlot(Visitor&& visit)
{
	visit("Frame Texture / ListBox外枠・旧互換", frameTexturePath, frameTexture, editorLastFrameLoadFailed);
	visit("Header Texture / Dropdown 1欄", headerTexturePath, headerTexture, editorLastHeaderLoadFailed);
	visit("Dropdown Frame Texture / 展開枠", dropdownFrameTexturePath, dropdownFrameTexture, editorLastDropdownFrameLoadFailed);
	visit("Item Texture / 通常項目", itemTexturePath, itemTexture, editorLastItemLoadFailed);
	visit("Selected Item Texture / 選択項目", selectedItemTexturePath, selectedItemTexture, editorLastSelectedItemLoadFailed);
	visit("Mark Texture / 選択マーク", markTexturePath, markTexture, editorLastMarkLoadFailed);
}

void ECS::cmp_SettingList2D::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["layer"] = layer;
	json["size"] = Json::array({ size.x, size.y });
	json["paddingX"] = paddingX;
	json["paddingY"] = paddingY;
	json["itemHeight"] = itemHeight;
	json["itemSpacing"] = itemSpacing;
	json["displayMode"] = displayMode;
	json["dropdownMaxVisibleItems"] = dropdownMaxVisibleItems;
	json["dropdownCloseWhenSelectSingle"] = dropdownCloseWhenSelectSingle;
	json["dropdownCloseWhenClickOutside"] = dropdownCloseWhenClickOutside;
	json["emptySelectionText"] = emptySelectionText;
	json["dropdownClampToGameView"] = dropdownClampToGameView;
	json["dropdownAutoFlipUp"] = dropdownAutoFlipUp;
	json["dropdownViewportMargin"] = dropdownViewportMargin;
	json["drawHeaderText"] = drawHeaderText;
	json["drawItemText"] = drawItemText;
	json["textFontSize"] = textFontSize;
	json["textOffset"] = Json::array({ textOffset.x, textOffset.y });
	json["textColor"] = Json::array({ textColor.x, textColor.y, textColor.z, textColor.w });
	json["selectedTextColor"] = Json::array({ selectedTextColor.x, selectedTextColor.y, selectedTextColor.z, selectedTextColor.w });
	json["fontPath"] = fontPath;
	json["markSize"] = Json::array({ markSize.x, markSize.y });
	json["markOffset"] = Json::array({ markOffset.x, markOffset.y });
	json["frameColor"] = Json::array({ frameColor.x, frameColor.y, frameColor.z, frameColor.w });
	json["itemColor"] = Json::array({ itemColor.x, itemColor.y, itemColor.z, itemColor.w });
	json["selectedItemColor"] = Json::array({ selectedItemColor.x, selectedItemColor.y, selectedItemColor.z, selectedItemColor.w });
	json["markColor"] = Json::array({ markColor.x, markColor.y, markColor.z, markColor.w });
	json["frameTexturePath"] = frameTexturePath;
	json["headerTexturePath"] = headerTexturePath;
	json["dropdownFrameTexturePath"] = dropdownFrameTexturePath;
	json["itemTexturePath"] = itemTexturePath;
	json["selectedItemTexturePath"] = selectedItemTexturePath;
	json["markTexturePath"] = markTexturePath;
	json["multiSelect"] = multiSelect;
	json["allowDeselect"] = allowDeselect;
	json["selectedIndex"] = selectedIndex;
	json["scrollOffsetIndex"] = scrollOffsetIndex;
	json["mouseWheelScroll"] = mouseWheelScroll;
	json["touchpadTwoFingerScroll"] = touchpadTwoFingerScroll;
	json["scrollOpenDropdownWithoutItemHover"] = scrollOpenDropdownWithoutItemHover;
	json["requireMouseInsideGameView"] = requireMouseInsideGameView;
	json["autoCollision2D"] = autoCollision2D;
	json["collisionCueName"] = collisionCueName;
	json["debugCollision2D"] = debugCollision2D;
	json["variableName"] = variableName;
	json["applyToAllNodeGraphs"] = applyToAllNodeGraphs;
	json["createVariableIfMissing"] = createVariableIfMissing;
	json["writeVariableEveryFrame"] = writeVariableEveryFrame;
	json["createPerItemVariables"] = createPerItemVariables;
	json["perItemVariablePrefix"] = perItemVariablePrefix;

	Json arr = Json::array();
	for (const auto& item : items)
	{
		Json j;
		j["name"] = item.name;
		j["displayText"] = item.displayText;
		j["texturePath"] = item.texturePath;
		j["selected"] = item.selected;
		arr.push_back(j);
	}
	json["items"] = arr;
}

void ECS::cmp_SettingList2D::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	layer = json.value("layer", layer);
	LoadVec2(json, "size", size);
	paddingX = json.value("paddingX", paddingX);
	paddingY = json.value("paddingY", paddingY);
	itemHeight = json.value("itemHeight", itemHeight);
	itemSpacing = json.value("itemSpacing", itemSpacing);
	displayMode = json.value("displayMode", displayMode);
	dropdownMaxVisibleItems = json.value("dropdownMaxVisibleItems", dropdownMaxVisibleItems);
	dropdownCloseWhenSelectSingle = json.value("dropdownCloseWhenSelectSingle", dropdownCloseWhenSelectSingle);
	dropdownCloseWhenClickOutside = json.value("dropdownCloseWhenClickOutside", dropdownCloseWhenClickOutside);
	emptySelectionText = json.value("emptySelectionText", emptySelectionText);
	dropdownClampToGameView = json.value("dropdownClampToGameView", dropdownClampToGameView);
	dropdownAutoFlipUp = json.value("dropdownAutoFlipUp", dropdownAutoFlipUp);
	dropdownViewportMargin = json.value("dropdownViewportMargin", dropdownViewportMargin);
	drawHeaderText = json.value("drawHeaderText", drawHeaderText);
	drawItemText = json.value("drawItemText", drawItemText);
	textFontSize = json.value("textFontSize", textFontSize);
	LoadVec2(json, "textOffset", textOffset);
	LoadVec4(json, "textColor", textColor);
	LoadVec4(json, "selectedTextColor", selectedTextColor);
	fontPath = json.value("fontPath", fontPath);
	LoadVec2(json, "markSize", markSize);
	LoadVec2(json, "markOffset", markOffset);
	LoadVec4(json, "frameColor", frameColor);
	LoadVec4(json, "itemColor", itemColor);
	LoadVec4(json, "selectedItemColor", selectedItemColor);
	LoadVec4(json, "markColor", markColor);
	frameTexturePath = json.value("frameTexturePath", frameTexturePath);
	headerTexturePath = json.value("headerTexturePath", headerTexturePath);
	dropdownFrameTexturePath = json.value("dropdownFrameTexturePath", dropdownFrameTexturePath);
	itemTexturePath = json.value("itemTexturePath", itemTexturePath);
	selectedItemTexturePath = json.value("selectedItemTexturePath", selectedItemTexturePath);
	markTexturePath = json.value("markTexturePath", markTexturePath);
	multiSelect = json.value("multiSelect", multiSelect);
	allowDeselect = json.value("allowDeselect", allowDeselect);
	selectedIndex = json.value("selectedIndex", selectedIndex);
	scrollOffsetIndex = json.value("scrollOffsetIndex", scrollOffsetIndex);
	mouseWheelScroll = json.value("mouseWheelScroll", mouseWheelScroll);
	touchpadTwoFingerScroll = json.value("touchpadTwoFingerScroll", touchpadTwoFingerScroll);
	scrollOpenDropdownWithoutItemHover = json.value("scrollOpenDropdownWithoutItemHover", scrollOpenDropdownWithoutItemHover);
	requireMouseInsideGameView = json.value("requireMouseInsideGameView", requireMouseInsideGameView);
	autoCollision2D = json.value("autoCollision2D", autoCollision2D);
	collisionCueName = json.value("collisionCueName", collisionCueName);
	debugCollision2D = json.value("debugCollision2D", debugCollision2D);
	variableName = json.value("variableName", variableName);
	applyToAllNodeGraphs = json.value("applyToAllNodeGraphs", applyToAllNodeGraphs);
	createVariableIfMissing = json.value("createVariableIfMissing", createVariableIfMissing);
	writeVariableEveryFrame = json.value("writeVariableEveryFrame", writeVariableEveryFrame);
	createPerItemVariables = json.value("createPerItemVariables", createPerItemVariables);
	perItemVariablePrefix = json.value("perItemVariablePrefix", perItemVariablePrefix);

	items.clear();
	if (json.contains("items") && json["items"].is_array())
	{
		for (const auto& j : json["items"])
		{
			Item item;
			item.name = j.value("name", item.name);
			item.displayText = j.value("displayText", item.displayText);
			item.texturePath = j.value("texturePath", item.texturePath);
			item.selected = j.value("selected", item.selected);
			if (!item.texturePath.empty()) LoadTexturePath(item.texturePath, item.texture, item.loadFailed);
			items.push_back(std::move(item));
		}
	}
	EnsureDefaultItems(false);
	Sanitize();
	ForEachTextureSlot([this](const char*, std::string& path, std::shared_ptr<Texture>& texture, bool& failed)
	{
		if (!path.empty()) LoadTexturePath(path, texture, failed);
	});
	ClearRuntime();
}

void ECS::cmp_SettingList2D::ExposeToEditor()
{
	EnsureDefaultItems(false);
	// まだ読んでいない (失敗もしていない) 画像だけ読む。
	ForEachTextureSlot([this](const char*, std::string& path, std::shared_ptr<Texture>& texture, bool& failed)
	{
		if (!texture && !path.empty() && !failed) LoadTexturePath(path, texture, failed);
	});
	for (auto& item : items)
	{
		if (!item.texture && !item.texturePath.empty() && !item.loadFailed) LoadTexturePath(item.texturePath, item.texture, item.loadFailed);
	}

	EditorList_Layout();
	EditorList_Look();
	EditorList_Items();
	EditorList_Binding();

	Sanitize();
	NormalizeSelection();
	ClearRuntimeDerivedOnly();

	ImGui::SeparatorText("実行時");
	ImGui::Text("選択インデックス:%d 件数:%d Mask:%d", selectedIndex, runtimeSelectionCount, SelectedMask());
	ImGui::Text("Dropdown:%s Dir:%s 表示数:%d HeaderHover:%s", runtimeDropdownOpen ? "open" : "closed", runtimeDropdownOpenUp ? "up" : "down", DropdownVisibleItems(), runtimeHoverHeader ? "true" : "false");
	ImGui::Text("ホバー:%s 押下:%s クリック:%s 変更:%s HoverIndex:%d ClickIndex:%d",
		runtimeHover ? "true" : "false",
		runtimePressed ? "true" : "false",
		runtimeClicked ? "true" : "false",
		runtimeChanged ? "true" : "false",
		runtimeHoverIndex,
		runtimeClickedIndex);
	ImGui::TextWrapped("選択中: %s", runtimeSelectedNames.c_str());
	ImGui::TextWrapped("%s", runtimeStatus.c_str());
}

// 表示形式・大きさ・選択の動き・色。
void ECS::cmp_SettingList2D::EditorList_Layout()
{
	ImGui::Checkbox("有効", &enabled);
	ImGui::DragInt("レイヤー###Layer", &layer, 1.0f, -10000, 10000);

	const char* modeNames[] = { "ListBox / 常時表示", "Dropdown / 1欄から展開" };
	displayMode = std::clamp(displayMode, 0, 1);
	ImGui::Combo("表示形式", &displayMode, modeNames, 2);
	ImGui::DragFloat2(IsDropdownMode() ? "1欄サイズ" : "全体サイズ", &size.x, 0.5f, 1.0f, 100000.0f);
	ImGui::DragFloat("余白 X###Padding X", &paddingX, 0.25f, 0.0f, 100000.0f);
	ImGui::DragFloat("余白 Y###Padding Y", &paddingY, 0.25f, 0.0f, 100000.0f);
	ImGui::DragFloat(IsDropdownMode() ? "1行高さ" : "項目高さ", &itemHeight, 0.25f, 1.0f, 100000.0f);
	ImGui::DragFloat("項目間隔", &itemSpacing, 0.25f, 0.0f, 100000.0f);
	if (IsDropdownMode())
	{
		ImGui::DragInt("展開時の最大表示数", &dropdownMaxVisibleItems, 1.0f, 1, 128);
		ImGui::Checkbox("GameView外へ展開しない", &dropdownClampToGameView);
		ImGui::Checkbox("下に入らない時は上へ展開", &dropdownAutoFlipUp);
		ImGui::DragFloat("画面端の余白", &dropdownViewportMargin, 0.5f, 0.0f, 512.0f);
		ImGui::Checkbox("単一選択後に閉じる", &dropdownCloseWhenSelectSingle);
		ImGui::Checkbox("外側クリックで閉じる", &dropdownCloseWhenClickOutside);
		ImGui::InputText("未選択表示", &emptySelectionText);
	}
	ImGui::DragFloat2("選択マークサイズ", &markSize.x, 0.5f, 0.0f, 100000.0f);
	ImGui::DragFloat2("選択マークOffset", &markOffset.x, 0.5f);

	ImGui::Checkbox("複数選択", &multiSelect);
	ImGui::Checkbox("選択解除を許可", &allowDeselect);
	ImGui::Checkbox("マウスホイールでスクロール", &mouseWheelScroll);
	ImGui::Checkbox("タッチパッド2本指スクロール", &touchpadTwoFingerScroll);
	ImGui::Checkbox("展開中は候補外でもスクロールを拾う", &scrollOpenDropdownWithoutItemHover);
	ImGui::Checkbox("GameView内のマウスだけ反応", &requireMouseInsideGameView);
	ImGui::DragInt("Scroll オフセット###Scroll Offset", &scrollOffsetIndex, 1.0f, 0, MaxScrollOffset());
	ImGui::ColorEdit4("枠Color", &frameColor.x);
	ImGui::ColorEdit4("通常項目Color", &itemColor.x);
	ImGui::ColorEdit4("選択項目Color", &selectedItemColor.x);
	ImGui::ColorEdit4("マークColor", &markColor.x);
}

// 文字と画像。
void ECS::cmp_SettingList2D::EditorList_Look()
{
	ImGui::SeparatorText("文字表示");
	ImGui::Checkbox("1欄に選択名を描画", &drawHeaderText);
	ImGui::Checkbox("項目名を描画", &drawItemText);
	ImGui::DragFloat("文字サイズ", &textFontSize, 0.25f, 1.0f, 256.0f);
	ImGui::DragFloat2("文字Offset", &textOffset.x, 0.25f);
	ImGui::ColorEdit4("通常文字Color", &textColor.x);
	ImGui::ColorEdit4("選択文字Color", &selectedTextColor.x);
	DrawFontPicker("List Font", fontPath, editorLastFontLoadFailed);

	ForEachTextureSlot([this](const char* label, std::string& path, std::shared_ptr<Texture>& texture, bool& failed)
	{
		DrawTexturePicker(label, path, texture, failed);
	});

	if (ImGui::Button("デフォルト画像を使う")) ApplyDefaultDropdownLook();
	ImGui::SameLine();
	if (ImGui::Button("枠画像サイズを使う")) ApplyFrameTextureSize();
}

// 同梱の Dropdown 用画像と、それに合う大きさ・文字位置にする。
void ECS::cmp_SettingList2D::ApplyDefaultDropdownLook()
{
	frameTexturePath = "Asset/Texture/UI/setting_list_frame.png";
	headerTexturePath = "Asset/Texture/UI/setting_dropdown_header.png";
	dropdownFrameTexturePath = "Asset/Texture/UI/setting_dropdown_popup_frame.png";
	itemTexturePath = "Asset/Texture/UI/setting_list_item.png";
	selectedItemTexturePath = "Asset/Texture/UI/setting_list_item_selected.png";
	markTexturePath = "Asset/Texture/UI/setting_checkbox_check.png";
	ForEachTextureSlot([this](const char*, std::string& path, std::shared_ptr<Texture>& texture, bool& failed)
	{
		LoadTexturePath(path, texture, failed);
	});
	displayMode = static_cast<int>(DisplayMode::Dropdown);
	size = { 360.0f, 48.0f };
	itemHeight = 48.0f;
	itemSpacing = 6.0f;
	dropdownMaxVisibleItems = 6;
	dropdownClampToGameView = true;
	dropdownAutoFlipUp = true;
	dropdownViewportMargin = 8.0f;
	paddingX = 12.0f;
	paddingY = 8.0f;
	drawHeaderText = true;
	drawItemText = true;
	textFontSize = 22.0f;
	textOffset = { 16.0f, 0.0f };
	markSize = { 28.0f, 28.0f };
	markOffset = { -144.0f, 0.0f };
}

// 選択肢の追加・編集・削除。
void ECS::cmp_SettingList2D::EditorList_Items()
{
	ImGui::SeparatorText("選択肢");
	if (ImGui::Button("選択肢を追加"))
	{
		Item item;
		item.name = "Option" + std::to_string(items.size() + 1);
		items.push_back(std::move(item));
	}
	ImGui::SameLine();
	if (ImGui::Button("デフォルト3項目"))
	{
		items.clear();
		AddDefaultItems();
	}

	int removeIndex = -1;
	for (int i = 0; i < static_cast<int>(items.size()); ++i)
	{
		ImGui::PushID(i);
		Item& item = items[static_cast<size_t>(i)];
		ImGui::Separator();
		ImGui::Text("項目 %d", i);
		ImGui::InputText("内部名 / 変数名", &item.name);
		ImGui::InputText("リストに描画する文字", &item.displayText);
		ImGui::SameLine();
		if (ImGui::SmallButton("内部名を表示文字へコピー")) item.displayText = item.name;
		bool selected = IsItemSelected(i);
		if (ImGui::Checkbox("選択", &selected))
		{
			if (multiSelect) item.selected = selected;
			else selectedIndex = selected ? i : (allowDeselect ? -1 : selectedIndex);
			NormalizeSelection();
		}
		DrawTexturePicker("項目個別Texture", item.texturePath, item.texture, item.loadFailed);
		if (ImGui::Button("削除")) removeIndex = i;
		ImGui::PopID();
	}
	if (removeIndex >= 0 && removeIndex < static_cast<int>(items.size()))
	{
		items.erase(items.begin() + removeIndex);
		NormalizeSelection();
	}
}

// 当たり判定の Cue と、選択結果を書き込む NodeGraph 変数。
void ECS::cmp_SettingList2D::EditorList_Binding()
{
	ImGui::SeparatorText("当たり判定 / NodeGraph変数");
	ImGui::Checkbox("Collision2D Cueを自動作成/同期", &autoCollision2D);
	ImGui::InputText("Collision2D Cue名", &collisionCueName);
	ImGui::Checkbox("Collision2D Debug表示", &debugCollision2D);
	ImGui::InputText("反映する変数名", &variableName);
	ImGui::Checkbox("すべてのNodeGraphへ反映", &applyToAllNodeGraphs);
	ImGui::Checkbox("変数が無い時は作成", &createVariableIfMissing);
	ImGui::Checkbox("毎フレーム変数へ書く", &writeVariableEveryFrame);
	ImGui::Checkbox("項目ごとのbool変数も作る", &createPerItemVariables);
	ImGui::InputText("項目bool変数Prefix", &perItemVariablePrefix);
	ImGui::TextDisabled("例: variableName=quality -> intValue=index / stringValue=選択名。複数選択時は intValue=bit mask / stringValue=CSV。");
}

namespace HRGen_cmp_SettingList2D
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_SettingList2D);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 619;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Other;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_SettingList2D>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e))
		{
			w.Emplace<ECS::TransformComponent>(e);
		}
		if (!w.Has<ECS::cmp_SettingList2D>(e))
		{
			w.Emplace<ECS::cmp_SettingList2D>(e);
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<ECS::cmp_SettingList2D>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_SettingList2D>(e))
		{
			c->ExposeToEditor();
		}
	}

	static bool SaveMain(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_SettingList2D>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_SettingList2D>(e);
		if (!c) c = w.Emplace<ECS::cmp_SettingList2D>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_SettingList2D(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_SettingList2D,
		HRGen_cmp_SettingList2D::kCategory,
		HRGen_cmp_SettingList2D::kOrder,
		&HRGen_cmp_SettingList2D::Has,
		&HRGen_cmp_SettingList2D::Add,
		&HRGen_cmp_SettingList2D::Remove,
		&HRGen_cmp_SettingList2D::Draw);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_SettingList2D::kTypeKey,
		HRGen_cmp_SettingList2D::kOrder,
		ownerId,
		&HRGen_cmp_SettingList2D::Has,
		&HRGen_cmp_SettingList2D::Add,
		&HRGen_cmp_SettingList2D::SaveMain,
		&HRGen_cmp_SettingList2D::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_SettingList2D::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_SettingList2D::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
