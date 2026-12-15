#include "Pch.h"
#include "Scr/Common/Render/cmp_PlainFogController.h"

#include "Framework/Runtime/RuntimePlainFogSettings.h"


// ---- エディタ表示・保存/読込 ----

void ECS::cmp_PlainFogController::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["fogEnabled"] = fogEnabled;
	json["applyEveryFrame"] = applyEveryFrame;
	json["applyOnceOnPlay"] = applyOnceOnPlay;
	json["density"] = density;
	json["startDistance"] = startDistance;
	json["endDistance"] = endDistance;
	json["maxOpacity"] = maxOpacity;
	json["skyFogAmount"] = skyFogAmount;
	json["color"] = Json::array({ color.x, color.y, color.z });
	json["heightFogEnabled"] = heightFogEnabled;
	json["baseHeight"] = baseHeight;
	json["heightFalloff"] = heightFalloff;
	json["heightStrength"] = heightStrength;
}

void ECS::cmp_PlainFogController::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	fogEnabled = json.value("fogEnabled", fogEnabled);
	applyEveryFrame = json.value("applyEveryFrame", applyEveryFrame);
	applyOnceOnPlay = json.value("applyOnceOnPlay", applyOnceOnPlay);
	density = json.value("density", density);
	startDistance = json.value("startDistance", startDistance);
	endDistance = json.value("endDistance", endDistance);
	maxOpacity = json.value("maxOpacity", maxOpacity);
	skyFogAmount = json.value("skyFogAmount", skyFogAmount);
	LoadVec3(json, "color", color);
	heightFogEnabled = json.value("heightFogEnabled", heightFogEnabled);
	baseHeight = json.value("baseHeight", baseHeight);
	heightFalloff = json.value("heightFalloff", heightFalloff);
	heightStrength = json.value("heightStrength", heightStrength);
	Sanitize();
	ClearRuntime();
}

void ECS::cmp_PlainFogController::ExposeToEditor()
{
	ImGui::Checkbox("Componentを有効化###Component Enabled", &enabled);
	ImGui::Checkbox("フォグを有効化###Fog Enabled", &fogEnabled);
	ImGui::Checkbox("毎フレーム反映", &applyEveryFrame);
	ImGui::Checkbox("Play開始/ロード後に1回反映", &applyOnceOnPlay);

	ImGui::SeparatorText("距離霧");
	ImGui::DragFloat("密度###Density", &density, 0.0005f, 0.0f, 1.0f, "%.4f");
	ImGui::DragFloat("開始距離###Start Distance", &startDistance, 0.5f, 0.0f, 100000.0f, "%.1f");
	ImGui::DragFloat("終了距離###End Distance", &endDistance, 0.5f, 1.0f, 100000.0f, "%.1f");
	ImGui::SliderFloat("最大不透明度###Max Opacity", &maxOpacity, 0.0f, 1.0f, "%.3f");
	ImGui::SliderFloat("空フォグ量###Sky Fog Amount", &skyFogAmount, 0.0f, 1.0f, "%.3f");
	ImGui::ColorEdit3("フォグ色###Fog Color", &color.x);

	ImGui::SeparatorText("高さ霧 / 任意");
	ImGui::Checkbox("高さフォグ###Height Fog", &heightFogEnabled);
	ImGui::DragFloat("基準高さ###Base Height", &baseHeight, 0.5f, -100000.0f, 100000.0f, "%.1f");
	ImGui::DragFloat("高さ減衰###Height Falloff", &heightFalloff, 0.0005f, 0.0f, 10.0f, "%.4f");
	ImGui::SliderFloat("高さ強度###Height Strength", &heightStrength, 0.0f, 1.0f, "%.3f");

	if (ImGui::Button("薄い霧プリセット###Soft Mist Preset"))
	{
		fogEnabled = true;
		density = 0.014f;
		startDistance = 12.0f;
		endDistance = 220.0f;
		maxOpacity = 0.62f;
		skyFogAmount = 0.06f;
		color = DirectX::XMFLOAT3(0.68f, 0.76f, 0.84f);
		heightFogEnabled = false;
		runtimeApplied = false;
	}
	ImGui::SameLine();
	if (ImGui::Button("濃い霧プリセット###Dense Fog Preset"))
	{
		fogEnabled = true;
		density = 0.040f;
		startDistance = 3.0f;
		endDistance = 120.0f;
		maxOpacity = 0.92f;
		skyFogAmount = 0.24f;
		color = DirectX::XMFLOAT3(0.72f, 0.76f, 0.78f);
		heightFogEnabled = true;
		baseHeight = 12.0f;
		heightFalloff = 0.045f;
		heightStrength = 0.42f;
		runtimeApplied = false;
	}

	Sanitize();

	ImGui::SeparatorText("実行時");
	ImGui::TextWrapped("%s", runtimeStatus.c_str());
	ImGui::TextDisabled("VolumetricFogではなく、Depth距離から画面色へ霧色を混ぜる普通の軽い霧です。");
}

namespace HRGen_cmp_PlainFogController
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_PlainFogController);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 645;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Render;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_PlainFogController>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::cmp_PlainFogController>(e))
		{
			w.Emplace<ECS::cmp_PlainFogController>(e);
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<ECS::cmp_PlainFogController>(e);
		RuntimePlainFogSettings::ClearPlainFogControllerSettings();
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_PlainFogController>(e))
		{
			c->ExposeToEditor();
		}
	}

	static bool SaveMain(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_PlainFogController>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_PlainFogController>(e);
		if (!c) c = w.Emplace<ECS::cmp_PlainFogController>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_PlainFogController(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_PlainFogController,
		HRGen_cmp_PlainFogController::kCategory,
		HRGen_cmp_PlainFogController::kOrder,
		&HRGen_cmp_PlainFogController::Has,
		&HRGen_cmp_PlainFogController::Add,
		&HRGen_cmp_PlainFogController::Remove,
		&HRGen_cmp_PlainFogController::Draw);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_PlainFogController::kTypeKey,
		HRGen_cmp_PlainFogController::kOrder,
		ownerId,
		&HRGen_cmp_PlainFogController::Has,
		&HRGen_cmp_PlainFogController::Add,
		&HRGen_cmp_PlainFogController::SaveMain,
		&HRGen_cmp_PlainFogController::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_PlainFogController::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_PlainFogController::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
