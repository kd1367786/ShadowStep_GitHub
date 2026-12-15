#include "Pch.h"
#include "cmp_StageSelectCarousel.h"

#include "Framework/ECS/Components/Move/TransformComponent.h"


// ---- エディタ表示・保存/読込 ----

namespace
{
	// 保存: 値をそのまま、ベクトル・色は配列で書く。
	struct CarouselJsonWriter
	{
		Json& json;
		template <class T>
		void operator()(const char* key, const T& value) { json[key] = value; }
		void operator()(const char* key, const Math::Vector3& v) { json[key] = Json::array({ v.x, v.y, v.z }); }
		void operator()(const char* key, const DirectX::XMFLOAT4& c) { json[key] = Json::array({ c.x, c.y, c.z, c.w }); }
	};

	// 読込: キーが無い・型が合わない時は今の値を残す。
	struct CarouselJsonReader
	{
		const Json& json;
		template <class T>
		void operator()(const char* key, T& value) { value = json.value(key, value); }
		void operator()(const char* key, Math::Vector3& v)
		{
			float values[3]{};
			if (ReadNumbers(key, values, 3)) v = Math::Vector3(values[0], values[1], values[2]);
		}
		void operator()(const char* key, DirectX::XMFLOAT4& c)
		{
			float values[4]{};
			if (ReadNumbers(key, values, 4)) c = { values[0], values[1], values[2], values[3] };
		}

		bool ReadNumbers(const char* key, float* out, size_t count) const
		{
			const auto it = json.find(key);
			if (it == json.end() || !it->is_array() || it->size() < count) return false;
			for (size_t i = 0; i < count; ++i)
			{
				if (!(*it)[i].is_number()) return false;
				out[i] = (*it)[i].get<float>();
			}
			return true;
		}
	};
}

// 保存する設定の一覧。保存と読込で同じ一覧を使い、キーの書き漏れ・食い違いを防ぐ。
template <class Self, class Visitor>
void ECS::cmp_StageSelectCarousel::VisitSerializedSettings(Self& self, Visitor&& visit)
{
#define CAROUSEL_SETTING(name) visit(#name, self.name)
	CAROUSEL_SETTING(enabled);
	CAROUSEL_SETTING(inputEnabled);
	CAROUSEL_SETTING(useAdKeys);
	CAROUSEL_SETTING(entryCount);

	CAROUSEL_SETTING(useProgressUnlocks);
	CAROUSEL_SETTING(progressCsvPath);
	CAROUSEL_SETTING(progressKeyColumn);
	CAROUSEL_SETTING(progressClearColumn);
	CAROUSEL_SETTING(progressValueMeansLocked);
	CAROUSEL_SETTING(worldSwitchEnabled);
	CAROUSEL_SETTING(stagePreviewFolder);

	CAROUSEL_SETTING(ringRadius);
	CAROUSEL_SETTING(ringHeightOffset);
	CAROUSEL_SETTING(ringYawOffsetDegrees);
	CAROUSEL_SETTING(rightAngleDegrees);
	CAROUSEL_SETTING(rightDepthScale);
	CAROUSEL_SETTING(rightScaleFalloff);
	CAROUSEL_SETTING(leftAngleDegrees);
	CAROUSEL_SETTING(leftDepthScale);
	CAROUSEL_SETTING(leftScaleFalloff);
	CAROUSEL_SETTING(domeBaseScale);
	CAROUSEL_SETTING(selectedScale);
	CAROUSEL_SETTING(visibleNeighbors);
	CAROUSEL_SETTING(loopSelection);
	CAROUSEL_SETTING(slideSeconds);
	CAROUSEL_SETTING(slideOvershoot);
	CAROUSEL_SETTING(previewInEditor);

	CAROUSEL_SETTING(driveNameEntities);
	CAROUSEL_SETTING(nameBarY);
	CAROUSEL_SETTING(nameOffsetX);
	CAROUSEL_SETTING(nameSelectedScale);
	CAROUSEL_SETTING(nameNeighborScale);
	CAROUSEL_SETTING(nameOverrideText);

	CAROUSEL_SETTING(driveLockUi);
	CAROUSEL_SETTING(lockUiEntityName);
	CAROUSEL_SETTING(lockPadlockEntityName);
	// 旧版の lockAnimSeconds（施錠/解除共通・フェードだけの演出用）は読まない。
	// 新しい演出は鎖が飛び込む分だけ長さが要るので、既定値から始める。
	CAROUSEL_SETTING(lockInSeconds);
	CAROUSEL_SETTING(lockOutSeconds);
	CAROUSEL_SETTING(lockChainAlpha);
	CAROUSEL_SETTING(lockPadlockAlpha);
	CAROUSEL_SETTING(lockChainColor);
	CAROUSEL_SETTING(lockPadlockColor);
	CAROUSEL_SETTING(lockOutlineColor);
	CAROUSEL_SETTING(lockGlowColor);
	CAROUSEL_SETTING(lockDeniedColor);
	CAROUSEL_SETTING(lockOutlinePixels);
	CAROUSEL_SETTING(lockShadowOffsetX);
	CAROUSEL_SETTING(lockShadowOffsetY);
	CAROUSEL_SETTING(lockShadowAlpha);
	CAROUSEL_SETTING(lockGlintPeriod);
	CAROUSEL_SETTING(lockChainFadeStart);
	CAROUSEL_SETTING(lockChainFadeEnd);

	CAROUSEL_SETTING(hint);

	CAROUSEL_SETTING(crystalEnabled);
	CAROUSEL_SETTING(crystalAutoFit);
	CAROUSEL_SETTING(crystalCompensateTonemap);
	CAROUSEL_SETTING(crystalHideMesh);
	CAROUSEL_SETTING(crystalSizeScale);
	CAROUSEL_SETTING(crystalSeatOnBase);
	CAROUSEL_SETTING(crystalBaseTopLocalY);
	CAROUSEL_SETTING(crystalBaseRadiusLocal);
	CAROUSEL_SETTING(crystalContactShadow);
	CAROUSEL_SETTING(crystalBaseCaustic);
	CAROUSEL_SETTING(lockWrapCrystal);
	CAROUSEL_SETTING(lockWrapTiltDegrees);
	CAROUSEL_SETTING(lockWrapSegmentRatio);
	CAROUSEL_SETTING(lockWrapPadlockRatio);
	CAROUSEL_SETTING(lockWrapInSeconds);
	CAROUSEL_SETTING(lockWrapOutSeconds);
	CAROUSEL_SETTING(crystalLocalCenter);
	CAROUSEL_SETTING(crystalLocalRadius);
	CAROUSEL_SETTING(crystalRadiusScale);
	CAROUSEL_SETTING(crystalImageZoom);
	CAROUSEL_SETTING(crystalImageBrightness);
	CAROUSEL_SETTING(crystalRefraction);
	CAROUSEL_SETTING(crystalChromatic);
	CAROUSEL_SETTING(crystalIor);
	CAROUSEL_SETTING(crystalHighlight);
	CAROUSEL_SETTING(crystalEnvStrength);
	CAROUSEL_SETTING(crystalCaustic);
	CAROUSEL_SETTING(crystalSparkle);
	CAROUSEL_SETTING(crystalHalo);
	CAROUSEL_SETTING(crystalEdgeDarken);
	CAROUSEL_SETTING(crystalVibrance);
	CAROUSEL_SETTING(crystalLockedBlur);
	CAROUSEL_SETTING(crystalSweepSeconds);
	CAROUSEL_SETTING(crystalSweepInterval);
	CAROUSEL_SETTING(crystalGlassColor);
	CAROUSEL_SETTING(crystalGlowColor);
#undef CAROUSEL_SETTING
}

void ECS::cmp_StageSelectCarousel::SaveData(Json& json) const
{
	VisitSerializedSettings(*this, CarouselJsonWriter{ json });

	// 項目ごとの配列は、項目数に関係なく常に kMaxEntries 個書く。
	Json labels = Json::array();
	Json enabledEntries = Json::array();
	Json domeNames = Json::array();
	Json unlockKeys = Json::array();
	Json stageNames = Json::array();
	for (int i = 0; i < kMaxEntries; ++i)
	{
		const size_t index = static_cast<size_t>(i);
		labels.push_back(entryLabels[index]);
		enabledEntries.push_back(entryEnabled[index]);
		domeNames.push_back(domeEntityNames[index]);
		unlockKeys.push_back(entryUnlockKeys[index]);
		stageNames.push_back(nameEntityNames[index]);
	}
	json["entryLabels"] = std::move(labels);
	json["entryEnabled"] = std::move(enabledEntries);
	json["domeEntityNames"] = std::move(domeNames);
	json["entryUnlockKeys"] = std::move(unlockKeys);
	json["nameEntityNames"] = std::move(stageNames);
}

void ECS::cmp_StageSelectCarousel::LoadData(const Json& json)
{
	if (!json.is_object()) return;

	VisitSerializedSettings(*this, CarouselJsonReader{ json });

	auto loadStringArray = [&](const char* key, std::array<std::string, kMaxEntries>& target)
	{
		const auto it = json.find(key);
		if (it == json.end() || !it->is_array()) return;
		const size_t count = (std::min)(it->size(), target.size());
		for (size_t i = 0; i < count; ++i)
		{
			if ((*it)[i].is_string()) target[i] = (*it)[i].get<std::string>();
		}
	};
	loadStringArray("entryLabels", entryLabels);
	loadStringArray("domeEntityNames", domeEntityNames);
	loadStringArray("entryUnlockKeys", entryUnlockKeys);
	loadStringArray("nameEntityNames", nameEntityNames);

	if (const auto it = json.find("entryEnabled"); it != json.end() && it->is_array())
	{
		const size_t count = (std::min)(it->size(), entryEnabled.size());
		for (size_t i = 0; i < count; ++i)
		{
			if ((*it)[i].is_boolean()) entryEnabled[i] = (*it)[i].get<bool>();
		}
	}

	ResetRuntimeState();
	Sanitize();
}

// 読み込み直した時に、選択・鎖の演出・解放演出などの実行中の状態を初期へ戻す。
void ECS::cmp_StageSelectCarousel::ResetRuntimeState()
{
	runtimeSelectedIndex = 0;
	runtimeLockProgress = 0.0f;
	runtimeLockInitialized = false;
	runtimeLockClosing = true;
	runtimeLockTime = 0.0f;
	runtimeLockChainsLanded = false;
	runtimeLockPadlockLanded = false;
	runtimeLockShake = 0.0f;
	runtimeLockDenied = 0.0f;
	runtimeLockFlash = 0.0f;
	runtimeLockPresence = 1.0f;
	runtimeVisualIndex = 0.0f;
	runtimeVisualTarget = 0.0f;
	runtimeVisualInitialized = false;
	runtimeProgressUnlocked.fill(true);
	runtimeConfirmPending = false;
	runtimeConfirmIndex = -1;
	runtimeLayoutSuspended = false;
	runtimeUnlockFromIndex = -1;
	runtimeUnlockIndex = -1;
	runtimeUnlockWorld = 0;
	runtimeUnlockTime = -1.0f;
	runtimeUnlockBreakAt = -1.0f;
	runtimeUnlockMoved = false;
	runtimeUnlockBanner.clear();
	runtimeUnlockBannerTime = -1.0f;
}

namespace
{
	// ドーム番号ごとの Entity 名入力欄 ("Dome 1", "Dome 2", ...)。
	template <class Names>
	void DrawEntryNameInputs(const char* prefix, int idBase, int entryCount, Names& names)
	{
		for (int i = 0; i < entryCount; ++i)
		{
			ImGui::PushID(idBase + i);
			char label[48]{};
			std::snprintf(label, sizeof(label), "%s %d", prefix, i + 1);
			ImGui::InputText(label, &names[static_cast<size_t>(i)]);
			ImGui::PopID();
		}
	}
}

void ECS::cmp_StageSelectCarousel::ExposeToEditor()
{
	Sanitize();
	ImGui::Checkbox("有効###Enabled", &enabled);
	ImGui::SameLine();
	ImGui::Checkbox("入力有効###Input Enabled", &inputEnabled);
	ImGui::Checkbox("A / D Keysを使用###Use A / D Keys", &useAdKeys);
	ImGui::TextDisabled("A/DはStageSelectPlayerの移動キーと重なります。歩き回るシーンに置く時はOFFのままにしてください。");
	ImGui::SliderInt("Entry 数###Entry Count", &entryCount, 1, kMaxEntries);
	ImGui::TextDisabled("1ワールド5ステージなら Entry Count = 5。");
	ImGui::Checkbox("ワールド切替 (Q / E)###World Switch (Q / E)", &worldSwitchEnabled);
	ImGui::InputText("ステージプレビュー フォルダー###Stage Preview Folder", &stagePreviewFolder);
	ImGui::TextDisabled("ワールド切替ON の間は、ラベル・進行CSV・開放条件・行き先・ドームの絵をワールドごとに自動で差し替えます。");

	if (ImGui::TreeNodeEx("構図 / Ring", ImGuiTreeNodeFlags_DefaultOpen))
	{
		EditorCarousel_Ring();
		ImGui::TreePop();
	}
	if (ImGui::TreeNode("水晶 / Crystal"))
	{
		EditorCarousel_Crystal();
		ImGui::TreePop();
	}
	if (ImGui::TreeNode("ドームEntity / Dome Entities"))
	{
		ImGui::TextDisabled("並べる対象のEntity名。空欄ならその番号は動かしません。");
		DrawEntryNameInputs("Dome", 2000, entryCount, domeEntityNames);
		ImGui::TreePop();
	}
	if (ImGui::TreeNode("Progress Unlock / 進行ロック"))
	{
		ImGui::Checkbox("CSVの進行・解放データを使用###Use CSV Progress Unlocks", &useProgressUnlocks);
		ImGui::InputText("進行状況CSV###Progress CSV", &progressCsvPath);
		ImGui::InputText("キー Column###Key Column", &progressKeyColumn);
		ImGui::InputText("値 Column###Value Column", &progressClearColumn);
		ImGui::Checkbox("値 Means 固定中###Value Means Locked", &progressValueMeansLocked);
		if (progressValueMeansLocked)
		{
			ImGui::TextDisabled("ロック列を直接読みます。キーはそのステージ自身の行、値が1ならロック。");
		}
		else
		{
			ImGui::TextDisabled("進行式です。キーは1つ前のステージの行、そのClear列が1なら開放。");
		}
		ImGui::TextDisabled("キーが空欄なら常に開放です。");
		for (int i = 0; i < entryCount; ++i)
		{
			ImGui::PushID(1000 + i);
			char label[64]{};
			std::snprintf(label, sizeof(label), "Entry %d Required Clear Key", i + 1);
			ImGui::InputText(label, &entryUnlockKeys[static_cast<size_t>(i)]);
			ImGui::SameLine();
			ImGui::TextDisabled(runtimeProgressUnlocked[static_cast<size_t>(i)] ? "UNLOCK" : "LOCK");
			ImGui::PopID();
		}
		ImGui::TreePop();
	}
	if (ImGui::TreeNode("項目一覧###Entries"))
	{
		for (int i = 0; i < entryCount; ++i)
		{
			ImGui::PushID(i);
			ImGui::Checkbox("##Enabled", &entryEnabled[static_cast<size_t>(i)]);
			ImGui::SameLine();
			char label[32]{};
			std::snprintf(label, sizeof(label), "Entry %d", i + 1);
			ImGui::InputText(label, &entryLabels[static_cast<size_t>(i)]);
			ImGui::PopID();
		}
		ImGui::TreePop();
	}
	if (ImGui::TreeNode("ステージ名 / Stage Name"))
	{
		ImGui::Checkbox("動かす名前 Entities###Drive Name Entities", &driveNameEntities);
		ImGui::TextWrapped("セレクトライン上に置いたcmp_StringRenderのEntityを、担当ドームの真上へ動かします。横位置だけドームに追従し、縦はライン上で固定です。");
		ImGui::DragFloat("名前バーのY座標###Name Bar Y", &nameBarY, 1.0f, -8000.0f, 8000.0f, "%.0f");
		ImGui::TextDisabled("Sprite2Dと同じ座標系。画面中心が原点、1単位=1px、+Yが上です。");
		ImGui::DragFloat("名前オフセット X###Name Offset X", &nameOffsetX, 1.0f, -8000.0f, 8000.0f, "%.0f");
		ImGui::DragFloat("名前選択中拡大率###Name Selected Scale", &nameSelectedScale, 0.01f, 0.01f, 20.0f, "%.2f");
		ImGui::DragFloat("名前 Neighbor 拡大率###Name Neighbor Scale", &nameNeighborScale, 0.01f, 0.01f, 20.0f, "%.2f");
		ImGui::Checkbox("上書きテキスト付き Entry ラベル###Override Text With Entry Labels", &nameOverrideText);
		ImGui::TextDisabled("OFFなら各Entityにシーンで書いた文字をそのまま使います。");
		DrawEntryNameInputs("Name", 3000, entryCount, nameEntityNames);
		ImGui::InputText("ヒント###Hint", &hint);
		ImGui::TreePop();
	}
	if (ImGui::TreeNode("ロック表示 / Lock UI"))
	{
		EditorCarousel_LockUi();
		ImGui::TreePop();
	}

	ImGui::Separator();
	ImGui::Text("選択中: %d / %d", runtimeSelectedIndex + 1, entryCount);
	ImGui::Text("表示インデックス: %.3f → %.3f", runtimeVisualIndex, runtimeVisualTarget);
	Sanitize();
}

// 輪の構図 (半径・左右の角度と奥行き・大きさ) とスライド。
void ECS::cmp_StageSelectCarousel::EditorCarousel_Ring()
{
	ImGui::TextDisabled("このEntityのTransform位置が輪の中心です。カメラと同じ位置に置くと、");
	ImGui::TextDisabled("Angle Per Step がそのまま画面上の角度になります。");
	ImGui::DragFloat("リング半径###Ring Radius", &ringRadius, 0.05f, 0.10f, 200.0f, "%.2f");
	ImGui::DragFloat("リング高さオフセット###Ring Height Offset", &ringHeightOffset, 0.05f, -100.0f, 100.0f, "%.2f");
	ImGui::SliderFloat("リング Yaw オフセット###Ring Yaw Offset", &ringYawOffsetDegrees, -180.0f, 180.0f, "%.1f deg");
	ImGui::TextDisabled("マイナスで選択中が左へ寄ります。");

	ImGui::SeparatorText("左（前のステージ側）: 近いが小さく");
	ImGui::SliderFloat("左角度###Left Angle", &leftAngleDegrees, 2.0f, 170.0f, "%.1f deg");
	ImGui::SliderFloat("左深さ拡大率###Left Depth Scale", &leftDepthScale, 0.20f, 5.00f, "%.2f");
	ImGui::SliderFloat("左拡大率減衰###Left Scale Falloff", &leftScaleFalloff, 0.05f, 2.00f, "%.2f");

	ImGui::SeparatorText("右（次のステージ側）: 遠く・小さく");
	ImGui::SliderFloat("右角度###Right Angle", &rightAngleDegrees, 2.0f, 170.0f, "%.1f deg");
	ImGui::SliderFloat("右深さ拡大率###Right Depth Scale", &rightDepthScale, 0.20f, 5.00f, "%.2f");
	ImGui::SliderFloat("右拡大率減衰###Right Scale Falloff", &rightScaleFalloff, 0.05f, 2.00f, "%.2f");
	ImGui::TextDisabled("Depth Scaleは距離の倍率。1より大きいと奥、小さいと手前。");
	ImGui::TextDisabled("左右で違う値にするほど、鏡写しでない構図になります。");

	ImGui::Separator();
	ImGui::DragFloat3("ドーム基本拡大率###Dome Base Scale", &domeBaseScale.x, 0.01f, 0.001f, 100.0f, "%.3f");
	ImGui::TextDisabled("ドームモデルの基準サイズ。書き込まれるScaleはこれ×倍率。");
	ImGui::SliderFloat("選択中拡大率###Selected Scale", &selectedScale, 0.05f, 4.00f, "%.2f");
	ImGui::SliderInt("表示 Neighbors###Visible Neighbors", &visibleNeighbors, 0, kMaxEntries);
	ImGui::TextDisabled("1で「前のステージと次のステージだけ」。それより遠いものは消えます。");
	ImGui::Separator();
	ImGui::Checkbox("ループ選択###Loop Selection", &loopSelection);
	ImGui::SliderFloat("Slide 秒###Slide Seconds", &slideSeconds, 0.0f, 1.0f, "%.2f");
	ImGui::SliderFloat("スライドの行き過ぎ量###Slide Overshoot", &slideOvershoot, 0.0f, 4.0f, "%.2f");
	ImGui::TextDisabled("Overshoot 0 で行き過ぎなし。1.7前後 + Slide Seconds 0.16 くらいが一番弾む。");
	ImGui::Checkbox("プレビュー 中エディタ###Preview In Editor", &previewInEditor);

	ImGui::SeparatorText("プレビュー");
	for (int i = 0; i < entryCount; ++i)
	{
		const float r = RailCoordinate(i, static_cast<float>(runtimeSelectedIndex));
		const DomeLayout layout = ResolveLayout(r);
		const float radius = std::sqrt(
			layout.offset.x * layout.offset.x + layout.offset.z * layout.offset.z);
		ImGui::Text("%d: 半径=%+5.2f / 位置差(%.2f, %.2f, %.2f) / 距離 %.2f / 倍率×%.3f%s",
			i + 1, r, layout.offset.x, layout.offset.y, layout.offset.z, radius, layout.scale,
			layout.visible ? "" : "  (hidden)");
	}
}

// ドームの水晶へ重ねる専用シェーダーの水晶玉。
void ECS::cmp_StageSelectCarousel::EditorCarousel_Crystal()
{
	ImGui::Checkbox("Crystal 有効###Crystal Enabled", &crystalEnabled);
	ImGui::TextWrapped("ドームの水晶パーツの上へ、専用シェーダーの水晶玉を重ねて描きます。中の景色は正立のまま中央に来て、縁へ行くほどレンズのように寄り、縁の厚みの帯には逆さまの小さな景色が映ります。");
	ImGui::Checkbox("自動合わせるへモデル###Auto Fit To Model", &crystalAutoFit);
	ImGui::Checkbox("トーンマップを補正###Compensate Tonemap", &crystalCompensateTonemap);
	ImGui::TextDisabled("ON: 最終の露出/トーンマップで白っぽくならないよう、水晶の色を打ち消して出します。");
	if (!crystalAutoFit)
	{
		ImGui::DragFloat3("ローカル中央###Local Center", &crystalLocalCenter.x, 0.01f, -1000.0f, 1000.0f, "%.3f");
		ImGui::DragFloat("ローカル半径###Local Radius", &crystalLocalRadius, 0.01f, 0.001f, 1000.0f, "%.3f");
	}
	ImGui::SliderFloat("半径拡大率###Radius Scale", &crystalRadiusScale, 0.9f, 1.1f, "%.3f");
	ImGui::Checkbox("水晶メッシュを非表示###Hide Mesh Crystal", &crystalHideMesh);
	ImGui::SliderFloat("サイズ拡大率###Size Scale", &crystalSizeScale, 0.5f, 1.2f, "%.2f");
	ImGui::TextDisabled("モデルの水晶に対する大きさ。台座とのバランスはここで合わせます。");
	ImGui::Checkbox("Seat ON 基本###Seat On Base", &crystalSeatOnBase);
	ImGui::DragFloat("基本上 Y (ローカル)###Base Top Y (local)", &crystalBaseTopLocalY, 0.01f, -1000.0f, 1000.0f, "%.3f");
	ImGui::DragFloat("基本半径 (ローカル)###Base Radius (local)", &crystalBaseRadiusLocal, 0.01f, 0.0f, 1000.0f, "%.3f");
	ImGui::SliderFloat("接触影###Contact Shadow", &crystalContactShadow, 0.0f, 1.0f, "%.2f");
	ImGui::SliderFloat("基本コースティクス###Base Caustic", &crystalBaseCaustic, 0.0f, 2.0f, "%.2f");

	ImGui::SeparatorText("中の景色");
	ImGui::SliderFloat("画像ズーム###Image Zoom", &crystalImageZoom, 0.5f, 2.5f, "%.2f");
	ImGui::TextDisabled("1で水晶の直径 = 画像の高さ。屈折で中央が拡大されるので、1未満で広めに入れるのが基本です。");
	ImGui::SliderFloat("画像明るさ###Image Brightness", &crystalImageBrightness, 0.0f, 2.0f, "%.2f");
	ImGui::SliderFloat("屈折###Refraction", &crystalRefraction, 0.0f, 1.0f, "%.2f");
	ImGui::SliderFloat("色収差###Chromatic", &crystalChromatic, 0.0f, 0.1f, "%.3f");
	ImGui::SliderFloat("IOR", &crystalIor, 1.0f, 2.0f, "%.2f");
	ImGui::SliderFloat("固定中 Blur###Locked Blur", &crystalLockedBlur, 0.0f, 6.0f, "%.1f");

	ImGui::SeparatorText("ガラスと光");
	ImGui::SliderFloat("強調表示###Highlight", &crystalHighlight, 0.0f, 2.0f, "%.2f");
	ImGui::SliderFloat("反射###Reflection", &crystalEnvStrength, 0.0f, 2.0f, "%.2f");
	ImGui::SliderFloat("コースティクス###Caustic", &crystalCaustic, 0.0f, 2.0f, "%.2f");
	ImGui::SliderFloat("きらめき###Sparkle", &crystalSparkle, 0.0f, 2.0f, "%.2f");
	ImGui::SliderFloat("光輪###Halo", &crystalHalo, 0.0f, 2.0f, "%.2f");
	ImGui::SliderFloat("Rim 太さ###Rim Thickness", &crystalEdgeDarken, 0.0f, 1.0f, "%.2f");
	ImGui::SliderFloat("彩度強調###Vibrance", &crystalVibrance, 0.0f, 1.0f, "%.2f");
	ImGui::ColorEdit3("Glass 色###Glass Color", &crystalGlassColor.x);
	ImGui::ColorEdit3("光彩色###Glow Color", &crystalGlowColor.x);
	ImGui::SliderFloat("スイープ秒###Sweep Seconds", &crystalSweepSeconds, 0.1f, 2.0f, "%.2f");
	ImGui::SliderFloat("スイープ間隔###Sweep Interval", &crystalSweepInterval, 0.0f, 15.0f, "%.1f sec");
}

// 未開放ステージの鎖と錠前。
void ECS::cmp_StageSelectCarousel::EditorCarousel_LockUi()
{
	ImGui::Checkbox("UI操作をロック###Drive Lock UI", &driveLockUi);
	ImGui::TextWrapped("選択中のステージが未開放の時だけ表示します。シーンの鎖・錠前スプライトの配置をそのまま使い、Play中は縁取り・影・動きを付けて描き直します（シーンのスプライトはPlay中だけ非表示）。");
	ImGui::InputText("固定 UI Entity###Lock UI Entity", &lockUiEntityName);
	ImGui::InputText("南京錠のEntity###Padlock Entity", &lockPadlockEntityName);
	ImGui::TextDisabled("錠前として扱うEntity。これ以外の配下スプライトは鎖です（親Entityごとに1本）。");

	ImGui::Checkbox("水晶の周囲を囲む###Wrap Around Crystal", &lockWrapCrystal);
	ImGui::TextDisabled("ON: 鎖を水晶に巻き付け、錠前を正面に吊ります。シーンの鎖は素材と色だけ使います。");
	ImGui::SliderFloat("囲みの傾き###Wrap Tilt", &lockWrapTiltDegrees, 0.0f, 80.0f, "%.0f deg");
	ImGui::SliderFloat("ラップ Link サイズ###Wrap Link Size", &lockWrapSegmentRatio, 0.1f, 0.8f, "%.2f");
	ImGui::SliderFloat("ラップ Padlock サイズ###Wrap Padlock Size", &lockWrapPadlockRatio, 0.2f, 1.5f, "%.2f");
	ImGui::SliderFloat("ラップ固定中秒###Wrap Lock In Seconds", &lockWrapInSeconds, 0.0f, 4.0f, "%.2f");
	ImGui::SliderFloat("ラップ固定外秒###Wrap Lock Out Seconds", &lockWrapOutSeconds, 0.0f, 3.0f, "%.2f");
	ImGui::TextDisabled("巻き付け: 鎖が外から飛んで来て球を回り込み、締まる → 錠前が落ちてガチャン。");

	ImGui::SeparatorText("施錠 / 解除の演出");
	ImGui::SliderFloat("固定中秒###Lock In Seconds", &lockInSeconds, 0.0f, 3.0f, "%.2f");
	ImGui::TextDisabled("施錠: 鎖が外から飛び込む → 錠前が落ちてガチャン。");
	ImGui::SliderFloat("固定外秒###Lock Out Seconds", &lockOutSeconds, 0.0f, 3.0f, "%.2f");
	ImGui::TextDisabled("解除: 錠前が弾けて消え、鎖は引き戻される。");
	ImGui::SliderFloat("鎖透明度###Chain Alpha", &lockChainAlpha, 0.0f, 1.0f, "%.2f");
	ImGui::SliderFloat("Padlock 透明度###Padlock Alpha", &lockPadlockAlpha, 0.0f, 1.0f, "%.2f");
	ImGui::SliderFloat("きらめき周期###Glint Period", &lockGlintPeriod, 0.0f, 10.0f, "%.1f sec");
	ImGui::DragFloat("鎖フェード開始###Chain Fade Start", &lockChainFadeStart, 2.0f, 0.0f, 8000.0f, "%.0f px");
	ImGui::DragFloat("鎖フェード終了###Chain Fade End", &lockChainFadeEnd, 2.0f, 0.0f, 8000.0f, "%.0f px");
	ImGui::TextDisabled("錠前からこの距離で鎖が薄れて消えます。HUDの文字に重ならないように。");

	ImGui::SeparatorText("色");
	ImGui::ColorEdit4("鎖###Chain", &lockChainColor.x);
	ImGui::ColorEdit4("南京錠###Padlock", &lockPadlockColor.x);
	ImGui::ColorEdit4("輪郭###Outline", &lockOutlineColor.x);
	ImGui::ColorEdit4("発光###Glow", &lockGlowColor.x);
	ImGui::ColorEdit4("拒否###Denied", &lockDeniedColor.x);
	ImGui::TextDisabled("Denied: 施錠中のステージで決定した時に錠前が光る色。");
	ImGui::SliderFloat("輪郭ピクセル###Outline Pixels", &lockOutlinePixels, 0.0f, 16.0f, "%.1f");
	ImGui::DragFloat("影オフセット X###Shadow Offset X", &lockShadowOffsetX, 0.5f, -64.0f, 64.0f, "%.1f");
	ImGui::DragFloat("影オフセット Y###Shadow Offset Y", &lockShadowOffsetY, 0.5f, -64.0f, 64.0f, "%.1f");
	ImGui::SliderFloat("影透明度###Shadow Alpha", &lockShadowAlpha, 0.0f, 1.0f, "%.2f");

	ImGui::Separator();
	ImGui::Text("選択中 %d: %s",
		runtimeSelectedIndex + 1,
		IsEntrySelectable(runtimeSelectedIndex) ? "unlocked" : "LOCKED");
	ImGui::ProgressBar(runtimeLockProgress, ImVec2(-1.0f, 0.0f), "Lock Progress");
	ImGui::Text("鎖スライド %.2f / %.2f / 南京錠落下 %.2f",
		ResolveChainSlide(0), ResolveChainSlide(1), ResolvePadlockDrop());
}

namespace HRGen_cmp_StageSelectCarousel
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_StageSelectCarousel);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 1007;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Gameplay;

	static bool Has(ECS::World& world, ECS::Entity entity)
	{
		return world.Has<cmp_StageSelectCarousel>(entity);
	}

	static void Add(ECS::World& world, ECS::Entity entity)
	{
		if (!world.Has<ECS::TransformComponent>(entity))
		{
			world.Emplace<ECS::TransformComponent>(entity);
		}
		if (!world.Has<cmp_StageSelectCarousel>(entity))
		{
			world.Emplace<cmp_StageSelectCarousel>(entity);
		}
	}

	static void Remove(ECS::World& world, ECS::Entity entity)
	{
		world.Remove<cmp_StageSelectCarousel>(entity);
	}

	static void Draw(ECS::World& world, ECS::Entity entity)
	{
		if (auto* component = world.Get<cmp_StageSelectCarousel>(entity))
		{
			component->ExposeToEditor();
		}
	}
}

void Register_cmp_StageSelectCarousel(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_StageSelectCarousel,
		HRGen_cmp_StageSelectCarousel::kCategory,
		HRGen_cmp_StageSelectCarousel::kOrder,
		&HRGen_cmp_StageSelectCarousel::Has,
		&HRGen_cmp_StageSelectCarousel::Add,
		&HRGen_cmp_StageSelectCarousel::Remove,
		&HRGen_cmp_StageSelectCarousel::Draw);

	HOTRELOAD_REGISTER_ECS_COMPONENT_FACTORY_AUTO(cmp_StageSelectCarousel, HRGen_cmp_StageSelectCarousel::kOrder, ownerId);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_StageSelectCarousel::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_StageSelectCarousel::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
