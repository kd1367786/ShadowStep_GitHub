#include "Pch.h"
#include "Scr/Common/Ui/cmp_UiTween2D.h"

#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"


// ---- エディタ表示・保存/読込 ----

void ECS::cmp_UiTween2D::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["animateScale"] = animateScale;
	json["autoFollowCollision2DHover"] = autoFollowCollision2DHover;
	json["collisionCueName"] = collisionCueName;
	json["captureExternalScaleEdits"] = captureExternalScaleEdits;
	json["animatePosition"] = animatePosition;
	json["captureExternalPositionEdits"] = captureExternalPositionEdits;
	json["hoverPulseEnabled"] = hoverPulseEnabled;
	json["hoverPulseAmount"] = hoverPulseAmount;
	json["hoverPulseFrequency"] = hoverPulseFrequency;
	json["captureCurrentAsNormalOnStart"] = captureCurrentAsNormalOnStart;
	json["makeHoverScaleFromCapturedNormal"] = makeHoverScaleFromCapturedNormal;
	json["normalScale"] = Json::array({ normalScale.x, normalScale.y, normalScale.z });
	json["hoverScale"] = Json::array({ hoverScale.x, hoverScale.y, hoverScale.z });
	json["hoverScaleMultiplier"] = Json::array({ hoverScaleMultiplier.x, hoverScaleMultiplier.y, hoverScaleMultiplier.z });
	json["basePosition"] = Json::array({ basePosition.x, basePosition.y, basePosition.z });
	json["normalOffset"] = Json::array({ normalOffset.x, normalOffset.y, normalOffset.z });
	json["hoverOffset"] = Json::array({ hoverOffset.x, hoverOffset.y, hoverOffset.z });
	json["scaleSpeed"] = scaleSpeed;
	json["positionSpeed"] = positionSpeed;
	json["targetState"] = static_cast<int>(targetState);
}

void ECS::cmp_UiTween2D::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	animateScale = json.value("animateScale", animateScale);
	autoFollowCollision2DHover = json.value("autoFollowCollision2DHover", autoFollowCollision2DHover);
	collisionCueName = json.value("collisionCueName", collisionCueName);
	captureExternalScaleEdits = json.value("captureExternalScaleEdits", captureExternalScaleEdits);
	animatePosition = json.value("animatePosition", animatePosition);
	captureExternalPositionEdits = json.value("captureExternalPositionEdits", captureExternalPositionEdits);
	hoverPulseEnabled = json.value("hoverPulseEnabled", hoverPulseEnabled);
	hoverPulseAmount = std::clamp(json.value("hoverPulseAmount", hoverPulseAmount), 0.0f, 0.5f);
	hoverPulseFrequency = std::clamp(json.value("hoverPulseFrequency", hoverPulseFrequency), 0.0f, 20.0f);
	hoverPulseTime = 0.0f;
	captureCurrentAsNormalOnStart = json.value("captureCurrentAsNormalOnStart", captureCurrentAsNormalOnStart);
	makeHoverScaleFromCapturedNormal = json.value("makeHoverScaleFromCapturedNormal", makeHoverScaleFromCapturedNormal);
	LoadVec3(json, "normalScale", normalScale);
	LoadVec3(json, "hoverScale", hoverScale);
	LoadVec3(json, "hoverScaleMultiplier", hoverScaleMultiplier);
	LoadVec3(json, "basePosition", basePosition);
	LoadVec3(json, "normalOffset", normalOffset);
	LoadVec3(json, "hoverOffset", hoverOffset);
	scaleSpeed = std::clamp(json.value("scaleSpeed", scaleSpeed), 0.0f, 120.0f);
	positionSpeed = std::clamp(json.value("positionSpeed", positionSpeed), 0.0f, 120.0f);
	targetState = static_cast<TargetState>(std::clamp(json.value("targetState", static_cast<int>(targetState)), 0, 1));
	initialized = false;
	snapNextFrame = false;
	hasLastAppliedPosition = false;
	hasLastAppliedScale = false;
	runtimeStatus = enabled ? "UI Tween 2D待機中" : "UI Tween 2D無効";
}

void ECS::cmp_UiTween2D::ExposeToEditor()
{
	ImGui::Checkbox("有効", &enabled);
	ImGui::Checkbox("Scaleを動かす", &animateScale);
	ImGui::Checkbox("Collision2D Hoverを自動追従", &autoFollowCollision2DHover);
	if (autoFollowCollision2DHover)
	{
		ImGui::InputText("Collision2D Cue名", &collisionCueName);
		ImGui::TextWrapped("指定Cueが見つからない場合は先頭Cueを使います。NodeGraph接続なしでも、cmp_CollisionNode2DのHover状態だけで拡縮できます。");
	}
	ImGui::Checkbox("Transform手動Scaleを通常Scaleへ反映", &captureExternalScaleEdits);
	ImGui::Checkbox("Positionを動かす", &animatePosition);
	ImGui::Checkbox("Transform手動移動を基準Positionへ反映", &captureExternalPositionEdits);
	ImGui::Checkbox("Hover中にPulseさせる", &hoverPulseEnabled);
	if (hoverPulseEnabled)
	{
		ImGui::DragFloat("Pulse量", &hoverPulseAmount, 0.001f, 0.0f, 0.5f, "%.3f");
		ImGui::DragFloat("Pulse速度", &hoverPulseFrequency, 0.05f, 0.0f, 20.0f, "%.2f");
	}
	ImGui::Checkbox("開始時のTransformを通常状態にする", &captureCurrentAsNormalOnStart);
	ImGui::Checkbox("取得した通常ScaleからHover Scaleを作る", &makeHoverScaleFromCapturedNormal);

	ImGui::SeparatorText("拡大率");
	ImGui::DragFloat3("通常Scale", &normalScale.x, 0.01f, 0.001f, 100.0f);
	ImGui::DragFloat3("ホバー 拡大率###Hover Scale", &hoverScale.x, 0.01f, 0.001f, 100.0f);
	ImGui::DragFloat3("Hover倍率", &hoverScaleMultiplier.x, 0.01f, 0.001f, 100.0f);
	ImGui::DragFloat("Scale補間速度", &scaleSpeed, 0.1f, 0.0f, 120.0f);

	ImGui::SeparatorText("位置");
	ImGui::DragFloat3("基準Position", &basePosition.x, 0.1f);
	ImGui::DragFloat3("通常Offset", &normalOffset.x, 0.1f);
	ImGui::DragFloat3("ホバー オフセット###Hover Offset", &hoverOffset.x, 0.1f);
	ImGui::DragFloat("Position補間速度", &positionSpeed, 0.1f, 0.0f, 120.0f);

	ImGui::SeparatorText("NodeGraph実行状態");
	const bool hover = targetState == TargetState::Hover;
	ImGui::Text("対象: %s", hover ? "Hover" : "Normal");
	if (ImGui::SmallButton("Hover Inテスト")) RequestHoverIn(false);
	ImGui::SameLine();
	if (ImGui::SmallButton("Hover Outテスト")) RequestHoverOut(false);
	if (ImGui::SmallButton("現在のTransformを通常状態として再取得")) RequestCaptureCurrentAsNormal();
	ImGui::TextWrapped("%s", runtimeStatus.c_str());
	ImGui::TextWrapped("Collision2D Hover自動追従をONにすると、NodeGraphをつながなくてもcmp_CollisionNode2DのPointerHover状態から拡縮します。OFFにした場合は、Collision2DのPointerEnter/PointerExitからNodeGraphのUI2D.PlayHoverIn / UI2D.PlayHoverOutへ接続して使います。Hover中はPulse設定により、大きくなる→少し小さくなる→大きくなる動きを続けます。右クリックなどの入力はMouseノードと分けてください。TransformのScaleを変更した時は通常Scaleへ自動反映されるため、ボタンサイズを変えても古いScaleへ戻らず、そのサイズを基準に拡縮します。Positionを動かす場合でも、Transformを手動移動した時は基準Positionへ自動反映されるため原点へ戻りません。");
}

namespace HRGen_cmp_UiTween2D
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_UiTween2D);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 611;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Other;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_UiTween2D>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e))
		{
			w.Emplace<ECS::TransformComponent>(e);
		}
		if (!w.Has<ECS::cmp_UiTween2D>(e))
		{
			w.Emplace<ECS::cmp_UiTween2D>(e);
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<ECS::cmp_UiTween2D>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_UiTween2D>(e))
		{
			c->ExposeToEditor();
		}
	}

	static bool SaveMain(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_UiTween2D>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_UiTween2D>(e);
		if (!c) c = w.Emplace<ECS::cmp_UiTween2D>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_UiTween2D(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_UiTween2D,
		HRGen_cmp_UiTween2D::kCategory,
		HRGen_cmp_UiTween2D::kOrder,
		&HRGen_cmp_UiTween2D::Has,
		&HRGen_cmp_UiTween2D::Add,
		&HRGen_cmp_UiTween2D::Remove,
		&HRGen_cmp_UiTween2D::Draw);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_UiTween2D::kTypeKey,
		HRGen_cmp_UiTween2D::kOrder,
		ownerId,
		&HRGen_cmp_UiTween2D::Has,
		&HRGen_cmp_UiTween2D::Add,
		&HRGen_cmp_UiTween2D::SaveMain,
		&HRGen_cmp_UiTween2D::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_UiTween2D::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_UiTween2D::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
