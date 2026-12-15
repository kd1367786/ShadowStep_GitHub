#include "Pch.h"
#include "Scr/Common/Ui/cmp_HoverScale2D.h"

#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"


// ---- エディタ表示・保存/読込 ----

void ECS::cmp_HoverScale2D::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["captureCurrentScaleOnStart"] = captureCurrentScaleOnStart;
	json["captureExternalScaleEdits"] = captureExternalScaleEdits;
	json["normalScale"] = Json::array({ normalScale.x, normalScale.y, normalScale.z });
	json["hoverScale"] = Json::array({ hoverScale.x, hoverScale.y, hoverScale.z });
	json["speed"] = speed;
	json["collisionCueName"] = collisionCueName;
}

void ECS::cmp_HoverScale2D::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	captureCurrentScaleOnStart = json.value("captureCurrentScaleOnStart", captureCurrentScaleOnStart);
	captureExternalScaleEdits = json.value("captureExternalScaleEdits", captureExternalScaleEdits);
	LoadVec3(json, "normalScale", normalScale);
	LoadVec3(json, "hoverScale", hoverScale);
	speed = json.value("speed", speed);
	collisionCueName = json.value("collisionCueName", collisionCueName);
	speed = std::clamp(speed, 0.0f, 120.0f);
	initialized = false;
	hasLastAppliedScale = false;
}

void ECS::cmp_HoverScale2D::ExposeToEditor()
{
	ImGui::Checkbox("有効", &enabled);
	ImGui::Checkbox("開始時のScaleを通常Scaleにする", &captureCurrentScaleOnStart);
	ImGui::Checkbox("Transform手動Scaleを通常Scaleへ反映", &captureExternalScaleEdits);
	ImGui::DragFloat3("通常Scale", &normalScale.x, 0.01f, 0.001f, 100.0f);
	ImGui::DragFloat3("ホバー 拡大率###Hover Scale", &hoverScale.x, 0.01f, 0.001f, 100.0f);
	ImGui::DragFloat("補間速度", &speed, 0.1f, 0.0f, 120.0f);
	ImGui::InputText("Collision2D Cue名", &collisionCueName);
	if (ImGui::SmallButton("1.0 -> 1.1"))
	{
		normalScale = { 1.0f, 1.0f, 1.0f };
		hoverScale = { 1.1f, 1.1f, 1.0f };
	}
	ImGui::SameLine();
	if (ImGui::SmallButton("1.0 -> 1.2"))
	{
		normalScale = { 1.0f, 1.0f, 1.0f };
		hoverScale = { 1.2f, 1.2f, 1.0f };
	}
	ImGui::TextWrapped("同じEntityのcmp_CollisionNode2Dの指定Collision2D CueがHover中ならHover Scaleへ、外れたら通常Scaleへ戻します。Cue名が空なら先頭Cueを使います。TransformのScaleを変更した場合は、その値を新しい通常Scaleとして取り込みます。");
}

namespace HRGen_cmp_HoverScale2D
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_HoverScale2D);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 610;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Other;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_HoverScale2D>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e))
		{
			w.Emplace<ECS::TransformComponent>(e);
		}
		if (!w.Has<ECS::cmp_HoverScale2D>(e))
		{
			w.Emplace<ECS::cmp_HoverScale2D>(e);
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<ECS::cmp_HoverScale2D>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_HoverScale2D>(e))
		{
			c->ExposeToEditor();
		}
	}

	static bool SaveMain(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_HoverScale2D>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_HoverScale2D>(e);
		if (!c) c = w.Emplace<ECS::cmp_HoverScale2D>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_HoverScale2D(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_HoverScale2D,
		HRGen_cmp_HoverScale2D::kCategory,
		HRGen_cmp_HoverScale2D::kOrder,
		&HRGen_cmp_HoverScale2D::Has,
		&HRGen_cmp_HoverScale2D::Add,
		&HRGen_cmp_HoverScale2D::Remove,
		&HRGen_cmp_HoverScale2D::Draw);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_HoverScale2D::kTypeKey,
		HRGen_cmp_HoverScale2D::kOrder,
		ownerId,
		&HRGen_cmp_HoverScale2D::Has,
		&HRGen_cmp_HoverScale2D::Add,
		&HRGen_cmp_HoverScale2D::SaveMain,
		&HRGen_cmp_HoverScale2D::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_HoverScale2D::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_HoverScale2D::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
