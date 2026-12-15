#include "Pch.h"
#include "cmp_StageSelectDomeTransition.h"

#include "Framework/ECS/Components/Move/TransformComponent.h"


// ---- エディタ表示・保存/読込 ----

void ECS::cmp_StageSelectDomeTransition::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["mode"] = static_cast<int>(mode);
	json["carouselEntityName"] = carouselEntityName;

	Json list = Json::array();
	for (int i = 0; i < kMaxEntries; ++i)
	{
		const auto& d = destinations[static_cast<size_t>(i)];
		list.push_back({
			{"enabled", d.enabled},
			{"sceneKey", d.sceneKey},
			{"sceneJsonPath", d.sceneJsonPath},
			{"viewTitle", d.viewTitle},
			{"viewSubtitle", d.viewSubtitle},
			{"viewImagePath", d.viewImagePath}
		});
	}
	json["destinations"] = std::move(list);

	json["expandSeconds"] = expandSeconds;
	json["coverHoldSeconds"] = coverHoldSeconds;
	json["expandEase"] = expandEase;
	json["expandSpinDegrees"] = expandSpinDegrees;
	json["autoFitCoverage"] = autoFitCoverage;
	json["coverageSafety"] = coverageSafety;
	json["nearMargin"] = nearMargin;
	json["manualCoverRadius"] = manualCoverRadius;
	json["manualCoverDistance"] = manualCoverDistance;
	json["domeModelRadius"] = domeModelRadius;
	json["domeAimHeightRatio"] = domeAimHeightRatio;

	json["imageTakeoverStart"] = imageTakeoverStart;
	json["imageZoomPerSecond"] = imageZoomPerSecond;
	json["takeoverFlashStrength"] = takeoverFlashStrength;
	json["drawCoverOverlay"] = drawCoverOverlay;
	json["coverColor"] = Json::array({ coverColor.x, coverColor.y, coverColor.z, coverColor.w });
	json["coverOverlayStart"] = coverOverlayStart;

	json["stageViewSceneJsonPath"] = stageViewSceneJsonPath;
	json["stageViewMinSeconds"] = stageViewMinSeconds;
	json["stageViewOutSeconds"] = stageViewOutSeconds;
	json["asyncCpuLoad"] = asyncCpuLoad;

	json["stageViewInSeconds"] = stageViewInSeconds;
	json["driveStageViewImage"] = driveStageViewImage;
	json["stageViewAccentColor"] = Json::array({ stageViewAccentColor.x, stageViewAccentColor.y, stageViewAccentColor.z, stageViewAccentColor.w });
	json["showProgressBar"] = showProgressBar;
}

void ECS::cmp_StageSelectDomeTransition::LoadData(const Json& json)
{
	if (!json.is_object()) return;

	enabled = json.value("enabled", enabled);
	mode = static_cast<Mode>(json.value("mode", static_cast<int>(mode)));
	carouselEntityName = json.value("carouselEntityName", carouselEntityName);

	if (const auto it = json.find("destinations"); it != json.end() && it->is_array())
	{
		const size_t count = (std::min)(it->size(), destinations.size());
		for (size_t i = 0; i < count; ++i)
		{
			if (!(*it)[i].is_object()) continue;
			auto& d = destinations[i];
			d.enabled = (*it)[i].value("enabled", d.enabled);
			d.sceneKey = (*it)[i].value("sceneKey", d.sceneKey);
			d.sceneJsonPath = (*it)[i].value("sceneJsonPath", d.sceneJsonPath);
			d.viewTitle = (*it)[i].value("viewTitle", d.viewTitle);
			d.viewSubtitle = (*it)[i].value("viewSubtitle", d.viewSubtitle);
			d.viewImagePath = (*it)[i].value("viewImagePath", d.viewImagePath);
		}
	}

	expandSeconds = json.value("expandSeconds", expandSeconds);
	coverHoldSeconds = json.value("coverHoldSeconds", coverHoldSeconds);
	expandEase = json.value("expandEase", expandEase);
	expandSpinDegrees = json.value("expandSpinDegrees", expandSpinDegrees);
	autoFitCoverage = json.value("autoFitCoverage", autoFitCoverage);
	coverageSafety = json.value("coverageSafety", coverageSafety);
	nearMargin = json.value("nearMargin", nearMargin);
	manualCoverRadius = json.value("manualCoverRadius", manualCoverRadius);
	manualCoverDistance = json.value("manualCoverDistance", manualCoverDistance);
	domeModelRadius = json.value("domeModelRadius", domeModelRadius);
	domeAimHeightRatio = json.value("domeAimHeightRatio", domeAimHeightRatio);

	imageTakeoverStart = json.value("imageTakeoverStart", imageTakeoverStart);
	imageZoomPerSecond = json.value("imageZoomPerSecond", imageZoomPerSecond);
	takeoverFlashStrength = json.value("takeoverFlashStrength", takeoverFlashStrength);
	drawCoverOverlay = json.value("drawCoverOverlay", drawCoverOverlay);
	LoadColor(json, "coverColor", coverColor);
	coverOverlayStart = json.value("coverOverlayStart", coverOverlayStart);

	stageViewSceneJsonPath = json.value("stageViewSceneJsonPath", stageViewSceneJsonPath);
	stageViewMinSeconds = json.value("stageViewMinSeconds", stageViewMinSeconds);
	stageViewOutSeconds = json.value("stageViewOutSeconds", stageViewOutSeconds);
	asyncCpuLoad = json.value("asyncCpuLoad", asyncCpuLoad);

	stageViewInSeconds = json.value("stageViewInSeconds", stageViewInSeconds);
	driveStageViewImage = json.value("driveStageViewImage", driveStageViewImage);
	LoadColor(json, "stageViewAccentColor", stageViewAccentColor);
	showProgressBar = json.value("showProgressBar", showProgressBar);

	Sanitize();
	ResetRuntime();
}

void ECS::cmp_StageSelectDomeTransition::ExposeToEditor()
{
	Sanitize();

	ImGui::Checkbox("有効###Enabled", &enabled);

	int modeValue = static_cast<int>(mode);
	const char* modeNames[] = { "Select / ステージセレクト側", "StageView / ロード画面側" };
	if (ImGui::Combo("モード###Mode", &modeValue, modeNames, IM_ARRAYSIZE(modeNames)))
	{
		mode = static_cast<Mode>(std::clamp(modeValue, 0, 1));
		ResetRuntime();
	}

	if (mode == Mode::Select)
	{
		ImGui::TextDisabled("cmp_StageSelectCarouselと同じEntityへ置いてください。");
		ImGui::TextDisabled("Enterでドームがカメラへ迫り、画面を覆ってからロードへ進みます。");
		ImGui::InputText("カルーセルのEntity###Carousel Entity", &carouselEntityName);

		if (ImGui::TreeNodeEx("行き先 / Destinations", ImGuiTreeNodeFlags_DefaultOpen))
		{
			ImGui::TextDisabled("番号はCarouselのステージ番号と同じです。");
			for (int i = 0; i < kMaxEntries; ++i)
			{
				auto& d = destinations[static_cast<size_t>(i)];
				ImGui::PushID(i);
				char label[32]{};
				std::snprintf(label, sizeof(label), "ステージ%d", i + 1);
				if (ImGui::TreeNode(label))
				{
					ImGui::Checkbox("有効##Destination", &d.enabled);
					ImGui::InputText("シーンキー###Scene Key", &d.sceneKey);
					ImGui::InputText("シーンJSONパス###Scene JSON Path", &d.sceneJsonPath);
					ImGui::InputText("表示 Title###View Title", &d.viewTitle);
					ImGui::InputText("表示 Subtitle###View Subtitle", &d.viewSubtitle);
					ImGui::InputText("表示画像パス###View Image Path", &d.viewImagePath);
					ImGui::TreePop();
				}
				ImGui::PopID();
			}
			ImGui::TreePop();
		}

		if (ImGui::TreeNodeEx("拡大 / Expand", ImGuiTreeNodeFlags_DefaultOpen))
		{
			ImGui::DragFloat("展開にかける秒数###Expand Seconds", &expandSeconds, 0.01f, 0.05f, 10.0f, "%.2f");
			ImGui::DragFloat("覆う Hold 秒###Cover Hold Seconds", &coverHoldSeconds, 0.01f, 0.0f, 5.0f, "%.2f");
			const char* easeNames[] = { "線形", "滑らかな補間", "正弦補間", "指数的に加速" };
			ImGui::Combo("イージング###Ease", &expandEase, easeNames, IM_ARRAYSIZE(easeNames));
			ImGui::DragFloat("回転角（度）###Spin Degrees", &expandSpinDegrees, 1.0f, -3600.0f, 3600.0f, "%.0f");
			ImGui::TreePop();
		}

		if (ImGui::TreeNodeEx("覆い方 / Coverage", ImGuiTreeNodeFlags_DefaultOpen))
		{
			ImGui::Checkbox("自動合わせるカバレッジ###Auto Fit Coverage", &autoFitCoverage);
			if (autoFitCoverage)
			{
				ImGui::TextDisabled("カメラの画角とニアクリップから、画面を覆う半径と距離を計算します。");
				ImGui::DragFloat("カバー範囲の安全設定###Coverage Safety", &coverageSafety, 0.01f, 1.0f, 2.0f, "%.2f");
				ImGui::DragFloat("近距離の余白###Near Margin", &nearMargin, 0.05f, 1.05f, 20.0f, "%.2f");
			}
			else
			{
				ImGui::DragFloat("手動で覆う半径###Manual Cover Radius", &manualCoverRadius, 0.05f, 0.01f, 1000.0f, "%.2f");
				ImGui::DragFloat("手動覆う距離###Manual Cover Distance", &manualCoverDistance, 0.05f, 0.02f, 1000.0f, "%.2f");
			}
			ImGui::DragFloat("ドームモデル半径###Dome Model Radius", &domeModelRadius, 0.01f, 0.0f, 1000.0f, "%.3f");
			ImGui::TextDisabled("0ならモデルの境界球から自動で取ります。");
			ImGui::DragFloat("ドーム Aim 高さ比率###Dome Aim Height Ratio", &domeAimHeightRatio, 0.01f, -2.0f, 2.0f, "%.2f");
			ImGui::TextDisabled("半球ドームの原点は底です。0.5前後にすると画面の中心で覆えます。");
			ImGui::TreePop();
		}

		if (ImGui::TreeNodeEx("絵を張る / Image Takeover", ImGuiTreeNodeFlags_DefaultOpen))
		{
			ImGui::DragFloat("Takeover 開始###Takeover Start", &imageTakeoverStart, 0.01f, 0.0f, 0.99f, "%.2f");
			ImGui::DragFloat("毎秒ズーム量###Zoom Per Second", &imageZoomPerSecond, 0.001f, 0.0f, 1.0f, "%.3f");
			ImGui::DragFloat("Flash 強度###Flash Strength", &takeoverFlashStrength, 0.01f, 0.0f, 1.0f, "%.2f");
			ImGui::TextDisabled("水晶の絵が、白い光と一緒に画面いっぱいに張られます。");
			ImGui::TreePop();
		}

		if (ImGui::TreeNodeEx("覆い / Cover Overlay（旧）", ImGuiTreeNodeFlags_DefaultOpen))
		{
			ImGui::Checkbox("描画覆うオーバーレイ###Draw Cover Overlay", &drawCoverOverlay);
			ImGui::ColorEdit4("覆う色###Cover Color", &coverColor.x);
			ImGui::DragFloat("オーバーレイ開始###Overlay Start", &coverOverlayStart, 0.01f, 0.0f, 1.0f, "%.2f");
			ImGui::TextDisabled("ドームが完全な球でなくても、ここで画面を閉じ切ります。");
			ImGui::TreePop();
		}

		if (ImGui::TreeNodeEx("ロード / Stage View", ImGuiTreeNodeFlags_DefaultOpen))
		{
			ImGui::InputText("ステージ表示シーン JSON###Stage View Scene JSON", &stageViewSceneJsonPath);
			ImGui::DragFloat("ステージ表示最小秒###Stage View Min Seconds", &stageViewMinSeconds, 0.05f, 0.0f, 30.0f, "%.2f");
			ImGui::DragFloat("ステージ表示外秒###Stage View Out Seconds", &stageViewOutSeconds, 0.01f, 0.05f, 10.0f, "%.2f");
			ImGui::Checkbox("Async CPU 読み込み###Async CPU Load", &asyncCpuLoad);
			ImGui::TreePop();
		}

		ImGui::Separator();
		ImGui::Text("ステップ: %s", runtimeStatus.c_str());
		ImGui::Text("進行度: %.2f", runtimeProgress);
		if (ImGui::Button("Runtimeをリセット###Reset Runtime")) ResetRuntime();
	}
	else
	{
		ImGui::TextDisabled("ロード演出World(lod_*.json)のルートへ置いてください。");
		ImGui::TextDisabled("ステージ名はSelect側から受け取ります。");
		ImGui::DragFloat("ステージ表示中秒###Stage View In Seconds", &stageViewInSeconds, 0.01f, 0.0f, 10.0f, "%.2f");
		ImGui::Checkbox("動かすステージ表示画像###Drive Stage View Image", &driveStageViewImage);
		ImGui::TextDisabled("同じEntityのcmp_SpriteRendererへ、決定したステージの絵を敷きます。");
		ImGui::ColorEdit4("Accent 色###Accent Color", &stageViewAccentColor.x);
		ImGui::Checkbox("進捗バーを表示###Show Progress Bar", &showProgressBar);

		ImGui::Separator();
		ImGui::Text("画面アルファ: %.2f", runtimeViewAlpha);
		ImGui::Text("画像: %s", runtimeImageActive ? "敷いている" : "なし");
		if (ImGui::Button("Runtimeをリセット###Reset Runtime")) ResetRuntime();
	}

	Sanitize();
}

namespace HRGen_cmp_StageSelectDomeTransition
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_StageSelectDomeTransition);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 1008;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Gameplay;

	static bool Has(ECS::World& world, ECS::Entity entity)
	{
		return world.Has<cmp_StageSelectDomeTransition>(entity);
	}

	static void Add(ECS::World& world, ECS::Entity entity)
	{
		if (!world.Has<ECS::TransformComponent>(entity))
		{
			world.Emplace<ECS::TransformComponent>(entity);
		}
		if (!world.Has<cmp_StageSelectDomeTransition>(entity))
		{
			world.Emplace<cmp_StageSelectDomeTransition>(entity);
		}
	}

	static void Remove(ECS::World& world, ECS::Entity entity)
	{
		world.Remove<cmp_StageSelectDomeTransition>(entity);
	}

	static void Draw(ECS::World& world, ECS::Entity entity)
	{
		if (auto* component = world.Get<cmp_StageSelectDomeTransition>(entity))
		{
			component->ExposeToEditor();
		}
	}
}

void Register_cmp_StageSelectDomeTransition(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_StageSelectDomeTransition,
		HRGen_cmp_StageSelectDomeTransition::kCategory,
		HRGen_cmp_StageSelectDomeTransition::kOrder,
		&HRGen_cmp_StageSelectDomeTransition::Has,
		&HRGen_cmp_StageSelectDomeTransition::Add,
		&HRGen_cmp_StageSelectDomeTransition::Remove,
		&HRGen_cmp_StageSelectDomeTransition::Draw);

	HOTRELOAD_REGISTER_ECS_COMPONENT_FACTORY_AUTO(cmp_StageSelectDomeTransition, HRGen_cmp_StageSelectDomeTransition::kOrder, ownerId);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_StageSelectDomeTransition::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_StageSelectDomeTransition::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
