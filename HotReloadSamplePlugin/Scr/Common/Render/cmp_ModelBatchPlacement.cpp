#include "Pch.h"
#include "Scr/Common/Render/cmp_ModelBatchPlacement.h"

// ---- エディタ表示・保存/読込 ----

void ECS::ModelBatchPlacement::SaveData(Json& json) const
{
	json["batch_mode"] = static_cast<int>(mode);
	json["batch_countX"] = countX;
	json["batch_countZ"] = countZ;
	json["batch_spacingX"] = spacingX;
	json["batch_spacingZ"] = spacingZ;
	json["batch_offsetY"] = offsetY;
	json["batch_centerPlacement"] = centerPlacement;
	json["batch_gridScatter"] = gridScatter;
	json["batch_gridHeightJitter"] = gridHeightJitter;
	json["batch_gridScaleJitter"] = gridScaleJitter;
	json["batch_gridYawJitterDeg"] = gridYawJitterDeg;
	json["batch_gridSeed"] = gridSeed;
	json["batch_randomCount"] = randomCount;
	json["batch_randomUseDensity"] = randomUseDensity;
	json["batch_randomDensity"] = randomDensity;
	json["batch_randomSizeX"] = randomSizeX;
	json["batch_randomSizeZ"] = randomSizeZ;
	json["batch_randomizeScale"] = randomizeScale;
	json["batch_randomMinScale"] = randomMinScale;
	json["batch_randomMaxScale"] = randomMaxScale;
	json["batch_randomizeRotation"] = randomizeRotation;
	json["batch_randomYawMinDeg"] = randomYawMinDeg;
	json["batch_randomYawMaxDeg"] = randomYawMaxDeg;
	json["batch_randomSeed"] = randomSeed;
	json["batch_circleCount"] = circleCount;
	json["batch_circleUseDensity"] = circleUseDensity;
	json["batch_circleDensity"] = circleDensity;
	json["batch_circleRadius"] = circleRadius;
	json["batch_circleInnerRadius"] = circleInnerRadius;
	json["batch_circleRandomFill"] = circleRandomFill;
	json["batch_circleScatter"] = circleScatter;
	json["batch_circleHeightJitter"] = circleHeightJitter;
	json["batch_circleMinScale"] = circleMinScale;
	json["batch_circleMaxScale"] = circleMaxScale;
	json["batch_circleYawMinDeg"] = circleYawMinDeg;
	json["batch_circleYawMaxDeg"] = circleYawMaxDeg;
	json["batch_circleSeed"] = circleSeed;
	json["batch_pathClosed"] = pathClosed;
	json["batch_pathSpacing"] = pathSpacing;
	json["batch_pathYawOffsetDeg"] = pathYawOffsetDeg;
	json["batch_pathInstanceScale"] = { pathInstanceScale.x, pathInstanceScale.y, pathInstanceScale.z };
	json["batch_pathFitToSegment"] = pathFitToSegment;
	json["batch_pathLongAxisIsX"] = pathLongAxisIsX;
	json["batch_pathOverlap"] = pathOverlap;
	Json pathArray = Json::array();
	for (const auto& p : pathPoints) pathArray.push_back({ p.x, p.y, p.z });
	json["batch_pathPoints"] = pathArray;
	json["batch_instanceScale"] = instanceScale;
	json["batch_drawInEditor"] = drawInEditor;
	json["batch_chunkSize"] = chunkSize;
	json["batch_enableChunkCulling"] = enableChunkCulling;
	json["batch_enableDistanceCulling"] = enableDistanceCulling;
	json["batch_maxDrawDistance"] = maxDrawDistance;
	json["batch_autoChunkSizeForLargeBatch"] = autoChunkSizeForLargeBatch;
	json["batch_largeBatchMinChunkSize"] = largeBatchMinChunkSize;
	json["batch_runtimeFreezeGuard"] = runtimeFreezeGuard;
	json["batch_runtimeMaxInstancesPerFrame"] = runtimeMaxInstancesPerFrame;
	json["batch_runtimeMaxInstancesPerDraw"] = runtimeMaxInstancesPerDraw;
	json["batch_heavyBatchThreshold"] = heavyBatchThreshold;
	json["batch_skipShadowPassWhenHeavy"] = skipShadowPassWhenHeavy;
	json["batch_skipVelocityPassWhenHeavy"] = skipVelocityPassWhenHeavy;
	json["batch_editorPreviewLimitEnabled"] = editorPreviewLimitEnabled;
	json["batch_editorMaxInstancesPerFrame"] = editorMaxInstancesPerFrame;

	if (mode == Mode::Manual || !manualInstances.empty())
	{
		Json arr = Json::array();
		for (const auto& inst : manualInstances)
		{
			Json j;
			j["p"] = { inst.position.x, inst.position.y, inst.position.z };
			j["r"] = { inst.rotationDeg.x, inst.rotationDeg.y, inst.rotationDeg.z };
			j["s"] = { inst.scale.x, inst.scale.y, inst.scale.z };
			arr.push_back(j);
		}
		json["batch_manualInstances"] = arr;
	}

	if (!generatedInstanceOverrides.empty())
	{
		Json arr = Json::array();
		for (const auto& edit : generatedInstanceOverrides)
		{
			Json j;
			j["i"] = edit.sourceIndex;
			j["p"] = { edit.instance.position.x, edit.instance.position.y, edit.instance.position.z };
			j["r"] = { edit.instance.rotationDeg.x, edit.instance.rotationDeg.y, edit.instance.rotationDeg.z };
			j["s"] = { edit.instance.scale.x, edit.instance.scale.y, edit.instance.scale.z };
			arr.push_back(j);
		}
		json["batch_generatedInstanceOverrides"] = arr;
	}

	if (!deletedGeneratedInstanceIndices.empty())
	{
		json["batch_deletedGeneratedInstanceIndices"] = deletedGeneratedInstanceIndices;
	}
}

namespace
{
	// {"p":[x,y,z], "r":[..], "s":[..]} 形式の位置・回転(度)・拡縮。無い成分は既定値のまま。
	void ReadPlacementInstance(const Json& j, ECS::ModelBatchPlacement::Instance& inst)
	{
		const auto read3 = [&](const char* key, DirectX::XMFLOAT3& out)
		{
			auto it = j.find(key);
			if (it == j.end() || !it->is_array() || it->size() < 3) return;
			out.x = (*it)[0].get<float>();
			out.y = (*it)[1].get<float>();
			out.z = (*it)[2].get<float>();
		};
		read3("p", inst.position);
		read3("r", inst.rotationDeg);
		read3("s", inst.scale);
	}

	// 生成配置の通し番号として有効か。
	bool IsValidGeneratedIndex(int sourceIndex)
	{
		return sourceIndex >= 0 && sourceIndex < 200000;
	}
}

void ECS::ModelBatchPlacement::LoadData(const Json& json)
{
	mode = static_cast<Mode>(std::clamp(json.value("batch_mode", static_cast<int>(mode)), 0, 4));
	LoadGeneratorSettings(json);
	LoadPerformanceSettings(json);
	SanitizeSettings();

	if (GetInstanceCount() >= 1024u)
	{
		// コピー前の対策zipで保存された大きすぎるチャンクを自動で安全値へ戻す。
		if (chunkSize > 512) chunkSize = 512;
		if (largeBatchMinChunkSize >= 1024) largeBatchMinChunkSize = 256;
	}
	LoadInstanceEdits(json);
	MarkBatchDirty();
}

// Grid / Random Area / Circle / Path の各生成設定。
void ECS::ModelBatchPlacement::LoadGeneratorSettings(const Json& json)
{
	countX = json.value("batch_countX", countX);
	countZ = json.value("batch_countZ", countZ);
	spacingX = json.value("batch_spacingX", spacingX);
	spacingZ = json.value("batch_spacingZ", spacingZ);
	offsetY = json.value("batch_offsetY", offsetY);
	centerPlacement = json.value("batch_centerPlacement", centerPlacement);
	gridScatter = json.value("batch_gridScatter", gridScatter);
	gridHeightJitter = json.value("batch_gridHeightJitter", gridHeightJitter);
	gridScaleJitter = json.value("batch_gridScaleJitter", gridScaleJitter);
	gridYawJitterDeg = json.value("batch_gridYawJitterDeg", gridYawJitterDeg);
	gridSeed = json.value("batch_gridSeed", gridSeed);

	randomCount = json.value("batch_randomCount", randomCount);
	randomUseDensity = json.value("batch_randomUseDensity", randomUseDensity);
	randomDensity = json.value("batch_randomDensity", randomDensity);
	randomSizeX = json.value("batch_randomSizeX", randomSizeX);
	randomSizeZ = json.value("batch_randomSizeZ", randomSizeZ);
	// 旧SceneはRandom AreaでScale/Yawが常時ランダムだった。
	// 新しいトグルが無いデータはOFFとして読み、勝手に大きさや向きが崩れない状態へ移行する。
	randomizeScale = json.value("batch_randomizeScale", false);
	randomMinScale = json.value("batch_randomMinScale", randomMinScale);
	randomMaxScale = json.value("batch_randomMaxScale", randomMaxScale);
	randomizeRotation = json.value("batch_randomizeRotation", false);
	randomYawMinDeg = json.value("batch_randomYawMinDeg", randomYawMinDeg);
	randomYawMaxDeg = json.value("batch_randomYawMaxDeg", randomYawMaxDeg);
	randomSeed = json.value("batch_randomSeed", randomSeed);

	circleCount = json.value("batch_circleCount", circleCount);
	circleUseDensity = json.value("batch_circleUseDensity", circleUseDensity);
	circleDensity = json.value("batch_circleDensity", circleDensity);
	circleRadius = json.value("batch_circleRadius", circleRadius);
	circleInnerRadius = json.value("batch_circleInnerRadius", circleInnerRadius);
	circleRandomFill = json.value("batch_circleRandomFill", circleRandomFill);
	circleScatter = json.value("batch_circleScatter", circleScatter);
	circleHeightJitter = json.value("batch_circleHeightJitter", circleHeightJitter);
	circleMinScale = json.value("batch_circleMinScale", circleMinScale);
	circleMaxScale = json.value("batch_circleMaxScale", circleMaxScale);
	circleYawMinDeg = json.value("batch_circleYawMinDeg", circleYawMinDeg);
	circleYawMaxDeg = json.value("batch_circleYawMaxDeg", circleYawMaxDeg);
	circleSeed = json.value("batch_circleSeed", circleSeed);

	pathClosed = json.value("batch_pathClosed", pathClosed);
	pathSpacing = json.value("batch_pathSpacing", pathSpacing);
	pathYawOffsetDeg = json.value("batch_pathYawOffsetDeg", pathYawOffsetDeg);
	pathFitToSegment = json.value("batch_pathFitToSegment", pathFitToSegment);
	pathLongAxisIsX = json.value("batch_pathLongAxisIsX", pathLongAxisIsX);
	pathOverlap = json.value("batch_pathOverlap", pathOverlap);
	if (auto it = json.find("batch_pathInstanceScale"); it != json.end() && it->is_array() && it->size() >= 3)
		pathInstanceScale = DirectX::XMFLOAT3((*it)[0].get<float>(), (*it)[1].get<float>(), (*it)[2].get<float>());
	if (auto it = json.find("batch_pathPoints"); it != json.end() && it->is_array())
	{
		pathPoints.clear();
		for (const auto& point : *it)
		{
			if (!point.is_array() || point.size() < 3) continue;
			pathPoints.emplace_back(point[0].get<float>(), point[1].get<float>(), point[2].get<float>());
			if (pathPoints.size() >= 4096u) break;
		}
	}
	instanceScale = json.value("batch_instanceScale", instanceScale);
}

// 描画分割・カリング・固まり対策の上限。
void ECS::ModelBatchPlacement::LoadPerformanceSettings(const Json& json)
{
	drawInEditor = json.value("batch_drawInEditor", drawInEditor);
	chunkSize = json.value("batch_chunkSize", chunkSize);
	enableChunkCulling = json.value("batch_enableChunkCulling", enableChunkCulling);
	enableDistanceCulling = json.value("batch_enableDistanceCulling", enableDistanceCulling);
	maxDrawDistance = json.value("batch_maxDrawDistance", maxDrawDistance);
	autoChunkSizeForLargeBatch = json.value("batch_autoChunkSizeForLargeBatch", autoChunkSizeForLargeBatch);
	largeBatchMinChunkSize = json.value("batch_largeBatchMinChunkSize", largeBatchMinChunkSize);
	runtimeFreezeGuard = json.value("batch_runtimeFreezeGuard", runtimeFreezeGuard);
	runtimeMaxInstancesPerFrame = json.value("batch_runtimeMaxInstancesPerFrame", runtimeMaxInstancesPerFrame);
	runtimeMaxInstancesPerDraw = json.value("batch_runtimeMaxInstancesPerDraw", runtimeMaxInstancesPerDraw);
	heavyBatchThreshold = json.value("batch_heavyBatchThreshold", heavyBatchThreshold);
	skipShadowPassWhenHeavy = json.value("batch_skipShadowPassWhenHeavy", skipShadowPassWhenHeavy);
	skipVelocityPassWhenHeavy = json.value("batch_skipVelocityPassWhenHeavy", skipVelocityPassWhenHeavy);
	editorPreviewLimitEnabled = json.value("batch_editorPreviewLimitEnabled", editorPreviewLimitEnabled);
	editorMaxInstancesPerFrame = json.value("batch_editorMaxInstancesPerFrame", editorMaxInstancesPerFrame);
	// 以前の固まり対策zipでは既定値が 512 / 128 だったため、
	// そのまま保存されているSceneを読むと大量配置が欠けて見える。
	// 古い小さすぎる値だけ、新しい安全既定値へ自動移行する。
	if (json.contains("batch_runtimeMaxInstancesPerFrame") && runtimeMaxInstancesPerFrame > 0 && runtimeMaxInstancesPerFrame <= 512)
		runtimeMaxInstancesPerFrame = 0;
	if (json.contains("batch_runtimeMaxInstancesPerDraw") && runtimeMaxInstancesPerDraw > 0 && runtimeMaxInstancesPerDraw <= 128)
		runtimeMaxInstancesPerDraw = 512;
}

// 手置き・生成配置の個別編集・削除した生成配置。
void ECS::ModelBatchPlacement::LoadInstanceEdits(const Json& json)
{
	manualInstances.clear();
	if (auto it = json.find("batch_manualInstances"); it != json.end() && it->is_array())
	{
		manualInstances.reserve(it->size());
		for (const auto& j : *it)
		{
			Instance inst{};
			ReadPlacementInstance(j, inst);
			manualInstances.push_back(SanitizeInstance(inst));
		}
	}

	generatedInstanceOverrides.clear();
	if (auto it = json.find("batch_generatedInstanceOverrides"); it != json.end() && it->is_array())
	{
		for (const auto& j : *it)
		{
			const int sourceIndex = j.value("i", -1);
			if (!IsValidGeneratedIndex(sourceIndex)) continue;
			Instance inst{};
			ReadPlacementInstance(j, inst);
			generatedInstanceOverrides.push_back(GeneratedInstanceOverride{ static_cast<uint32_t>(sourceIndex), SanitizeInstance(inst) });
		}
	}

	deletedGeneratedInstanceIndices.clear();
	if (auto it = json.find("batch_deletedGeneratedInstanceIndices"); it != json.end() && it->is_array())
	{
		for (const auto& j : *it)
		{
			if (!j.is_number_integer() && !j.is_number_unsigned()) continue;
			const int sourceIndex = j.get<int>();
			if (IsValidGeneratedIndex(sourceIndex)) deletedGeneratedInstanceIndices.push_back(static_cast<uint32_t>(sourceIndex));
		}
		std::sort(deletedGeneratedInstanceIndices.begin(), deletedGeneratedInstanceIndices.end());
		deletedGeneratedInstanceIndices.erase(
			std::unique(deletedGeneratedInstanceIndices.begin(), deletedGeneratedInstanceIndices.end()),
			deletedGeneratedInstanceIndices.end());
	}
}

// 読み込んだ値・エディタで編集した値を、安全な範囲へ収める。
void ECS::ModelBatchPlacement::SanitizeSettings()
{
	countX = std::clamp(countX, 0, 200000);
	countZ = std::clamp(countZ, 0, 200000);
	randomCount = std::clamp(randomCount, 0, 200000);
	circleCount = std::clamp(circleCount, 0, 200000);
	spacingX = SafeFloat(spacingX, 2.0f, -100000.0f, 100000.0f);
	spacingZ = SafeFloat(spacingZ, 2.0f, -100000.0f, 100000.0f);
	offsetY = SafeFloat(offsetY, 0.0f, -100000.0f, 100000.0f);
	gridScatter = SafeFloat(gridScatter, 0.0f, 0.0f, 1.0f);
	gridHeightJitter = SafeFloat(gridHeightJitter, 0.0f, 0.0f, 100000.0f);
	gridScaleJitter = SafeFloat(gridScaleJitter, 0.0f, 0.0f, 100.0f);
	gridYawJitterDeg = SafeFloat(gridYawJitterDeg, 0.0f, 0.0f, 360000.0f);
	randomSizeX = SafeFloat(randomSizeX, 80.0f, 0.0f, 1000000.0f);
	randomSizeZ = SafeFloat(randomSizeZ, 80.0f, 0.0f, 1000000.0f);
	randomMinScale = SafeFloat(randomMinScale, 0.85f, 0.0001f, 10000.0f);
	randomMaxScale = SafeFloat(randomMaxScale, 1.20f, 0.0001f, 10000.0f);
	randomDensity = SafeFloat(randomDensity, 0.15f, 0.0f, 100000.0f);
	randomYawMinDeg = SafeFloat(randomYawMinDeg, 0.0f, -360000.0f, 360000.0f);
	randomYawMaxDeg = SafeFloat(randomYawMaxDeg, 360.0f, -360000.0f, 360000.0f);
	circleDensity = SafeFloat(circleDensity, 0.20f, 0.0f, 100000.0f);
	circleRadius = SafeFloat(circleRadius, 40.0f, 0.0f, 1000000.0f);
	circleInnerRadius = std::clamp(SafeFloat(circleInnerRadius, 0.0f, 0.0f, 1000000.0f), 0.0f, circleRadius);
	circleScatter = SafeFloat(circleScatter, 0.35f, 0.0f, 1.0f);
	circleHeightJitter = SafeFloat(circleHeightJitter, 0.0f, 0.0f, 100000.0f);
	circleMinScale = SafeFloat(circleMinScale, 0.85f, 0.0001f, 10000.0f);
	circleMaxScale = SafeFloat(circleMaxScale, 1.20f, 0.0001f, 10000.0f);
	circleYawMinDeg = SafeFloat(circleYawMinDeg, 0.0f, -360000.0f, 360000.0f);
	circleYawMaxDeg = SafeFloat(circleYawMaxDeg, 360.0f, -360000.0f, 360000.0f);
	instanceScale = SafeFloat(instanceScale, 1.0f, 0.0001f, 10000.0f);
	maxDrawDistance = SafeFloat(maxDrawDistance, 0.0f, 0.0f, 1000000.0f);
	chunkSize = std::clamp(chunkSize, 16, 8192);
	largeBatchMinChunkSize = std::clamp(largeBatchMinChunkSize, 64, 8192);
	runtimeMaxInstancesPerFrame = std::clamp(runtimeMaxInstancesPerFrame, 0, 200000);
	runtimeMaxInstancesPerDraw = std::clamp(runtimeMaxInstancesPerDraw, 0, 8192);
	heavyBatchThreshold = std::clamp(heavyBatchThreshold, 1, 200000);
	editorMaxInstancesPerFrame = std::clamp(editorMaxInstancesPerFrame, 0, 200000);
}

void ECS::ModelBatchPlacement::ExposeToEditor()
{
	bool dirty = false;
	const char* modeNames[] = { "格子配置", "手動配置", "範囲内ランダム", "円／リング配置", "経路／柵／壁に沿って配置" };
	int modeValue = static_cast<int>(mode);
	if (ImGui::Combo("配置モード###Placement Mode", &modeValue, modeNames, 5))
	{
		mode = static_cast<Mode>(modeValue);
		// Source index meanings differ between Grid / Random / Circle.
		// Do not leak sparse edits from the previous generated layout into another mode.
		generatedInstanceOverrides.clear();
		deletedGeneratedInstanceIndices.clear();
		m_editorSelected = -1;
		dirty = true;
	}

	EditorPlacement_Common(dirty);
	EditorPlacement_PerformanceGuard(dirty);
	switch (mode)
	{
	case Mode::Grid: EditorPlacement_Grid(dirty); break;
	case Mode::RandomArea: EditorPlacement_RandomArea(dirty); break;
	case Mode::Circle: EditorPlacement_Circle(dirty); break;
	case Mode::Path: EditorPlacement_Path(dirty); break;
	default: EditorPlacement_Manual(dirty); break;
	}
	EditorPlacement_GeneratedEdits(dirty);

	if (dirty)
	{
		SanitizeSettings();
		MarkBatchDirty();
	}

	if (ImGui::Button("配置キャッシュを再生成###Rebuild Placement Cache"))
	{
		MarkBatchDirty();
		EnsureLocalWorlds();
	}
	ImGui::SameLine();
	ImGui::Text("インスタンス: %zu  チャンク: %zu", EnsureLocalWorlds().size(), EnsureChunks().size());
	if (GetInstanceCount() >= 200000u)
	{
		ImGui::TextWrapped("負荷対策のため、インスタンス数はComponentあたり最大200000に制限します。");
	}
}

bool ECS::ModelBatchPlacement::DragSeed(const char* label, uint32_t& seed)
{
	int value = static_cast<int>(std::min<uint32_t>(seed, 2147483647u));
	if (!ImGui::DragInt(label, &value, 1.0f, 0, 2147483647)) return false;
	seed = static_cast<uint32_t>(std::max(0, value));
	return true;
}

// 生成配置を Manual の配置一覧へ焼き込む。焼き込みは自前で再構築するので、このフレームの dirty は捨てる。
void ECS::ModelBatchPlacement::DrawBakeToManualButton(const char* label, bool& dirty)
{
	if (!ImGui::Button(label)) return;
	BakeCurrentToManual();
	dirty = false;
}

void ECS::ModelBatchPlacement::EditorPlacement_Common(bool& dirty)
{
	dirty |= ImGui::DragFloat("全体インスタンス拡大率###Global Instance Scale", &instanceScale, 0.01f, 0.0001f, 10000.0f, "%.3f");
	dirty |= ImGui::DragFloat("オフセット Y###Offset Y", &offsetY, 0.05f, -10000.0f, 10000.0f, "%.3f");
	ImGui::Checkbox("描画中エディタ###Draw In Editor", &drawInEditor);
	dirty |= ImGui::Checkbox("チャンクカリング###Chunk Culling", &enableChunkCulling);
	dirty |= ImGui::Checkbox("距離カリング###Distance Culling", &enableDistanceCulling);
	if (enableDistanceCulling)
	{
		dirty |= ImGui::DragFloat("最大描画距離 (0=自動)###Max Draw Distance (0=Auto)", &maxDrawDistance, 5.0f, 0.0f, 1000000.0f, "%.1f");
		ImGui::TextDisabled("0ではモデル半径から安全側の描画距離を自動決定し、Instance単位で距離カリングします。");
	}
	dirty |= ImGui::DragInt("チャンクサイズ###Chunk Size", &chunkSize, 1.0f, 16, 8192);
	dirty |= ImGui::Checkbox("自動大きいバッチチャンク###Auto Large Batch Chunk", &autoChunkSizeForLargeBatch);
	if (autoChunkSizeForLargeBatch)
	{
		dirty |= ImGui::DragInt("大きいバッチ最小チャンク###Large Batch Min Chunk", &largeBatchMinChunkSize, 16.0f, 256, 8192);
		ImGui::TextDisabled("大量描画時はチャンクを粗くしてDrawCall/カリング判定を減らします。");
	}
}

void ECS::ModelBatchPlacement::EditorPlacement_PerformanceGuard(bool& dirty)
{
	if (!ImGui::TreeNodeEx("バッチ Performance 保護###Batch Performance Guard", ImGuiTreeNodeFlags_DefaultOpen)) return;
	dirty |= ImGui::Checkbox("高負荷時のバッチ保護を有効化###Enable Heavy Batch Guard", &runtimeFreezeGuard);
	dirty |= ImGui::DragInt("高負荷バッチしきい値###Heavy Batch Threshold", &heavyBatchThreshold, 64.0f, 1, 200000);
	dirty |= ImGui::Checkbox("スキップ影時高負荷###Skip Shadow When Heavy", &skipShadowPassWhenHeavy);
	dirty |= ImGui::Checkbox("スキップ Velocity 時高負荷###Skip Velocity When Heavy", &skipVelocityPassWhenHeavy);
	dirty |= ImGui::DragInt("実行時最大インスタンス / フレーム###Runtime Max Instances / Frame", &runtimeMaxInstancesPerFrame, 128.0f, 0, 200000);
	dirty |= ImGui::DragInt("最大インスタンス / 描画###Max Instances / Draw", &runtimeMaxInstancesPerDraw, 64.0f, 0, 8192);
	dirty |= ImGui::Checkbox("エディタプレビュー 上限###Editor Preview Limit", &editorPreviewLimitEnabled);
	if (editorPreviewLimitEnabled)
	{
		dirty |= ImGui::DragInt("エディタ最大インスタンス / フレーム###Editor Max Instances / Frame", &editorMaxInstancesPerFrame, 128.0f, 0, 200000);
	}
	ImGui::TextDisabled("0は無制限です。重い大量配置では影/Velocityを抜き、Editorは表示数を抑えて操作不能を避けます。");
	ImGui::TreePop();
}

void ECS::ModelBatchPlacement::EditorPlacement_Grid(bool& dirty)
{
	dirty |= ImGui::DragInt("数 X###Count X", &countX, 1.0f, 0, 100000);
	dirty |= ImGui::DragInt("数 Z###Count Z", &countZ, 1.0f, 0, 100000);
	dirty |= ImGui::DragFloat("X方向の間隔###Spacing X", &spacingX, 0.05f, -10000.0f, 10000.0f, "%.3f");
	dirty |= ImGui::DragFloat("Z方向の間隔###Spacing Z", &spacingZ, 0.05f, -10000.0f, 10000.0f, "%.3f");
	dirty |= ImGui::Checkbox("中央配置###Center Placement", &centerPlacement);
	if (ImGui::TreeNodeEx("格子状配置###Grid Scatter", ImGuiTreeNodeFlags_DefaultOpen))
	{
		dirty |= ImGui::DragFloat("散布量###Scatter Amount", &gridScatter, 0.01f, 0.0f, 1.0f, "%.2f");
		dirty |= ImGui::DragFloat("高さジッター###Height Jitter", &gridHeightJitter, 0.01f, 0.0f, 10000.0f, "%.3f");
		dirty |= ImGui::DragFloat("拡大率ジッター###Scale Jitter", &gridScaleJitter, 0.01f, 0.0f, 10.0f, "%.3f");
		dirty |= ImGui::DragFloat("Yaw ジッター 度###Yaw Jitter Deg", &gridYawJitterDeg, 1.0f, 0.0f, 3600.0f, "%.1f");
		dirty |= DragSeed("Grid Seed", gridSeed);
		ImGui::TextDisabled("Scatter 0で格子配置、値を上げるほど位置・回転・大きさが自然に崩れます。");
		ImGui::TreePop();
	}
	DrawBakeToManualButton("Bake Grid To Manual", dirty);
}

void ECS::ModelBatchPlacement::EditorPlacement_RandomArea(bool& dirty)
{
	if (ImGui::TreeNodeEx("ランダム配置：範囲###Random Area - Placement Range", ImGuiTreeNodeFlags_DefaultOpen))
	{
		dirty |= ImGui::DragFloat("領域幅 X###Area Width X", &randomSizeX, 0.5f, 0.0f, 100000.0f, "%.2f");
		dirty |= ImGui::DragFloat("領域深さ Z###Area Depth Z", &randomSizeZ, 0.5f, 0.0f, 100000.0f, "%.2f");
		const float halfX = 0.5f * std::max(0.0f, randomSizeX);
		const float halfZ = 0.5f * std::max(0.0f, randomSizeZ);
		ImGui::TextDisabled("Entityを中心に X %.2f ～ %.2f / Z %.2f ～ %.2f の範囲へ生成します。", -halfX, halfX, -halfZ, halfZ);
		ImGui::TreePop();
	}

	if (ImGui::TreeNodeEx("ランダム配置：数・密度###Random Area - Amount / Density", ImGuiTreeNodeFlags_DefaultOpen))
	{
		const char* amountModes[] = { "固定個数", "密度" };
		int amountMode = randomUseDensity ? 1 : 0;
		if (ImGui::Combo("量モード###Amount Mode", &amountMode, amountModes, 2))
		{
			randomUseDensity = (amountMode == 1);
			dirty = true;
		}
		if (randomUseDensity)
		{
			dirty |= ImGui::DragFloat("密度 (インスタンス / Unit^2)###Density (Instances / Unit^2)", &randomDensity, 0.01f, 0.0f, 1000.0f, "%.4f");
			ImGui::TextDisabled("範囲を広げると、同じ密度を保つため生成数も自動で増えます。");
		}
		else
		{
			dirty |= ImGui::DragInt("インスタンス数###Instance Count", &randomCount, 1.0f, 0, 200000);
		}
		ImGui::Text("生成インスタンス数: %u", ResolveRandomAreaCount());
		ImGui::TreePop();
	}

	if (ImGui::TreeNodeEx("ランダム配置：ばらつき###Random Area - Random Variation", ImGuiTreeNodeFlags_DefaultOpen))
	{
		dirty |= ImGui::Checkbox("ランダム化拡大率###Randomize Scale", &randomizeScale);
		if (randomizeScale)
		{
			dirty |= ImGui::DragFloat("拡大率最小###Scale Min", &randomMinScale, 0.01f, 0.0001f, 10000.0f, "%.3f");
			dirty |= ImGui::DragFloat("拡大率最大###Scale Max", &randomMaxScale, 0.01f, 0.0001f, 10000.0f, "%.3f");
		}
		else
		{
			ImGui::TextDisabled("Scaleは全Instanceで1.0固定。Global Instance Scaleだけを使用します。");
		}
		dirty |= ImGui::Checkbox("ランダム化 Y 回転###Randomize Y Rotation", &randomizeRotation);
		if (randomizeRotation)
		{
			dirty |= ImGui::DragFloat("Yaw 最小度###Yaw Min Deg", &randomYawMinDeg, 1.0f, -3600.0f, 3600.0f, "%.1f");
			dirty |= ImGui::DragFloat("Yaw 最大度###Yaw Max Deg", &randomYawMaxDeg, 1.0f, -3600.0f, 3600.0f, "%.1f");
		}
		else
		{
			ImGui::TextDisabled("Rotationは全Instanceで0度固定です。");
		}
		ImGui::TreePop();
	}

	if (ImGui::Button("ランダム配置を再抽選###Reroll Random Placement"))
	{
		randomSeed = AdvanceEditorSeed(randomSeed);
		dirty = true;
	}
	ImGui::SameLine();
	dirty |= DragSeed("Random Seed", randomSeed);
	ImGui::TextDisabled("RerollはSeedを進め、位置と有効なランダム項目をまとめて作り直します。");
	DrawBakeToManualButton("Bake Random To Manual", dirty);
}

void ECS::ModelBatchPlacement::EditorPlacement_Circle(bool& dirty)
{
	dirty |= ImGui::Checkbox("密度を使用###Use Density", &circleUseDensity);
	if (circleUseDensity)
	{
		dirty |= ImGui::DragFloat("円密度###Circle Density", &circleDensity, 0.01f, 0.0f, 1000.0f, "%.4f");
		ImGui::TextDisabled("円・リングの面積×密度から個数を求めます。");
	}
	else
	{
		dirty |= ImGui::DragInt("円数###Circle Count", &circleCount, 1.0f, 0, 200000);
	}
	dirty |= ImGui::DragFloat("外側半径###Outer Radius", &circleRadius, 0.1f, 0.0f, 100000.0f, "%.2f");
	dirty |= ImGui::DragFloat("内側半径###Inner Radius", &circleInnerRadius, 0.1f, 0.0f, 100000.0f, "%.2f");
	dirty |= ImGui::Checkbox("ランダム塗り###Random Fill", &circleRandomFill);
	if (!circleRandomFill)
	{
		dirty |= ImGui::DragFloat("円散布###Circle Scatter", &circleScatter, 0.01f, 0.0f, 1.0f, "%.2f");
		ImGui::TextDisabled("OFF: 黄金角で均一に置き、Scatterで少し崩します。ON: 完全ランダム配置です。");
	}
	dirty |= ImGui::DragFloat("円高さジッター###Circle Height Jitter", &circleHeightJitter, 0.01f, 0.0f, 10000.0f, "%.3f");
	dirty |= ImGui::DragFloat("円最小拡大率###Circle Min Scale", &circleMinScale, 0.01f, 0.0001f, 10000.0f, "%.3f");
	dirty |= ImGui::DragFloat("円最大拡大率###Circle Max Scale", &circleMaxScale, 0.01f, 0.0001f, 10000.0f, "%.3f");
	dirty |= ImGui::DragFloat("円 Yaw 最小###Circle Yaw Min", &circleYawMinDeg, 1.0f, -3600.0f, 3600.0f, "%.1f");
	dirty |= ImGui::DragFloat("円 Yaw 最大###Circle Yaw Max", &circleYawMaxDeg, 1.0f, -3600.0f, 3600.0f, "%.1f");
	dirty |= DragSeed("Circle Seed", circleSeed);
	DrawBakeToManualButton("Bake Circle To Manual", dirty);
}

void ECS::ModelBatchPlacement::EditorPlacement_Path(bool& dirty)
{
	dirty |= ImGui::Checkbox("Closed ループ###Closed Loop", &pathClosed);
	dirty |= ImGui::DragFloat("モデル長さ / Spacing###Model Length / Spacing", &pathSpacing, 0.05f, 0.01f, 100000.0f, "%.3f");
	dirty |= ImGui::DragFloat("Yaw 軸オフセット度###Yaw Axis Offset Deg", &pathYawOffsetDeg, 0.5f, -3600.0f, 3600.0f, "%.2f");
	dirty |= ImGui::DragFloat3("パスインスタンス拡大率###Path Instance Scale", &pathInstanceScale.x, 0.01f, 0.0001f, 10000.0f, "%.3f");
	dirty |= ImGui::Checkbox("長手方向をX軸にする###Long Axis Is X", &pathLongAxisIsX);
	dirty |= ImGui::Checkbox("合わせる Pieces へ Segment###Fit Pieces To Segment", &pathFitToSegment);
	if (pathFitToSegment) dirty |= ImGui::DragFloat("接合部の重なり###Joint Overlap", &pathOverlap, 0.005f, 0.0f, 0.5f, "%.3f");
	ImGui::Text("生成ピース数: %u", ResolvePathCount());
	ImGui::TextDisabled("各区間の接線からYawを自動計算します。Closed Loopで最後の点と最初の点も接続します。");

	if (ImGui::Button("経路ポイントを追加###Add Path Point"))
	{
		DirectX::XMFLOAT3 next = pathPoints.empty() ? DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f) : pathPoints.back();
		next.x += 5.0f;
		pathPoints.push_back(next);
		dirty = true;
	}
	ImGui::SameLine();
	if (ImGui::Button("最後のポイントを削除###Remove Last Point") && pathPoints.size() > 2u)
	{
		pathPoints.pop_back();
		dirty = true;
	}
	for (size_t i = 0; i < pathPoints.size(); ++i)
	{
		ImGui::PushID(static_cast<int>(i));
		char label[64]{};
		std::snprintf(label, sizeof(label), "Point %zu", i);
		dirty |= ImGui::DragFloat3(label, &pathPoints[i].x, 0.1f, -100000.0f, 100000.0f, "%.3f");
		ImGui::PopID();
	}
	DrawBakeToManualButton("Bake Path To Manual", dirty);
}

void ECS::ModelBatchPlacement::EditorPlacement_Manual(bool& dirty)
{
	// 追加・削除などは自前で再構築するので、その時はこのフレームの dirty を捨てる。
	if (ImGui::Button("Instanceを追加###Add Instance"))
	{
		AddInstance(DirectX::XMFLOAT3(0.0f, offsetY, 0.0f));
		dirty = false;
	}
	ImGui::SameLine();
	if (ImGui::Button("Manualをクリア###Clear Manual"))
	{
		ClearManualInstances();
		dirty = false;
	}

	const int count = static_cast<int>(manualInstances.size());
	if (count <= 0) return;
	m_editorSelected = std::clamp(m_editorSelected, 0, count - 1);
	ImGui::SliderInt("選択中インスタンス###Selected Instance", &m_editorSelected, 0, count - 1);
	auto& inst = manualInstances[static_cast<size_t>(m_editorSelected)];
	dirty |= ImGui::DragFloat3("位置###Position", &inst.position.x, 0.05f, -100000.0f, 100000.0f, "%.3f");
	dirty |= ImGui::DragFloat3("回転角（度）###Rotation Deg", &inst.rotationDeg.x, 0.5f, -3600.0f, 3600.0f, "%.2f");
	dirty |= ImGui::DragFloat3("拡大率###Scale", &inst.scale.x, 0.01f, 0.0001f, 10000.0f, "%.3f");
	if (ImGui::Button("選択項目を複製###Duplicate Selected"))
	{
		manualInstances.push_back(SanitizeInstance(inst));
		m_editorSelected = static_cast<int>(manualInstances.size()) - 1;
		dirty = true;
	}
	ImGui::SameLine();
	if (ImGui::Button("選択中を削除###Delete Selected"))
	{
		RemoveInstance(static_cast<uint32_t>(m_editorSelected));
		dirty = false;
	}
}

// 生成配置のうち、個別に動かした / 消したモデルの数と、そのリセット。
void ECS::ModelBatchPlacement::EditorPlacement_GeneratedEdits(bool& dirty)
{
	if (mode == Mode::Manual || (generatedInstanceOverrides.empty() && deletedGeneratedInstanceIndices.empty())) return;
	ImGui::Separator();
	ImGui::Text("Individual 上書き数: %zu  削除数: %zu", generatedInstanceOverrides.size(), deletedGeneratedInstanceIndices.size());
	ImGui::TextDisabled("クリック・ギズモ・Deleteでは選んだ生成モデルだけを編集し、配置モードや密度の設定は維持します。");
	if (ImGui::Button("バッチの個別編集・削除情報をリセット###Reset Individual Batch Edits / Deletes"))
	{
		ClearGeneratedInstanceEdits();
		dirty = false;
	}
}
