#include "Pch.h"
#include "Scr/Game/LightZone/cmp_GameLightEmitter.h"

#include "Framework/ECS/Components/Move/TransformComponent.h"


// ---- エディタ表示・保存/読込 ----

void ECS::cmp_GameLightEmitter::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["renderLight"] = renderLight;
	json["gameplayDangerEnabled"] = gameplayDangerEnabled;
	json["emissionShape"] = emissionShape;
	json["followTransform"] = followTransform;
	json["manualPosition"] = Json::array({ manualPosition.x, manualPosition.y, manualPosition.z });
	json["localOffset"] = Json::array({ localOffset.x, localOffset.y, localOffset.z });
	json["color"] = Json::array({ color.x, color.y, color.z });
	json["intensity"] = intensity;
	json["range"] = range;
	json["renderPriority"] = renderPriority;
	json["surroundingGlowEnabled"] = surroundingGlowEnabled;
	json["useLightRangeForGlow"] = useLightRangeForGlow;
	json["glowRadius"] = glowRadius;
	json["glowStrength"] = glowStrength;
	json["visualPriority"] = visualPriority;
	json["layeredGlowEnabled"] = layeredGlowEnabled;
	json["innerGlowColor"] = Json::array({ innerGlowColor.x, innerGlowColor.y, innerGlowColor.z });
	json["innerGlowRadiusScale"] = innerGlowRadiusScale;
	json["innerGlowStrength"] = innerGlowStrength;
	json["innerGlowEdgeSoftness"] = innerGlowEdgeSoftness;
	json["fantasyAuraEnabled"] = fantasyAuraEnabled;
	json["fantasyAuraColor"] = Json::array({ fantasyAuraColor.x, fantasyAuraColor.y, fantasyAuraColor.z });
	json["fantasyAuraRadiusScale"] = fantasyAuraRadiusScale;
	json["fantasyAuraStrength"] = fantasyAuraStrength;
	json["fantasyAuraShimmerStrength"] = fantasyAuraShimmerStrength;
	json["fantasyAuraShimmerScale"] = fantasyAuraShimmerScale;
	json["fantasyAuraShimmerSpeed"] = fantasyAuraShimmerSpeed;
	json["useLightRangeForDanger"] = useLightRangeForDanger;
	json["dangerRadius"] = dangerRadius;
	json["innerRadius"] = innerRadius;
	json["gameplayPriority"] = gameplayPriority;
	json["stageSelectAccessMode"] = stageSelectAccessMode;
	json["occlusionCreatesShadow"] = occlusionCreatesShadow;
	json["visualShadowEnabled"] = visualShadowEnabled;
	json["visualShadowStrength"] = visualShadowStrength;
	json["visualShadowBias"] = visualShadowBias;
	json["visualShadowNormalBias"] = visualShadowNormalBias;
	json["visualShadowSoftness"] = visualShadowSoftness;
	json["visualShadowNear"] = visualShadowNear;
	json["gameplayReadabilityEnabled"] = gameplayReadabilityEnabled;
	json["dangerReadabilityStrength"] = dangerReadabilityStrength;
	json["shadowReadabilityColor"] = Json::array({ shadowReadabilityColor.x, shadowReadabilityColor.y, shadowReadabilityColor.z });
	json["shadowReadabilityStrength"] = shadowReadabilityStrength;
	json["boundaryOutlineEnabled"] = boundaryOutlineEnabled;
	json["boundaryOutlineStrength"] = boundaryOutlineStrength;
	json["boundaryHazeEnabled"] = boundaryHazeEnabled;
	json["boundaryHazeStrength"] = boundaryHazeStrength;
	json["boundaryHazeScale"] = boundaryHazeScale;
	json["boundaryHazeSpeed"] = boundaryHazeSpeed;
	json["boundaryWidth"] = boundaryWidth;
	json["visualEdgeSoftness"] = visualEdgeSoftness;
	SaveConeData(json);
	json["damagePerSecond"] = damagePerSecond;
	json["damageDistanceFalloff"] = damageDistanceFalloff;
	json["damageFalloffExponent"] = damageFalloffExponent;
	json["playerSampleHeight"] = playerSampleHeight;
	json["rayStartOffset"] = rayStartOffset;
	json["rayEndOffset"] = rayEndOffset;
	json["shadowCollisionMask"] = shadowCollisionMask;
	json["shadowTypeMask"] = shadowTypeMask;
}

void ECS::cmp_GameLightEmitter::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	renderLight = json.value("renderLight", renderLight);
	gameplayDangerEnabled = json.value("gameplayDangerEnabled", gameplayDangerEnabled);
	emissionShape = json.value("emissionShape", emissionShape);
	followTransform = json.value("followTransform", followTransform);
	LoadVec3(json, "manualPosition", manualPosition);
	LoadVec3(json, "localOffset", localOffset);
	LoadVec3(json, "color", color);
	intensity = json.value("intensity", intensity);
	range = json.value("range", range);
	renderPriority = json.value("renderPriority", renderPriority);
	surroundingGlowEnabled = json.value("surroundingGlowEnabled", surroundingGlowEnabled);
	useLightRangeForGlow = json.value("useLightRangeForGlow", useLightRangeForGlow);
	glowRadius = json.value("glowRadius", glowRadius);
	glowStrength = json.value("glowStrength", glowStrength);
	visualPriority = json.value("visualPriority", visualPriority);
	layeredGlowEnabled = json.value("layeredGlowEnabled", layeredGlowEnabled);
	LoadVec3(json, "innerGlowColor", innerGlowColor);
	innerGlowRadiusScale = json.value("innerGlowRadiusScale", innerGlowRadiusScale);
	innerGlowStrength = json.value("innerGlowStrength", innerGlowStrength);
	innerGlowEdgeSoftness = json.value("innerGlowEdgeSoftness", innerGlowEdgeSoftness);
	fantasyAuraEnabled = json.value("fantasyAuraEnabled", fantasyAuraEnabled);
	LoadVec3(json, "fantasyAuraColor", fantasyAuraColor);
	fantasyAuraRadiusScale = json.value("fantasyAuraRadiusScale", fantasyAuraRadiusScale);
	fantasyAuraStrength = json.value("fantasyAuraStrength", fantasyAuraStrength);
	fantasyAuraShimmerStrength = json.value("fantasyAuraShimmerStrength", fantasyAuraShimmerStrength);
	fantasyAuraShimmerScale = json.value("fantasyAuraShimmerScale", fantasyAuraShimmerScale);
	fantasyAuraShimmerSpeed = json.value("fantasyAuraShimmerSpeed", fantasyAuraShimmerSpeed);
	useLightRangeForDanger = json.value("useLightRangeForDanger", useLightRangeForDanger);
	dangerRadius = json.value("dangerRadius", dangerRadius);
	innerRadius = json.value("innerRadius", innerRadius);
	gameplayPriority = json.value("gameplayPriority", gameplayPriority);
	stageSelectAccessMode = json.value("stageSelectAccessMode", stageSelectAccessMode);
	occlusionCreatesShadow = json.value("occlusionCreatesShadow", occlusionCreatesShadow);
	visualShadowEnabled = json.value("visualShadowEnabled", visualShadowEnabled);
	visualShadowStrength = json.value("visualShadowStrength", visualShadowStrength);
	visualShadowBias = json.value("visualShadowBias", visualShadowBias);
	visualShadowNormalBias = json.value("visualShadowNormalBias", visualShadowNormalBias);
	visualShadowSoftness = json.value("visualShadowSoftness", visualShadowSoftness);
	visualShadowNear = json.value("visualShadowNear", visualShadowNear);
	gameplayReadabilityEnabled = json.value("gameplayReadabilityEnabled", gameplayReadabilityEnabled);
	dangerReadabilityStrength = json.value("dangerReadabilityStrength", dangerReadabilityStrength);
	LoadVec3(json, "shadowReadabilityColor", shadowReadabilityColor);
	shadowReadabilityStrength = json.value("shadowReadabilityStrength", shadowReadabilityStrength);
	boundaryOutlineEnabled = json.value("boundaryOutlineEnabled", boundaryOutlineEnabled);
	boundaryOutlineStrength = json.value("boundaryOutlineStrength", boundaryOutlineStrength);
	boundaryHazeEnabled = json.value("boundaryHazeEnabled", boundaryHazeEnabled);
	boundaryHazeStrength = json.value("boundaryHazeStrength", boundaryHazeStrength);
	boundaryHazeScale = json.value("boundaryHazeScale", boundaryHazeScale);
	boundaryHazeSpeed = json.value("boundaryHazeSpeed", boundaryHazeSpeed);
	boundaryWidth = json.value("boundaryWidth", boundaryWidth);
	visualEdgeSoftness = json.value("visualEdgeSoftness", visualEdgeSoftness);
	LoadConeData(json);
	damagePerSecond = json.value("damagePerSecond", damagePerSecond);
	damageDistanceFalloff = json.value("damageDistanceFalloff", damageDistanceFalloff);
	damageFalloffExponent = json.value("damageFalloffExponent", damageFalloffExponent);
	playerSampleHeight = json.value("playerSampleHeight", playerSampleHeight);
	rayStartOffset = json.value("rayStartOffset", rayStartOffset);
	rayEndOffset = json.value("rayEndOffset", rayEndOffset);
	shadowCollisionMask = json.value("shadowCollisionMask", shadowCollisionMask);
	shadowTypeMask = json.value("shadowTypeMask", shadowTypeMask);
	Sanitize();
	ResetRuntime();
}

void ECS::cmp_GameLightEmitter::ExposeToEditor()
{
	ImGui::Checkbox("ゲームライト有効###Game Light Enabled", &enabled);
	ImGui::Checkbox("描画ライトを出す", &renderLight);
	ImGui::Checkbox("光が届く範囲をDangerにする", &gameplayDangerEnabled);
	static const char* kEmissionShapes[] = { "Point / 全方向", "Spot / 懐中電灯" };
	emissionShape = std::clamp(emissionShape, 0, 1);
	ImGui::Combo("発光形状###Emission Shape", &emissionShape, kEmissionShapes, IM_ARRAYSIZE(kEmissionShapes));

	ImGui::Checkbox("Transform位置を使う", &followTransform);
	if (!followTransform) ImGui::DragFloat3("手動位置###Manual Position", &manualPosition.x, 0.1f);
	ImGui::DragFloat3("ローカルオフセット###Local Offset", &localOffset.x, 0.05f);

	EditorGameLight_Render();
	EditorGameLight_Glow();
	EditorGameLight_Gameplay();
	EditorGameLight_Boundary();
	EditorGameLight_Presets();
	EditorGameLight_Runtime();
}

// 描画ライト (色・強さ・範囲・Spot の円錐)。
void ECS::cmp_GameLightEmitter::EditorGameLight_Render()
{
	ImGui::SeparatorText("描画点ライト");
	ImGui::ColorEdit3("ライト色###Light Color", &color.x);
	ImGui::DragFloat("光量###Intensity", &intensity, 0.1f, 0.0f, 100000.0f, "%.3f");
	ImGui::DragFloat("ライト範囲###Light Range", &range, 0.1f, 0.01f, 100000.0f, "%.2f");
	ImGui::DragInt("描画優先度###Render Priority", &renderPriority, 1.0f, -10000, 10000);
	if (emissionShape == static_cast<int>(LocalLightShape::Spot))
	{
		ImGui::SeparatorText("Spot Cone / Gameplay共通");
		ExposeConeEditor();
	}
}

// 周囲を柔らかく光らせる Glow / Inner Glow / Fantasy Veil。
void ECS::cmp_GameLightEmitter::EditorGameLight_Glow()
{
	ImGui::SeparatorText("周囲の発光");
	ImGui::Checkbox("周囲を柔らかく発光させる", &surroundingGlowEnabled);
	if (surroundingGlowEnabled)
	{
		ImGui::Checkbox("発光半径=Light Range", &useLightRangeForGlow);
		if (!useLightRangeForGlow)
		{
			ImGui::DragFloat("光彩半径###Glow Radius", &glowRadius, 0.1f, 0.01f, 100000.0f, "%.2f");
		}
		ImGui::DragFloat("光彩強度###Glow Strength", &glowStrength, 0.01f, 0.0f, 16.0f, "%.3f");
		ImGui::DragInt("表示優先度###Visual Priority", &visualPriority, 1.0f, -10000, 10000);
		ImGui::Checkbox("Layered Inner Aura / 内側へ別色を重ねる", &layeredGlowEnabled);
		if (layeredGlowEnabled)
		{
			ImGui::ColorEdit3("内側オーラ色###Inner Aura Color", &innerGlowColor.x);
			ImGui::DragFloat("内側オーラ半径###Inner Aura Radius", &innerGlowRadiusScale, 0.01f, 0.05f, 1.0f, "%.2f x");
			ImGui::DragFloat("内側オーラ強度###Inner Aura Strength", &innerGlowStrength, 0.01f, 0.0f, 16.0f, "%.3f");
			ImGui::DragFloat("内側オーラ柔らかさ###Inner Aura Softness", &innerGlowEdgeSoftness, 0.01f, 0.0f, 0.45f, "%.3f");
		}
		ImGui::Checkbox("Fantasy Veil / 幻想的な薄いオーラ", &fantasyAuraEnabled);
		if (fantasyAuraEnabled)
		{
			ImGui::ColorEdit3("Fantasy オーラ色###Fantasy Aura Color", &fantasyAuraColor.x);
			ImGui::DragFloat("Fantasy オーラ半径###Fantasy Aura Radius", &fantasyAuraRadiusScale, 0.01f, 0.10f, 1.5f, "%.2f x");
			ImGui::DragFloat("Fantasy オーラ強度###Fantasy Aura Strength", &fantasyAuraStrength, 0.01f, 0.0f, 2.0f, "%.3f");
			ImGui::DragFloat("幻想的なきらめき###Fantasy Shimmer", &fantasyAuraShimmerStrength, 0.01f, 0.0f, 1.0f, "%.2f");
			ImGui::DragFloat("Fantasy ノイズ拡大率###Fantasy Noise Scale", &fantasyAuraShimmerScale, 0.01f, 0.02f, 8.0f, "%.2f");
			ImGui::DragFloat("Fantasy 移動速度###Fantasy Move Speed", &fantasyAuraShimmerSpeed, 0.01f, 0.0f, 4.0f, "%.2f");
		}
		ImGui::TextDisabled("光量ではなく表面色を穏やかに染めるため、花や地面の元の色を残します。");
	}
}

// 光が届く範囲の Danger 判定と、遮蔽物の影・見やすさの強調。
void ECS::cmp_GameLightEmitter::EditorGameLight_Gameplay()
{
	ImGui::SeparatorText("危険 / 影 Gameplay");
	ImGui::Checkbox("Danger半径=Light Range", &useLightRangeForDanger);
	if (!useLightRangeForDanger)
	{
		ImGui::DragFloat("危険半径###Danger Radius", &dangerRadius, 0.1f, 0.01f, 100000.0f, "%.2f");
	}
	ImGui::DragFloat("内側半径###Inner Radius", &innerRadius, 0.05f, 0.0f, 100000.0f, "%.2f");
	ImGui::DragInt("Gameplay 優先度###Gameplay Priority", &gameplayPriority, 1.0f, -10000, 10000);
	static const char* kStageSelectAccessModes[] =
	{
		"Follow Gameplay / 照射部は不可・影は可能",
		"Always Allow / 常に侵入可能",
		"Always Block / 常に侵入不可能",
	};
	stageSelectAccessMode = std::clamp(stageSelectAccessMode, 0, 2);
	ImGui::Combo("StageSelect2への入口###StageSelect2 Entry", &stageSelectAccessMode, kStageSelectAccessModes, IM_ARRAYSIZE(kStageSelectAccessModes));
	ImGui::DragFloat("毎秒ダメージ###Damage / sec", &damagePerSecond, 0.01f, 0.0f, 10.0f, "%.3f");
	ImGui::Checkbox("距離でDamageを減衰", &damageDistanceFalloff);
	if (damageDistanceFalloff) ImGui::DragFloat("Damage 減衰###Damage Falloff", &damageFalloffExponent, 0.05f, 0.1f, 8.0f, "%.2f");
	ImGui::Checkbox("遮蔽物の裏をゲーム判定でShadowにする", &occlusionCreatesShadow);
	ImGui::Checkbox("遮蔽物の描画影も出す", &visualShadowEnabled);
	if (visualShadowEnabled)
	{
		ImGui::DragFloat("表示影強度###Visual Shadow Strength", &visualShadowStrength, 0.01f, 0.0f, 1.0f, "%.2f");
		ImGui::DragFloat("ワールド影バイアス###World Shadow Bias", &visualShadowBias, 0.001f, 0.0005f, 0.25f, "%.4f");
		ImGui::DragFloat("法線影バイアス###Normal Shadow Bias", &visualShadowNormalBias, 0.001f, 0.0f, 0.25f, "%.4f");
		ImGui::DragFloat("影の柔らかさ###Shadow Softness", &visualShadowSoftness, 0.05f, 0.35f, 4.0f, "%.2f");
		ImGui::DragFloat("影近い Plane###Shadow Near Plane", &visualShadowNear, 0.01f, 0.01f, 10.0f, "%.2f");
		ImGui::TextDisabled("6面シャドウマップで、画面外を含む周囲のモデルが実際に影を落とします。描画影は優先度順で最大4灯です。");
	}
	ImGui::SeparatorText("危険・安全の見やすさ");
	ImGui::Checkbox("照射面と安全な影を補助表示", &gameplayReadabilityEnabled);
	if (gameplayReadabilityEnabled)
	{
		ImGui::DragFloat("危険表示の強調###Danger Highlight", &dangerReadabilityStrength, 0.01f, 0.0f, 2.0f, "%.2f");
		ImGui::ColorEdit3("安全影色調###Safe Shadow Tint", &shadowReadabilityColor.x);
		ImGui::DragFloat("安全影 Highlight###Safe Shadow Highlight", &shadowReadabilityStrength, 0.01f, 0.0f, 2.0f, "%.2f");
		ImGui::TextDisabled("同じCube Shadowを使い、光が届く面と遮蔽物の裏を視認しやすくします。");
	}
}

// Danger 範囲の縁 (アウトライン・もや) と判定レイの設定。
void ECS::cmp_GameLightEmitter::EditorGameLight_Boundary()
{
	ImGui::SeparatorText("危険 Boundary / 範囲表示###Danger Boundary / 範囲表示");
	ImGui::Checkbox("Danger範囲アウトライン", &boundaryOutlineEnabled);
	if (boundaryOutlineEnabled)
		ImGui::DragFloat("輪郭強度###Outline Strength", &boundaryOutlineStrength, 0.02f, 0.0f, 2.0f, "%.2f");
	ImGui::Checkbox("判定境界にもやを出す", &boundaryHazeEnabled);
	if (boundaryHazeEnabled)
	{
		ImGui::DragFloat("かすみ強度###Haze Strength", &boundaryHazeStrength, 0.01f, 0.0f, 2.0f, "%.2f");
		ImGui::DragFloat("かすみノイズ拡大率###Haze Noise Scale", &boundaryHazeScale, 0.01f, 0.02f, 8.0f, "%.2f");
		ImGui::DragFloat("かすみ移動速度###Haze Move Speed", &boundaryHazeSpeed, 0.01f, 0.0f, 4.0f, "%.2f");
		ImGui::DragFloat("境界の幅###Boundary Width", &boundaryWidth, 0.005f, 0.01f, 0.45f, "%.3f");
		ImGui::TextDisabled("もやは外周の立体感だけに使い、光の範囲自体はぼかしません。");
	}
	ImGui::DragFloat("端柔らかさ (0=硬い)###Edge Softness (0=Hard)", &visualEdgeSoftness, 0.002f, 0.0f, 0.45f, "%.3f");
	ImGui::DragFloat("プレイヤー サンプル高さ###Player Sample Height", &playerSampleHeight, 0.05f, -10.0f, 10.0f, "%.2f");
	if (occlusionCreatesShadow)
	{
		ImGui::DragFloat("レイ開始位置のオフセット###Ray Start Offset", &rayStartOffset, 0.01f, 0.0f, 10.0f, "%.3f");
		ImGui::DragFloat("レイ終了オフセット###Ray End Offset", &rayEndOffset, 0.01f, 0.0f, 10.0f, "%.3f");
		ImGui::InputScalar("影衝突マスク###Shadow Collision Mask", ImGuiDataType_U16, &shadowCollisionMask, nullptr, nullptr, "%04X", ImGuiInputTextFlags_CharsHexadecimal);
		ImGui::InputScalar("影種類マスク###Shadow Type Mask", ImGuiDataType_U32, &shadowTypeMask, nullptr, nullptr, "%08X", ImGuiInputTextFlags_CharsHexadecimal);
	}
}

// よく使う組み合わせのプリセット。
void ECS::cmp_GameLightEmitter::EditorGameLight_Presets()
{
	if (ImGui::Button("危険ランププリセット###Danger Lamp Preset"))
	{
		color = { 1.0f, 0.32f, 0.10f };
		intensity = 14.0f;
		range = 8.0f;
		useLightRangeForDanger = true;
		innerRadius = 0.0f;
		surroundingGlowEnabled = true;
		useLightRangeForGlow = true;
		glowStrength = 0.38f;
		visualPriority = 50;
		occlusionCreatesShadow = true;
		visualShadowEnabled = true;
		visualShadowStrength = 0.90f;
		gameplayPriority = 50;
		stageSelectAccessMode = static_cast<int>(LightingZoneAccessMode::FollowGameplay);
		gameplayReadabilityEnabled = true;
		dangerReadabilityStrength = 0.68f;
		shadowReadabilityColor = { 0.12f, 0.24f, 0.58f };
		shadowReadabilityStrength = 0.60f;
		boundaryOutlineEnabled = true;
		boundaryOutlineStrength = 1.0f;
		boundaryHazeEnabled = true;
		boundaryHazeStrength = 0.58f;
		boundaryHazeScale = 0.72f;
		boundaryHazeSpeed = 0.34f;
		boundaryWidth = 0.04f;
		visualEdgeSoftness = 0.0f;
	}
	ImGui::SameLine();
	if (ImGui::Button("Flashlight 危険プリセット###Flashlight Danger Preset"))
	{
		emissionShape = static_cast<int>(LocalLightShape::Spot);
		color = { 1.0f, 0.78f, 0.30f };
		intensity = 16.0f;
		range = 14.0f;
		spotInnerAngleDegrees = 17.0f;
		spotOuterAngleDegrees = 30.0f;
		spotFalloff = 1.5f;
		surroundingGlowEnabled = true;
		glowStrength = 0.32f;
		visualShadowEnabled = true;
		gameplayReadabilityEnabled = true;
		dangerReadabilityStrength = 0.60f;
		shadowReadabilityStrength = 0.62f;
		boundaryOutlineEnabled = true;
		boundaryOutlineStrength = 1.0f;
		boundaryHazeEnabled = true;
		boundaryHazeStrength = 0.55f;
		boundaryHazeScale = 0.82f;
		boundaryHazeSpeed = 0.38f;
		boundaryWidth = 0.04f;
		visualEdgeSoftness = 0.0f;
	}
	if (ImGui::Button("月光ランププリセット###Moon Lamp Preset"))
	{
		color = { 0.36f, 0.58f, 1.0f };
		intensity = 8.0f;
		range = 10.0f;
		useLightRangeForDanger = true;
		surroundingGlowEnabled = true;
		useLightRangeForGlow = true;
		glowStrength = 0.40f;
		occlusionCreatesShadow = true;
		visualShadowEnabled = true;
		visualShadowStrength = 0.82f;
	}
}

// 実行中の状態表示。
void ECS::cmp_GameLightEmitter::EditorGameLight_Runtime()
{
	Sanitize();
	ImGui::SeparatorText("実行時");
	ImGui::Text("ライトスロット: %d / 発光スロット: %d", runtimeLightSlot, runtimeVisualZoneSlot);
	ImGui::Text("範囲内: %d / 危険: %d / 遮蔽: %d", runtimePlayersInside, runtimePlayersDanger, runtimePlayersBlocked);
	ImGui::Text("位置: %.2f, %.2f, %.2f", runtimePosition.x, runtimePosition.y, runtimePosition.z);
	if (emissionShape == static_cast<int>(LocalLightShape::Spot))
		ImGui::Text("方向: %.3f, %.3f, %.3f", runtimeDirection.x, runtimeDirection.y, runtimeDirection.z);
	ImGui::TextWrapped("%s", runtimeStatus.c_str());
	ImGui::TextDisabled("Collider RayでPlayerへの光到達とDamageを判定し、Visual Shadow ON時は6方向の実シャドウマップを描画します。");
}

namespace HRGen_cmp_GameLightEmitter
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_GameLightEmitter);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 720;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Light;

	static bool Has(ECS::World& w, ECS::Entity e) { return w.Has<ECS::cmp_GameLightEmitter>(e); }
	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e)) w.Emplace<ECS::TransformComponent>(e);
		if (!w.Has<ECS::cmp_GameLightEmitter>(e)) w.Emplace<ECS::cmp_GameLightEmitter>(e);
	}
	static void Remove(ECS::World& w, ECS::Entity e) { w.Remove<ECS::cmp_GameLightEmitter>(e); }
	static void Draw(ECS::World& w, ECS::Entity e) { if (auto* c = w.Get<ECS::cmp_GameLightEmitter>(e)) c->ExposeToEditor(); }
	static bool Save(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_GameLightEmitter>(e); if (!c) return false; c->SaveData(out); return true;
	}
	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_GameLightEmitter>(e); if (!c) c = w.Emplace<ECS::cmp_GameLightEmitter>(e); if (c) c->LoadData(in);
	}
}

void Register_cmp_GameLightEmitter(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host, cmp_GameLightEmitter, HRGen_cmp_GameLightEmitter::kCategory, HRGen_cmp_GameLightEmitter::kOrder,
		&HRGen_cmp_GameLightEmitter::Has, &HRGen_cmp_GameLightEmitter::Add,
		&HRGen_cmp_GameLightEmitter::Remove, &HRGen_cmp_GameLightEmitter::Draw);

	ECS::ECSComponentFactory::Instance().RegisterRawOwned(
		HRGen_cmp_GameLightEmitter::kTypeKey, HRGen_cmp_GameLightEmitter::kOrder, ownerId,
		&HRGen_cmp_GameLightEmitter::Has, &HRGen_cmp_GameLightEmitter::Add,
		&HRGen_cmp_GameLightEmitter::Save, &HRGen_cmp_GameLightEmitter::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_GameLightEmitter::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_GameLightEmitter::kTypeKey);
		host.Log(message.c_str());
	}
	(void)scene;
}
