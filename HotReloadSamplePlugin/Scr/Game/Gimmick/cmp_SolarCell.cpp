#include "Pch.h"
#include "cmp_SolarCell.h"

#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"


// ---- エディタ表示・保存/読込 ----

namespace ECS
{
void cmp_SolarCell::SaveData(Json& json) const
{
	json["enabled"] = enabled;

	json["heightOffset"] = heightOffset;
	json["ringSampleCount"] = ringSampleCount;
	json["sampleRadius"] = sampleRadius;
	json["requiredLitRatio"] = requiredLitRatio;

	json["litThreshold"] = litThreshold;
	json["hysteresis"] = hysteresis;
	json["acceptOtherLights"] = acceptOtherLights;

	json["offscreenMode"] = offscreenMode;
	json["raycastAlsoOnScreen"] = raycastAlsoOnScreen;
	json["rayDistance"] = rayDistance;
	json["rayStartOffset"] = rayStartOffset;
	json["screenEdgeMargin"] = screenEdgeMargin;

	json["treatNightAsShadow"] = treatNightAsShadow;
	json["sunHeightThreshold"] = sunHeightThreshold;

	json["turnOnDelaySeconds"] = turnOnDelaySeconds;
	json["turnOffDelaySeconds"] = turnOffDelaySeconds;
	json["latchOnce"] = latchOnce;
	json["invert"] = invert;
	json["initialState"] = initialState;
	json["holdInitialUntilChange"] = holdInitialUntilChange;
	json["emitOnSceneStart"] = emitOnSceneStart;

	json["driveRendererColor"] = driveRendererColor;
	json["onColor"] = Json::array({ onColor.x, onColor.y, onColor.z, onColor.w });
	json["offColor"] = Json::array({ offColor.x, offColor.y, offColor.z, offColor.w });
	json["colorBlendSeconds"] = colorBlendSeconds;

	json["showDebugGizmo"] = showDebugGizmo;
}

void cmp_SolarCell::LoadData(const Json& json)
{
	if (!json.is_object()) return;

	enabled = json.value("enabled", enabled);

	heightOffset = json.value("heightOffset", heightOffset);
	ringSampleCount = json.value("ringSampleCount", ringSampleCount);
	sampleRadius = json.value("sampleRadius", sampleRadius);
	requiredLitRatio = json.value("requiredLitRatio", requiredLitRatio);

	litThreshold = json.value("litThreshold", litThreshold);
	hysteresis = json.value("hysteresis", hysteresis);
	acceptOtherLights = json.value("acceptOtherLights", acceptOtherLights);

	offscreenMode = json.value("offscreenMode", offscreenMode);
	raycastAlsoOnScreen = json.value("raycastAlsoOnScreen", raycastAlsoOnScreen);
	rayDistance = json.value("rayDistance", rayDistance);
	rayStartOffset = json.value("rayStartOffset", rayStartOffset);
	screenEdgeMargin = json.value("screenEdgeMargin", screenEdgeMargin);

	treatNightAsShadow = json.value("treatNightAsShadow", treatNightAsShadow);
	sunHeightThreshold = json.value("sunHeightThreshold", sunHeightThreshold);

	turnOnDelaySeconds = json.value("turnOnDelaySeconds", turnOnDelaySeconds);
	turnOffDelaySeconds = json.value("turnOffDelaySeconds", turnOffDelaySeconds);
	latchOnce = json.value("latchOnce", latchOnce);
	invert = json.value("invert", invert);
	initialState = json.value("initialState", initialState);
	holdInitialUntilChange = json.value("holdInitialUntilChange", holdInitialUntilChange);
	emitOnSceneStart = json.value("emitOnSceneStart", emitOnSceneStart);

	driveRendererColor = json.value("driveRendererColor", driveRendererColor);
	LoadColor(json, "onColor", onColor);
	LoadColor(json, "offColor", offColor);
	colorBlendSeconds = json.value("colorBlendSeconds", colorBlendSeconds);

	showDebugGizmo = json.value("showDebugGizmo", showDebugGizmo);

	Sanitize();
	ResetRuntime();
}

void cmp_SolarCell::ExposeToEditor()
{
	Sanitize();

	ImGui::Checkbox("有効###Enabled", &enabled);
	ImGui::TextDisabled("判定モードに合う時にONになります。ノードは SolarCell.On / Off / Changed で受けてください。");

	if (ImGui::TreeNodeEx("判定モード / 初期状態", ImGuiTreeNodeFlags_DefaultOpen))
	{
		int mode = invert ? 1 : 0;
		const char* modeItems[] = { "日向でON", "日陰でON" };
		if (ImGui::Combo("判定モード", &mode, modeItems, IM_ARRAYSIZE(modeItems)))
		{
			invert = (mode == 1);
			// 保持中にモードを変えた時は、保持を解いて新しいモードの判定へすぐ従わせる。
			runtimeHoldActive = false;
		}
		ImGui::TextDisabled("ノード Set Solar Cell Detect Sunlight / Shade / Toggle でも切り替えられます。");

		const char* initialItems[] = { "判定結果に従う", "日向から始める", "日陰から始める" };
		ImGui::Combo("初期状態", &initialState, initialItems, IM_ARRAYSIZE(initialItems));
		if (GetInitialState() != InitialState::FromDetection)
		{
			ImGui::Checkbox("日当たりが変わるまで保持", &holdInitialUntilChange);
			ImGui::TextDisabled(holdInitialUntilChange
				? "開始時の日当たりから実際に変わるまで、指定した初期状態のままにします。"
				: "開始直後の判定が違えば、遅延のあと判定側へ切り替わります。");
		}
		ImGui::TreePop();
	}

	if (ImGui::TreeNodeEx("判定点 / Samples", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::DragFloat("高さオフセット###Height Offset", &heightOffset, 0.05f, -50.0f, 50.0f, "%.2f m");
		ImGui::TextDisabled("Entityの位置から持ち上げた点を見ます。床に埋まると常に日陰になります。");
		ImGui::SliderInt("リングサンプル数###Ring Sample Count", &ringSampleCount, 0, kMaxRingSamples);
		ImGui::DragFloat("サンプル半径###Sample Radius", &sampleRadius, 0.05f, 0.01f, 20.0f, "%.2f m");
		ImGui::SliderFloat("必須 Lit 比率###Required Lit Ratio", &requiredLitRatio, 0.0f, 1.0f, "%.2f");
		ImGui::TextDisabled("中心1点 + リング%d点 = %d点を使います。", RingSampleCountSafe(), TotalSampleCount());
		ImGui::TextDisabled("判定点は1フレーム64点までをPlayerや他のスイッチと分け合います。増やしすぎに注意。");
		ImGui::TreePop();
	}

	if (ImGui::TreeNodeEx("明るさ / Threshold", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::SliderFloat("日向判定しきい値###Lit Threshold", &litThreshold, 0.01f, 0.99f, "%.2f");
		ImGui::SliderFloat("ヒステリシス###Hysteresis", &hysteresis, 0.0f, 0.5f, "%.2f");
		ImGui::Checkbox("ほかのライトも許可###Accept Other Lights", &acceptOtherLights);
		ImGui::TextDisabled("OFFなら太陽の光だけを見ます。松明やランプで開く扉にしたい時だけONにしてください。");
		ImGui::Checkbox("夜を影として扱う###Treat Night As Shadow", &treatNightAsShadow);
		if (treatNightAsShadow)
		{
			ImGui::SliderFloat("太陽高度しきい値###Sun Height Threshold", &sunHeightThreshold, -0.25f, 0.15f, "%.3f");
		}
		ImGui::TreePop();
	}

	if (ImGui::TreeNodeEx("シャドウマップ外の判定 / Fallback", ImGuiTreeNodeFlags_DefaultOpen))
	{
		const char* offscreenItems[] = { "物理レイで判定", "最後の結果を保持", "シャドウマップのまま（従来）" };
		ImGui::Combo("情報が無い時の判定", &offscreenMode, offscreenItems, IM_ARRAYSIZE(offscreenItems));
		ImGui::TextDisabled("シャドウマップのカスケードから外れた判定点に使います。判定できたかどうかは"
			"シェーダーが結果へ載せて返すので、カメラの向きでは切り替わりません。");
		if (GetOffscreenMode() == OffscreenMode::Raycast)
		{
			ImGui::TextDisabled("物理レイはColliderを持つ物だけを遮蔽物にします。");
		}
		ImGui::Checkbox("シャドウマップがある時も物理レイを併用", &raycastAlsoOnScreen);
		ImGui::TextDisabled("両方を見て暗い方を採ります。Colliderは有るがメッシュが影を落とさない物、"
			"その逆の物が混ざるステージで、判定の取りこぼしを減らせます。");
		ImGui::DragFloat("レイ距離###Ray Distance", &rayDistance, 1.0f, 1.0f, 2000.0f, "%.0f m");
		ImGui::DragFloat("レイ開始位置のオフセット###Ray Start Offset", &rayStartOffset, 0.01f, 0.0f, 5.0f, "%.2f m");
		ImGui::TreePop();
	}

	if (ImGui::TreeNodeEx("応答 / Response", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::DragFloat("切替 ON 遅延###Turn On Delay", &turnOnDelaySeconds, 0.01f, 0.0f, 30.0f, "%.2f 秒");
		ImGui::DragFloat("OFFになるまでの遅延###Turn Off Delay", &turnOffDelaySeconds, 0.01f, 0.0f, 30.0f, "%.2f 秒");
		ImGui::Checkbox("一度だけ固定###Latch Once", &latchOnce);
		ImGui::TextDisabled("ONで、一度点いたら日が陰っても戻りません。開けたままの扉向けです。");
		ImGui::Checkbox("放出 ON シーン開始###Emit On Scene Start", &emitOnSceneStart);
		ImGui::TreePop();
	}

	if (ImGui::TreeNodeEx("見た目 / Visual", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::Checkbox("動かすレンダラー 色###Drive Renderer Color", &driveRendererColor);
		if (driveRendererColor)
		{
			ImGui::ColorEdit4("日向の色", &onColor.x);
			ImGui::ColorEdit4("日陰の色", &offColor.x);
			ImGui::DragFloat("色ブレンド秒###Color Blend Seconds", &colorBlendSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
			ImGui::TextDisabled("同じEntityのcmp_ModelRendererの色を、判定モードに関係なく日当たりで塗り替えます。");
		}
		ImGui::Checkbox("デバッグ用ギズモを表示###Show Debug Gizmo", &showDebugGizmo);
		ImGui::TextDisabled("判定点をEdit中のGame画面へ描きます。黄=日向、青=日陰です。");
		ImGui::TreePop();
	}

	ImGui::Separator();
	ImGui::Text("状態: %s  (%s)", runtimeOn ? "ON" : "OFF", IsCurrentlySunlit() ? "日向" : "日陰");
	if (runtimeHoldActive)
	{
		ImGui::TextDisabled("初期状態を保持中。日当たりが変わると判定に従います。");
	}
	ImGui::Text("日向割合: %.2f（太陽 %.2f / その他 %.2f）",
		runtimeLitRatio, runtimeSunVisibility, runtimeOtherVisibility);
	ImGui::TextDisabled("GPU結果の遅れ: %u フレーム / 添字を合わせられなかった回数: %d",
		RuntimeShadowQuery::GetResultLatencyFrames(), runtimeQueryMisalignedFrames);
	if (runtimeOffscreenSampleCount > 0)
	{
		ImGui::TextDisabled("シャドウマップ外の判定点: %d / %d", runtimeOffscreenSampleCount, runtimeSampleCount);
	}
	if (!runtimeResultValid)
	{
		ImGui::TextDisabled("判定結果待ち。Play開始直後の数フレームはここに出ます。");
	}
	if (latchOnce && runtimeLatched)
	{
		ImGui::TextDisabled("ラッチ済み。Reset Latchノードか下のボタンで戻せます。");
	}
	if (ImGui::Button("Runtimeをリセット###Reset Runtime")) ResetRuntime();

	Sanitize();
}
} // namespace ECS

namespace HRGen_cmp_SolarCell
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_SolarCell);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 1009;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Gameplay;

	static bool Has(ECS::World& world, ECS::Entity entity)
	{
		return world.Has<cmp_SolarCell>(entity);
	}

	static void Add(ECS::World& world, ECS::Entity entity)
	{
		// 判定点はEntityのワールド座標から作るので、Transformが無い場合は一緒に足しておく。
		if (!world.Has<ECS::TransformComponent>(entity))
		{
			world.Emplace<ECS::TransformComponent>(entity);
		}
		if (!world.Has<cmp_SolarCell>(entity))
		{
			world.Emplace<cmp_SolarCell>(entity);
		}
	}

	static void Remove(ECS::World& world, ECS::Entity entity)
	{
		world.Remove<cmp_SolarCell>(entity);
	}

	static void Draw(ECS::World& world, ECS::Entity entity)
	{
		if (auto* component = world.Get<cmp_SolarCell>(entity))
		{
			// 装置自身のモデルが影を落とすと、判定点が自分の影に入って日向にならない。
			// 判定点はモデルの内側（Height Offset 0.6m）にあるので、ほぼ常に日陰になる。
			if (const auto* renderer = world.Get<ECS::cmp_ModelRenderer>(entity))
			{
				if ((renderer->drawPhase & DrawPhase3D::Shadow) != DrawPhase3D::None)
				{
					ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.35f, 1.0f),
						"Model Renderer の Draw Phase に Shadow が入っています。");
					ImGui::TextWrapped("装置が自分の影で日陰になり、日向でもONになりません。Draw Phase を Lit だけにしてください。");
				}
			}
			component->ExposeToEditor();
		}
	}
}

void Register_cmp_SolarCell(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_SolarCell,
		HRGen_cmp_SolarCell::kCategory,
		HRGen_cmp_SolarCell::kOrder,
		&HRGen_cmp_SolarCell::Has,
		&HRGen_cmp_SolarCell::Add,
		&HRGen_cmp_SolarCell::Remove,
		&HRGen_cmp_SolarCell::Draw);

	HOTRELOAD_REGISTER_ECS_COMPONENT_FACTORY_AUTO(cmp_SolarCell, HRGen_cmp_SolarCell::kOrder, ownerId);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_SolarCell::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_SolarCell::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
