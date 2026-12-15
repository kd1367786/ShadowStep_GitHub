#include "Pch.h"
#include "Scr/Common/Puppet2D/cmp_Puppet2D.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include "Framework/ECS/ECSComponentFactory.h"

// ---- エディタ表示・保存/読込 ----

namespace
{
	void EditColor(const char* label, DirectX::XMFLOAT4& c)
	{
		float v[4]{ c.x, c.y, c.z, c.w };
		if (ImGui::ColorEdit4(label, v)) c = { v[0], v[1], v[2], v[3] };
	}

	Json ColorToJson(const DirectX::XMFLOAT4& c) { return Json::array({ c.x, c.y, c.z, c.w }); }

	void ReadColor(const Json& src, const char* key, DirectX::XMFLOAT4& out)
	{
		const auto it = src.find(key);
		if (it == src.end() || !it->is_array() || it->size() < 4) return;
		out = { (*it)[0].get<float>(), (*it)[1].get<float>(), (*it)[2].get<float>(), (*it)[3].get<float>() };
	}
}

void ECS::cmp_Puppet2D::ExposeToEditor()
{
	ImGui::Checkbox("有効###Enabled", &enabled);
	ImGui::InputText("パペット (.puppet.json)###PuppetPath", &puppetPath);
	ImGui::InputText("役割名###Role", &role);
	if (ImGui::Button("再読み込み###Reload")) runtimeReloadRequest = true;
	ImGui::SameLine();
	ImGui::Text("読み込み: %s / 表示 %.2f", runtimeLoaded ? "OK" : "未", runtimeShow);
	if (!runtimeError.empty()) ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.4f, 1.0f), "%s", runtimeError.c_str());

	ImGui::SeparatorText("置き場所 (HUD 1920x1080)");
	static const char* kAnchors[] = { "中央", "左下", "右下", "左上", "右上" };
	ImGui::Combo("基準の角###Anchor", &anchor, kAnchors, Anchor_Count);
	ImGui::DragFloat("角からの X###OffsetX", &offsetX, 1.0f, -2000.0f, 2000.0f, "%.0f");
	ImGui::DragFloat("角からの Y###OffsetY", &offsetY, 1.0f, -2000.0f, 2000.0f, "%.0f");
	ImGui::DragFloat("絵の大きさ###DrawSize", &drawSize, 1.0f, 32.0f, 1600.0f, "%.0f");
	ImGui::DragFloat("絵の高さ（0 で正方形）###DrawHeight", &drawHeight, 1.0f, 0.0f, 1600.0f, "%.0f");
	ImGui::DragFloat("すべり込み距離###SlideDistance", &slideDistance, 1.0f, 0.0f, 1200.0f, "%.0f");

	ImGui::SeparatorText("映す範囲 (キャンバス単位)");
	ImGui::DragFloat("中心 X###ViewCenterX", &viewCenterX, 1.0f, -1000.0f, 1000.0f, "%.1f");
	ImGui::DragFloat("中心 Y###ViewCenterY", &viewCenterY, 1.0f, -1000.0f, 1000.0f, "%.1f");
	ImGui::DragFloat("一辺###ViewSize", &viewSize, 1.0f, 16.0f, 4000.0f, "%.0f");
	ImGui::DragInt("解像度###TargetSize", &targetSize, 8.0f, 128, 2048);
	ImGui::Checkbox("アートボード全体を映す（.riv）###FitArtboard", &fitArtboard);

	ImGui::SeparatorText("動き");
	ImGui::Checkbox("最初から出す###StartVisible", &startVisible);
	ImGui::InputText("待機モーション###IdleMotion", &idleMotion);
	ImGui::InputText("既定の表情###Expression", &expression);
	ImGui::Checkbox("自動で見回す###AutoLook", &autoLook);

	ImGui::SeparatorText("枠");
	ImGui::Checkbox("枠を描く###DrawFrame", &drawFrame);
	ImGui::Checkbox("枠の内側で切り抜く###ClipToFrame", &clipToFrame);
	ImGui::DragFloat("枠の半径###FrameRadius", &frameRadius, 0.5f, 8.0f, 1000.0f, "%.1f");
	ImGui::DragFloat("ふちの太さ###RingWidth", &ringWidth, 0.1f, 0.0f, 32.0f, "%.1f");
	ImGui::DragFloat("後光の広がり###GlowWidth", &glowWidth, 0.5f, 0.0f, 300.0f, "%.1f");
	ImGui::DragFloat("縁取りの太さ###OutlineWidth", &outlineWidth, 0.1f, 0.0f, 16.0f, "%.1f");
	EditColor("台座の上###PlateTop", plateTopColor);
	EditColor("台座の下###PlateBottom", plateBottomColor);
	EditColor("ふち###RingColor", ringColor);
	EditColor("縁取り###OutlineColor", outlineColor);
	EditColor("後光###GlowColor", glowColor);
}

void ECS::cmp_Puppet2D::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["puppetPath"] = puppetPath;
	json["role"] = role;
	json["anchor"] = anchor;
	json["offsetX"] = offsetX;
	json["offsetY"] = offsetY;
	json["drawSize"] = drawSize;
	json["drawHeight"] = drawHeight;
	json["slideDistance"] = slideDistance;
	json["viewCenterX"] = viewCenterX;
	json["viewCenterY"] = viewCenterY;
	json["viewSize"] = viewSize;
	json["targetSize"] = targetSize;
	json["fitArtboard"] = fitArtboard;
	json["startVisible"] = startVisible;
	json["idleMotion"] = idleMotion;
	json["expression"] = expression;
	json["autoLook"] = autoLook;
	json["drawFrame"] = drawFrame;
	json["clipToFrame"] = clipToFrame;
	json["frameRadius"] = frameRadius;
	json["ringWidth"] = ringWidth;
	json["glowWidth"] = glowWidth;
	json["outlineWidth"] = outlineWidth;
	json["plateTopColor"] = ColorToJson(plateTopColor);
	json["plateBottomColor"] = ColorToJson(plateBottomColor);
	json["ringColor"] = ColorToJson(ringColor);
	json["outlineColor"] = ColorToJson(outlineColor);
	json["glowColor"] = ColorToJson(glowColor);
}

void ECS::cmp_Puppet2D::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	puppetPath = json.value("puppetPath", puppetPath);
	role = json.value("role", role);
	anchor = std::clamp(json.value("anchor", anchor), 0, static_cast<int>(Anchor_Count) - 1);
	offsetX = json.value("offsetX", offsetX);
	offsetY = json.value("offsetY", offsetY);
	drawSize = json.value("drawSize", drawSize);
	drawHeight = (std::max)(json.value("drawHeight", drawHeight), 0.0f);
	slideDistance = json.value("slideDistance", slideDistance);
	viewCenterX = json.value("viewCenterX", viewCenterX);
	viewCenterY = json.value("viewCenterY", viewCenterY);
	viewSize = json.value("viewSize", viewSize);
	targetSize = std::clamp(json.value("targetSize", targetSize), 128, 2048);
	fitArtboard = json.value("fitArtboard", fitArtboard);
	startVisible = json.value("startVisible", startVisible);
	idleMotion = json.value("idleMotion", idleMotion);
	expression = json.value("expression", expression);
	autoLook = json.value("autoLook", autoLook);
	drawFrame = json.value("drawFrame", drawFrame);
	clipToFrame = json.value("clipToFrame", clipToFrame);
	frameRadius = json.value("frameRadius", frameRadius);
	ringWidth = json.value("ringWidth", ringWidth);
	glowWidth = json.value("glowWidth", glowWidth);
	outlineWidth = json.value("outlineWidth", outlineWidth);
	ReadColor(json, "plateTopColor", plateTopColor);
	ReadColor(json, "plateBottomColor", plateBottomColor);
	ReadColor(json, "ringColor", ringColor);
	ReadColor(json, "outlineColor", outlineColor);
	ReadColor(json, "glowColor", glowColor);
	runtimeReloadRequest = true;
}

namespace HRGen_cmp_Puppet2D
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_Puppet2D);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 613;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Gameplay;

	static bool Has(ECS::World& w, ECS::Entity e) { return w.Has<ECS::cmp_Puppet2D>(e); }

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::cmp_Puppet2D>(e)) w.Emplace<ECS::cmp_Puppet2D>(e);
	}

	static void Remove(ECS::World& w, ECS::Entity e) { w.Remove<ECS::cmp_Puppet2D>(e); }

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_Puppet2D>(e)) c->ExposeToEditor();
	}

	static bool SaveMain(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_Puppet2D>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_Puppet2D>(e);
		if (!c) c = w.Emplace<ECS::cmp_Puppet2D>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_Puppet2D(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_Puppet2D,
		HRGen_cmp_Puppet2D::kCategory,
		HRGen_cmp_Puppet2D::kOrder,
		&HRGen_cmp_Puppet2D::Has,
		&HRGen_cmp_Puppet2D::Add,
		&HRGen_cmp_Puppet2D::Remove,
		&HRGen_cmp_Puppet2D::Draw);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_Puppet2D::kTypeKey,
		HRGen_cmp_Puppet2D::kOrder,
		ownerId,
		&HRGen_cmp_Puppet2D::Has,
		&HRGen_cmp_Puppet2D::Add,
		&HRGen_cmp_Puppet2D::SaveMain,
		&HRGen_cmp_Puppet2D::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_Puppet2D::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_Puppet2D::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
