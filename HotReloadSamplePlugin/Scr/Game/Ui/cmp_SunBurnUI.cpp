#include "Pch.h"
#include "Scr/Game/Ui/cmp_SunBurnUI.h"

#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"


// ---- エディタ表示・保存/読込 ----

void ECS::cmp_SunBurnUI::ExposeToEditor()
{
	ImGui::Checkbox("有効###Enabled", &enabled);
	ImGui::SeparatorText("プレイヤー 元");
	ImGui::Checkbox("自動 Find プレイヤー###Auto Find Player", &autoFindPlayer);
	ImGui::BeginDisabled(autoFindPlayer);
	int idx = (targetPlayerIndex == UINT32_MAX) ? -1 : static_cast<int>(targetPlayerIndex);
	int gen = static_cast<int>(targetPlayerGeneration);
	if (ImGui::InputInt("対象プレイヤー インデックス###Target Player Index", &idx))
	{
		targetPlayerIndex = (idx < 0) ? UINT32_MAX : static_cast<uint32_t>(idx);
	}
	if (ImGui::InputInt("対象プレイヤーの生成###Target Player Generation", &gen))
	{
		targetPlayerGeneration = (gen < 0) ? 0u : static_cast<uint32_t>(gen);
	}
	ImGui::EndDisabled();

	ImGui::Checkbox("プレイヤー Shadowを使用###Use Player Shadow", &usePlayerShadow);
	ImGui::Checkbox("夜間のノード制御を有効化###Enable Night Node Control", &nightNodeControlEnabled);
	ImGui::Checkbox("消失ゲージを使用###Use Disappearance Gauge", &useDisappearanceGauge);
	ImGui::Checkbox("Draw Sun Damage Edge (旧演出)", &drawSunDamageEdge);
	ImGui::Checkbox("ゲームオーバー時に表示###Show When GameOver", &showWhenGameOver);
	ImGui::SliderFloat("手動プレビュー###Manual Preview", &manualPreviewIntensity, 0.0f, 1.0f, "%.3f");
	ImGui::Checkbox("手動プレビュー として夜###Manual Preview As Night", &manualPreviewNight);
	ImGui::Text("プレイヤー検出: %s / Sun: %s / 夜間 Node 状態: %d",
		runtimePlayerFound ? "true" : "false",
		runtimePlayerInSun ? "true" : "false",
		runtimeNightState);
	ImGui::Text("対象: %.3f / 強度: %.3f / Gauge: %.3f", runtimeTargetIntensity, runtimeIntensity, runtimeGauge);
	ImGui::Text("夜間ブレンド: %.3f", runtimeNightBlend);

	ImGui::SeparatorText("太陽危険 UI");
	ImGui::SliderFloat("基本太陽光量###Base Sun Intensity", &baseSunIntensity, 0.0f, 1.0f, "%.3f");
	ImGui::SliderFloat("太陽ゲージ拡大率###Sun Gauge Scale", &gaugeIntensityScale, 0.0f, 2.0f, "%.3f");
	ImGui::SliderFloat("最小ゲージへ表示###Min Gauge To Show", &minGaugeToShow, 0.0f, 1.0f, "%.3f");

	ImGui::SeparatorText("夜間の危険UI");
	ImGui::SliderFloat("夜警告光量###Night Warning Intensity", &nightWarningIntensity, 0.0f, 1.0f, "%.3f");
	ImGui::SliderFloat("夜危険光量###Night Danger Intensity", &nightDangerIntensity, 0.0f, 1.5f, "%.3f");
	ImGui::SliderFloat("太陽/夜ブレンド速度###Sun/Night Blend Speed", &hazardBlendSpeed, 0.0f, 30.0f, "%.2f");
	ImGui::Checkbox("夜が近づく警告を表示###Show Night Approach Indicator", &nightApproachIndicatorEnabled);
	ImGui::BeginDisabled(!nightApproachIndicatorEnabled);
	ImGui::SliderFloat("夜 Indicator 不透明度###Night Indicator Opacity", &nightApproachIndicatorOpacity, 0.0f, 1.0f, "%.3f");
	ImGui::SliderFloat("夜 Indicator 拡大率###Night Indicator Scale", &nightApproachIndicatorScale, 0.50f, 2.0f, "%.2f");
	ImGui::SliderFloat("夜インジケータY###Night Indicator Y", &nightApproachIndicatorY, 0.04f, 0.35f, "%.3f");
	ImGui::EndDisabled();
	ImGui::Text("夜間の実効状態: %d / 警告 %.3f / 危険 %.3f",
		runtimeEffectiveNightState, runtimeNightWarningProgress, runtimeNightDangerProgress);

	ImGui::SeparatorText("光量");
	ImGui::SliderFloat("最大光量###Max Intensity", &maxIntensity, 0.0f, 2.0f, "%.3f");
	ImGui::SliderFloat("光量強さ###Intensity Power", &intensityPower, 0.25f, 4.0f, "%.2f");
	ImGui::SliderFloat("フェード中速度###Fade In Speed", &fadeInSpeed, 0.0f, 30.0f, "%.2f");
	ImGui::SliderFloat("フェード外速度###Fade Out Speed", &fadeOutSpeed, 0.0f, 30.0f, "%.2f");

	ImGui::SeparatorText("危険シェーダー");
	ImGui::SliderFloat("端幅###Edge Width", &edgeWidth, 0.02f, 0.95f, "%.3f");
	ImGui::SliderFloat("中央クリア###Center Clear", &centerClear, 0.0f, 0.95f, "%.3f");
	ImGui::SliderFloat("ノイズ拡大率###Noise Scale", &noiseScale, 1.0f, 120.0f, "%.1f");
	ImGui::SliderFloat("Flicker 速度###Flicker Speed", &flickerSpeed, 0.0f, 60.0f, "%.1f");
	ImGui::SliderFloat("Crack / Vein 強度###Crack / Vein Strength", &crackStrength, 0.0f, 2.0f, "%.3f");
	ImGui::SliderFloat("熱・冷気の流れ###Heat / Cold Flow", &heatStrength, 0.0f, 2.0f, "%.3f");
	ImGui::SliderFloat("Pulse 強度###Pulse Strength", &pulseStrength, 0.0f, 2.0f, "%.3f");
	ImGui::SliderFloat("透明度拡大率###Alpha Scale", &alphaScale, 0.0f, 2.0f, "%.3f");

	float burn[4]{ burnColor.x, burnColor.y, burnColor.z, burnColor.w };
	if (ImGui::ColorEdit4("日焼けエフェクトの色###Sun Burn Color", burn)) burnColor = { burn[0], burn[1], burn[2], burn[3] };
	float core[4]{ coreColor.x, coreColor.y, coreColor.z, coreColor.w };
	if (ImGui::ColorEdit4("太陽中心の色###Sun Core Color", core)) coreColor = { core[0], core[1], core[2], core[3] };
	float dark[4]{ darkColor.x, darkColor.y, darkColor.z, darkColor.w };
	if (ImGui::ColorEdit4("太陽 Scorch 色###Sun Scorch Color", dark)) darkColor = { dark[0], dark[1], dark[2], dark[3] };

	float nightEdge[4]{ nightEdgeColor.x, nightEdgeColor.y, nightEdgeColor.z, nightEdgeColor.w };
	if (ImGui::ColorEdit4("夜端色###Night Edge Color", nightEdge)) nightEdgeColor = { nightEdge[0], nightEdge[1], nightEdge[2], nightEdge[3] };
	float nightCore[4]{ nightCoreColor.x, nightCoreColor.y, nightCoreColor.z, nightCoreColor.w };
	if (ImGui::ColorEdit4("夜中心色###Night Core Color", nightCore)) nightCoreColor = { nightCore[0], nightCore[1], nightCore[2], nightCore[3] };
	float nightDark[4]{ nightDarkColor.x, nightDarkColor.y, nightDarkColor.z, nightDarkColor.w };
	if (ImGui::ColorEdit4("夜 Dark 色###Night Dark Color", nightDark)) nightDarkColor = { nightDark[0], nightDark[1], nightDark[2], nightDark[3] };

	if (ImGui::Button("Danger UI Defaultsをリセット###Reset Danger UI Defaults"))
	{
		baseSunIntensity = 0.28f;
		gaugeIntensityScale = 0.82f;
		nightWarningIntensity = 0.30f;
		nightDangerIntensity = 0.62f;
		hazardBlendSpeed = 8.0f;
		nightApproachIndicatorEnabled = true;
		nightApproachIndicatorOpacity = 1.0f;
		nightApproachIndicatorScale = 1.12f;
		nightApproachIndicatorY = 0.105f;
		fadeInSpeed = 10.0f;
		fadeOutSpeed = 5.0f;
		edgeWidth = 0.34f;
		centerClear = 0.34f;
		noiseScale = 18.0f;
		flickerSpeed = 8.0f;
		crackStrength = 0.55f;
		heatStrength = 0.35f;
		pulseStrength = 0.24f;
		alphaScale = 1.08f;
		burnColor = { 1.0f, 0.24f, 0.02f, 1.0f };
		coreColor = { 1.0f, 0.92f, 0.28f, 1.0f };
		darkColor = { 0.10f, 0.018f, 0.0f, 1.0f };
		nightEdgeColor = { 0.12f, 0.34f, 0.88f, 1.0f };
		nightCoreColor = { 0.40f, 0.58f, 1.00f, 1.0f };
		nightDarkColor = { 0.030f, 0.040f, 0.140f, 1.0f };
	}
	ImGui::TextDisabled("夜WarningはPlayerの共通判定から自動表示します。影自体も青紫へ変化し、上部表示と左右矢印で夜接近を直感的に知らせます。");
}

void ECS::cmp_SunBurnUI::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["autoFindPlayer"] = autoFindPlayer;
	json["targetPlayerIndex"] = targetPlayerIndex;
	json["targetPlayerGeneration"] = targetPlayerGeneration;
	json["usePlayerShadow"] = usePlayerShadow;
	json["nightNodeControlEnabled"] = nightNodeControlEnabled;
	json["useDisappearanceGauge"] = useDisappearanceGauge;
	json["drawSunDamageEdge"] = drawSunDamageEdge;
	json["showWhenGameOver"] = showWhenGameOver;
	json["manualPreviewIntensity"] = manualPreviewIntensity;
	json["manualPreviewNight"] = manualPreviewNight;
	json["baseSunIntensity"] = baseSunIntensity;
	json["gaugeIntensityScale"] = gaugeIntensityScale;
	json["minGaugeToShow"] = minGaugeToShow;
	json["nightWarningIntensity"] = nightWarningIntensity;
	json["nightDangerIntensity"] = nightDangerIntensity;
	json["hazardBlendSpeed"] = hazardBlendSpeed;
	json["nightApproachIndicatorEnabled"] = nightApproachIndicatorEnabled;
	json["nightApproachIndicatorOpacity"] = nightApproachIndicatorOpacity;
	json["nightApproachIndicatorScale"] = nightApproachIndicatorScale;
	json["nightApproachIndicatorY"] = nightApproachIndicatorY;
	json["maxIntensity"] = maxIntensity;
	json["intensityPower"] = intensityPower;
	json["fadeInSpeed"] = fadeInSpeed;
	json["fadeOutSpeed"] = fadeOutSpeed;
	json["edgeWidth"] = edgeWidth;
	json["centerClear"] = centerClear;
	json["noiseScale"] = noiseScale;
	json["flickerSpeed"] = flickerSpeed;
	json["crackStrength"] = crackStrength;
	json["heatStrength"] = heatStrength;
	json["pulseStrength"] = pulseStrength;
	json["alphaScale"] = alphaScale;
	json["burnColor"] = Json::array({ burnColor.x, burnColor.y, burnColor.z, burnColor.w });
	json["coreColor"] = Json::array({ coreColor.x, coreColor.y, coreColor.z, coreColor.w });
	json["darkColor"] = Json::array({ darkColor.x, darkColor.y, darkColor.z, darkColor.w });
	json["nightEdgeColor"] = Json::array({ nightEdgeColor.x, nightEdgeColor.y, nightEdgeColor.z, nightEdgeColor.w });
	json["nightCoreColor"] = Json::array({ nightCoreColor.x, nightCoreColor.y, nightCoreColor.z, nightCoreColor.w });
	json["nightDarkColor"] = Json::array({ nightDarkColor.x, nightDarkColor.y, nightDarkColor.z, nightDarkColor.w });
}

void ECS::cmp_SunBurnUI::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	autoFindPlayer = json.value("autoFindPlayer", autoFindPlayer);
	targetPlayerIndex = json.value("targetPlayerIndex", targetPlayerIndex);
	targetPlayerGeneration = json.value("targetPlayerGeneration", targetPlayerGeneration);
	usePlayerShadow = json.value("usePlayerShadow", usePlayerShadow);
	nightNodeControlEnabled = json.value("nightNodeControlEnabled", nightNodeControlEnabled);
	useDisappearanceGauge = json.value("useDisappearanceGauge", useDisappearanceGauge);
	drawSunDamageEdge = json.value("drawSunDamageEdge", drawSunDamageEdge);
	showWhenGameOver = json.value("showWhenGameOver", showWhenGameOver);
	manualPreviewIntensity = json.value("manualPreviewIntensity", manualPreviewIntensity);
	manualPreviewNight = json.value("manualPreviewNight", manualPreviewNight);
	baseSunIntensity = json.value("baseSunIntensity", baseSunIntensity);
	gaugeIntensityScale = json.value("gaugeIntensityScale", gaugeIntensityScale);
	minGaugeToShow = json.value("minGaugeToShow", minGaugeToShow);
	nightWarningIntensity = json.value("nightWarningIntensity", nightWarningIntensity);
	nightDangerIntensity = json.value("nightDangerIntensity", nightDangerIntensity);
	hazardBlendSpeed = json.value("hazardBlendSpeed", hazardBlendSpeed);
	nightApproachIndicatorEnabled = json.value("nightApproachIndicatorEnabled", nightApproachIndicatorEnabled);
	nightApproachIndicatorOpacity = json.value("nightApproachIndicatorOpacity", nightApproachIndicatorOpacity);
	nightApproachIndicatorScale = json.value("nightApproachIndicatorScale", nightApproachIndicatorScale);
	nightApproachIndicatorY = json.value("nightApproachIndicatorY", nightApproachIndicatorY);
	maxIntensity = json.value("maxIntensity", maxIntensity);
	intensityPower = json.value("intensityPower", intensityPower);
	fadeInSpeed = json.value("fadeInSpeed", fadeInSpeed);
	fadeOutSpeed = json.value("fadeOutSpeed", fadeOutSpeed);
	edgeWidth = json.value("edgeWidth", edgeWidth);
	centerClear = json.value("centerClear", centerClear);
	noiseScale = json.value("noiseScale", noiseScale);
	flickerSpeed = json.value("flickerSpeed", flickerSpeed);
	crackStrength = json.value("crackStrength", crackStrength);
	heatStrength = json.value("heatStrength", heatStrength);
	pulseStrength = json.value("pulseStrength", pulseStrength);
	alphaScale = json.value("alphaScale", alphaScale);

	auto readColor = [](const Json& src, const char* key, DirectX::XMFLOAT4& out)
		{
			if (src.contains(key) && src[key].is_array() && src[key].size() >= 4)
			{
				out.x = src[key][0].get<float>();
				out.y = src[key][1].get<float>();
				out.z = src[key][2].get<float>();
				out.w = src[key][3].get<float>();
			}
		};
	readColor(json, "burnColor", burnColor);
	readColor(json, "coreColor", coreColor);
	readColor(json, "darkColor", darkColor);
	readColor(json, "nightEdgeColor", nightEdgeColor);
	readColor(json, "nightCoreColor", nightCoreColor);
	readColor(json, "nightDarkColor", nightDarkColor);

	runtimeIntensity = 0.0f;
	runtimeTargetIntensity = 0.0f;
	runtimeGauge = 0.0f;
	runtimeTime = 0.0f;
	runtimeNightBlend = 0.0f;
	runtimeNightState = 0;
	runtimeEffectiveNightState = 0;
	runtimeNightWarningProgress = 0.0f;
	runtimeNightDangerProgress = 0.0f;
	runtimePlayerFound = false;
	runtimePlayerInSun = false;
}

namespace HRGen_cmp_SunBurnUI
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_SunBurnUI);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 612;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Gameplay;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_SunBurnUI>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::cmp_SunBurnUI>(e))
		{
			w.Emplace<ECS::cmp_SunBurnUI>(e);
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<ECS::cmp_SunBurnUI>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_SunBurnUI>(e))
		{
			c->ExposeToEditor();
		}
	}

	static bool SaveMain(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_SunBurnUI>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_SunBurnUI>(e);
		if (!c) c = w.Emplace<ECS::cmp_SunBurnUI>(e);
		if (c) c->LoadData(in);
	}

	static ECS::cmp_SunBurnUI* FindUi(Debug::NodeGraph::FunctionContext& context)
	{
		return context.world ? context.world->Get<ECS::cmp_SunBurnUI>(context.entity) : nullptr;
	}

	static void ConfigureNightWarning(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Night Warning UI Start";
	}

	static void ExecuteNightWarning(Debug::NodeGraph::FunctionContext& context)
	{
		auto* ui = FindUi(context);
		if (!ui || !ui->nightNodeControlEnabled)
		{
			context.continueExecution = false;
			return;
		}
		ui->runtimeNightState = 1;
	}

	static void ConfigureNightDanger(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Night Danger UI Start";
	}

	static void ExecuteNightDanger(Debug::NodeGraph::FunctionContext& context)
	{
		auto* ui = FindUi(context);
		if (!ui || !ui->nightNodeControlEnabled)
		{
			context.continueExecution = false;
			return;
		}
		ui->runtimeNightState = 2;
	}

	static void ConfigureNightStop(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Night Danger UI Stop";
	}

	static void ExecuteNightStop(Debug::NodeGraph::FunctionContext& context)
	{
		auto* ui = FindUi(context);
		if (!ui)
		{
			context.continueExecution = false;
			return;
		}
		ui->runtimeNightState = 0;
	}

	static void RegisterNodeGraphFunctions(uint64_t ownerId)
	{
		auto& registry = Debug::NodeGraph::NodeGraphFunctionRegistry::Instance();
		registry.RegisterRaw(
			"DangerUI.NightWarning.Start",
			"Start Night Warning UI",
			"UI / Danger Overlay",
			"Node Signalから夜接近の青紫Warning UIを開始します。時間帯やPlayerを直接参照しません。",
			100, ownerId, &ConfigureNightWarning, nullptr, &ExecuteNightWarning, nullptr, kTypeKey);
		registry.RegisterRaw(
			"DangerUI.NightDanger.Start",
			"Start Night Danger UI",
			"UI / Danger Overlay",
			"Node Signalから夜の致死危険UIへ切り替えます。",
			110, ownerId, &ConfigureNightDanger, nullptr, &ExecuteNightDanger, nullptr, kTypeKey);
		registry.RegisterRaw(
			"DangerUI.Night.Stop",
			"Stop Night Danger UI",
			"UI / Danger Overlay",
			"Node Signalから夜UI状態を解除します。",
			120, ownerId, &ConfigureNightStop, nullptr, &ExecuteNightStop, nullptr, kTypeKey);
	}
}

void Register_cmp_SunBurnUI(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_SunBurnUI,
		HRGen_cmp_SunBurnUI::kCategory,
		HRGen_cmp_SunBurnUI::kOrder,
		&HRGen_cmp_SunBurnUI::Has,
		&HRGen_cmp_SunBurnUI::Add,
		&HRGen_cmp_SunBurnUI::Remove,
		&HRGen_cmp_SunBurnUI::Draw);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_SunBurnUI::kTypeKey,
		HRGen_cmp_SunBurnUI::kOrder,
		ownerId,
		&HRGen_cmp_SunBurnUI::Has,
		&HRGen_cmp_SunBurnUI::Add,
		&HRGen_cmp_SunBurnUI::SaveMain,
		&HRGen_cmp_SunBurnUI::Load);

	HRGen_cmp_SunBurnUI::RegisterNodeGraphFunctions(ownerId);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_SunBurnUI::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_SunBurnUI::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
