#include "Pch.h"
#include "cmp_StageViewCamera.h"
#include <imgui_stdlib.h>

#include "Framework/ECS/Components/Move/TransformComponent.h"

// ---- ヘッダーから移動したInspector補助処理 ----

void ECS::cmp_StageViewCamera::DrawRoutePointEditor(size_t index)
{
	if (index >= m_route.size()) return;
	RoutePoint& point = m_route[index];
	ImGui::PushID(static_cast<int>(index));
	bool open = ImGui::TreeNodeEx("点###Point", ImGuiTreeNodeFlags_DefaultOpen, "Point %d", static_cast<int>(index));
	ImGui::SameLine();
	if (ImGui::SmallButton("Afterを追加###Add After"))
	{
		RoutePoint newPoint = point;
		newPoint.position.x += 2.0f;
		m_route.insert(m_route.begin() + static_cast<std::ptrdiff_t>(index + 1), newPoint);
		if (open) ImGui::TreePop();
		ImGui::PopID();
		return;
	}
	ImGui::SameLine();
	if (ImGui::SmallButton("後ろに新しいグループを追加###Add New Group After"))
	{
		RoutePoint newPoint = point;
		newPoint.position.x += 4.0f;
		int maxGroup = point.groupId;
		for (const RoutePoint& routePoint : m_route) maxGroup = (std::max)(maxGroup, routePoint.groupId);
		newPoint.groupId = maxGroup + 1;
		m_route.insert(m_route.begin() + static_cast<std::ptrdiff_t>(index + 1), newPoint);
		if (open) ImGui::TreePop();
		ImGui::PopID();
		return;
	}
	ImGui::SameLine();
	if (ImGui::SmallButton("削除###Delete"))
	{
		m_route.erase(m_route.begin() + static_cast<std::ptrdiff_t>(index));
		if (open) ImGui::TreePop();
		ImGui::PopID();
		return;
	}

	if (open)
	{
		ImGui::DragFloat3("位置###Position", &point.position.x, 0.05f);
		ImGui::DragFloat3("注視する###Look At", &point.lookAt.x, 0.05f);
		ImGui::SliderFloat("FOV", &point.fovDeg, 1.0f, 170.0f, "%.1f deg");
		ImGui::DragInt("グループID###Group ID", &point.groupId, 1.0f, 0, 9999);
		if (index + 1 < m_route.size() && IsWarpSegment(index))
		{
			ImGui::TextDisabled("次のPointは別Groupです。この境目はワープし、秒数は使いません。");
		}
		if (index + 1 < m_route.size() && !IsWarpSegment(index))
		{
			ImGui::DragFloat("秒へ Next###Seconds To Next", &point.segmentSeconds, 0.02f, 0.001f, 120.0f, "%.3f");
		}
		else
		{
			ImGui::TextDisabled("最後のポイントでは次のポイントへの移動秒数は使用しません。");
		}
		ImGui::TreePop();
	}
	ImGui::PopID();
}



// ---- エディタ表示・保存/読込 ----

void ECS::cmp_StageViewCamera::ExposeToEditor()
{
	ImGui::TextDisabled("Stage View Camera / ステージ見渡し用");
	ImGui::Checkbox("有効###Enabled", &enabled);
	ImGui::DragInt("カメラの優先度###Camera Priority", &cameraPriority, 1.0f, -10000, 10000);
	ImGui::TextDisabled("再生中だけsys_Cameraの候補になります。演出用なのでPriority初期値は高めです。");

	ImGui::SeparatorText("再生");
	ImGui::Checkbox("シーン開始時に再生###Play On Scene Start", &m_playOnSceneStart);
	ImGui::Checkbox("ループ###Loop", &m_loop);
	ImGui::Checkbox("Hold 最後フレーム後終了###Hold Last Frame After Finish", &m_holdLastFrameAfterFinish);
	ImGui::Checkbox("終了時にカメラを無効化###Disable Camera When Finished", &m_disableCameraWhenFinished);
	ImGui::DragFloat("再生速度###Playback Speed", &m_playbackSpeed, 0.01f, 0.01f, 20.0f, "%.2f");
	ImGui::Checkbox("なめらかステップ###Smooth Step", &m_useSmoothStep);
	ImGui::Checkbox("等しい速度 By 距離###Equal Speed By Distance", &m_useEqualSpeedByDistance);
	ImGui::DragFloat("等しい速度 Total 秒###Equal Speed Total Seconds", &m_equalSpeedTotalSeconds, 0.05f, 0.001f, 600.0f, "%.3f sec");
	ImGui::TextDisabled("完全な等速にしたい場合は Smooth Step をOFFにしてください。ONでは開始/終了だけ少しなめらかになります。");
	if (ImGui::Button("ベイク等しい速度へ Segment 秒###Bake Equal Speed Into Segment Seconds"))
	{
		BakeEqualSpeedIntoSegmentSeconds();
	}

	ImGui::SeparatorText("スキップ");
	ImGui::Checkbox("キーでスキップできる", &m_allowSkip);
	ImGui::SetItemTooltip("再生中にキーを押すと、軌道の最終フレームへ飛んで終了信号を出します。演出の後の流れは通常再生と同じです。");
	ImGui::BeginDisabled(!m_allowSkip);
	ImGui::InputInt("スキップキー (VK)", &m_skipKey);
	ImGui::SameLine();
	if (ImGui::SmallButton("入る###Enter")) m_skipKey = 13;
	ImGui::SameLine();
	if (ImGui::SmallButton("空間###Space")) m_skipKey = 32;
	ImGui::DragFloat("スキップ受付までの猶予", &m_skipGuardSeconds, 0.01f, 0.0f, 5.0f, "%.2f sec");
	ImGui::SetItemTooltip("再生開始からこの秒数はスキップを受け付けません。前の画面での入力が残って即スキップされるのを防ぎます。");
	ImGui::Checkbox("スキップ案内を画面に出す", &m_showSkipHint);
	ImGui::BeginDisabled(!m_showSkipHint);
	ImGui::InputText("案内テキスト", &m_skipHintText);
	ImGui::EndDisabled();
	ImGui::InputText("スキップ信号Key", &m_skipSignalKey);
	ImGui::SetItemTooltip("スキップされた時だけ追加で出す信号です。空にすると出しません。演出の後始末を短くしたい時にNodeGraphで拾ってください。");
	ImGui::EndDisabled();
	if (m_runtimeSkipped)
	{
		ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.05f, 1.0f), "直前の再生はスキップされました");
	}

	ImGui::SeparatorText("終了シグナル");
	ImGui::Checkbox("放出終了シグナル###Emit Finish Signal", &m_emitFinishSignal);
	ImGui::InputText("終了シグナルキー###Finish Signal Key", &m_finishSignalKey);
	const char* finishTimingLabels[] = { "最終フレーム／カメラ解除前", "カメラ解除後" };
	int finishTiming = std::clamp(m_finishSignalTiming, 0, 1);
	if (ImGui::Combo("終了シグナルタイミング###Finish Signal Timing", &finishTiming, finishTimingLabels, IM_ARRAYSIZE(finishTimingLabels)))
	{
		m_finishSignalTiming = finishTiming;
	}
	ImGui::TextDisabled("NodeGraphでは Program Event / Receive Event にこのKeyを置くと、見渡し終了を受け取れます。Playノードから開始した場合は開始元Entityへ返します。");
	ImGui::TextDisabled("IrisOutを最後のカメラ位置で開始したい時は Before Camera Release + Hold Last Frame ON + Disable OFF が安全です。");

	ImGui::SeparatorText("投影");
	DrawProjectionEditor("Base FOV");

	ImGui::SeparatorText("円プリセット");
	ImGui::DragFloat3("中央###Center", &m_presetCenter.x, 0.05f);
	ImGui::DragFloat("見る高さ###Look Height", &m_presetLookHeight, 0.05f, -1000.0f, 1000.0f, "%.2f");
	ImGui::DragFloat("半径###Radius", &m_presetRadius, 0.05f, 0.001f, 10000.0f, "%.2f");
	ImGui::DragFloat("高さ###Height", &m_presetHeight, 0.05f, -1000.0f, 1000.0f, "%.2f");
	ImGui::DragFloat("開始 Yaw 度###Start Yaw Deg", &m_presetStartYawDeg, 0.2f, -3600.0f, 3600.0f, "%.1f");
	ImGui::DragFloat("終了 Yaw 度###End Yaw Deg", &m_presetEndYawDeg, 0.2f, -3600.0f, 3600.0f, "%.1f");
	ImGui::DragFloat("所要時間###Duration", &m_presetDuration, 0.05f, 0.001f, 120.0f, "%.2f sec");
	ImGui::SliderInt("点数###Point Count", &m_presetPointCount, 2, 32);
	if (ImGui::Button("ビルド円 Route###Build Circle Route"))
	{
		BuildCirclePreset();
	}
	ImGui::SameLine();
	if (ImGui::Button("既定ルートをリセット###Reset Default Route"))
	{
		m_route.clear();
		EnsureDefaultRoute();
	}

	ImGui::SeparatorText("経路グループ・地点");
	ImGui::TextDisabled("同じGroup IDの連続Pointは補間移動、Group IDが変わる境目はワープします。");
	if (ImGui::Button("Pointを追加###Add Point"))
	{
		RoutePoint p{};
		if (!m_route.empty())
		{
			p = m_route.back();
			p.position.x += 2.0f;
		}
		m_route.push_back(p);
	}
	ImGui::SameLine();
	if (ImGui::Button("All Pointsをクリア###Clear All Points"))
	{
		m_route.clear();
		ResetRuntime();
	}
	if (m_route.size() < 2)
	{
		ImGui::TextDisabled("Pointが2個未満です。再生するには2個以上必要です。Deleteで0個まで消せます。");
		if (ImGui::Button("既定ポイントを作成###Create Default Points"))
		{
			m_route.clear();
			EnsureDefaultRoute();
		}
	}
	for (size_t i = 0; i < m_route.size();)
	{
		const size_t before = m_route.size();
		DrawRoutePointEditor(i);
		if (m_route.size() == before) ++i;
	}

	ImGui::SeparatorText("プレビュー / 実行時");
	if (ImGui::Button("プレビュー から開始###Preview From Start"))
	{
		RequestPlay({}, true, true);
	}
	ImGui::SameLine();
	if (ImGui::Button("Previewを停止###Stop Preview"))
	{
		RequestStop(false);
	}
	ImGui::Text("再生中: %s", m_playing ? "true" : "false");
	ImGui::Text("完了: %s", m_finished ? "true" : "false");
	ImGui::Text("カメラ有効: %s", m_runtimeCameraValid ? "true" : "false");
	ImGui::Text("経過時間: %.3f / %.3f", m_runtimeElapsed, CalculateTotalSeconds());
	ImGui::Text("カメラ位置: %.2f / %.2f / %.2f", m_runtimeCameraPosition.x, m_runtimeCameraPosition.y, m_runtimeCameraPosition.z);
	ImGui::Text("注視点: %.2f / %.2f / %.2f", m_runtimeLookAt.x, m_runtimeLookAt.y, m_runtimeLookAt.z);
}

void ECS::cmp_StageViewCamera::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["cameraPriority"] = cameraPriority;
	SaveProjectionData(json, "baseFovDeg");
	json["playOnSceneStart"] = m_playOnSceneStart;
	json["loop"] = m_loop;
	json["holdLastFrameAfterFinish"] = m_holdLastFrameAfterFinish;
	json["disableCameraWhenFinished"] = m_disableCameraWhenFinished;
	json["playbackSpeed"] = m_playbackSpeed;
	json["useSmoothStep"] = m_useSmoothStep;
	json["useEqualSpeedByDistance"] = m_useEqualSpeedByDistance;
	json["equalSpeedTotalSeconds"] = m_equalSpeedTotalSeconds;
	json["allowSkip"] = m_allowSkip;
	json["skipKey"] = m_skipKey;
	json["skipGuardSeconds"] = m_skipGuardSeconds;
	json["showSkipHint"] = m_showSkipHint;
	json["skipHintText"] = m_skipHintText;
	json["skipSignalKey"] = m_skipSignalKey;
	json["emitFinishSignal"] = m_emitFinishSignal;
	json["finishSignalKey"] = m_finishSignalKey;
	json["finishSignalTiming"] = m_finishSignalTiming;
	json["presetCenter"] = { m_presetCenter.x, m_presetCenter.y, m_presetCenter.z };
	json["presetLookHeight"] = m_presetLookHeight;
	json["presetRadius"] = m_presetRadius;
	json["presetHeight"] = m_presetHeight;
	json["presetStartYawDeg"] = m_presetStartYawDeg;
	json["presetEndYawDeg"] = m_presetEndYawDeg;
	json["presetDuration"] = m_presetDuration;
	json["presetPointCount"] = m_presetPointCount;

	json["route"] = Json::array();
	for (const RoutePoint& point : m_route)
	{
		Json item;
		item["position"] = { point.position.x, point.position.y, point.position.z };
		item["lookAt"] = { point.lookAt.x, point.lookAt.y, point.lookAt.z };
		item["fovDeg"] = point.fovDeg;
		item["segmentSeconds"] = point.segmentSeconds;
		item["groupId"] = point.groupId;
		json["route"].push_back(std::move(item));
	}
}

void ECS::cmp_StageViewCamera::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	cameraPriority = json.value("cameraPriority", cameraPriority);
	LoadProjectionData(json, "baseFovDeg", "fovDeg");
	m_playOnSceneStart = json.value("playOnSceneStart", m_playOnSceneStart);
	m_loop = json.value("loop", m_loop);
	m_holdLastFrameAfterFinish = json.value("holdLastFrameAfterFinish", m_holdLastFrameAfterFinish);
	m_disableCameraWhenFinished = json.value("disableCameraWhenFinished", m_disableCameraWhenFinished);
	m_playbackSpeed = json.value("playbackSpeed", m_playbackSpeed);
	m_useSmoothStep = json.value("useSmoothStep", m_useSmoothStep);
	m_useEqualSpeedByDistance = json.value("useEqualSpeedByDistance", m_useEqualSpeedByDistance);
	m_equalSpeedTotalSeconds = json.value("equalSpeedTotalSeconds", m_equalSpeedTotalSeconds);
	m_allowSkip = json.value("allowSkip", m_allowSkip);
	m_skipKey = json.value("skipKey", m_skipKey);
	m_skipGuardSeconds = json.value("skipGuardSeconds", m_skipGuardSeconds);
	m_showSkipHint = json.value("showSkipHint", m_showSkipHint);
	m_skipHintText = json.value("skipHintText", m_skipHintText);
	m_skipSignalKey = json.value("skipSignalKey", m_skipSignalKey);
	m_emitFinishSignal = json.value("emitFinishSignal", m_emitFinishSignal);
	m_finishSignalKey = json.value("finishSignalKey", m_finishSignalKey);
	m_finishSignalTiming = std::clamp(json.value("finishSignalTiming", m_finishSignalTiming), 0, 1);

	auto loadVec3 = [](const Json& source, const char* key, DirectX::SimpleMath::Vector3& out)
	{
		if (!source.contains(key) || !source[key].is_array() || source[key].size() < 3) return;
		out.x = source[key][0].get<float>();
		out.y = source[key][1].get<float>();
		out.z = source[key][2].get<float>();
	};

	loadVec3(json, "presetCenter", m_presetCenter);
	m_presetLookHeight = json.value("presetLookHeight", m_presetLookHeight);
	m_presetRadius = json.value("presetRadius", m_presetRadius);
	m_presetHeight = json.value("presetHeight", m_presetHeight);
	m_presetStartYawDeg = json.value("presetStartYawDeg", m_presetStartYawDeg);
	m_presetEndYawDeg = json.value("presetEndYawDeg", m_presetEndYawDeg);
	m_presetDuration = json.value("presetDuration", m_presetDuration);
	m_presetPointCount = json.value("presetPointCount", m_presetPointCount);

	m_route.clear();
	const bool hasRouteArray = json.contains("route") && json["route"].is_array();
	if (hasRouteArray)
	{
		for (const auto& item : json["route"])
		{
			if (!item.is_object()) continue;
			RoutePoint point{};
			loadVec3(item, "position", point.position);
			loadVec3(item, "lookAt", point.lookAt);
			point.fovDeg = item.value("fovDeg", point.fovDeg);
			point.segmentSeconds = item.value("segmentSeconds", point.segmentSeconds);
			point.groupId = item.value("groupId", point.groupId);
			if (point.groupId < 0) point.groupId = 0;
			m_route.push_back(point);
		}
	}
	if (!hasRouteArray)
	{
		EnsureDefaultRoute();
	}
	ResetRuntime();
	if (m_playOnSceneStart)
	{
		enabled = true;
	}
}

namespace HRGen_cmp_StageViewCamera
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_StageViewCamera);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 1003;
	static constexpr ECS::Editor::ComponentCategory kCategory =
		ECS::Editor::ComponentCategory::Camera;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<cmp_StageViewCamera>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e))
		{
			w.Emplace<ECS::TransformComponent>(e);
		}

		if (!w.Has<cmp_StageViewCamera>(e))
		{
			w.Emplace<cmp_StageViewCamera>(e);
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<cmp_StageViewCamera>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<cmp_StageViewCamera>(e))
		{
			c->ExposeToEditor();
			c->DrawEditorPreviewControls(e, "cmp_StageViewCamera");
		}
	}
}

void Register_cmp_StageViewCamera(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_StageViewCamera,
		HRGen_cmp_StageViewCamera::kCategory,
		HRGen_cmp_StageViewCamera::kOrder,
		&HRGen_cmp_StageViewCamera::Has,
		&HRGen_cmp_StageViewCamera::Add,
		&HRGen_cmp_StageViewCamera::Remove,
		&HRGen_cmp_StageViewCamera::Draw);

	HOTRELOAD_REGISTER_ECS_COMPONENT_FACTORY_AUTO(cmp_StageViewCamera, HRGen_cmp_StageViewCamera::kOrder, ownerId);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_StageViewCamera::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_StageViewCamera::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
