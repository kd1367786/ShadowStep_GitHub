#include "Pch.h"
#include "Scr/Game/Atmosphere/cmp_PlayerLightRig.h"

#include "Framework/ECS/Components/Move/TransformComponent.h"

namespace
{
	void LoadVec3(const Json& json, const char* key, DirectX::XMFLOAT3& out)
	{
		if (!json.contains(key) || !json[key].is_array() || json[key].size() < 3) return;
		out.x = json[key][0].get<float>();
		out.y = json[key][1].get<float>();
		out.z = json[key][2].get<float>();
	}

	Json Vec3Json(const DirectX::XMFLOAT3& v)
	{
		return Json::array({ v.x, v.y, v.z });
	}
}

void ECS::cmp_PlayerLightRig::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["centerOffset"] = Vec3Json(centerOffset);
	json["keyEnabled"] = keyEnabled;
	json["keyColor"] = Vec3Json(keyColor);
	json["keyIntensity"] = keyIntensity;
	json["keyRange"] = keyRange;
	json["keyDistance"] = keyDistance;
	json["keyHeight"] = keyHeight;
	json["keySideAngleDegrees"] = keySideAngleDegrees;
	json["rimEnabled"] = rimEnabled;
	json["rimColor"] = Vec3Json(rimColor);
	json["rimIntensity"] = rimIntensity;
	json["rimRange"] = rimRange;
	json["rimDistance"] = rimDistance;
	json["rimHeight"] = rimHeight;
	json["priority"] = priority;
}

void ECS::cmp_PlayerLightRig::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	LoadVec3(json, "centerOffset", centerOffset);
	keyEnabled = json.value("keyEnabled", keyEnabled);
	LoadVec3(json, "keyColor", keyColor);
	keyIntensity = json.value("keyIntensity", keyIntensity);
	keyRange = json.value("keyRange", keyRange);
	keyDistance = json.value("keyDistance", keyDistance);
	keyHeight = json.value("keyHeight", keyHeight);
	keySideAngleDegrees = json.value("keySideAngleDegrees", keySideAngleDegrees);
	rimEnabled = json.value("rimEnabled", rimEnabled);
	LoadVec3(json, "rimColor", rimColor);
	rimIntensity = json.value("rimIntensity", rimIntensity);
	rimRange = json.value("rimRange", rimRange);
	rimDistance = json.value("rimDistance", rimDistance);
	rimHeight = json.value("rimHeight", rimHeight);
	priority = json.value("priority", priority);
	Sanitize();
}

void ECS::cmp_PlayerLightRig::ExposeToEditor()
{
	ImGui::Checkbox("ライトアップ有効###PlayerLightRig Enabled", &enabled);
	ImGui::DragFloat3("体の中心オフセット###PlayerLightRig Center", &centerOffset.x, 0.02f);

	ImGui::SeparatorText("キーライト（正面斜め上）");
	ImGui::Checkbox("有効###PlayerLightRig Key Enabled", &keyEnabled);
	ImGui::ColorEdit3("色###PlayerLightRig Key Color", &keyColor.x);
	ImGui::DragFloat("光量###PlayerLightRig Key Intensity", &keyIntensity, 0.02f, 0.0f, 100.0f, "%.2f");
	ImGui::DragFloat("範囲###PlayerLightRig Key Range", &keyRange, 0.02f, 0.05f, 20.0f, "%.2f m");
	ImGui::DragFloat("体からの距離###PlayerLightRig Key Distance", &keyDistance, 0.02f, 0.0f, 10.0f, "%.2f m");
	ImGui::DragFloat("高さ###PlayerLightRig Key Height", &keyHeight, 0.02f, -10.0f, 10.0f, "%.2f m");
	ImGui::DragFloat("横への角度###PlayerLightRig Key Side", &keySideAngleDegrees, 0.5f, -180.0f, 180.0f, "%.1f deg");

	ImGui::SeparatorText("リムライト（輪郭）");
	ImGui::Checkbox("有効###PlayerLightRig Rim Enabled", &rimEnabled);
	ImGui::ColorEdit3("色###PlayerLightRig Rim Color", &rimColor.x);
	ImGui::DragFloat("光量###PlayerLightRig Rim Intensity", &rimIntensity, 0.02f, 0.0f, 100.0f, "%.2f");
	ImGui::DragFloat("範囲###PlayerLightRig Rim Range", &rimRange, 0.02f, 0.05f, 20.0f, "%.2f m");
	ImGui::DragFloat("体からの距離###PlayerLightRig Rim Distance", &rimDistance, 0.02f, 0.0f, 10.0f, "%.2f m");
	ImGui::DragFloat("高さ###PlayerLightRig Rim Height", &rimHeight, 0.02f, -10.0f, 10.0f, "%.2f m");

	ImGui::DragInt("優先度###PlayerLightRig Priority", &priority, 1.0f, -10000, 10000);
	Sanitize();
	ImGui::TextDisabled(
		"範囲を広げすぎると足元の床まで明るくなり、日陰に立っているのが分かりにくくなります。\n"
		"影は落とさないので日向／影の判定には影響しません。");
}

namespace HRGen_cmp_PlayerLightRig
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_PlayerLightRig);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 447;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Light;

	static bool Has(ECS::World& w, ECS::Entity e) { return w.Has<ECS::cmp_PlayerLightRig>(e); }
	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e)) w.Emplace<ECS::TransformComponent>(e);
		if (!w.Has<ECS::cmp_PlayerLightRig>(e)) w.Emplace<ECS::cmp_PlayerLightRig>(e);
	}
	static void Remove(ECS::World& w, ECS::Entity e) { w.Remove<ECS::cmp_PlayerLightRig>(e); }
	static void Draw(ECS::World& w, ECS::Entity e) { if (auto* c = w.Get<ECS::cmp_PlayerLightRig>(e)) c->ExposeToEditor(); }
	static bool Save(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_PlayerLightRig>(e); if (!c) return false; c->SaveData(out); return true;
	}
	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_PlayerLightRig>(e); if (!c) c = w.Emplace<ECS::cmp_PlayerLightRig>(e); if (c) c->LoadData(in);
	}
}

void Register_cmp_PlayerLightRig(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host, cmp_PlayerLightRig, HRGen_cmp_PlayerLightRig::kCategory, HRGen_cmp_PlayerLightRig::kOrder,
		&HRGen_cmp_PlayerLightRig::Has, &HRGen_cmp_PlayerLightRig::Add, &HRGen_cmp_PlayerLightRig::Remove, &HRGen_cmp_PlayerLightRig::Draw);

	ECS::ECSComponentFactory::Instance().RegisterRawOwned(
		HRGen_cmp_PlayerLightRig::kTypeKey, HRGen_cmp_PlayerLightRig::kOrder, ownerId,
		&HRGen_cmp_PlayerLightRig::Has, &HRGen_cmp_PlayerLightRig::Add, &HRGen_cmp_PlayerLightRig::Save, &HRGen_cmp_PlayerLightRig::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_PlayerLightRig::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_PlayerLightRig::kTypeKey);
		host.Log(message.c_str());
	}
	(void)scene;
}
