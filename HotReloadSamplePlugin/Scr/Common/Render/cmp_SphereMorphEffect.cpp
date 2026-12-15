#include "Pch.h"
#include "Scr/Common/Render/cmp_SphereMorphEffect.h"

#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Render/cmp_DeformableModelRenderer.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"


// ---- エディタ表示・保存/読込 ----

void ECS::cmp_SphereMorphEffect::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["playOnStart"] = playOnStart;
	json["autoReturnFromSphere"] = autoReturnFromSphere;
	json["useUnscaledTime"] = useUnscaledTime;
	json["morphToSphereSeconds"] = morphToSphereSeconds;
	json["sphereHoldSeconds"] = sphereHoldSeconds;
	json["morphFromSphereSeconds"] = morphFromSphereSeconds;
	json["easeMode"] = easeMode;
	json["autoFitFromModelBounds"] = autoFitFromModelBounds;
	json["sphereRadiusMultiplier"] = sphereRadiusMultiplier;
	json["sphereRadiusOverride"] = sphereRadiusOverride;
	json["worldCenterOffset"] = Json::array({ worldCenterOffset.x, worldCenterOffset.y, worldCenterOffset.z });
	json["writeVelocity"] = writeVelocity;
	json["castShadow"] = castShadow;
	json["registerDxr"] = registerDxr;
}

void ECS::cmp_SphereMorphEffect::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	playOnStart = json.value("playOnStart", playOnStart);
	autoReturnFromSphere = json.value("autoReturnFromSphere", autoReturnFromSphere);
	useUnscaledTime = json.value("useUnscaledTime", useUnscaledTime);
	morphToSphereSeconds = json.value("morphToSphereSeconds", morphToSphereSeconds);
	sphereHoldSeconds = json.value("sphereHoldSeconds", sphereHoldSeconds);
	morphFromSphereSeconds = json.value("morphFromSphereSeconds", morphFromSphereSeconds);
	easeMode = json.value("easeMode", easeMode);
	autoFitFromModelBounds = json.value("autoFitFromModelBounds", autoFitFromModelBounds);
	sphereRadiusMultiplier = json.value("sphereRadiusMultiplier", sphereRadiusMultiplier);
	sphereRadiusOverride = json.value("sphereRadiusOverride", sphereRadiusOverride);
	if (json.contains("worldCenterOffset") && json["worldCenterOffset"].is_array() && json["worldCenterOffset"].size() >= 3)
	{
		worldCenterOffset = {
			json["worldCenterOffset"][0].get<float>(),
			json["worldCenterOffset"][1].get<float>(),
			json["worldCenterOffset"][2].get<float>()
		};
	}
	writeVelocity = json.value("writeVelocity", writeVelocity);
	castShadow = json.value("castShadow", castShadow);
	registerDxr = json.value("registerDxr", registerDxr);
	state = State::Idle;
	morphAmount = 0.0f;
	transitionStartAmount = 0.0f;
	stateTime = 0.0f;
	runtimeInitialized = false;
	startedThisFrame = false;
	peakReachedThisFrame = false;
	finishedThisFrame = false;
	cancelledThisFrame = false;
	waitingForExternalContinue = false;
	sphereFitLocked = false;
	runtimeStatus = "Idle";
	Sanitize();
}

void ECS::cmp_SphereMorphEffect::ExposeToEditor()
{
	Sanitize();
	ImGui::Checkbox("有効###Enabled", &enabled);
	ImGui::SameLine();
	if (ImGui::Button("Fullを再生###Play Full")) PlayFull();
	ImGui::SameLine();
	if (ImGui::Button("キャンセル###Cancel")) Cancel(true);
	ImGui::Checkbox("ON Startを再生###Play On Start", &playOnStart);
	ImGui::Checkbox("自動 Return から球###Auto Return From Sphere", &autoReturnFromSphere);
	ImGui::Checkbox("時間の拡縮を受けない実時間を使用###Use Unscaled Time", &useUnscaledTime);

	ImGui::SeparatorText("タイミング");
	ImGui::DragFloat("へ球###To Sphere", &morphToSphereSeconds, 0.005f, 0.001f, 30.0f, "%.3f sec");
	ImGui::DragFloat("球の保持###Sphere Hold", &sphereHoldSeconds, 0.005f, 0.0f, 30.0f, "%.3f sec");
	ImGui::DragFloat("から球###From Sphere", &morphFromSphereSeconds, 0.005f, 0.001f, 30.0f, "%.3f sec");
	const char* easeItems[] = { "線形", "滑らかな補間", "正弦補間" };
	ImGui::Combo("イージング###Ease", &easeMode, easeItems, IM_ARRAYSIZE(easeItems));

	ImGui::SeparatorText("球への合わせ込み");
	ImGui::Checkbox("自動合わせるモデル Bounds###Auto Fit Model Bounds", &autoFitFromModelBounds);
	if (autoFitFromModelBounds)
		ImGui::DragFloat("半径 Multiplier###Radius Multiplier", &sphereRadiusMultiplier, 0.01f, 0.01f, 8.0f, "x%.2f");
	else
		ImGui::DragFloat("半径上書き###Radius Override", &sphereRadiusOverride, 0.01f, 0.01f, 1000.0f, "%.3f");
	ImGui::DragFloat3("ワールド中央オフセット###World Center Offset", &worldCenterOffset.x, 0.01f);

	ImGui::SeparatorText("描画の安全設定");
	ImGui::Checkbox("速度情報を書き込む###Write Velocity", &writeVelocity);
	ImGui::SameLine();
	ImGui::Checkbox("影を落とす###Cast Shadow", &castShadow);
	ImGui::SameLine();
	ImGui::Checkbox("DXRに登録###Register DXR", &registerDxr);
	ImGui::TextWrapped("球体化は描画頂点だけを変形します。Collider、Player、モデル差し替え処理には依存しません。");
	ImGui::Text("状態: %d / 適用量: %.3f", static_cast<int>(state), morphAmount);
	ImGui::Text("解決した中心: %.2f, %.2f, %.2f", resolvedWorldCenter.x, resolvedWorldCenter.y, resolvedWorldCenter.z);
	ImGui::Text("解決した半径: %.3f", resolvedSphereRadius);
	ImGui::TextWrapped("%s", runtimeStatus.c_str());
}

namespace HRGen_cmp_SphereMorphEffect
{
	static constexpr const char* kTypeKey = ECS_COMPONENT_TYPE_KEY(cmp_SphereMorphEffect);
	static constexpr int kOrder = 318;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Render;

	static bool Has(ECS::World& w, ECS::Entity e) { return w.Has<ECS::cmp_SphereMorphEffect>(e); }
	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::cmp_ModelRenderer>(e) && !w.Has<ECS::cmp_DeformableModelRenderer>(e))
			w.Emplace<ECS::cmp_ModelRenderer>(e);
		if (!w.Has<ECS::cmp_SphereMorphEffect>(e)) w.Emplace<ECS::cmp_SphereMorphEffect>(e);
	}
	static void Remove(ECS::World& w, ECS::Entity e) { w.Remove<ECS::cmp_SphereMorphEffect>(e); }
	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_SphereMorphEffect>(e)) c->ExposeToEditor();
	}
	static bool Save(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_SphereMorphEffect>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}
	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_SphereMorphEffect>(e);
		if (!c) c = w.Emplace<ECS::cmp_SphereMorphEffect>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_SphereMorphEffect(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host, cmp_SphereMorphEffect,
		HRGen_cmp_SphereMorphEffect::kCategory,
		HRGen_cmp_SphereMorphEffect::kOrder,
		&HRGen_cmp_SphereMorphEffect::Has,
		&HRGen_cmp_SphereMorphEffect::Add,
		&HRGen_cmp_SphereMorphEffect::Remove,
		&HRGen_cmp_SphereMorphEffect::Draw);

	ECS::ECSComponentFactory::Instance().RegisterRawOwned(
		HRGen_cmp_SphereMorphEffect::kTypeKey,
		HRGen_cmp_SphereMorphEffect::kOrder,
		ownerId,
		&HRGen_cmp_SphereMorphEffect::Has,
		&HRGen_cmp_SphereMorphEffect::Add,
		&HRGen_cmp_SphereMorphEffect::Save,
		&HRGen_cmp_SphereMorphEffect::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_SphereMorphEffect::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_SphereMorphEffect::kTypeKey);
		host.Log(message.c_str());
	}
	(void)scene;
}
