#include "Pch.h"
#include "Scr/Common/Render/cmp_PointFogController.h"

#include "Framework/Runtime/RuntimePlainFogSettings.h"


// ---- エディタ表示・保存/読込 ----

void ECS::cmp_PointFogController::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["fogEnabled"] = fogEnabled;
	json["followTransform"] = followTransform;
	json["shape"] = shape;
	json["manualPosition"] = Json::array({ manualPosition.x, manualPosition.y, manualPosition.z });
	json["offset"] = Json::array({ offset.x, offset.y, offset.z });
	json["horizontalRadius"] = horizontalRadius;
	json["verticalRadius"] = verticalRadius;
	json["innerRadius"] = innerRadius;
	json["density"] = density;
	json["maxOpacity"] = maxOpacity;
	json["color"] = Json::array({ color.x, color.y, color.z });
}

void ECS::cmp_PointFogController::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	fogEnabled = json.value("fogEnabled", fogEnabled);
	followTransform = json.value("followTransform", followTransform);
	shape = json.value("shape", shape);
	LoadVec3(json, "manualPosition", manualPosition);
	LoadVec3(json, "offset", offset);
	horizontalRadius = json.value("horizontalRadius", horizontalRadius);
	verticalRadius = json.value("verticalRadius", verticalRadius);
	innerRadius = json.value("innerRadius", innerRadius);
	density = json.value("density", density);
	maxOpacity = json.value("maxOpacity", maxOpacity);
	LoadVec3(json, "color", color);
	Sanitize();
	ResetRuntimeVisualState();
	runtimeEditorPreviewActive = false;
	runtimeStatus = "PointFog未適用";
}

void ECS::cmp_PointFogController::ExposeToEditor()
{
	ImGui::Checkbox("Componentを有効化###Component Enabled", &enabled);
	ImGui::Checkbox("ポイントフォグを有効化###Point Fog Enabled", &fogEnabled);
	ImGui::Checkbox("Transform座標を中心にする", &followTransform);

	static const char* kShapeItems[] = {
		"Ellipsoid / 丸い霧",
		"Box / 四角",
		"Cylinder / 円柱",
		"Donut / ドーナッツ"
	};
	shape = std::clamp(shape, 0, 3);
	ImGui::Combo("Fog Shape / 形", &shape, kShapeItems, IM_ARRAYSIZE(kShapeItems));

	if (!followTransform)
	{
		ImGui::DragFloat3("手動位置###Manual Position", &manualPosition.x, 0.1f);
	}
	ImGui::DragFloat3("オフセット###Offset", &offset.x, 0.1f);

	ImGui::SeparatorText("Point Fog / 地点霧");
	ImGui::DragFloat("Horizontal Radius / 横半径", &horizontalRadius, 0.1f, 0.01f, 100000.0f, "%.2f");
	ImGui::DragFloat("Vertical Radius / 高さ半径", &verticalRadius, 0.1f, 0.01f, 100000.0f, "%.2f");
	const bool donutShape = shape == static_cast<int>(PointFogShape::Donut);
	ImGui::DragFloat(donutShape ? "Inner Radius / 穴の半径" : "Inner Radius / 中心の濃い範囲", &innerRadius, 0.1f, 0.0f, 100000.0f, "%.2f");
	if (donutShape)
	{
		ImGui::TextDisabled("DonutではHorizontalが外側半径、Innerが穴の半径、Verticalが霧の太さになります。");
	}
	ImGui::DragFloat("密度###Density", &density, 0.01f, 0.0f, 10.0f, "%.3f");
	ImGui::SliderFloat("最大不透明度###Max Opacity", &maxOpacity, 0.0f, 1.0f, "%.3f");
	ImGui::ColorEdit3("フォグ色###Fog Color", &color.x);

	ImGui::TextDisabled("通行制限は別Entityのcmp_Colliderを配置し、NodeGraphのPhysics.Colliderで制御します。");

	if (ImGui::Button("柔らかい点フォグプリセット###Soft Point Fog Preset"))
	{
		fogEnabled = true;
		shape = static_cast<int>(PointFogShape::Ellipsoid);
		horizontalRadius = 22.0f;
		verticalRadius = 12.0f;
		innerRadius = 4.0f;
		density = 0.55f;
		maxOpacity = 0.52f;
		color = DirectX::XMFLOAT3(0.68f, 0.76f, 0.84f);
	}
	ImGui::SameLine();
	if (ImGui::Button("Dense 点フォグプリセット###Dense Point Fog Preset"))
	{
		fogEnabled = true;
		shape = static_cast<int>(PointFogShape::Ellipsoid);
		horizontalRadius = 16.0f;
		verticalRadius = 9.0f;
		innerRadius = 3.0f;
		density = 1.35f;
		maxOpacity = 0.86f;
		color = DirectX::XMFLOAT3(0.72f, 0.76f, 0.78f);
	}
	if (ImGui::Button("ボックスフォグプリセット###Box Fog Preset"))
	{
		fogEnabled = true;
		shape = static_cast<int>(PointFogShape::Box);
		horizontalRadius = 14.0f;
		verticalRadius = 8.0f;
		innerRadius = 2.0f;
		density = 0.95f;
		maxOpacity = 0.72f;
		color = DirectX::XMFLOAT3(0.66f, 0.74f, 0.82f);
	}
	ImGui::SameLine();
	if (ImGui::Button("Donut フォグプリセット###Donut Fog Preset"))
	{
		fogEnabled = true;
		shape = static_cast<int>(PointFogShape::Donut);
		horizontalRadius = 22.0f;
		verticalRadius = 4.5f;
		innerRadius = 9.0f;
		density = 1.15f;
		maxOpacity = 0.78f;
		color = DirectX::XMFLOAT3(0.68f, 0.76f, 0.84f);
	}

	Sanitize();

	ImGui::SeparatorText("実行時");
	ImGui::Text("中心: %.2f, %.2f, %.2f", runtimeCenter.x, runtimeCenter.y, runtimeCenter.z);
	if (transitionActive)
	{
		const float duration = (std::max)(transitionDurationSeconds, 0.0001f);
		ImGui::Text("遷移: %.2f / %.2f秒", transitionElapsedSeconds, duration);
		ImGui::Text("密度 %.3f → %.3f", transitionStartDensity, transitionTargetDensity);
		ImGui::Text("不透明度 %.3f → %.3f", transitionStartMaxOpacity, transitionTargetMaxOpacity);
	}
	if (runtimeOverrideActive)
	{
		ImGui::Text("実行時 Override: %s / Density %.3f / Opacity %.3f",
			runtimeOverrideFogEnabled ? "ON" : "OFF",
			runtimeOverrideDensity,
			runtimeOverrideMaxOpacity);
	}
	ImGui::TextWrapped("%s", runtimeStatus.c_str());
	ImGui::TextDisabled("このEntityのTransform位置を中心に、周囲だけ霧を重ねます。普通の距離霧とは同時に使えます。最大8個まで有効です。");
}

namespace HRGen_cmp_PointFogController
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_PointFogController);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 646;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Render;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_PointFogController>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::cmp_PointFogController>(e))
		{
			w.Emplace<ECS::cmp_PointFogController>(e);
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<ECS::cmp_PointFogController>(e);
		RuntimePlainFogSettings::ClearPointFogs();
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_PointFogController>(e))
		{
			c->ExposeToEditor();
		}
	}

	static bool SaveMain(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_PointFogController>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_PointFogController>(e);
		if (!c) c = w.Emplace<ECS::cmp_PointFogController>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_PointFogController(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_PointFogController,
		HRGen_cmp_PointFogController::kCategory,
		HRGen_cmp_PointFogController::kOrder,
		&HRGen_cmp_PointFogController::Has,
		&HRGen_cmp_PointFogController::Add,
		&HRGen_cmp_PointFogController::Remove,
		&HRGen_cmp_PointFogController::Draw);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_PointFogController::kTypeKey,
		HRGen_cmp_PointFogController::kOrder,
		ownerId,
		&HRGen_cmp_PointFogController::Has,
		&HRGen_cmp_PointFogController::Add,
		&HRGen_cmp_PointFogController::SaveMain,
		&HRGen_cmp_PointFogController::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_PointFogController::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_PointFogController::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
