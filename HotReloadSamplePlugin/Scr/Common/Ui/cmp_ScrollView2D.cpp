#include "Pch.h"
#include "Scr/Common/Ui/cmp_ScrollView2D.h"

#include "Framework/ECS/Components/Move/TransformComponent.h"


// ---- エディタ表示・保存/読込 ----

void ECS::cmp_ScrollView2D::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["viewSize"] = Json::array({ viewSize.x, viewSize.y });
	json["hasContentEntity"] = hasContentEntity;
	if (hasContentEntity)
	{
		json["contentEntity"] = {
			{ "index", contentEntity.index },
			{ "generation", contentEntity.generation }
		};
	}
	json["contentOriginOffset"] = Json::array({ contentOriginOffset.x, contentOriginOffset.y });
	json["contentSize"] = Json::array({ contentSize.x, contentSize.y });
	json["vertical"] = vertical;
	json["horizontal"] = horizontal;
	json["scrollX"] = scrollX;
	json["scrollY"] = scrollY;
	json["wheelSpeed"] = wheelSpeed;
	json["touchpadSpeed"] = touchpadSpeed;
	json["invertWheel"] = invertWheel;
	json["clampScroll"] = clampScroll;
	json["requireMouseInsideGameView"] = requireMouseInsideGameView;
	json["moveContentTransform"] = moveContentTransform;
	json["clipChildrenDraw"] = clipChildrenDraw;
	json["blockChildrenInputOutsideView"] = blockChildrenInputOutsideView;
	json["drawDebugFrame"] = drawDebugFrame;
	json["debugFrameColor"] = Json::array({ debugFrameColor.x, debugFrameColor.y, debugFrameColor.z, debugFrameColor.w });
}

void ECS::cmp_ScrollView2D::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	LoadVec2(json, "viewSize", viewSize);
	hasContentEntity = json.value("hasContentEntity", hasContentEntity);
	if (hasContentEntity && json.contains("contentEntity") && json["contentEntity"].is_object())
	{
		const auto& ce = json["contentEntity"];
		contentEntity.index = ce.value("index", contentEntity.index);
		contentEntity.generation = ce.value("generation", contentEntity.generation);
	}
	else
	{
		hasContentEntity = false;
		contentEntity = {};
	}
	LoadVec2(json, "contentOriginOffset", contentOriginOffset);
	LoadVec2(json, "contentSize", contentSize);
	vertical = json.value("vertical", vertical);
	horizontal = json.value("horizontal", horizontal);
	scrollX = json.value("scrollX", scrollX);
	scrollY = json.value("scrollY", scrollY);
	wheelSpeed = json.value("wheelSpeed", wheelSpeed);
	touchpadSpeed = json.value("touchpadSpeed", touchpadSpeed);
	invertWheel = json.value("invertWheel", invertWheel);
	clampScroll = json.value("clampScroll", clampScroll);
	requireMouseInsideGameView = json.value("requireMouseInsideGameView", requireMouseInsideGameView);
	moveContentTransform = json.value("moveContentTransform", moveContentTransform);
	clipChildrenDraw = json.value("clipChildrenDraw", clipChildrenDraw);
	blockChildrenInputOutsideView = json.value("blockChildrenInputOutsideView", blockChildrenInputOutsideView);
	drawDebugFrame = json.value("drawDebugFrame", drawDebugFrame);
	LoadVec4(json, "debugFrameColor", debugFrameColor);
	Sanitize();
	ClearRuntime();
}

void ECS::cmp_ScrollView2D::ExposeToEditor()
{
	ImGui::Checkbox("有効", &enabled);
	ImGui::DragFloat2("表示範囲サイズ", &viewSize.x, 1.0f, 1.0f, 100000.0f);

	ImGui::SeparatorText("中身Entity");
	ImGui::Checkbox("Content Entityを使う", &hasContentEntity);
	int idx = contentEntity.IsValid() ? static_cast<int>(contentEntity.index) : -1;
	int gen = contentEntity.IsValid() ? static_cast<int>(contentEntity.generation) : 0;
	ImGui::SetNextItemWidth(120.0f);
	if (ImGui::InputInt("Content インデックス###Content Index", &idx))
	{
		if (idx < 0)
		{
			contentEntity = {};
			hasContentEntity = false;
		}
		else
		{
			contentEntity.index = static_cast<uint32_t>(idx);
			hasContentEntity = true;
		}
	}
	ImGui::SameLine();
	ImGui::SetNextItemWidth(120.0f);
	if (ImGui::InputInt("生成###Generation", &gen))
	{
		contentEntity.generation = static_cast<uint32_t>(std::max(0, gen));
		hasContentEntity = contentEntity.IsValid();
	}
	ImGui::DragFloat2("Content基準Offset", &contentOriginOffset.x, 1.0f, -100000.0f, 100000.0f);
	ImGui::DragFloat2("Content全体サイズ", &contentSize.x, 1.0f, 1.0f, 100000.0f);
	ImGui::Checkbox("Content Transformを動かす", &moveContentTransform);
	ImGui::TextWrapped("使い方: ScrollView Entityを表示枠、Content Entityをその子にして、さらにボタン/文字/画像をContent Entityの子にしてください。");

	ImGui::SeparatorText("スクロール");
	ImGui::Checkbox("縦スクロール", &vertical);
	ImGui::SameLine();
	ImGui::Checkbox("横スクロール", &horizontal);
	ImGui::DragFloat("横スクロール###Scroll X", &scrollX, 1.0f, -100000.0f, 100000.0f);
	ImGui::DragFloat("縦スクロール###Scroll Y", &scrollY, 1.0f, -100000.0f, 100000.0f);
	ImGui::DragFloat("ホイール速度", &wheelSpeed, 1.0f, 0.0f, 10000.0f);
	ImGui::DragFloat("タッチパッド補正", &touchpadSpeed, 0.05f, 0.0f, 100.0f);
	ImGui::Checkbox("Wheel反転", &invertWheel);
	ImGui::Checkbox("範囲内にClamp", &clampScroll);
	ImGui::Checkbox("GameView内のマウスだけ反応", &requireMouseInsideGameView);

	ImGui::SeparatorText("描画/入力制限");
	ImGui::Checkbox("子Entity描画を表示範囲で切る", &clipChildrenDraw);
	ImGui::Checkbox("表示範囲外では子Entity入力を無効", &blockChildrenInputOutsideView);
	ImGui::Checkbox("Debug枠を表示", &drawDebugFrame);
	ImGui::ColorEdit4("Debug枠Color", &debugFrameColor.x);

	Sanitize();

	ImGui::SeparatorText("実行時");
	ImGui::Text("最大スクロール量: X %.1f / Y %.1f", runtimeMaxScrollX, runtimeMaxScrollY);
	ImGui::Text("適用スクロール量: X %.1f / Y %.1f", runtimeAppliedScrollX, runtimeAppliedScrollY);
	ImGui::Text("ホバー:%s スクロール中:%s", runtimeHover ? "true" : "false", runtimeScrolled ? "true" : "false");
	ImGui::TextWrapped("%s", runtimeStatus.c_str());
}

namespace HRGen_cmp_ScrollView2D
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_ScrollView2D);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 617;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Other;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_ScrollView2D>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e))
		{
			w.Emplace<ECS::TransformComponent>(e);
		}
		if (!w.Has<ECS::cmp_ScrollView2D>(e))
		{
			w.Emplace<ECS::cmp_ScrollView2D>(e);
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<ECS::cmp_ScrollView2D>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_ScrollView2D>(e))
		{
			c->ExposeToEditor();
		}
	}

	static bool SaveMain(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_ScrollView2D>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_ScrollView2D>(e);
		if (!c) c = w.Emplace<ECS::cmp_ScrollView2D>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_ScrollView2D(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_ScrollView2D,
		HRGen_cmp_ScrollView2D::kCategory,
		HRGen_cmp_ScrollView2D::kOrder,
		&HRGen_cmp_ScrollView2D::Has,
		&HRGen_cmp_ScrollView2D::Add,
		&HRGen_cmp_ScrollView2D::Remove,
		&HRGen_cmp_ScrollView2D::Draw);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_ScrollView2D::kTypeKey,
		HRGen_cmp_ScrollView2D::kOrder,
		ownerId,
		&HRGen_cmp_ScrollView2D::Has,
		&HRGen_cmp_ScrollView2D::Add,
		&HRGen_cmp_ScrollView2D::SaveMain,
		&HRGen_cmp_ScrollView2D::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_ScrollView2D::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_ScrollView2D::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
