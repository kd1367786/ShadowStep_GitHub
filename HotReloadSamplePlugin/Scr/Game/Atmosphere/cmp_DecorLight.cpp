#include "Pch.h"
#include "Scr/Game/Atmosphere/cmp_DecorLight.h"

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
}

void ECS::cmp_DecorLight::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["preset"] = preset;
	json["localOffset"] = Json::array({ localOffset.x, localOffset.y, localOffset.z });
	json["color"] = Json::array({ color.x, color.y, color.z });
	json["intensity"] = intensity;
	json["range"] = range;
	json["flickerDepth"] = flickerDepth;
	json["flickerSpeed"] = flickerSpeed;
	json["pulseDepth"] = pulseDepth;
	json["pulseHz"] = pulseHz;
	json["wanderRadius"] = wanderRadius;
	json["wanderSpeed"] = wanderSpeed;
	json["animateModel"] = animateModel;
	json["modelBobHeight"] = modelBobHeight;
	json["modelBobHz"] = modelBobHz;
	json["modelSpinSpeed"] = modelSpinSpeed;
	json["modelPulseScale"] = modelPulseScale;
	json["maxCameraDistance"] = maxCameraDistance;
	json["priority"] = priority;
}

void ECS::cmp_DecorLight::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	preset = json.value("preset", preset);
	LoadVec3(json, "localOffset", localOffset);
	LoadVec3(json, "color", color);
	intensity = json.value("intensity", intensity);
	range = json.value("range", range);
	flickerDepth = json.value("flickerDepth", flickerDepth);
	flickerSpeed = json.value("flickerSpeed", flickerSpeed);
	pulseDepth = json.value("pulseDepth", pulseDepth);
	pulseHz = json.value("pulseHz", pulseHz);
	wanderRadius = json.value("wanderRadius", wanderRadius);
	wanderSpeed = json.value("wanderSpeed", wanderSpeed);
	animateModel = json.value("animateModel", animateModel);
	// 旧データにはモデルの動きの項目が無い。その時は光の動き（漂い・脈打ち）から推定する。
	if (json.contains("modelBobHeight") || json.contains("modelSpinSpeed") || json.contains("modelPulseScale"))
	{
		modelBobHeight = json.value("modelBobHeight", modelBobHeight);
		modelBobHz = json.value("modelBobHz", modelBobHz);
		modelSpinSpeed = json.value("modelSpinSpeed", modelSpinSpeed);
		modelPulseScale = json.value("modelPulseScale", modelPulseScale);
	}
	else
	{
		ApplyLegacyModelMotionDefaults();
	}
	maxCameraDistance = json.value("maxCameraDistance", maxCameraDistance);
	priority = json.value("priority", priority);
	Sanitize();
	runtimeStatus = enabled ? "待機中" : "無効";
}

void ECS::cmp_DecorLight::ExposeToEditor()
{
	ImGui::Checkbox("有効###DecorLight Enabled", &enabled);

	static const char* kPresets[] = {
		"ランタン (暖色・穏やか)",
		"たいまつ (炎・ちらつき)",
		"結晶 (青白・脈打つ)",
		"鬼火 (漂う淡い光)",
		"カスタム",
	};
	int nextPreset = std::clamp(preset, 0, static_cast<int>(Preset::Count) - 1);
	if (ImGui::Combo("プリセット###DecorLight Preset", &nextPreset, kPresets, IM_ARRAYSIZE(kPresets)) && nextPreset != preset)
	{
		preset = nextPreset;
		PresetValues(static_cast<Preset>(preset), *this);
	}

	ImGui::DragFloat3("ローカルオフセット###DecorLight Offset", &localOffset.x, 0.05f);
	bool edited = false;
	edited |= ImGui::ColorEdit3("光の色###DecorLight Color", &color.x);
	edited |= ImGui::DragFloat("光量###DecorLight Intensity", &intensity, 0.05f, 0.0f, 1000.0f, "%.2f");
	edited |= ImGui::DragFloat("範囲###DecorLight Range", &range, 0.05f, 0.05f, 200.0f, "%.2f m");

	ImGui::SeparatorText("揺らぎ");
	edited |= ImGui::SliderFloat("ちらつきの深さ###DecorLight Flicker Depth", &flickerDepth, 0.0f, 1.0f, "%.2f");
	edited |= ImGui::SliderFloat("ちらつきの速さ###DecorLight Flicker Speed", &flickerSpeed, 0.0f, 30.0f, "%.1f");
	edited |= ImGui::SliderFloat("脈打ちの深さ###DecorLight Pulse Depth", &pulseDepth, 0.0f, 1.0f, "%.2f");
	edited |= ImGui::SliderFloat("脈打ちの周期###DecorLight Pulse Hz", &pulseHz, 0.0f, 4.0f, "%.2f Hz");
	edited |= ImGui::SliderFloat("漂う半径###DecorLight Wander Radius", &wanderRadius, 0.0f, 2.0f, "%.2f m");
	edited |= ImGui::SliderFloat("漂う速さ###DecorLight Wander Speed", &wanderSpeed, 0.0f, 5.0f, "%.2f");
	if (edited) preset = static_cast<int>(Preset::Custom);

	ImGui::SeparatorText("負荷");
	ImGui::DragFloat("表示する最大カメラ距離###DecorLight Max Distance", &maxCameraDistance, 0.5f, 0.0f, 100000.0f, "%.1f m");
	ImGui::DragInt("優先度###DecorLight Priority", &priority, 1.0f, -10000, 10000);

	Sanitize();
	ImGui::SeparatorText("実行時");
	ImGui::Text("現在の光量: %.2f", runtimeIntensity);
	ImGui::TextWrapped("%s", runtimeStatus.c_str());
	ImGui::TextDisabled(
		"影を落とさない見た目専用の光です。ゲームの日向／影判定には影響しません。\n"
		"発光モデル（例: GoalFx/Fx_Orb_Gold.gltf）を同じEntityの cmp_ModelRenderer に入れると灯りらしく見えます。");
}

namespace HRGen_cmp_DecorLight
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_DecorLight);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 446;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Light;

	static bool Has(ECS::World& w, ECS::Entity e) { return w.Has<ECS::cmp_DecorLight>(e); }
	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e)) w.Emplace<ECS::TransformComponent>(e);
		if (!w.Has<ECS::cmp_DecorLight>(e)) w.Emplace<ECS::cmp_DecorLight>(e);
	}
	static void Remove(ECS::World& w, ECS::Entity e) { w.Remove<ECS::cmp_DecorLight>(e); }
	static void Draw(ECS::World& w, ECS::Entity e) { if (auto* c = w.Get<ECS::cmp_DecorLight>(e)) c->ExposeToEditor(); }
	static bool Save(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_DecorLight>(e); if (!c) return false; c->SaveData(out); return true;
	}
	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_DecorLight>(e); if (!c) c = w.Emplace<ECS::cmp_DecorLight>(e); if (c) c->LoadData(in);
	}
}

void Register_cmp_DecorLight(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host, cmp_DecorLight, HRGen_cmp_DecorLight::kCategory, HRGen_cmp_DecorLight::kOrder,
		&HRGen_cmp_DecorLight::Has, &HRGen_cmp_DecorLight::Add, &HRGen_cmp_DecorLight::Remove, &HRGen_cmp_DecorLight::Draw);

	ECS::ECSComponentFactory::Instance().RegisterRawOwned(
		HRGen_cmp_DecorLight::kTypeKey, HRGen_cmp_DecorLight::kOrder, ownerId,
		&HRGen_cmp_DecorLight::Has, &HRGen_cmp_DecorLight::Add, &HRGen_cmp_DecorLight::Save, &HRGen_cmp_DecorLight::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_DecorLight::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_DecorLight::kTypeKey);
		host.Log(message.c_str());
	}
	(void)scene;
}
