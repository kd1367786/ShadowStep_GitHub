#include "Pch.h"
#include "Scr/Common/Render/cmp_SpriteRenderer.h"

#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"


// ---- エディタ表示・保存/読込 ----

void ECS::cmp_SpriteRenderer::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["layer"] = layer;
	json["color"] = Json::array({ color.x, color.y, color.z, color.w });
	json["texturePath"] = texturePath;
	json["hasRect"] = hasRect;
	json["aspectMode"] = std::clamp(aspectMode, 0, 4);
	json["transformScaleMode"] = std::clamp(transformScaleMode, 0, 4);
	json["preserveTransformScaleAspect"] = (transformScaleMode != static_cast<int>(TransformScaleMode::Free));
	json["drawMode"] = std::clamp(drawMode, 0, 2);
	json["nineSliceBorder"] = Json::array({ nineSliceBorder.x, nineSliceBorder.y, nineSliceBorder.z, nineSliceBorder.w });
	json["nineSliceBorderScale"] = std::max(0.0f, nineSliceBorderScale);
	json["useCustomNineSliceDrawBorder"] = useCustomNineSliceDrawBorder;
	json["nineSliceDrawBorder"] = Json::array({ nineSliceDrawBorder.x, nineSliceDrawBorder.y, nineSliceDrawBorder.z, nineSliceDrawBorder.w });
	json["gaugeFillTexturePath"] = gaugeFillTexturePath;
	json["gaugeFillColor"] = Json::array({ gaugeFillColor.x, gaugeFillColor.y, gaugeFillColor.z, gaugeFillColor.w });
	json["gaugeMinValue"] = gaugeMinValue;
	json["gaugeMaxValue"] = gaugeMaxValue;
	json["gaugeValue"] = gaugeValue;
	json["gaugeLeftPadding"] = gaugeLeftPadding;
	json["gaugeRightPadding"] = gaugeRightPadding;
	json["gaugeTopPadding"] = gaugeTopPadding;
	json["gaugeBottomPadding"] = gaugeBottomPadding;
	json["gaugeFillFromLeft"] = gaugeFillFromLeft;
	if (hasRect)
	{
		json["rect"] = Json::array({ rect.x, rect.y, rect.z, rect.w });
	}

	DirectX::XMFLOAT4X4 m{};
	DirectX::XMStoreFloat4x4(&m, world);
	json["world"] = Json::array({
		m._11, m._12, m._13, m._14,
		m._21, m._22, m._23, m._24,
		m._31, m._32, m._33, m._34,
		m._41, m._42, m._43, m._44
		});
}

void ECS::cmp_SpriteRenderer::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	layer = json.value("layer", layer);
	texturePath = json.value("texturePath", texturePath);
	gaugeFillTexturePath = json.value("gaugeFillTexturePath", gaugeFillTexturePath);
	m_editorLastTextureLoadFailed = false;
	m_editorLastGaugeFillTextureLoadFailed = false;

	if (json.contains("color") && json["color"].is_array() && json["color"].size() >= 4)
	{
		color.x = json["color"][0].get<float>();
		color.y = json["color"][1].get<float>();
		color.z = json["color"][2].get<float>();
		color.w = json["color"][3].get<float>();
	}

	hasRect = json.value("hasRect", hasRect);
	aspectMode = std::clamp(json.value("aspectMode", aspectMode), 0, 4);
	if (json.contains("transformScaleMode"))
	{
		transformScaleMode = std::clamp(json.value("transformScaleMode", transformScaleMode), 0, 4);
	}
	else
	{
		// 旧保存データでは bool しかなかったため、true は以前と同じ UniformMax に寄せる。
		preserveTransformScaleAspect = json.value("preserveTransformScaleAspect", preserveTransformScaleAspect);
		transformScaleMode = preserveTransformScaleAspect
			? static_cast<int>(TransformScaleMode::UniformMax)
			: static_cast<int>(TransformScaleMode::Free);
	}
	preserveTransformScaleAspect = (transformScaleMode != static_cast<int>(TransformScaleMode::Free));
	drawMode = std::clamp(json.value("drawMode", drawMode), 0, 2);
	if (json.contains("nineSliceBorder") && json["nineSliceBorder"].is_array() && json["nineSliceBorder"].size() >= 4)
	{
		nineSliceBorder.x = std::max(0.0f, json["nineSliceBorder"][0].get<float>());
		nineSliceBorder.y = std::max(0.0f, json["nineSliceBorder"][1].get<float>());
		nineSliceBorder.z = std::max(0.0f, json["nineSliceBorder"][2].get<float>());
		nineSliceBorder.w = std::max(0.0f, json["nineSliceBorder"][3].get<float>());
	}
	nineSliceBorderScale = std::max(0.0f, json.value("nineSliceBorderScale", nineSliceBorderScale));
	useCustomNineSliceDrawBorder = json.value("useCustomNineSliceDrawBorder", useCustomNineSliceDrawBorder);
	if (json.contains("nineSliceDrawBorder") && json["nineSliceDrawBorder"].is_array() && json["nineSliceDrawBorder"].size() >= 4)
	{
		nineSliceDrawBorder.x = std::max(0.0f, json["nineSliceDrawBorder"][0].get<float>());
		nineSliceDrawBorder.y = std::max(0.0f, json["nineSliceDrawBorder"][1].get<float>());
		nineSliceDrawBorder.z = std::max(0.0f, json["nineSliceDrawBorder"][2].get<float>());
		nineSliceDrawBorder.w = std::max(0.0f, json["nineSliceDrawBorder"][3].get<float>());
	}
	else
	{
		nineSliceDrawBorder = { nineSliceBorder.x, nineSliceBorder.y, nineSliceBorder.z, nineSliceBorder.w };
	}
	if (json.contains("gaugeFillColor") && json["gaugeFillColor"].is_array() && json["gaugeFillColor"].size() >= 4)
	{
		gaugeFillColor.x = json["gaugeFillColor"][0].get<float>();
		gaugeFillColor.y = json["gaugeFillColor"][1].get<float>();
		gaugeFillColor.z = json["gaugeFillColor"][2].get<float>();
		gaugeFillColor.w = json["gaugeFillColor"][3].get<float>();
	}
	gaugeMinValue = json.value("gaugeMinValue", gaugeMinValue);
	gaugeMaxValue = json.value("gaugeMaxValue", gaugeMaxValue);
	gaugeValue = json.value("gaugeValue", gaugeValue);
	gaugeLeftPadding = std::max(0.0f, json.value("gaugeLeftPadding", gaugeLeftPadding));
	gaugeRightPadding = std::max(0.0f, json.value("gaugeRightPadding", gaugeRightPadding));
	gaugeTopPadding = std::max(0.0f, json.value("gaugeTopPadding", gaugeTopPadding));
	gaugeBottomPadding = std::max(0.0f, json.value("gaugeBottomPadding", gaugeBottomPadding));
	gaugeFillFromLeft = json.value("gaugeFillFromLeft", gaugeFillFromLeft);
	const float gaugeLo = std::min(gaugeMinValue, gaugeMaxValue);
	const float gaugeHi = std::max(gaugeMinValue, gaugeMaxValue);
	if (!std::isfinite(gaugeValue)) gaugeValue = gaugeLo;
	gaugeValue = std::clamp(gaugeValue, gaugeLo, gaugeHi);

	if (hasRect && json.contains("rect") && json["rect"].is_array() && json["rect"].size() >= 4)
	{
		rect.x = json["rect"][0].get<float>();
		rect.y = json["rect"][1].get<float>();
		rect.z = json["rect"][2].get<float>();
		rect.w = json["rect"][3].get<float>();
	}

	if (json.contains("world") && json["world"].is_array() && json["world"].size() >= 16)
	{
		DirectX::XMFLOAT4X4 m{};
		const auto& a = json["world"];
		m._11 = a[0].get<float>();  m._12 = a[1].get<float>();  m._13 = a[2].get<float>();  m._14 = a[3].get<float>();
		m._21 = a[4].get<float>();  m._22 = a[5].get<float>();  m._23 = a[6].get<float>();  m._24 = a[7].get<float>();
		m._31 = a[8].get<float>();  m._32 = a[9].get<float>();  m._33 = a[10].get<float>(); m._34 = a[11].get<float>();
		m._41 = a[12].get<float>(); m._42 = a[13].get<float>(); m._43 = a[14].get<float>(); m._44 = a[15].get<float>();
		world = DirectX::XMLoadFloat4x4(&m);
	}
	else
	{
		world = DirectX::XMMatrixIdentity();
	}

	if (!texturePath.empty())
	{
		LoadTextureFromPath(texturePath);
	}
	else
	{
		texture.reset();
	}

	if (!gaugeFillTexturePath.empty())
	{
		LoadGaugeFillTextureFromPath(gaugeFillTexturePath);
	}
	else
	{
		gaugeFillTexture.reset();
	}
}

namespace
{
	// 画像1枚ぶんの状態表示と Select / Reload / Clear ボタン。枠画像とゲージの中身画像で共用する。
	template <class LoadFn>
	void DrawSpriteTextureSlot(const char* label, const char* pathLabel, const char* failedMessage,
		std::shared_ptr<Texture>& texture, std::string& path, bool& loadFailed, LoadFn&& load)
	{
		ImGui::Text("%s: %s", label, texture ? "(set)" : "(none)");
		if (path.empty()) ImGui::TextDisabled("%s: なし", pathLabel);
		else ImGui::TextWrapped("%s: %s", pathLabel, path.c_str());

		char button[64];
		std::snprintf(button, sizeof(button), "Select %s...", label);
		if (ImGui::Button(button))
		{
			std::string pick = path.empty() ? std::string("Asset/Texture/") : path;
			if (ECS::cmp_SpriteRenderer::OpenTextureFileDialog(pick)) load(pick);
		}
		ImGui::SameLine();
		std::snprintf(button, sizeof(button), "Reload %s", label);
		if (ImGui::Button(button) && !path.empty()) load(path);
		ImGui::SameLine();
		std::snprintf(button, sizeof(button), "Clear %s", label);
		if (ImGui::Button(button))
		{
			texture.reset();
			path.clear();
			loadFailed = false;
		}
		if (loadFailed) ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "%s", failedMessage);
	}

	bool DragNonNegativeFloat4(const char* label, DirectX::XMFLOAT4& value)
	{
		float v[4]{ value.x, value.y, value.z, value.w };
		if (!ImGui::DragFloat4(label, v, 0.25f, 0.0f, 10000.0f)) return false;
		value = { std::max(0.0f, v[0]), std::max(0.0f, v[1]), std::max(0.0f, v[2]), std::max(0.0f, v[3]) };
		return true;
	}
}

void ECS::cmp_SpriteRenderer::ExposeToEditor()
{
	if (!texture && !texturePath.empty() && !m_editorLastTextureLoadFailed)
		LoadTextureFromPath(texturePath);
	if (!gaugeFillTexture && !gaugeFillTexturePath.empty() && !m_editorLastGaugeFillTextureLoadFailed)
		LoadGaugeFillTextureFromPath(gaugeFillTexturePath);

	DrawSpriteTextureSlot("Texture", "Path", "Texture load failed (path / format / encoding)",
		texture, texturePath, m_editorLastTextureLoadFailed,
		[this](const std::string& path) { LoadTextureFromPath(path); });
	ImGui::ColorEdit4("色###Color", &color.x);

	EditorSprite_Modes();
	if (drawMode == static_cast<int>(DrawMode::GaugeBar)) EditorSprite_Gauge();
	if (drawMode == static_cast<int>(DrawMode::NineSlice)) EditorSprite_NineSlice();
	EditorSprite_Rect();

	ImGui::Text("ワールド行列:");
	for (int row = 0; row < 4; ++row)
	{
		ImGui::Text("%.3f %.3f %.3f %.3f",
			world.r[row].m128_f32[0], world.r[row].m128_f32[1], world.r[row].m128_f32[2], world.r[row].m128_f32[3]);
	}

	ImGui::Checkbox("有効###Enabled", &enabled);
	ImGui::DragInt("レイヤー###Layer", &layer, 1.0f);
	ImGui::TextDisabled("SpriteRenderer と StringRender は同じ Layer で前後関係を決めます。小さい Layer ほど奥、大きい Layer ほど手前です。");
}

// 縦横比・Transform Scale・描画方式の選択。
void ECS::cmp_SpriteRenderer::EditorSprite_Modes()
{
	ImGui::Separator();
	ImGui::TextUnformatted("スプライト矩形");
	ImGui::TextDisabled("Stretch = 横だけ伸ばせる / Width or Height Keep = 画像を潰さず片方基準でサイズ変更");

	static const char* const kAspectItems[] = {
		"引き伸ばし／幅と高さを個別指定", "縦横比を維持して内側に収める", "縦横比を維持して全体を満たす", "幅に合わせて縦横比を維持", "高さに合わせて縦横比を維持"
	};
	aspectMode = std::clamp(aspectMode, 0, 4);
	ImGui::Combo("縦横比モード###Aspect Mode", &aspectMode, kAspectItems, IM_ARRAYSIZE(kAspectItems));

	static const char* const kScaleItems[] = {
		"X/Yを個別拡大", "大きい倍率に統一", "小さい倍率に統一", "Xに合わせる", "Yに合わせる"
	};
	transformScaleMode = std::clamp(transformScaleMode, 0, 4);
	if (ImGui::Combo("変換拡大率モード###Transform Scale Mode", &transformScaleMode, kScaleItems, IM_ARRAYSIZE(kScaleItems)))
	{
		preserveTransformScaleAspect = (transformScaleMode != static_cast<int>(TransformScaleMode::Free));
	}

	static const char* const kDrawModeItems[] = {
		"通常スプライト", "9分割ボタン／パネル", "ゲージバー／塗りつぶし"
	};
	drawMode = std::clamp(drawMode, 0, 2);
	ImGui::Combo("描画モード###Draw Mode", &drawMode, kDrawModeItems, IM_ARRAYSIZE(kDrawModeItems));
}

void ECS::cmp_SpriteRenderer::EditorSprite_Gauge()
{
	ImGui::TextDisabled("GaugeBar: テクスチャ=枠画像、Fill テクスチャ=中身画像です。ValueをMin/Maxで正規化し、Fillを横方向に切り取って描画します。");
	DrawSpriteTextureSlot("Fill Texture", "Fill Path", "Fill texture load failed",
		gaugeFillTexture, gaugeFillTexturePath, m_editorLastGaugeFillTextureLoadFailed,
		[this](const std::string& path) { LoadGaugeFillTextureFromPath(path); });

	ImGui::ColorEdit4("ゲージ塗り色###Gauge Fill Color", &gaugeFillColor.x);
	ImGui::DragFloat("ゲージ最小値###Gauge Min", &gaugeMinValue, 0.01f);
	ImGui::DragFloat("ゲージ最大値###Gauge Max", &gaugeMaxValue, 0.01f);
	const float gaugeLo = std::min(gaugeMinValue, gaugeMaxValue);
	const float gaugeHi = std::max(gaugeMinValue, gaugeMaxValue);
	ImGui::DragFloat("ゲージ現在値###Gauge Value", &gaugeValue, 0.01f, gaugeLo, gaugeHi);
	if (!std::isfinite(gaugeValue)) gaugeValue = gaugeLo;
	gaugeValue = std::clamp(gaugeValue, gaugeLo, gaugeHi);
	ImGui::DragFloat("ゲージ左余白###Gauge Left Padding", &gaugeLeftPadding, 0.25f, 0.0f, 100000.0f);
	ImGui::DragFloat("ゲージ右余白###Gauge Right Padding", &gaugeRightPadding, 0.25f, 0.0f, 100000.0f);
	ImGui::DragFloat("ゲージ上余白###Gauge Top Padding", &gaugeTopPadding, 0.25f, 0.0f, 100000.0f);
	ImGui::DragFloat("ゲージ下余白###Gauge Bottom Padding", &gaugeBottomPadding, 0.25f, 0.0f, 100000.0f);
	ImGui::Checkbox("ゲージ塗りから左###Gauge Fill From Left", &gaugeFillFromLeft);
	ImGui::Text("正規化ゲージ: %.3f", GetNormalizedGaugeValue());
	if (ImGui::SmallButton("HP バー 既定###HP Bar Default"))
	{
		drawMode = static_cast<int>(DrawMode::GaugeBar);
		SetRect(0.0f, 0.0f, 880.0f, 126.0f);
		gaugeMinValue = 0.0f;
		gaugeMaxValue = 100.0f;
		gaugeValue = 100.0f;
	}
}

void ECS::cmp_SpriteRenderer::EditorSprite_NineSlice()
{
	ImGui::TextDisabled("9-Slice: Rect Size と Transform 倍率 の両方で全体サイズを変更できます。");
	ImGui::TextDisabled("角/縁の太さは Transform Scale では太くならず、Border Scale で調整します。");
	ImGui::TextDisabled("Border L+R は Texture幅 より小さく、T+B は Texture高さ より小さくするのが基本です。");
	ImGui::TextDisabled("大きすぎる時は自動補正して中央に最低1px残します。");

	DragNonNegativeFloat4("9-Slice Source Border L,R,T,B", nineSliceBorder);
	ImGui::Checkbox("9分割の描画枠を個別設定###Use Custom 9-Slice Draw Border", &useCustomNineSliceDrawBorder);
	if (useCustomNineSliceDrawBorder)
		DragNonNegativeFloat4("9-Slice Draw Border L,R,T,B", nineSliceDrawBorder);
	else
		ImGui::DragFloat("9スライス境界の拡大率###9-Slice Border Scale", &nineSliceBorderScale, 0.01f, 0.0f, 100.0f);

	for (const float preset : { 8.0f, 16.0f, 32.0f })
	{
		char label[16];
		std::snprintf(label, sizeof(label), "Border %d", static_cast<int>(preset));
		if (ImGui::Button(label))
		{
			nineSliceBorder = { preset, preset, preset, preset };
			nineSliceDrawBorder = nineSliceBorder;
		}
		ImGui::SameLine();
	}
	if (ImGui::Button("元 -> Drawをコピー###Copy Source -> Draw")) nineSliceDrawBorder = nineSliceBorder;

	ImGui::TextDisabled("Source Border = テクスチャの切り取りサイズ / Draw Border = 画面上の四隅サイズ");
	ImGui::TextDisabled("全体サイズが小さすぎる時は、四隅がつぶれないように自動で最小サイズまで広げます。");
	if (!hasRect)
		ImGui::TextDisabled("ローカル矩形を有効にすると基準サイズを決めやすいです。Transform Scaleでも拡縮できます。");
}

// ローカル矩形の ON/OFF・中心・サイズと、実際に使われる矩形の表示。
void ECS::cmp_SpriteRenderer::EditorSprite_Rect()
{
	// ONにした瞬間は、今見えている矩形をそのまま初期値にする。
	if (ImGui::Checkbox("ローカル Rectを使用###Use Local Rect", &hasRect) && hasRect)
	{
		DirectX::XMFLOAT4 effective{};
		GetEffectiveRect(effective);
		rect = effective;
	}

	DirectX::XMFLOAT4 effectiveRect{};
	const bool hasEffectiveRect = GetEffectiveRect(effectiveRect);
	if (hasRect)
	{
		ImGui::DragFloat2("矩形中央オフセット###Rect Center Offset", &rect.x, 0.5f);
		float size[2]{ rect.z, rect.w };
		if (ImGui::DragFloat2("矩形サイズ###Rect Size", size, 0.5f, 0.0f, 100000.0f))
		{
			rect.z = std::max(0.0f, size[0]);
			rect.w = std::max(0.0f, size[1]);
		}
		float raw[4]{ rect.x, rect.y, rect.z, rect.w };
		if (ImGui::DragFloat4("矩形 Raw x,y,w,h###Rect Raw x,y,w,h", raw, 0.5f))
			SetRect(raw[0], raw[1], raw[2], raw[3]);
	}

	if (hasEffectiveRect)
	{
		ImGui::Text("実効矩形: center(%.1f, %.1f), size(%.1f, %.1f)",
			effectiveRect.x, effectiveRect.y, effectiveRect.z, effectiveRect.w);
	}
	else
	{
		ImGui::TextDisabled("実効矩形: unavailable until texture or size is set.");
	}

	if (ImGui::Button("テクスチャ Sizeを使用###Use Texture Size"))
	{
		uint32_t texW = 0;
		uint32_t texH = 0;
		if (texture) texture->GetSize(texW, texH);
		if (texW > 0 && texH > 0) SetRect(0.0f, 0.0f, static_cast<float>(texW), static_cast<float>(texH));
	}
	ImGui::SameLine();
	if (ImGui::Button("ローカル Rectをクリア###Clear Local Rect")) ClearRect();
}

namespace HRGen_cmp_SpriteRenderer
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_SpriteRenderer);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr const char* kLegacyTypeKey = "SpriteRendererComponent";
	static constexpr int kOrder = 310;
	static constexpr ECS::Editor::ComponentCategory kCategory =
		ECS::Editor::ComponentCategory::Render;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_SpriteRenderer>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e))
		{
			w.Emplace<ECS::TransformComponent>(e);
		}

		if (!w.Has<ECS::cmp_SpriteRenderer>(e))
		{
			w.Emplace<ECS::cmp_SpriteRenderer>(e);
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<ECS::cmp_SpriteRenderer>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_SpriteRenderer>(e))
		{
			c->ExposeToEditor();
		}
	}

	static bool SaveMain(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_SpriteRenderer>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static bool SaveAlias(ECS::World&, ECS::Entity, Json&)
	{
		return false;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_SpriteRenderer>(e);
		if (!c) c = w.Emplace<ECS::cmp_SpriteRenderer>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_SpriteRenderer(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_SpriteRenderer,
		HRGen_cmp_SpriteRenderer::kCategory,
		HRGen_cmp_SpriteRenderer::kOrder,
		&HRGen_cmp_SpriteRenderer::Has,
		&HRGen_cmp_SpriteRenderer::Add,
		&HRGen_cmp_SpriteRenderer::Remove,
		&HRGen_cmp_SpriteRenderer::Draw);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_SpriteRenderer::kTypeKey,
		HRGen_cmp_SpriteRenderer::kOrder,
		ownerId,
		&HRGen_cmp_SpriteRenderer::Has,
		&HRGen_cmp_SpriteRenderer::Add,
		&HRGen_cmp_SpriteRenderer::SaveMain,
		&HRGen_cmp_SpriteRenderer::Load);

	// 古い保存シーンが以前の EngineCore キーでも読み込めるようにする。
	// ただしこの別名は保存しないため、JSON内でコンポーネントが重複しない。
	factory.RegisterRawOwned(
		HRGen_cmp_SpriteRenderer::kLegacyTypeKey,
		HRGen_cmp_SpriteRenderer::kOrder + 10000,
		ownerId,
		&HRGen_cmp_SpriteRenderer::Has,
		&HRGen_cmp_SpriteRenderer::Add,
		&HRGen_cmp_SpriteRenderer::SaveAlias,
		&HRGen_cmp_SpriteRenderer::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_SpriteRenderer::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_SpriteRenderer::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
