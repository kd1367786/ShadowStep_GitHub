#include "Pch.h"
#include "Scr/Common/Direction/cmp_IrisDirection.h"

#include "Framework/ECS/ECSComponentFactory.h"


// ---- エディタ表示・保存/読込 ----

void ECS::cmp_IrisDirection::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["visible"] = visible;
	json["progress"] = progress;
	json["direction"] = direction;
	json["duration"] = duration;
	json["playOnSceneStart"] = playOnSceneStart;
	json["playOnSceneStartDirection"] = playOnSceneStartDirection;
	json["hideWhenFullyOpen"] = hideWhenFullyOpen;
	json["keepBlackAfterIrisOut"] = keepBlackAfterIrisOut;
	json["center01"] = Json::array({ center01.x, center01.y });
	json["softness01"] = softness01;
	json["radiusScale"] = radiusScale;
	json["segments"] = segments;
	json["color"] = Json::array({ color.x, color.y, color.z, color.w });
}

void ECS::cmp_IrisDirection::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	visible = json.value("visible", visible);
	progress = std::clamp(json.value("progress", progress), 0.0f, 1.0f);
	direction = std::clamp(json.value("direction", direction), 0, 1);
	duration = std::clamp(json.value("duration", duration), 0.0f, 30.0f);
	playOnSceneStart = json.value("playOnSceneStart", playOnSceneStart);
	playOnSceneStartDirection = std::clamp(json.value("playOnSceneStartDirection", playOnSceneStartDirection), 0, 1);
	hideWhenFullyOpen = json.value("hideWhenFullyOpen", hideWhenFullyOpen);
	keepBlackAfterIrisOut = json.value("keepBlackAfterIrisOut", keepBlackAfterIrisOut);
	LoadVec2(json, "center01", center01);
	softness01 = std::clamp(json.value("softness01", softness01), 0.0f, 0.5f);
	radiusScale = std::clamp(json.value("radiusScale", radiusScale), 0.25f, 4.0f);
	segments = std::clamp(json.value("segments", segments), 16, 256);
	LoadVec4(json, "color", color);
	playing = false;
	timer = 0.0f;
	runtimeSceneStartPlayed = false;
	runtimeStatus = enabled ? "Iris Direction待機中" : "Iris Direction無効";
}

void ECS::cmp_IrisDirection::ExposeToEditor()
{
	ImGui::Checkbox("有効", &enabled);
	ImGui::Checkbox("表示中", &visible);
	ImGui::SliderFloat("Progress 0=黒 / 1=開く", &progress, 0.0f, 1.0f, "%.3f");

	const char* dirs[] = { "Iris In（黒から開く）", "Iris Out（黒へ閉じる）" };
	direction = std::clamp(direction, 0, 1);
	ImGui::Combo("現在Direction", &direction, dirs, IM_ARRAYSIZE(dirs));
	ImGui::DragFloat("所要時間###Duration", &duration, 0.01f, 0.0f, 30.0f, "%.2f 秒");

	ImGui::SeparatorText("シーン開始");
	ImGui::Checkbox("Scene開始時に自動再生", &playOnSceneStart);
	playOnSceneStartDirection = std::clamp(playOnSceneStartDirection, 0, 1);
	ImGui::Combo("自動再生Direction", &playOnSceneStartDirection, dirs, IM_ARRAYSIZE(dirs));

	ImGui::SeparatorText("描画");
	ImGui::DragFloat2("中心 0-1", &center01.x, 0.005f, -1.0f, 2.0f, "%.3f");
	ImGui::DragFloat("柔らかさ###Softness", &softness01, 0.002f, 0.0f, 0.5f, "%.3f");
	ImGui::DragFloat("半径拡大率###Radius Scale", &radiusScale, 0.01f, 0.25f, 4.0f, "%.2f");
	ImGui::DragInt("分割数###Segments", &segments, 1, 16, 256);
	ImGui::ColorEdit4("色###Color", &color.x);
	ImGui::Checkbox("開き切ったら非表示", &hideWhenFullyOpen);
	ImGui::Checkbox("IrisOut後は黒を保持", &keepBlackAfterIrisOut);

	ImGui::SeparatorText("テスト");
	if (ImGui::Button("Iris In 再生")) RequestIrisIn(duration, true);
	ImGui::SameLine();
	if (ImGui::Button("Iris Out 再生")) RequestIrisOut(duration, true);
	if (ImGui::Button("Openedへ即時設定")) SetOpened();
	ImGui::SameLine();
	if (ImGui::Button("Closedへ即時設定")) SetClosed();
	if (ImGui::Button("停止して非表示")) Stop(false);

	ImGui::Text("再生中: %s", playing ? "true" : "false");
	ImGui::Text("タイマー: %.2f / %.2f", timer, duration);
	ImGui::TextWrapped("%s", runtimeStatus.c_str());
	ImGui::TextWrapped("NodeGraphでは Direction.IrisIn.Play / Direction.IrisOut.Play を使います。OUTを完了後にしたい場合はノードInspectorのOUT Timingを Finished にしてください。完了時は Direction.IrisIn.Finished / Direction.IrisOut.Finished が発火します。");
}

namespace HRGen_cmp_IrisDirection
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_IrisDirection);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 640;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Effect;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_IrisDirection>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::cmp_IrisDirection>(e))
		{
			w.Emplace<ECS::cmp_IrisDirection>(e);
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<ECS::cmp_IrisDirection>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_IrisDirection>(e))
		{
			c->ExposeToEditor();
		}
	}

	static bool SaveMain(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_IrisDirection>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_IrisDirection>(e);
		if (!c) c = w.Emplace<ECS::cmp_IrisDirection>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_IrisDirection(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_IrisDirection,
		HRGen_cmp_IrisDirection::kCategory,
		HRGen_cmp_IrisDirection::kOrder,
		&HRGen_cmp_IrisDirection::Has,
		&HRGen_cmp_IrisDirection::Add,
		&HRGen_cmp_IrisDirection::Remove,
		&HRGen_cmp_IrisDirection::Draw);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_IrisDirection::kTypeKey,
		HRGen_cmp_IrisDirection::kOrder,
		ownerId,
		&HRGen_cmp_IrisDirection::Has,
		&HRGen_cmp_IrisDirection::Add,
		&HRGen_cmp_IrisDirection::SaveMain,
		&HRGen_cmp_IrisDirection::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_IrisDirection::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_IrisDirection::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
