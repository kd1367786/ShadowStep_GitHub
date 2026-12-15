#include "Pch.h"
#include "Scr/Common/Render/Light/cmp_Light.h"

#include "Framework/ECS/Components/Move/TransformComponent.h"

// ---- ヘッダーから移動したInspector補助処理 ----

void ECS::LightConeSettings::ExposeConeEditor(const char* directionLabel)
{
	ImGui::Checkbox("Transform回転を使う", &followTransformRotation);
	ImGui::DragFloat3(directionLabel, &direction.x, 0.01f, -1.0f, 1.0f, "%.3f");
	ImGui::DragFloat("内側円すい角度###Inner Cone Angle", &spotInnerAngleDegrees, 0.25f, 1.0f, 88.0f, "%.1f deg");
	ImGui::DragFloat("外側円すい角度###Outer Cone Angle", &spotOuterAngleDegrees, 0.25f, 2.0f, 89.0f, "%.1f deg");
	ImGui::DragFloat("円すい端減衰###Cone Edge Falloff", &spotFalloff, 0.05f, 0.15f, 8.0f, "%.2f");
	ImGui::TextDisabled("Inner～Outer間を滑らかに減衰します。Directionは光源から照射先へ向く方向です。");
}



// ---- エディタ表示・保存/読込 ----

void ECS::cmp_Light::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["type"] = type;
	json["followTransform"] = followTransform;
	json["manualPosition"] = Json::array({ manualPosition.x, manualPosition.y, manualPosition.z });
	json["localOffset"] = Json::array({ localOffset.x, localOffset.y, localOffset.z });
	json["color"] = Json::array({ color.x, color.y, color.z });
	json["intensity"] = intensity;
	json["range"] = range;
	json["priority"] = priority;
	json["castVisualShadow"] = castVisualShadow;
	json["visualShadowStrength"] = visualShadowStrength;
	json["visualShadowBias"] = visualShadowBias;
	json["visualShadowNormalBias"] = visualShadowNormalBias;
	json["visualShadowSoftness"] = visualShadowSoftness;
	SaveConeData(json);
	json["replaceEnvironmentDirectional"] = replaceEnvironmentDirectional;
}

void ECS::cmp_Light::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	type = json.value("type", type);
	followTransform = json.value("followTransform", followTransform);
	LoadVec3(json, "manualPosition", manualPosition);
	LoadVec3(json, "localOffset", localOffset);
	LoadVec3(json, "color", color);
	intensity = json.value("intensity", intensity);
	range = json.value("range", range);
	priority = json.value("priority", priority);
	castVisualShadow = json.value("castVisualShadow", castVisualShadow);
	visualShadowStrength = json.value("visualShadowStrength", visualShadowStrength);
	visualShadowBias = json.value("visualShadowBias", visualShadowBias);
	visualShadowNormalBias = json.value("visualShadowNormalBias", visualShadowNormalBias);
	visualShadowSoftness = json.value("visualShadowSoftness", visualShadowSoftness);
	LoadConeData(json);
	replaceEnvironmentDirectional = json.value("replaceEnvironmentDirectional", replaceEnvironmentDirectional);
	Sanitize();
	runtimeSlot = -1;
	runtimeStatus = enabled ? "Light待機中" : "Light無効";
}

void ECS::cmp_Light::ExposeToEditor()
{
	ImGui::Checkbox("ライト有効###Light Enabled", &enabled);
	static const char* kTypes[] = {
		"Point Light / 全方向",
		"Directional Light / 平行光",
		"Spot Light / 懐中電灯"
	};
	type = std::clamp(type, 0, 2);
	ImGui::Combo("ライト種類###Light Type", &type, kTypes, IM_ARRAYSIZE(kTypes));

	ImGui::Checkbox("Transform位置を使う", &followTransform);
	if (!followTransform) ImGui::DragFloat3("手動位置###Manual Position", &manualPosition.x, 0.1f);
	ImGui::DragFloat3("ローカルオフセット###Local Offset", &localOffset.x, 0.05f);
	ImGui::ColorEdit3("ライト色###Light Color", &color.x);
	ImGui::DragFloat("光量###Intensity", &intensity, 0.1f, 0.0f, 100000.0f, "%.3f");
	ImGui::DragInt("優先度###Priority", &priority, 1.0f, -10000, 10000);

	const bool localLight = type != static_cast<int>(LightType::Directional);
	if (localLight)
	{
		ImGui::DragFloat("範囲###Range", &range, 0.1f, 0.01f, 100000.0f, "%.2f");
		if (type == static_cast<int>(LightType::Spot))
		{
			ImGui::SeparatorText("スポットライトの円すい");
			ExposeConeEditor();
		}
		ImGui::Checkbox("遮蔽物の描画影を出す", &castVisualShadow);
		if (castVisualShadow)
		{
			ImGui::DragFloat("影の強さ###Shadow Strength", &visualShadowStrength, 0.01f, 0.0f, 1.0f, "%.2f");
			ImGui::DragFloat("ワールド影バイアス###World Shadow Bias", &visualShadowBias, 0.001f, 0.0005f, 0.25f, "%.4f");
			ImGui::DragFloat("法線影バイアス###Normal Shadow Bias", &visualShadowNormalBias, 0.001f, 0.0f, 0.25f, "%.4f");
			ImGui::DragFloat("影の柔らかさ###Shadow Softness", &visualShadowSoftness, 0.05f, 0.35f, 4.0f, "%.2f");
		}
		ImGui::TextDisabled("描画影は高解像度6方向シャドウです。Biasはワールド単位なので距離による影のずれを抑えます。");
	}
	else
	{
		ImGui::SeparatorText("方向ライト");
		ImGui::Checkbox("Transform回転を使う", &followTransformRotation);
		ImGui::DragFloat3("方向 (ライト -> シーン)###Direction (Light -> Scene)", &direction.x, 0.01f, -1.0f, 1.0f, "%.3f");
		ImGui::Checkbox("環境の主平行光を置き換える", &replaceEnvironmentDirectional);
		ImGui::TextDisabled("主平行光に選ばれたDirectionalだけが既存の4枚カスケード影を動かします。");

		ImGui::Checkbox("遮蔽物の描画影を出す", &castVisualShadow);
		if (castVisualShadow)
		{
			ImGui::DragFloat("影の強さ###Shadow Strength", &visualShadowStrength, 0.01f, 0.0f, 1.0f, "%.2f");
			ImGui::DragFloat("ワールド影バイアス###World Shadow Bias", &visualShadowBias, 0.001f, 0.0005f, 0.25f, "%.4f");
			ImGui::DragFloat("法線影バイアス###Normal Shadow Bias", &visualShadowNormalBias, 0.001f, 0.0f, 0.25f, "%.4f");
			ImGui::DragFloat("影の柔らかさ###Shadow Softness", &visualShadowSoftness, 0.05f, 0.35f, 4.0f, "%.2f");
		}
		ImGui::TextDisabled(
			"主平行光以外のDirectionalも影を落とせます。追加分はカスケードなしの1枚影で、"
			"同時に使えるのは2本まで。3本目以降は自動的に影なしへ落ちます。");
	}

	if (ImGui::Button("Warm 点プリセット###Warm Point Preset"))
	{
		type = static_cast<int>(LightType::Point);
		color = { 1.0f, 0.72f, 0.38f };
		intensity = 10.0f;
		range = 9.0f;
		castVisualShadow = true;
	}
	ImGui::SameLine();
	if (ImGui::Button("Flashlight プリセット###Flashlight Preset"))
	{
		type = static_cast<int>(LightType::Spot);
		color = { 1.0f, 0.92f, 0.72f };
		intensity = 15.0f;
		range = 14.0f;
		spotInnerAngleDegrees = 18.0f;
		spotOuterAngleDegrees = 30.0f;
		spotFalloff = 1.45f;
		castVisualShadow = true;
		visualShadowBias = 0.012f;
		visualShadowNormalBias = 0.018f;
	}

	Sanitize();
	ImGui::SeparatorText("実行時");
	ImGui::Text("シェーダースロット: %d", runtimeSlot);
	ImGui::Text("位置: %.2f, %.2f, %.2f", runtimePosition.x, runtimePosition.y, runtimePosition.z);
	if (type != static_cast<int>(LightType::Point))
	{
		ImGui::Text("方向: %.3f, %.3f, %.3f", runtimeDirection.x, runtimeDirection.y, runtimeDirection.z);
	}
	ImGui::TextWrapped("%s", runtimeStatus.c_str());
	ImGui::TextDisabled("環境の平行光を除いて追加31灯まで。描画影はPriority順で最大4灯です。");
}

namespace HRGen_cmp_Light
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_Light);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 445;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Light;

	static bool Has(ECS::World& w, ECS::Entity e) { return w.Has<ECS::cmp_Light>(e); }
	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e)) w.Emplace<ECS::TransformComponent>(e);
		if (!w.Has<ECS::cmp_Light>(e)) w.Emplace<ECS::cmp_Light>(e);
	}
	static void Remove(ECS::World& w, ECS::Entity e) { w.Remove<ECS::cmp_Light>(e); }
	static void Draw(ECS::World& w, ECS::Entity e) { if (auto* c = w.Get<ECS::cmp_Light>(e)) c->ExposeToEditor(); }
	static bool Save(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_Light>(e); if (!c) return false; c->SaveData(out); return true;
	}
	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_Light>(e); if (!c) c = w.Emplace<ECS::cmp_Light>(e); if (c) c->LoadData(in);
	}
}

void Register_cmp_Light(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host, cmp_Light, HRGen_cmp_Light::kCategory, HRGen_cmp_Light::kOrder,
		&HRGen_cmp_Light::Has, &HRGen_cmp_Light::Add, &HRGen_cmp_Light::Remove, &HRGen_cmp_Light::Draw);

	ECS::ECSComponentFactory::Instance().RegisterRawOwned(
		HRGen_cmp_Light::kTypeKey, HRGen_cmp_Light::kOrder, ownerId,
		&HRGen_cmp_Light::Has, &HRGen_cmp_Light::Add, &HRGen_cmp_Light::Save, &HRGen_cmp_Light::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_Light::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_Light::kTypeKey);
		host.Log(message.c_str());
	}
	(void)scene;
}
