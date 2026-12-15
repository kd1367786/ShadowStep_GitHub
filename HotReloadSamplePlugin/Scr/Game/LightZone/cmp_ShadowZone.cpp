#include "Pch.h"
#include "Scr/Game/LightZone/cmp_ShadowZone.h"

#include "Framework/ECS/Components/Move/TransformComponent.h"


// ---- エディタ表示・保存/読込 ----

void ECS::cmp_ShadowZone::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["shape"] = shape;
	json["priority"] = priority;
	json["stageSelectAccessMode"] = stageSelectAccessMode;
	json["followTransform"] = followTransform;
	json["manualPosition"] = Json::array({ manualPosition.x, manualPosition.y, manualPosition.z });
	json["localOffset"] = Json::array({ localOffset.x, localOffset.y, localOffset.z });
	json["useTransformScale"] = useTransformScale;
	json["sphereRadius"] = sphereRadius;
	json["boxHalfExtents"] = Json::array({ boxHalfExtents.x, boxHalfExtents.y, boxHalfExtents.z });
	json["cylinderRadius"] = cylinderRadius;
	json["cylinderHalfHeight"] = cylinderHalfHeight;
	json["coneLength"] = coneLength;
	SaveConeData(json);
	json["visualDarknessEnabled"] = visualDarknessEnabled;
	json["darknessColor"] = Json::array({ darknessColor.x, darknessColor.y, darknessColor.z });
	json["darknessStrength"] = darknessStrength;
	json["darknessRadiusScale"] = darknessRadiusScale;
	json["visualPriority"] = visualPriority;
	json["emphasizeSafeBoundary"] = emphasizeSafeBoundary;
	json["boundaryOutlineEnabled"] = boundaryOutlineEnabled;
	json["boundaryOutlineStrength"] = boundaryOutlineStrength;
	json["boundaryHazeEnabled"] = boundaryHazeEnabled;
	json["boundaryHazeStrength"] = boundaryHazeStrength;
	json["boundaryHazeScale"] = boundaryHazeScale;
	json["boundaryHazeSpeed"] = boundaryHazeSpeed;
	json["boundaryWidth"] = boundaryWidth;
	json["visualEdgeSoftness"] = visualEdgeSoftness;
}

void ECS::cmp_ShadowZone::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	shape = json.value("shape", shape);
	priority = json.value("priority", priority);
	stageSelectAccessMode = json.value("stageSelectAccessMode", stageSelectAccessMode);
	followTransform = json.value("followTransform", followTransform);
	LoadVec3(json, "manualPosition", manualPosition);
	LoadVec3(json, "localOffset", localOffset);
	useTransformScale = json.value("useTransformScale", useTransformScale);
	sphereRadius = json.value("sphereRadius", sphereRadius);
	LoadVec3(json, "boxHalfExtents", boxHalfExtents);
	cylinderRadius = json.value("cylinderRadius", cylinderRadius);
	cylinderHalfHeight = json.value("cylinderHalfHeight", cylinderHalfHeight);
	coneLength = json.value("coneLength", coneLength);
	LoadConeData(json);
	visualDarknessEnabled = json.value("visualDarknessEnabled", visualDarknessEnabled);
	LoadVec3(json, "darknessColor", darknessColor);
	darknessStrength = json.value("darknessStrength", darknessStrength);
	darknessRadiusScale = json.value("darknessRadiusScale", darknessRadiusScale);
	visualPriority = json.value("visualPriority", visualPriority);
	emphasizeSafeBoundary = json.value("emphasizeSafeBoundary", emphasizeSafeBoundary);
	boundaryOutlineEnabled = json.value("boundaryOutlineEnabled", boundaryOutlineEnabled);
	boundaryOutlineStrength = json.value("boundaryOutlineStrength", boundaryOutlineStrength);
	boundaryHazeEnabled = json.value("boundaryHazeEnabled", boundaryHazeEnabled);
	boundaryHazeStrength = json.value("boundaryHazeStrength", boundaryHazeStrength);
	boundaryHazeScale = json.value("boundaryHazeScale", boundaryHazeScale);
	boundaryHazeSpeed = json.value("boundaryHazeSpeed", boundaryHazeSpeed);
	boundaryWidth = json.value("boundaryWidth", boundaryWidth);
	visualEdgeSoftness = json.value("visualEdgeSoftness", visualEdgeSoftness);
	Sanitize();
	runtimePlayersInside = 0;
	runtimeVisualZoneSlot = -1;
	runtimeStatus = enabled ? "Shadow Zone待機中" : "Shadow Zone無効";
}

void ECS::cmp_ShadowZone::ExposeToEditor()
{
	ImGui::Checkbox("ゲーム影ライト有効###Game Shadow Light Enabled", &enabled);
	static const char* kShapes[] = { "Sphere / 球", "Box / 箱", "Cylinder / 円柱", "Cone / 一方向" };
	shape = std::clamp(shape, 0, 3);
	ImGui::Combo("Zone 形状###Zone Shape", &shape, kShapes, IM_ARRAYSIZE(kShapes));
	ImGui::DragInt("安全優先度###Safe Priority", &priority, 1.0f, -10000, 10000);
	static const char* kStageSelectAccessModes[] =
	{
		"Follow Gameplay / Safeとして侵入可能",
		"Always Allow / 常に侵入可能",
		"Always Block / 常に侵入不可能",
	};
	stageSelectAccessMode = std::clamp(stageSelectAccessMode, 0, 2);
	ImGui::Combo("StageSelect2への入口###StageSelect2 Entry", &stageSelectAccessMode, kStageSelectAccessModes, IM_ARRAYSIZE(kStageSelectAccessModes));

	ImGui::Checkbox("Transform位置・回転を使う", &followTransform);
	if (!followTransform) ImGui::DragFloat3("手動位置###Manual Position", &manualPosition.x, 0.1f);
	ImGui::DragFloat3("ローカルオフセット###Local Offset", &localOffset.x, 0.05f);
	ImGui::Checkbox("Transformの拡大率をゾーンサイズへ反映", &useTransformScale);

	if (shape == static_cast<int>(ShadowZoneShape::Sphere))
	{
		ImGui::DragFloat("球半径###Sphere Radius", &sphereRadius, 0.1f, 0.01f, 100000.0f, "%.2f");
	}
	else if (shape == static_cast<int>(ShadowZoneShape::Box))
	{
		ImGui::DragFloat3("ボックス半分 Extents###Box Half Extents", &boxHalfExtents.x, 0.1f, 0.01f, 100000.0f, "%.2f");
	}
	else if (shape == static_cast<int>(ShadowZoneShape::Cylinder))
	{
		ImGui::DragFloat("円柱半径###Cylinder Radius", &cylinderRadius, 0.1f, 0.01f, 100000.0f, "%.2f");
		ImGui::DragFloat("円柱半分高さ###Cylinder Half Height", &cylinderHalfHeight, 0.1f, 0.01f, 100000.0f, "%.2f");
	}
	else
	{
		ImGui::DragFloat("円すい長さ###Cone Length", &coneLength, 0.1f, 0.01f, 100000.0f, "%.2f");
		ExposeConeEditor("Cone Direction (Shadow -> Safe)");
		ImGui::TextDisabled("懐中電灯型の一方向Safe領域です。Player判定と描画の円錐を共有します。");
	}

	ImGui::SeparatorText("影ライト表示");
	ImGui::Checkbox("周囲を暗くして影を見せる", &visualDarknessEnabled);
	if (visualDarknessEnabled)
	{
		ImGui::ColorEdit3("暗さ色調###Darkness Tint", &darknessColor.x);
		ImGui::DragFloat("暗さ強度###Darkness Strength", &darknessStrength, 0.01f, 0.0f, 1.0f, "%.3f");
		ImGui::DragFloat("暗さ半径拡大率###Darkness Radius Scale", &darknessRadiusScale, 0.01f, 0.05f, 10.0f, "%.2f");
		ImGui::DragInt("表示優先度###Visual Priority", &visualPriority, 1.0f, -10000, 10000);
		ImGui::Checkbox("Safe境界を強調", &emphasizeSafeBoundary);
		ImGui::Checkbox("Safe範囲アウトライン", &boundaryOutlineEnabled);
		if (boundaryOutlineEnabled)
			ImGui::DragFloat("輪郭強度###Outline Strength", &boundaryOutlineStrength, 0.02f, 0.0f, 2.0f, "%.2f");
		ImGui::Checkbox("境界にもやを出す", &boundaryHazeEnabled);
		if (boundaryHazeEnabled)
		{
			ImGui::DragFloat("かすみ強度###Haze Strength", &boundaryHazeStrength, 0.01f, 0.0f, 2.0f, "%.2f");
			ImGui::DragFloat("かすみノイズ拡大率###Haze Noise Scale", &boundaryHazeScale, 0.01f, 0.02f, 8.0f, "%.2f");
			ImGui::DragFloat("かすみ移動速度###Haze Move Speed", &boundaryHazeSpeed, 0.01f, 0.0f, 4.0f, "%.2f");
			ImGui::DragFloat("境界の幅###Boundary Width", &boundaryWidth, 0.005f, 0.01f, 0.45f, "%.3f");
		}
		ImGui::DragFloat("端柔らかさ (0=硬い)###Edge Softness (0=Hard)", &visualEdgeSoftness, 0.002f, 0.0f, 0.45f, "%.3f");
		ImGui::TextDisabled("内部は一定の濃さで暗くし、Edge Softnessの細い外周だけを切り替えます。");
	}

	if (ImGui::Button("Small 安全ゾーンプリセット###Small Safe Zone Preset"))
	{
		shape = static_cast<int>(ShadowZoneShape::Sphere);
		sphereRadius = 3.0f;
		priority = 100;
		visualDarknessEnabled = true;
		stageSelectAccessMode = static_cast<int>(LightingZoneAccessMode::FollowGameplay);
		darknessColor = { 0.008f, 0.012f, 0.025f };
		darknessStrength = 1.0f;
		darknessRadiusScale = 1.0f;
		visualPriority = 100;
		boundaryOutlineEnabled = true;
		boundaryOutlineStrength = 1.0f;
		boundaryHazeEnabled = true;
		boundaryHazeStrength = 0.58f;
		boundaryHazeScale = 0.82f;
		boundaryHazeSpeed = 0.22f;
		boundaryWidth = 0.04f;
		visualEdgeSoftness = 0.0f;
	}
	ImGui::SameLine();
	if (ImGui::Button("方向ライトの安全なプリセット###Directional Safe Preset"))
	{
		shape = static_cast<int>(ShadowZoneShape::Cone);
		coneLength = 10.0f;
		spotInnerAngleDegrees = 20.0f;
		spotOuterAngleDegrees = 34.0f;
		spotFalloff = 1.45f;
		priority = 110;
		visualDarknessEnabled = true;
		darknessColor = { 0.010f, 0.018f, 0.040f };
		darknessStrength = 0.95f;
		darknessRadiusScale = 1.0f;
		visualPriority = 110;
		emphasizeSafeBoundary = true;
		boundaryOutlineEnabled = true;
		boundaryOutlineStrength = 1.0f;
		boundaryHazeEnabled = true;
		boundaryHazeStrength = 0.62f;
		boundaryHazeScale = 0.90f;
		boundaryHazeSpeed = 0.26f;
		boundaryWidth = 0.04f;
		visualEdgeSoftness = 0.0f;
	}
	if (ImGui::Button("Room 安全ゾーンプリセット###Room Safe Zone Preset"))
	{
		shape = static_cast<int>(ShadowZoneShape::Box);
		boxHalfExtents = { 5.0f, 3.0f, 5.0f };
		priority = 100;
		visualDarknessEnabled = true;
		darknessColor = { 0.008f, 0.012f, 0.025f };
		darknessStrength = 1.0f;
		darknessRadiusScale = 1.0f;
		visualPriority = 100;
		boundaryOutlineEnabled = true;
		boundaryOutlineStrength = 1.0f;
		boundaryWidth = 0.04f;
		visualEdgeSoftness = 0.0f;
	}

	Sanitize();
	ImGui::SeparatorText("実行時");
	ImGui::Text("Players 範囲内: %d / Darkness Slot: %d", runtimePlayersInside, runtimeVisualZoneSlot);
	if (shape == static_cast<int>(ShadowZoneShape::Cone))
		ImGui::Text("方向: %.3f, %.3f, %.3f", runtimeDirection.x, runtimeDirection.y, runtimeDirection.z);
	ImGui::TextWrapped("%s", runtimeStatus.c_str());
	ImGui::TextDisabled("周囲を暗くする見た目とSafe当たり判定を同じECSから作ります。Game Lightより高いPriorityなら安全な影として優先されます。");
}

namespace HRGen_cmp_ShadowZone
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_ShadowZone);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 721;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Light;

	static bool Has(ECS::World& w, ECS::Entity e) { return w.Has<ECS::cmp_ShadowZone>(e); }
	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e)) w.Emplace<ECS::TransformComponent>(e);
		if (!w.Has<ECS::cmp_ShadowZone>(e)) w.Emplace<ECS::cmp_ShadowZone>(e);
	}
	static void Remove(ECS::World& w, ECS::Entity e) { w.Remove<ECS::cmp_ShadowZone>(e); }
	static void Draw(ECS::World& w, ECS::Entity e) { if (auto* c = w.Get<ECS::cmp_ShadowZone>(e)) c->ExposeToEditor(); }
	static bool Save(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_ShadowZone>(e); if (!c) return false; c->SaveData(out); return true;
	}
	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_ShadowZone>(e); if (!c) c = w.Emplace<ECS::cmp_ShadowZone>(e); if (c) c->LoadData(in);
	}
}

void Register_cmp_ShadowZone(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host, cmp_ShadowZone, HRGen_cmp_ShadowZone::kCategory, HRGen_cmp_ShadowZone::kOrder,
		&HRGen_cmp_ShadowZone::Has, &HRGen_cmp_ShadowZone::Add,
		&HRGen_cmp_ShadowZone::Remove, &HRGen_cmp_ShadowZone::Draw);

	ECS::ECSComponentFactory::Instance().RegisterRawOwned(
		HRGen_cmp_ShadowZone::kTypeKey, HRGen_cmp_ShadowZone::kOrder, ownerId,
		&HRGen_cmp_ShadowZone::Has, &HRGen_cmp_ShadowZone::Add,
		&HRGen_cmp_ShadowZone::Save, &HRGen_cmp_ShadowZone::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_ShadowZone::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_ShadowZone::kTypeKey);
		host.Log(message.c_str());
	}
	(void)scene;
}
