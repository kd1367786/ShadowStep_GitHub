#include "Pch.h"
#include "Scr/Game/Ui/cmp_PersonaBackdrop.h"

#include <imgui_stdlib.h>

#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"

namespace
{
	float PersonaBackdrop_Clamp(float value, float fallback, float minValue, float maxValue)
	{
		if (!std::isfinite(value)) return fallback;
		return std::clamp(value, minValue, maxValue);
	}

	void PersonaBackdrop_EditColor(const char* label, DirectX::XMFLOAT4& color)
	{
		float rgba[4]{ color.x, color.y, color.z, color.w };
		if (ImGui::ColorEdit4(label, rgba))
		{
			color = { rgba[0], rgba[1], rgba[2], rgba[3] };
		}
	}

	void PersonaBackdrop_SaveColor(Json& json, const char* key, const DirectX::XMFLOAT4& color)
	{
		json[key] = Json::array({ color.x, color.y, color.z, color.w });
	}

	void PersonaBackdrop_LoadColor(const Json& json, const char* key, DirectX::XMFLOAT4& color)
	{
		if (!json.contains(key)) return;
		const Json& value = json[key];
		if (!value.is_array() || value.size() < 4) return;
		color.x = value[0].get<float>();
		color.y = value[1].get<float>();
		color.z = value[2].get<float>();
		color.w = value[3].get<float>();
	}

	void PersonaBackdrop_SaveVec2(Json& json, const char* key, const DirectX::XMFLOAT2& v)
	{
		json[key] = Json::array({ v.x, v.y });
	}

	void PersonaBackdrop_LoadVec2(const Json& json, const char* key, DirectX::XMFLOAT2& v)
	{
		if (!json.contains(key)) return;
		const Json& value = json[key];
		if (!value.is_array() || value.size() < 2) return;
		v.x = value[0].get<float>();
		v.y = value[1].get<float>();
	}

	void PersonaBackdrop_ClampVec2(DirectX::XMFLOAT2& v, const DirectX::XMFLOAT2& fallback, float limit)
	{
		v.x = PersonaBackdrop_Clamp(v.x, fallback.x, -limit, limit);
		v.y = PersonaBackdrop_Clamp(v.y, fallback.y, -limit, limit);
	}
}

void ECS::cmp_PersonaBackdrop::Sanitize()
{
	opacity = PersonaBackdrop_Clamp(opacity, 1.0f, 0.0f, 1.0f);

	stripeAngleDegrees = PersonaBackdrop_Clamp(stripeAngleDegrees, -22.0f, -180.0f, 180.0f);
	stripeWidth = PersonaBackdrop_Clamp(stripeWidth, 0.24f, 0.01f, 2.0f);
	stripeScrollSpeed = PersonaBackdrop_Clamp(stripeScrollSpeed, 0.055f, -4.0f, 4.0f);
	stripeSoftness = PersonaBackdrop_Clamp(stripeSoftness, 0.06f, 0.001f, 0.49f);
	stripeStrength = PersonaBackdrop_Clamp(stripeStrength, 1.0f, 0.0f, 1.0f);

	halftoneScale = PersonaBackdrop_Clamp(halftoneScale, 26.0f, 1.0f, 200.0f);
	halftoneStrength = PersonaBackdrop_Clamp(halftoneStrength, 0.55f, 0.0f, 1.0f);
	halftoneScrollSpeed = PersonaBackdrop_Clamp(halftoneScrollSpeed, 0.09f, -4.0f, 4.0f);

	burstStrength = PersonaBackdrop_Clamp(burstStrength, 0.45f, 0.0f, 1.0f);
	burstSpinSpeed = PersonaBackdrop_Clamp(burstSpinSpeed, 0.10f, -4.0f, 4.0f);
	burstCenterX = PersonaBackdrop_Clamp(burstCenterX, -0.18f, -2.0f, 2.0f);
	burstCenterY = PersonaBackdrop_Clamp(burstCenterY, 0.06f, -2.0f, 2.0f);
	rayCount = PersonaBackdrop_Clamp(rayCount, 14.0f, 1.0f, 64.0f);

	vignetteStrength = PersonaBackdrop_Clamp(vignetteStrength, 0.55f, 0.0f, 1.0f);
	grainStrength = PersonaBackdrop_Clamp(grainStrength, 0.035f, 0.0f, 0.5f);

	holeRadius = PersonaBackdrop_Clamp(holeRadius, 0.0f, 0.0f, 2.0f);
	holeSoftness = PersonaBackdrop_Clamp(holeSoftness, 0.18f, 0.001f, 1.0f);

	windowHalfHeight = PersonaBackdrop_Clamp(windowHalfHeight, 0.0f, 0.0f, 2.0f);
	windowCenterY = PersonaBackdrop_Clamp(windowCenterY, 0.0f, -1.0f, 1.0f);
	windowAngleDegrees = PersonaBackdrop_Clamp(windowAngleDegrees, -6.0f, -89.0f, 89.0f);
	windowSoftness = PersonaBackdrop_Clamp(windowSoftness, 0.003f, 0.0005f, 0.2f);
	windowEdgeWidth = PersonaBackdrop_Clamp(windowEdgeWidth, 0.012f, 0.0f, 0.2f);
	windowJag = PersonaBackdrop_Clamp(windowJag, 0.0f, 0.0f, 0.2f);
	windowTintStrength = PersonaBackdrop_Clamp(windowTintStrength, 0.25f, 0.0f, 1.0f);
	transitionOpenSeconds = PersonaBackdrop_Clamp(transitionOpenSeconds, 0.45f, 0.0f, 3.0f);
	runtimeTransitionOpen = PersonaBackdrop_Clamp(runtimeTransitionOpen, 0.0f, 0.0f, 1.0f);

	selectionKickSeconds = PersonaBackdrop_Clamp(selectionKickSeconds, 0.42f, 0.0f, 3.0f);
	flashSeconds = PersonaBackdrop_Clamp(flashSeconds, 0.22f, 0.0f, 3.0f);

	runtimeSelectionKick = PersonaBackdrop_Clamp(runtimeSelectionKick, 0.0f, 0.0f, 1.0f);
	runtimeFlash = PersonaBackdrop_Clamp(runtimeFlash, 0.0f, 0.0f, 1.0f);
	if (!std::isfinite(runtimeTime)) runtimeTime = 0.0f;
	if (!std::isfinite(runtimeKickDirection) || runtimeKickDirection == 0.0f) runtimeKickDirection = 1.0f;

	cutInOpacity = PersonaBackdrop_Clamp(cutInOpacity, 1.0f, 0.0f, 1.0f);
	captureYawDegrees = PersonaBackdrop_Clamp(captureYawDegrees, -25.0f, -180.0f, 180.0f);
	capturePitchDegrees = PersonaBackdrop_Clamp(capturePitchDegrees, 8.0f, -89.0f, 89.0f);
	captureResolution = PersonaBackdrop_Clamp(captureResolution, 1024.0f, 128.0f, 4096.0f);
	PersonaBackdrop_ClampVec2(ghostCenter, { -0.56f, -0.03f }, 4.0f);
	ghostHeight = PersonaBackdrop_Clamp(ghostHeight, 0.78f, 0.01f, 8.0f);
	ghostRotationDegrees = PersonaBackdrop_Clamp(ghostRotationDegrees, 4.0f, -180.0f, 180.0f);
	ghostBobAmplitude = PersonaBackdrop_Clamp(ghostBobAmplitude, 0.01f, 0.0f, 0.5f);
	ghostBobHz = PersonaBackdrop_Clamp(ghostBobHz, 0.35f, 0.0f, 10.0f);
	ghostSwayDegrees = PersonaBackdrop_Clamp(ghostSwayDegrees, 1.5f, 0.0f, 45.0f);
	ghostIntroSeconds = PersonaBackdrop_Clamp(ghostIntroSeconds, 0.55f, 0.0f, 5.0f);
	ghostKickDistance = PersonaBackdrop_Clamp(ghostKickDistance, 0.05f, 0.0f, 1.0f);
	sinkDepth = PersonaBackdrop_Clamp(sinkDepth, 1.3f, 0.0f, 4.0f);
	trailStrength = PersonaBackdrop_Clamp(trailStrength, 0.65f, 0.0f, 1.0f);
	PersonaBackdrop_ClampVec2(sunPosition, { -1.25f, 0.28f }, 6.0f);
	beamHalfAngleDegrees = PersonaBackdrop_Clamp(beamHalfAngleDegrees, 10.0f, 0.1f, 80.0f);
	beamStrength = PersonaBackdrop_Clamp(beamStrength, 0.24f, 0.0f, 1.0f);
	beamSlats = PersonaBackdrop_Clamp(beamSlats, 1.0f, 0.0f, 2.0f);
	windowBeamKeep = PersonaBackdrop_Clamp(windowBeamKeep, 0.35f, 0.0f, 1.0f);
	echoDistance = PersonaBackdrop_Clamp(echoDistance, 1.05f, -6.0f, 6.0f);
	PersonaBackdrop_ClampVec2(echoOffset, { 0.0f, 0.0f }, 4.0f);
	echoHeight = PersonaBackdrop_Clamp(echoHeight, 2.0f, 0.01f, 12.0f);
	echoRotationDegrees = PersonaBackdrop_Clamp(echoRotationDegrees, -8.0f, -180.0f, 180.0f);
	echoStrength = PersonaBackdrop_Clamp(echoStrength, 0.8f, 0.0f, 1.0f);
	echoWindowKeep = PersonaBackdrop_Clamp(echoWindowKeep, 0.22f, 0.0f, 1.0f);
	plateTop = PersonaBackdrop_Clamp(plateTop, 0.392f, -1.0f, 2.0f);
	plateLineWidth = PersonaBackdrop_Clamp(plateLineWidth, 0.0035f, 0.0f, 0.05f);
	plateStrength = PersonaBackdrop_Clamp(plateStrength, 1.0f, 0.0f, 1.0f);
	calmStart = PersonaBackdrop_Clamp(calmStart, 0.10f, -1.0f, 1.0f);
	calmEnd = PersonaBackdrop_Clamp(calmEnd, 0.22f, -1.0f, 1.0f);
	inkThreshold = PersonaBackdrop_Clamp(inkThreshold, 0.16f, 0.0f, 1.0f);
	darkThreshold = PersonaBackdrop_Clamp(darkThreshold, 0.48f, 0.0f, 1.0f);
	lightThreshold = PersonaBackdrop_Clamp(lightThreshold, 0.74f, 0.0f, 1.0f);
	cutInHalftoneScale = PersonaBackdrop_Clamp(cutInHalftoneScale, 150.0f, 4.0f, 600.0f);
	fresnelRim = PersonaBackdrop_Clamp(fresnelRim, 0.6f, 0.0f, 1.0f);
	outlineWidth = PersonaBackdrop_Clamp(outlineWidth, 0.009f, 0.0f, 0.1f);
	rimWidth = PersonaBackdrop_Clamp(rimWidth, 0.01f, 0.0f, 0.1f);
	PersonaBackdrop_ClampVec2(dropOffset, { 0.022f, -0.012f }, 0.5f);
	dropStrength = PersonaBackdrop_Clamp(dropStrength, 1.0f, 0.0f, 1.0f);

	interactionSeVolume = PersonaBackdrop_Clamp(interactionSeVolume, 0.6f, 0.0f, 1.0f);
	gazeYawDegrees = PersonaBackdrop_Clamp(gazeYawDegrees, 30.0f, 0.0f, 90.0f);
	gazePitchDegrees = PersonaBackdrop_Clamp(gazePitchDegrees, 10.0f, 0.0f, 45.0f);
	strokeWeight = PersonaBackdrop_Clamp(strokeWeight, 0.6f, 0.0f, 1.0f);
}

void ECS::cmp_PersonaBackdrop::ExposeToEditor()
{
	ImGui::Checkbox("有効###Enabled", &enabled);
	ImGui::SliderFloat("不透明度###Opacity", &opacity, 0.0f, 1.0f, "%.2f");
	ImGui::TextDisabled("Opacity 1 で後ろの3Dを完全に隠します。3Dを見せたい時は下げるか Hole Radius を使ってください。");

	EditorBackdrop_Pattern();
	EditorBackdrop_WindowAndReaction();
	EditorBackdrop_Colors();
	EditorBackdrop_CutIn();
	EditorBackdrop_Interaction();
}

// 背景の柄 (斜めストライプ・網点・集中線) と仕上げ。
void ECS::cmp_PersonaBackdrop::EditorBackdrop_Pattern()
{
	if (ImGui::CollapsingHeader("縞模様###Stripe", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::SliderFloat("しま模様角度###Stripe Angle", &stripeAngleDegrees, -180.0f, 180.0f, "%.1f");
		ImGui::SliderFloat("しま模様幅###Stripe Width", &stripeWidth, 0.02f, 1.0f, "%.3f");
		ImGui::SliderFloat("縞模様スクロール###Stripe Scroll", &stripeScrollSpeed, -1.0f, 1.0f, "%.3f");
		ImGui::SliderFloat("しま模様柔らかさ###Stripe Softness", &stripeSoftness, 0.001f, 0.49f, "%.3f");
		ImGui::SliderFloat("しま模様強度###Stripe Strength", &stripeStrength, 0.0f, 1.0f, "%.2f");
	}

	if (ImGui::CollapsingHeader("網点###Halftone", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::SliderFloat("Halftone 拡大率###Halftone Scale", &halftoneScale, 1.0f, 120.0f, "%.1f");
		ImGui::SliderFloat("Halftone 強度###Halftone Strength", &halftoneStrength, 0.0f, 1.0f, "%.2f");
		ImGui::SliderFloat("網点スクロール###Halftone Scroll", &halftoneScrollSpeed, -1.0f, 1.0f, "%.3f");
	}

	if (ImGui::CollapsingHeader("放射状バースト###Radial Burst", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::SliderFloat("バースト強度###Burst Strength", &burstStrength, 0.0f, 1.0f, "%.2f");
		ImGui::SliderFloat("バースト回転###Burst Spin", &burstSpinSpeed, -1.0f, 1.0f, "%.3f");
		ImGui::SliderFloat("バースト中央 X###Burst Center X", &burstCenterX, -1.0f, 1.0f, "%.3f");
		ImGui::SliderFloat("バースト中心Y###Burst Center Y", &burstCenterY, -1.0f, 1.0f, "%.3f");
		ImGui::SliderFloat("レイ数###Ray Count", &rayCount, 3.0f, 48.0f, "%.0f");
	}

	if (ImGui::CollapsingHeader("終了###Finish"))
	{
		ImGui::SliderFloat("周辺減光###Vignette", &vignetteStrength, 0.0f, 1.0f, "%.2f");
		ImGui::SliderFloat("粒状ノイズ###Grain", &grainStrength, 0.0f, 0.2f, "%.3f");
		ImGui::SliderFloat("Hole 半径###Hole Radius", &holeRadius, 0.0f, 1.2f, "%.3f");
		ImGui::SliderFloat("Hole 柔らかさ###Hole Softness", &holeSoftness, 0.001f, 0.6f, "%.3f");
	}
}

// 3D を覗かせる斜めの窓と、ステージ選択への反応。
void ECS::cmp_PersonaBackdrop::EditorBackdrop_WindowAndReaction()
{
	if (ImGui::CollapsingHeader("Slanted ウィンドウ###Slanted Window", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::TextDisabled("傾いた帯を抜いて後ろの3Dを見せます。Half Height 0 で窓なし。");
		ImGui::SliderFloat("ウィンドウ高さの半分###Window Half Height", &windowHalfHeight, 0.0f, 0.6f, "%.3f");
		ImGui::SliderFloat("ウィンドウ中央 Y###Window Center Y", &windowCenterY, -0.5f, 0.5f, "%.3f");
		ImGui::SliderFloat("ウィンドウ角度###Window Angle", &windowAngleDegrees, -30.0f, 30.0f, "%.1f");
		ImGui::SliderFloat("ウィンドウ柔らかさ###Window Softness", &windowSoftness, 0.0005f, 0.05f, "%.4f");
		ImGui::SliderFloat("ウィンドウ端幅###Window Edge Width", &windowEdgeWidth, 0.0f, 0.05f, "%.4f");
		ImGui::SliderFloat("ウィンドウ Jag###Window Jag", &windowJag, 0.0f, 0.08f, "%.3f");
		ImGui::SliderFloat("ウィンドウ色調###Window Tint", &windowTintStrength, 0.0f, 1.0f, "%.2f");
	}

	if (ImGui::CollapsingHeader("ステージ選択 Link###Stage Select Link"))
	{
		ImGui::Checkbox("React へステージ選択###React To Stage Select", &reactToStageSelect);
		ImGui::TextDisabled("Carouselの選択変更で輪、決定でフラッシュを出します。");
		ImGui::Checkbox("開く ON ステージ遷移###Open On Stage Transition", &openOnStageTransition);
		ImGui::SliderFloat("遷移開く秒###Transition Open Seconds", &transitionOpenSeconds, 0.0f, 1.5f, "%.2f");
	}

	if (ImGui::CollapsingHeader("リアクション###Reaction"))
	{
		ImGui::SliderFloat("選択押し出し秒###Selection Kick Seconds", &selectionKickSeconds, 0.0f, 1.5f, "%.2f");
		ImGui::SliderFloat("Flash 秒###Flash Seconds", &flashSeconds, 0.0f, 1.5f, "%.2f");
		if (ImGui::Button("テスト選択押し出し###Test Selection Kick")) TriggerSelectionKick();
		ImGui::SameLine();
		if (ImGui::Button("テスト Flash###Test Flash")) TriggerFlash();
	}
}

void ECS::cmp_PersonaBackdrop::EditorBackdrop_Colors()
{
	if (ImGui::CollapsingHeader("色###Colors", ImGuiTreeNodeFlags_DefaultOpen))
	{
		PersonaBackdrop_EditColor("Back Color", backColor);
		PersonaBackdrop_EditColor("Stripe Color", stripeColor);
		PersonaBackdrop_EditColor("Halftone Color", halftoneColor);
		PersonaBackdrop_EditColor("Accent Color", accentColor);
		PersonaBackdrop_EditColor("Flash Color", flashColor);

		struct ColorPreset
		{
			const char* label;
			DirectX::XMFLOAT4 back, stripe, halftone, accent, flash;
		};
		static const ColorPreset kPresets[] = {
			{ "Preset: Crimson",
				{ 0.055f, 0.020f, 0.035f, 1.0f }, { 0.85f, 0.055f, 0.085f, 1.0f }, { 0.10f, 0.030f, 0.045f, 1.0f },
				{ 1.00f, 0.20f, 0.16f, 1.0f }, { 1.00f, 0.97f, 0.92f, 1.0f } },
			// 紫をメイン、白をサブにした配色。窓の縁とフラッシュが白になる。
			{ "Preset: Violet",
				{ 0.045f, 0.018f, 0.085f, 1.0f }, { 0.36f, 0.10f, 0.62f, 1.0f }, { 0.13f, 0.045f, 0.22f, 1.0f },
				{ 0.58f, 0.30f, 0.92f, 1.0f }, { 1.00f, 1.00f, 1.00f, 1.0f } },
			// 本編の明るい世界観に寄せたい時用。版面の作りは変えず、色だけ入れ替える。
			{ "Preset: Daylight",
				{ 0.97f, 0.94f, 0.86f, 1.0f }, { 0.16f, 0.45f, 0.72f, 1.0f }, { 0.92f, 0.86f, 0.74f, 1.0f },
				{ 0.98f, 0.55f, 0.20f, 1.0f }, { 1.00f, 1.00f, 0.98f, 1.0f } },
		};
		for (size_t i = 0; i < std::size(kPresets); ++i)
		{
			if (i > 0) ImGui::SameLine();
			const ColorPreset& preset = kPresets[i];
			if (!ImGui::Button(preset.label)) continue;
			backColor = preset.back;
			stripeColor = preset.stripe;
			halftoneColor = preset.halftone;
			accentColor = preset.accent;
			flashColor = preset.flash;
		}
	}
}

// プレイヤーモデルのカットイン (光の帯と壁の影)。
void ECS::cmp_PersonaBackdrop::EditorBackdrop_CutIn()
{
	if (ImGui::CollapsingHeader("ライト & 影切断-in###Light & Shadow Cut-in", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::TextDisabled("主役（ゴースト）を描き、光の帯・壁の影と一緒に組みます。");
		ImGui::Checkbox("切断-in 有効###Cut-in Enabled", &cutInEnabled);
		ImGui::SliderFloat("切断-in 不透明度###Cut-in Opacity", &cutInOpacity, 0.0f, 1.0f, "%.2f");
		if (ImGui::Button("導入演出を再生###Replay Intro")) runtimeTime = 0.0f;

		ImGui::SeparatorText("モデル");
		ImGui::InputText("モデルパス###Model Path", &cutInModelPath);
		ImGui::InputText("Idle アニメーション###Idle Animation", &cutInIdleAnimation);
		ImGui::InputText("押し出しアニメーション###Kick Animation", &cutInKickAnimation);
		ImGui::InputText("Confirm アニメーション###Confirm Animation", &cutInConfirmAnimation);
		ImGui::SliderFloat("Yawを記録###Capture Yaw", &captureYawDegrees, -180.0f, 180.0f, "%.1f");
		ImGui::SliderFloat("Pitchを記録###Capture Pitch", &capturePitchDegrees, -60.0f, 60.0f, "%.1f");
		ImGui::SliderFloat("捕捉解像度###Capture Resolution", &captureResolution, 256.0f, 2048.0f, "%.0f");

		ImGui::SeparatorText("ゴースト");
		ImGui::DragFloat2("Ghost 中央###Ghost Center", &ghostCenter.x, 0.002f, -2.0f, 2.0f, "%.3f");
		ImGui::SliderFloat("Ghost 高さ###Ghost Height", &ghostHeight, 0.1f, 2.5f, "%.3f");
		ImGui::SliderFloat("Ghost 回転###Ghost Rotation", &ghostRotationDegrees, -45.0f, 45.0f, "%.1f");
		ImGui::SliderFloat("上下揺れの振幅###Bob Amplitude", &ghostBobAmplitude, 0.0f, 0.06f, "%.3f");
		ImGui::SliderFloat("上下揺れ周波数###Bob Hz", &ghostBobHz, 0.0f, 2.0f, "%.2f");
		ImGui::SliderFloat("揺れ角（度）###Sway Degrees", &ghostSwayDegrees, 0.0f, 10.0f, "%.1f");
		ImGui::SliderFloat("Intro 秒###Intro Seconds", &ghostIntroSeconds, 0.0f, 2.0f, "%.2f");
		ImGui::SliderFloat("押し出し距離###Kick Distance", &ghostKickDistance, 0.0f, 0.2f, "%.3f");
		ImGui::SliderFloat("Trail 強度###Trail Strength", &trailStrength, 0.0f, 1.0f, "%.2f");

		ImGui::SeparatorText("ライト");
		ImGui::DragFloat2("ライト位置###Light Position", &sunPosition.x, 0.002f, -3.0f, 3.0f, "%.3f");
		ImGui::SliderFloat("Beam 半分角度###Beam Half Angle", &beamHalfAngleDegrees, 1.0f, 40.0f, "%.1f");
		ImGui::SliderFloat("Beam 強度###Beam Strength", &beamStrength, 0.0f, 1.0f, "%.2f");
		ImGui::SliderFloat("光線のスリット###Beam Slats", &beamSlats, 0.0f, 2.0f, "%.2f");
		ImGui::SliderFloat("Beam 中ウィンドウ###Beam In Window", &windowBeamKeep, 0.0f, 1.0f, "%.2f");

		ImGui::SeparatorText("壁影");
		ImGui::SliderFloat("壁影距離###Wall Shadow Distance", &echoDistance, 0.0f, 3.0f, "%.3f");
		ImGui::DragFloat2("壁影オフセット###Wall Shadow Offset", &echoOffset.x, 0.002f, -1.0f, 1.0f, "%.3f");
		ImGui::SliderFloat("壁影高さ###Wall Shadow Height", &echoHeight, 0.2f, 5.0f, "%.3f");
		ImGui::SliderFloat("壁影回転###Wall Shadow Rotation", &echoRotationDegrees, -45.0f, 45.0f, "%.1f");
		ImGui::SliderFloat("壁影強度###Wall Shadow Strength", &echoStrength, 0.0f, 1.0f, "%.2f");
		ImGui::SliderFloat("ウィンドウ内の壁影###Wall Shadow In Window", &echoWindowKeep, 0.0f, 1.0f, "%.2f");

		ImGui::SeparatorText("テキストの下");
		ImGui::TextDisabled("Plate Top より下（と窓の下縁より下）を1色で塗り、Calm の高さから光と影を消します。");
		ImGui::SliderFloat("Plate 上###Plate Top", &plateTop, 0.0f, 0.5f, "%.3f");
		ImGui::SliderFloat("Plate 線幅###Plate Line Width", &plateLineWidth, 0.0f, 0.02f, "%.4f");
		ImGui::SliderFloat("Plate 強度###Plate Strength", &plateStrength, 0.0f, 1.0f, "%.2f");
		ImGui::SliderFloat("穏やかな開始###Calm Start", &calmStart, -0.5f, 0.5f, "%.3f");
		ImGui::SliderFloat("穏やかな終了###Calm End", &calmEnd, -0.5f, 0.5f, "%.3f");

		ImGui::SeparatorText("色調");
		ImGui::SliderFloat("Ink しきい値 (Albedo)###Ink Threshold (Albedo)", &inkThreshold, 0.0f, 1.0f, "%.3f");
		ImGui::SliderFloat("Dark しきい値 (ライト)###Dark Threshold (Light)", &darkThreshold, 0.0f, 1.0f, "%.3f");
		ImGui::SliderFloat("ライトしきい値 (ライト)###Light Threshold (Light)", &lightThreshold, 0.0f, 1.0f, "%.3f");
		ImGui::SliderFloat("ドットの大きさ###Dot Scale", &cutInHalftoneScale, 20.0f, 400.0f, "%.0f");
		ImGui::SliderFloat("フレネル輪郭###Fresnel Rim", &fresnelRim, 0.0f, 1.0f, "%.2f");
		ImGui::SliderFloat("輪郭幅###Outline Width", &outlineWidth, 0.0f, 0.03f, "%.4f");
		ImGui::SliderFloat("Rim 幅###Rim Width", &rimWidth, 0.0f, 0.03f, "%.4f");
		ImGui::DragFloat2("Drop オフセット###Drop Offset", &dropOffset.x, 0.002f, -0.1f, 0.1f, "%.3f");
		ImGui::SliderFloat("Drop 強度###Drop Strength", &dropStrength, 0.0f, 1.0f, "%.2f");

		ImGui::SeparatorText("ワールド切り替え時の影");
		ImGui::Checkbox("ワールド切り替え時の影###World Switch Shadow", &worldSwitchShadow);
		if (ImGui::Button("テストワールド切替###Test World Switch")) runtimePreviewSwitchTime = 0.0f;
		ImGui::SameLine();
		ImGui::Checkbox("プレビュー ループ###Preview Loop", &previewWorldSwitchLoop);
		ImGui::SliderFloat("Sink 深さ###Sink Depth", &sinkDepth, 0.5f, 2.5f, "%.2f");
		ImGui::TextDisabled("ワールド切り替えで、主役が影へ沈み、影から出てきます。");
		PersonaBackdrop_EditColor("Flood Color", floodColor);

		ImGui::SeparatorText("切断-in 色");
		PersonaBackdrop_EditColor("Plate", plateColor);
		PersonaBackdrop_EditColor("Ghost Ink", ghostInkColor);
		PersonaBackdrop_EditColor("Ghost Dark", ghostDarkColor);
		PersonaBackdrop_EditColor("Ghost Mid", ghostMidColor);
		PersonaBackdrop_EditColor("Ghost Light", ghostLightColor);
		PersonaBackdrop_EditColor("Outline", outlineColor);
		PersonaBackdrop_EditColor("Rim (Light Side)", rimColor);
		PersonaBackdrop_EditColor("Drop Shadow", dropColor);
		PersonaBackdrop_EditColor("Light Beam", beamColor);
		PersonaBackdrop_EditColor("Wall Shadow", echoColor);
	}
}

// ゴーストとのふれあい。
void ECS::cmp_PersonaBackdrop::EditorBackdrop_Interaction()
{
	if (!ImGui::CollapsingHeader("ふれあい###Ghost Interaction", ImGuiTreeNodeFlags_DefaultOpen)) return;

	ImGui::Checkbox("ふれあい 有効###Interaction Enabled", &interactionEnabled);
	ImGui::Checkbox("操作案内を出す###Show Interaction Hint", &showInteractionHint);
	ImGui::TextDisabled("クリック（押してそのまま離す） / パッドY短押し: つつく（5回で怒る）");
	ImGui::TextDisabled("押したまま左右にこする / Y長押し: なでる（軌跡が光る。なで続けると喜び、たくさんなでると大喜び）");
	ImGui::TextDisabled("押したまま周りをぐるぐる: 目が回る / 15秒放置: うとうと → 眠る");
	ImGui::TextDisabled("重ねるだけでは、目で追う・気づく以外は反応しません。");

	static const char* kMoodNames[] = { "ふつう", "気づいた", "びっくり", "ぷんぷん", "なでられ中", "大好き", "目が回った", "うとうと", "すやすや", "わくわく" };
	const int mood = std::clamp(runtimeGhostMood, 0, static_cast<int>(std::size(kMoodNames)) - 1);
	ImGui::Text("今の気分: %s", kMoodNames[mood]);

	if (ImGui::Button("つつく###Debug Poke")) runtimeDebugPoke = true;
	ImGui::SameLine();
	if (ImGui::Button("なでる###Debug Pet")) runtimeDebugPet = true;
	ImGui::SameLine();
	if (ImGui::Button("怒る###Debug Grumpy")) runtimeDebugMood = 3;
	ImGui::SameLine();
	if (ImGui::Button("目が回る###Debug Dizzy")) runtimeDebugMood = 6;
	if (ImGui::Button("眠る###Debug Sleep")) runtimeDebugMood = 8;
	ImGui::SameLine();
	if (ImGui::Button("わくわく###Debug Excited")) runtimeDebugMood = 9;
	ImGui::SameLine();
	if (ImGui::Button("大好き###Debug Love")) runtimeDebugMood = 5;
	ImGui::SameLine();
	if (ImGui::Button("ふつう###Debug Normal")) runtimeDebugMood = 0;

	ImGui::SeparatorText("モーション（待機に回転だけ重ねる）");
	ImGui::InputText("つつかれた###Poke Animation", &pokeAnimation);
	ImGui::InputText("ぷんぷん###Grumpy Animation", &grumpyAnimation);
	ImGui::InputText("なでられ中###Petted Animation", &pettedAnimation);
	ImGui::InputText("目が回った###Dizzy Animation", &dizzyAnimation);
	ImGui::InputText("なでる手に合わせる###Stroke Animation", &strokeAnimation);
	ImGui::Checkbox("なでる向きを反転###Mirror Stroke Direction", &mirrorStrokeDirection);
	ImGui::TextDisabled("頭が手と逆へ傾いて見える時だけ ON にします。");
	ImGui::SliderFloat("手に合わせる強さ###Stroke Weight", &strokeWeight, 0.0f, 1.0f, "%.2f");

	ImGui::SeparatorText("なでる演出");
	PersonaBackdrop_EditColor("Trail (なでた軌跡)", trailColor);
	ImGui::InputText("追加モーション###Extra Animation Path", &extraAnimationPath);
	ImGui::TextDisabled("追加モーションの glTF から \"Pet\"（なでられ）などを読み込みます。");
	ImGui::SliderFloat("向く角度 左右###Gaze Yaw", &gazeYawDegrees, 0.0f, 80.0f, "%.0f");
	ImGui::SliderFloat("向く角度 上下###Gaze Pitch", &gazePitchDegrees, 0.0f, 30.0f, "%.0f");

	ImGui::SeparatorText("色");
	PersonaBackdrop_EditColor("Wisp (人魂)", heartColor);
	PersonaBackdrop_EditColor("Sparkle", sparkleColor);

}

void ECS::cmp_PersonaBackdrop::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["opacity"] = opacity;

	json["stripeAngleDegrees"] = stripeAngleDegrees;
	json["stripeWidth"] = stripeWidth;
	json["stripeScrollSpeed"] = stripeScrollSpeed;
	json["stripeSoftness"] = stripeSoftness;
	json["stripeStrength"] = stripeStrength;

	json["halftoneScale"] = halftoneScale;
	json["halftoneStrength"] = halftoneStrength;
	json["halftoneScrollSpeed"] = halftoneScrollSpeed;

	json["burstStrength"] = burstStrength;
	json["burstSpinSpeed"] = burstSpinSpeed;
	json["burstCenterX"] = burstCenterX;
	json["burstCenterY"] = burstCenterY;
	json["rayCount"] = rayCount;

	json["vignetteStrength"] = vignetteStrength;
	json["grainStrength"] = grainStrength;
	json["holeRadius"] = holeRadius;
	json["holeSoftness"] = holeSoftness;

	json["windowHalfHeight"] = windowHalfHeight;
	json["windowCenterY"] = windowCenterY;
	json["windowAngleDegrees"] = windowAngleDegrees;
	json["windowSoftness"] = windowSoftness;
	json["windowEdgeWidth"] = windowEdgeWidth;
	json["windowJag"] = windowJag;
	json["windowTintStrength"] = windowTintStrength;

	json["reactToStageSelect"] = reactToStageSelect;
	json["openOnStageTransition"] = openOnStageTransition;
	json["transitionOpenSeconds"] = transitionOpenSeconds;

	json["selectionKickSeconds"] = selectionKickSeconds;
	json["flashSeconds"] = flashSeconds;

	PersonaBackdrop_SaveColor(json, "backColor", backColor);
	PersonaBackdrop_SaveColor(json, "stripeColor", stripeColor);
	PersonaBackdrop_SaveColor(json, "halftoneColor", halftoneColor);
	PersonaBackdrop_SaveColor(json, "accentColor", accentColor);
	PersonaBackdrop_SaveColor(json, "flashColor", flashColor);

	json["cutInEnabled"] = cutInEnabled;
	json["cutInModelPath"] = cutInModelPath;
	json["cutInIdleAnimation"] = cutInIdleAnimation;
	json["cutInKickAnimation"] = cutInKickAnimation;
	json["cutInConfirmAnimation"] = cutInConfirmAnimation;
	json["cutInOpacity"] = cutInOpacity;
	json["captureYawDegrees"] = captureYawDegrees;
	json["capturePitchDegrees"] = capturePitchDegrees;
	json["captureResolution"] = captureResolution;
	PersonaBackdrop_SaveVec2(json, "ghostCenter", ghostCenter);
	json["ghostHeight"] = ghostHeight;
	json["ghostRotationDegrees"] = ghostRotationDegrees;
	json["ghostBobAmplitude"] = ghostBobAmplitude;
	json["ghostBobHz"] = ghostBobHz;
	json["ghostSwayDegrees"] = ghostSwayDegrees;
	json["ghostIntroSeconds"] = ghostIntroSeconds;
	json["ghostKickDistance"] = ghostKickDistance;
	json["trailStrength"] = trailStrength;
	PersonaBackdrop_SaveVec2(json, "sunPosition", sunPosition);
	json["beamHalfAngleDegrees"] = beamHalfAngleDegrees;
	json["beamStrength"] = beamStrength;
	json["beamSlats"] = beamSlats;
	json["windowBeamKeep"] = windowBeamKeep;
	json["echoDistance"] = echoDistance;
	PersonaBackdrop_SaveVec2(json, "echoOffset", echoOffset);
	json["echoHeight"] = echoHeight;
	json["echoRotationDegrees"] = echoRotationDegrees;
	json["echoStrength"] = echoStrength;
	json["echoWindowKeep"] = echoWindowKeep;
	json["worldSwitchShadow"] = worldSwitchShadow;
	json["previewWorldSwitchLoop"] = previewWorldSwitchLoop;
	json["sinkDepth"] = sinkDepth;
	PersonaBackdrop_SaveColor(json, "floodColor", floodColor);
	json["plateTop"] = plateTop;
	json["plateLineWidth"] = plateLineWidth;
	json["plateStrength"] = plateStrength;
	json["calmStart"] = calmStart;
	json["calmEnd"] = calmEnd;
	json["inkThreshold"] = inkThreshold;
	json["darkThreshold"] = darkThreshold;
	json["lightThreshold"] = lightThreshold;
	json["cutInHalftoneScale"] = cutInHalftoneScale;
	json["fresnelRim"] = fresnelRim;
	json["outlineWidth"] = outlineWidth;
	json["rimWidth"] = rimWidth;
	PersonaBackdrop_SaveVec2(json, "dropOffset", dropOffset);
	json["dropStrength"] = dropStrength;
	PersonaBackdrop_SaveColor(json, "plateColor", plateColor);
	PersonaBackdrop_SaveColor(json, "ghostInkColor", ghostInkColor);
	PersonaBackdrop_SaveColor(json, "ghostDarkColor", ghostDarkColor);
	PersonaBackdrop_SaveColor(json, "ghostMidColor", ghostMidColor);
	PersonaBackdrop_SaveColor(json, "ghostLightColor", ghostLightColor);
	PersonaBackdrop_SaveColor(json, "outlineColor", outlineColor);
	PersonaBackdrop_SaveColor(json, "rimColor", rimColor);
	PersonaBackdrop_SaveColor(json, "dropColor", dropColor);
	PersonaBackdrop_SaveColor(json, "beamColor", beamColor);
	PersonaBackdrop_SaveColor(json, "echoColor", echoColor);

	json["interactionEnabled"] = interactionEnabled;
	json["showInteractionHint"] = showInteractionHint;
	PersonaBackdrop_SaveColor(json, "heartColor", heartColor);
	PersonaBackdrop_SaveColor(json, "sparkleColor", sparkleColor);
	json["interactionSeVolume"] = interactionSeVolume;
	json["pokeAnimation"] = pokeAnimation;
	json["grumpyAnimation"] = grumpyAnimation;
	json["pettedAnimation"] = pettedAnimation;
	json["dizzyAnimation"] = dizzyAnimation;
	json["strokeAnimation"] = strokeAnimation;
	json["mirrorStrokeDirection"] = mirrorStrokeDirection;
	json["strokeWeight"] = strokeWeight;
	PersonaBackdrop_SaveColor(json, "trailColor", trailColor);
	json["extraAnimationPath"] = extraAnimationPath;
	json["gazeYawDegrees"] = gazeYawDegrees;
	json["gazePitchDegrees"] = gazePitchDegrees;
}

void ECS::cmp_PersonaBackdrop::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	opacity = json.value("opacity", opacity);

	stripeAngleDegrees = json.value("stripeAngleDegrees", stripeAngleDegrees);
	stripeWidth = json.value("stripeWidth", stripeWidth);
	stripeScrollSpeed = json.value("stripeScrollSpeed", stripeScrollSpeed);
	stripeSoftness = json.value("stripeSoftness", stripeSoftness);
	stripeStrength = json.value("stripeStrength", stripeStrength);

	halftoneScale = json.value("halftoneScale", halftoneScale);
	halftoneStrength = json.value("halftoneStrength", halftoneStrength);
	halftoneScrollSpeed = json.value("halftoneScrollSpeed", halftoneScrollSpeed);

	burstStrength = json.value("burstStrength", burstStrength);
	burstSpinSpeed = json.value("burstSpinSpeed", burstSpinSpeed);
	burstCenterX = json.value("burstCenterX", burstCenterX);
	burstCenterY = json.value("burstCenterY", burstCenterY);
	rayCount = json.value("rayCount", rayCount);

	vignetteStrength = json.value("vignetteStrength", vignetteStrength);
	grainStrength = json.value("grainStrength", grainStrength);
	holeRadius = json.value("holeRadius", holeRadius);
	holeSoftness = json.value("holeSoftness", holeSoftness);

	windowHalfHeight = json.value("windowHalfHeight", windowHalfHeight);
	windowCenterY = json.value("windowCenterY", windowCenterY);
	windowAngleDegrees = json.value("windowAngleDegrees", windowAngleDegrees);
	windowSoftness = json.value("windowSoftness", windowSoftness);
	windowEdgeWidth = json.value("windowEdgeWidth", windowEdgeWidth);
	windowJag = json.value("windowJag", windowJag);
	windowTintStrength = json.value("windowTintStrength", windowTintStrength);

	reactToStageSelect = json.value("reactToStageSelect", reactToStageSelect);
	openOnStageTransition = json.value("openOnStageTransition", openOnStageTransition);
	transitionOpenSeconds = json.value("transitionOpenSeconds", transitionOpenSeconds);

	selectionKickSeconds = json.value("selectionKickSeconds", selectionKickSeconds);
	flashSeconds = json.value("flashSeconds", flashSeconds);

	PersonaBackdrop_LoadColor(json, "backColor", backColor);
	PersonaBackdrop_LoadColor(json, "stripeColor", stripeColor);
	PersonaBackdrop_LoadColor(json, "halftoneColor", halftoneColor);
	PersonaBackdrop_LoadColor(json, "accentColor", accentColor);
	PersonaBackdrop_LoadColor(json, "flashColor", flashColor);

	cutInEnabled = json.value("cutInEnabled", cutInEnabled);
	cutInModelPath = json.value("cutInModelPath", cutInModelPath);
	cutInIdleAnimation = json.value("cutInIdleAnimation", cutInIdleAnimation);
	cutInKickAnimation = json.value("cutInKickAnimation", cutInKickAnimation);
	cutInConfirmAnimation = json.value("cutInConfirmAnimation", cutInConfirmAnimation);
	cutInOpacity = json.value("cutInOpacity", cutInOpacity);
	captureYawDegrees = json.value("captureYawDegrees", captureYawDegrees);
	capturePitchDegrees = json.value("capturePitchDegrees", capturePitchDegrees);
	captureResolution = json.value("captureResolution", captureResolution);
	PersonaBackdrop_LoadVec2(json, "ghostCenter", ghostCenter);
	ghostHeight = json.value("ghostHeight", ghostHeight);
	ghostRotationDegrees = json.value("ghostRotationDegrees", ghostRotationDegrees);
	ghostBobAmplitude = json.value("ghostBobAmplitude", ghostBobAmplitude);
	ghostBobHz = json.value("ghostBobHz", ghostBobHz);
	ghostSwayDegrees = json.value("ghostSwayDegrees", ghostSwayDegrees);
	ghostIntroSeconds = json.value("ghostIntroSeconds", ghostIntroSeconds);
	ghostKickDistance = json.value("ghostKickDistance", ghostKickDistance);
	trailStrength = json.value("trailStrength", trailStrength);
	PersonaBackdrop_LoadVec2(json, "sunPosition", sunPosition);
	beamHalfAngleDegrees = json.value("beamHalfAngleDegrees", beamHalfAngleDegrees);
	beamStrength = json.value("beamStrength", beamStrength);
	beamSlats = json.value("beamSlats", beamSlats);
	windowBeamKeep = json.value("windowBeamKeep", windowBeamKeep);
	echoDistance = json.value("echoDistance", echoDistance);
	PersonaBackdrop_LoadVec2(json, "echoOffset", echoOffset);
	echoHeight = json.value("echoHeight", echoHeight);
	echoRotationDegrees = json.value("echoRotationDegrees", echoRotationDegrees);
	echoStrength = json.value("echoStrength", echoStrength);
	echoWindowKeep = json.value("echoWindowKeep", echoWindowKeep);
	worldSwitchShadow = json.value("worldSwitchShadow", worldSwitchShadow);
	previewWorldSwitchLoop = json.value("previewWorldSwitchLoop", previewWorldSwitchLoop);
	sinkDepth = json.value("sinkDepth", sinkDepth);
	PersonaBackdrop_LoadColor(json, "floodColor", floodColor);
	plateTop = json.value("plateTop", plateTop);
	plateLineWidth = json.value("plateLineWidth", plateLineWidth);
	plateStrength = json.value("plateStrength", plateStrength);
	calmStart = json.value("calmStart", calmStart);
	calmEnd = json.value("calmEnd", calmEnd);
	inkThreshold = json.value("inkThreshold", inkThreshold);
	darkThreshold = json.value("darkThreshold", darkThreshold);
	lightThreshold = json.value("lightThreshold", lightThreshold);
	cutInHalftoneScale = json.value("cutInHalftoneScale", cutInHalftoneScale);
	fresnelRim = json.value("fresnelRim", fresnelRim);
	outlineWidth = json.value("outlineWidth", outlineWidth);
	rimWidth = json.value("rimWidth", rimWidth);
	PersonaBackdrop_LoadVec2(json, "dropOffset", dropOffset);
	dropStrength = json.value("dropStrength", dropStrength);
	PersonaBackdrop_LoadColor(json, "plateColor", plateColor);
	PersonaBackdrop_LoadColor(json, "ghostInkColor", ghostInkColor);
	PersonaBackdrop_LoadColor(json, "ghostDarkColor", ghostDarkColor);
	PersonaBackdrop_LoadColor(json, "ghostMidColor", ghostMidColor);
	PersonaBackdrop_LoadColor(json, "ghostLightColor", ghostLightColor);
	PersonaBackdrop_LoadColor(json, "outlineColor", outlineColor);
	PersonaBackdrop_LoadColor(json, "rimColor", rimColor);
	PersonaBackdrop_LoadColor(json, "dropColor", dropColor);
	PersonaBackdrop_LoadColor(json, "beamColor", beamColor);
	PersonaBackdrop_LoadColor(json, "echoColor", echoColor);

	interactionEnabled = json.value("interactionEnabled", interactionEnabled);
	showInteractionHint = json.value("showInteractionHint", showInteractionHint);
	PersonaBackdrop_LoadColor(json, "heartColor", heartColor);
	PersonaBackdrop_LoadColor(json, "sparkleColor", sparkleColor);
	interactionSeVolume = json.value("interactionSeVolume", interactionSeVolume);
	pokeAnimation = json.value("pokeAnimation", pokeAnimation);
	grumpyAnimation = json.value("grumpyAnimation", grumpyAnimation);
	pettedAnimation = json.value("pettedAnimation", pettedAnimation);
	dizzyAnimation = json.value("dizzyAnimation", dizzyAnimation);
	strokeAnimation = json.value("strokeAnimation", strokeAnimation);
	mirrorStrokeDirection = json.value("mirrorStrokeDirection", mirrorStrokeDirection);
	strokeWeight = json.value("strokeWeight", strokeWeight);
	PersonaBackdrop_LoadColor(json, "trailColor", trailColor);
	extraAnimationPath = json.value("extraAnimationPath", extraAnimationPath);
	gazeYawDegrees = json.value("gazeYawDegrees", gazeYawDegrees);
	gazePitchDegrees = json.value("gazePitchDegrees", gazePitchDegrees);

	runtimeTime = 0.0f;
	runtimeSelectionKick = 0.0f;
	runtimeFlash = 0.0f;
	runtimeTransitionOpen = 0.0f;
	runtimeLastCarouselIndex = -1;
	runtimeTransitionWasRunning = false;
	runtimeKickDirection = 1.0f;
	runtimeFloodActive = false;
	runtimePreviewSwitchTime = -1.0f;
	runtimeFloodAmount = 0.0f;
	runtimeFloodRadius = 0.0f;
	runtimeShadowSink = 0.0f;
	runtimeShadowPool = 0.0f;
	runtimeShadowRipple = -1.0f;
}

namespace HRGen_cmp_PersonaBackdrop
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_PersonaBackdrop);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 614;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Gameplay;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_PersonaBackdrop>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::cmp_PersonaBackdrop>(e))
		{
			w.Emplace<ECS::cmp_PersonaBackdrop>(e);
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<ECS::cmp_PersonaBackdrop>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_PersonaBackdrop>(e))
		{
			c->ExposeToEditor();
		}
	}

	static bool SaveMain(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_PersonaBackdrop>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_PersonaBackdrop>(e);
		if (!c) c = w.Emplace<ECS::cmp_PersonaBackdrop>(e);
		if (c) c->LoadData(in);
	}

	static ECS::cmp_PersonaBackdrop* FindBackdrop(Debug::NodeGraph::FunctionContext& context)
	{
		return context.world ? context.world->Get<ECS::cmp_PersonaBackdrop>(context.entity) : nullptr;
	}

	static void ConfigureKick(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Persona Backdrop Selection Kick";
	}

	static void ExecuteKick(Debug::NodeGraph::FunctionContext& context)
	{
		auto* backdrop = FindBackdrop(context);
		if (!backdrop)
		{
			context.continueExecution = false;
			return;
		}
		backdrop->TriggerSelectionKick();
	}

	static void ConfigureFlash(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Persona Backdrop Flash";
	}

	static void ExecuteFlash(Debug::NodeGraph::FunctionContext& context)
	{
		auto* backdrop = FindBackdrop(context);
		if (!backdrop)
		{
			context.continueExecution = false;
			return;
		}
		backdrop->TriggerFlash();
	}

	static void RegisterNodeGraphFunctions(uint64_t ownerId)
	{
		auto& registry = Debug::NodeGraph::NodeGraphFunctionRegistry::Instance();
		registry.RegisterRaw(
			"PersonaBackdrop.SelectionKick",
			"Persona Backdrop Selection Kick",
			"UI / Persona Backdrop",
			"背景の中心から輪を1回走らせます。選択切り替えのSEと合わせて使います。",
			100, ownerId, &ConfigureKick, nullptr, &ExecuteKick, nullptr, kTypeKey);
		registry.RegisterRaw(
			"PersonaBackdrop.Flash",
			"Persona Backdrop Flash",
			"UI / Persona Backdrop",
			"背景を1回フラッシュさせます。決定やシーン遷移の直前に使います。",
			110, ownerId, &ConfigureFlash, nullptr, &ExecuteFlash, nullptr, kTypeKey);
	}
}

void Register_cmp_PersonaBackdrop(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_PersonaBackdrop,
		HRGen_cmp_PersonaBackdrop::kCategory,
		HRGen_cmp_PersonaBackdrop::kOrder,
		&HRGen_cmp_PersonaBackdrop::Has,
		&HRGen_cmp_PersonaBackdrop::Add,
		&HRGen_cmp_PersonaBackdrop::Remove,
		&HRGen_cmp_PersonaBackdrop::Draw);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_PersonaBackdrop::kTypeKey,
		HRGen_cmp_PersonaBackdrop::kOrder,
		ownerId,
		&HRGen_cmp_PersonaBackdrop::Has,
		&HRGen_cmp_PersonaBackdrop::Add,
		&HRGen_cmp_PersonaBackdrop::SaveMain,
		&HRGen_cmp_PersonaBackdrop::Load);

	HRGen_cmp_PersonaBackdrop::RegisterNodeGraphFunctions(ownerId);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_PersonaBackdrop::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_PersonaBackdrop::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
