#include "WeatherHdriEditor.h"
#include "Framework/Environment/SolarPosition.h"
#include "Framework/Environment/EnvironmentController.h"
#include "Framework/Core/StringUtil.h"
#include "Framework/Platform/Win32FileDialog.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Editor/UndoRedo/EditorUndoRedo.h"

const char* WeatherHdriEditor::WeatherName(int weather)
{
	static const char* kNames[] = { "Clear", "Cloudy", "Overcast", "Rain", "Storm" };
	if (weather < 0 || weather >= 5) return "Clear";
	return kNames[weather];
}

const char* WeatherHdriEditor::LightSlotName(int slot)
{
	return slot == 1 ? "Dark" : "Bright";
}

bool WeatherHdriEditor::ContextReady() const
{
	const Context& c = m_context;
	return m_hasContext && c.userData &&
		c.timeOfDayEnabled && c.timeOfDayAutoPlay && c.timeOfDayAffectsFog && c.timeOfDayAffectsColorGrading &&
		c.timeOfDaySkyOnlyFixedLighting && c.timeOfDayFixedLightingHour &&
		c.timeOfDayHour && c.timeOfDayAutoHoursPerSecond &&
		c.timeOfDayLatitudeDegrees && c.timeOfDayDayOfYear && c.timeOfDayAzimuthDegrees &&
		c.timeOfDayMidnightSun && c.timeOfDayMidnightSunElevationDegrees &&
		c.timeOfDayFlipEastWest && c.timeOfDayFlipNorthSouth && c.timeOfDayInvertY &&
		c.timeOfDaySkyBlend && c.timeOfDayPreserveHdriImage && c.timeOfDayHdriOverlayBlend &&
		c.environmentLookPreset && c.environmentNightVisibility && c.environmentShadowContrast &&
		c.environmentTwilightContrast && c.environmentSaturationScale && c.applyEnvironmentLookPreset &&
		c.weatherState && c.weatherEnabled && c.weatherBlend && c.weatherCloudinessCurrent && c.weatherRainCurrent &&
		c.weatherSkyUseShader &&
		c.weatherHdriEnabled && c.weatherHdriAutoApply && c.weatherHdriUseProceduralIfMissing &&
		c.weatherHdriUseSunHeightSwitch &&
		c.weatherHdriBrightStartHour && c.weatherHdriDarkStartHour &&
		c.weatherHdriDaySwitchSunHeight && c.weatherHdriNightSwitchSunHeight &&
		c.weatherHdriEditWeather &&
		c.weatherHdriSmoothSwitch && c.weatherHdriTransitionSeconds &&
		c.weatherHdriTransitionActive && c.weatherHdriTransitionProgress &&
		c.weatherHdriStatus && c.weatherHdriStatusCapacity > 0 &&
		c.pbrHdriPath && c.pbrHdriPathCapacity > 0 &&
		c.pbrSkyboxEnabled && c.pbrIblDiffuseStrength && c.pbrIblSpecularStrength &&
		c.pbrEnvironmentExposure && c.pbrSkyboxIntensity && c.pbrIblRotationYDegrees &&
		c.getActiveLightSlot && c.getCurrentHdriLabel && c.isHdriLoading && c.isRealIblReady &&
		c.getHdriStatus && c.getSlotPath && c.slotPathCapacity > 0 && c.fileExists;
}

bool WeatherHdriEditor::FileExists(const char* pathUtf8) const
{
	if (!pathUtf8 || !pathUtf8[0] || !m_context.fileExists) return false;
	return m_context.fileExists(m_context.userData, pathUtf8);
}

void WeatherHdriEditor::MarkDirty() const
{
	// Scene外部状態もPlay snapshotに含まれるため、Weather/HDRIを編集したら
	// Stop→F5 warm snapshotを無効化して古いenvironmentで巻き戻さない。
	EditorUndoRedo::Instance().MarkExternalContentChanged();
	if (m_context.markDirty)
	{
		m_context.markDirty(m_context.userData);
	}
}

namespace
{
	const char* const kWeatherItems[] = { "晴れ", "曇り", "厚い雲", "雨", "嵐" };
}

void WeatherHdriEditor::DrawUI()
{
	ImGui::Begin("天候 / HDRI###Weather / HDRI");

	if (!ContextReady())
	{
		ImGui::TextWrapped("天候/HDRIエディタのコンテキストが登録されていません。ImGuiManager::Init()後にApplicationから登録してください。");
		ImGui::End();
		return;
	}

	// 区画の途中で天候や時刻が変わっても、このフレームの表示はウィンドウ描画開始時の状態で揃える。
	const Context& c = m_context;
	FrameView view{};
	view.hdriLoading = c.isHdriLoading(c.userData);
	view.activeLightSlot = std::clamp(c.getActiveLightSlot(c.userData), 0, 1);
	view.activeWeather = std::clamp((*c.weatherEnabled ? *c.weatherState : 0), 0, 4);
	view.currentHdri = c.getCurrentHdriLabel(c.userData);
	view.shaderStatus = c.getHdriStatus(c.userData);

	DrawStatusSection(view);
	DrawSkySourceSection(view);
	DrawSpaceSkySection(view);
	DrawWeatherSwitchSection(view);
	DrawHdriSlotSection(view);
	DrawTimePresetSection(view);
	DrawManualHdriSection(view);
	DrawAdvancedSection(view);

	ImGui::End();
}

void WeatherHdriEditor::RequestActiveApply(bool instant)
{
	Context& c = m_context;
	if (instant)
	{
		if (c.applyActiveInstant) c.applyActiveInstant(c.userData);
	}
	else
	{
		if (c.applyActive) c.applyActive(c.userData);
	}
}

void WeatherHdriEditor::QueueWeatherApply(bool instant)
{
	Context& c = m_context;
	*c.weatherState = std::clamp(*c.weatherState, 0, 4);
	*c.weatherEnabled = true;
	*c.weatherHdriEnabled = true;
	*c.weatherHdriAutoApply = true;
	if (*c.weatherSkyUseShader)
	{
		// 見える空はシェーダーで描き、HDRIはIBL/反射と空色の参照として残す。
		*c.weatherHdriUseProceduralIfMissing = true;
		*c.timeOfDaySkyBlend = 1.0f;
		*c.timeOfDayPreserveHdriImage = false;
	}
	else
	{
		*c.timeOfDayPreserveHdriImage = true;
	}
	MarkDirty();
	RequestActiveApply(instant);
}

void WeatherHdriEditor::SelectWeather(int weather)
{
	Context& c = m_context;
	*c.weatherState = std::clamp(weather, 0, 4);
	*c.weatherHdriEditWeather = *c.weatherState;
	QueueWeatherApply(m_instantApplyMode);
}

void WeatherHdriEditor::NotifyTimeOnlyChanged(int oldLightSlot)
{
	// 時刻スライダーのドラッグ中に毎フレームHDRI/IBL再生成や手続き型スカイ解除を走らせない。
	// ライト・空定数はApplication側で毎フレームApplyTimeOfDayToLighting()されるため、
	// ここでは昼夜HDRIスロットが本当に変わった時だけHDRI選択をキューする。
	Context& c = m_context;
	if (!*c.weatherHdriEnabled || !*c.weatherHdriAutoApply)
		return;
	const int newLightSlot = std::clamp(c.getActiveLightSlot(c.userData), 0, 1);
	if (oldLightSlot != newLightSlot)
	{
		MarkDirty();
		if (c.applyActive) c.applyActive(c.userData);
	}
}

void WeatherHdriEditor::DrawStatusSection(const FrameView& view)
{
	Context& c = m_context;
	ImGui::Text("有効: %s / %s", WeatherName(view.activeWeather), LightSlotName(view.activeLightSlot));
	ImGui::Text("現在のHDRI: %s", (view.currentHdri && view.currentHdri[0]) ? view.currentHdri : "Procedural fallback");
	ImGui::Text("IBL: %s", c.isRealIblReady(c.userData) ? "Ready" : "Not Ready");
	if (view.shaderStatus && view.shaderStatus[0])
	{
		ImGui::TextWrapped("HDRIの状態: %s", view.shaderStatus);
	}
	ImGui::TextWrapped("天候の状態: %s", c.weatherHdriStatus);
	if (view.hdriLoading)
	{
		ImGui::TextDisabled("HDRI読み込み中です。適用操作はキューへ入るため、繰り返しクリックしないでください。");
	}
	ImGui::ProgressBar(std::clamp(*c.weatherHdriTransitionProgress, 0.0f, 1.0f), ImVec2(-FLT_MIN, 0.0f), *c.weatherHdriTransitionActive ? "Switching" : (view.hdriLoading ? "Loading HDRI" : "Ready"));
}

void WeatherHdriEditor::DrawSkySourceSection(const FrameView& view)
{
	Context& c = m_context;
	ImGui::SeparatorText("空のソース");
	ImGui::TextWrapped("空の描画元を切り替えます。HDRI Image は .hdr画像をそのまま空に表示し、Shader Weather Sky は見える空をシェーダーで描きます。HDRIはIBL/反射と空色の参照として残せます。");
	const bool useShaderSky = *c.weatherSkyUseShader;
	if (ImGui::RadioButton("HDRI Image / 画像の空", !useShaderSky))
	{
		*c.weatherSkyUseShader = false;
		*c.weatherHdriEnabled = true;
		*c.weatherHdriAutoApply = true;
		*c.timeOfDayPreserveHdriImage = true;
		MarkDirty();
		if (c.applyActiveInstant) c.applyActiveInstant(c.userData);
		if (c.save) c.save(c.userData);
	}
	ImGui::SameLine();
	if (ImGui::RadioButton("Shader Weather Sky / シェーダー天気空", useShaderSky))
	{
		*c.weatherSkyUseShader = true;
		*c.weatherHdriEnabled = true;
		*c.weatherHdriAutoApply = true;
		*c.weatherHdriUseProceduralIfMissing = true;
		*c.timeOfDaySkyBlend = 1.0f;
		*c.timeOfDayPreserveHdriImage = false;
		MarkDirty();
		if (c.applyActiveInstant) c.applyActiveInstant(c.userData);
		if (c.save) c.save(c.userData);
	}
	ImGui::TextDisabled(*c.weatherSkyUseShader
		? "現在: ハイブリッド。空はシェーダー、光/反射/IBLはHDRI、空色だけHDRIを弱く参照します。"
		: "現在: HDRI画像。WeatherごとのBright/Darkスロットに入れた.hdr画像を空にも表示します。");
}

void WeatherHdriEditor::DrawSpaceSkySection(const FrameView& view)
{
	Context& c = m_context;
	ImGui::SeparatorText("Space Sky / 宇宙背景");
	if (c.spaceSkyEnabled && c.spaceSkyAmount)
	{
		ImGui::TextWrapped("空を大気の空から深宇宙へ寄せます。星雲・暗黒帯・銀河核・星をすべてシェーダーで描くので画像は要りません。"
			"太陽と月はそのまま残るので、時刻や日向/影に依存する処理はこれまでどおり動きます。");
		if (ImGui::Checkbox("宇宙背景を使う", c.spaceSkyEnabled)) MarkDirty();

		ImGui::BeginDisabled(!*c.spaceSkyEnabled);
		bool changed = false;
		changed |= ImGui::SliderFloat("宇宙へ寄せる量", c.spaceSkyAmount, 0.0f, 1.0f, "%.2f");
		if (c.spaceSkyNebulaStrength) changed |= ImGui::SliderFloat("星雲の濃さ", c.spaceSkyNebulaStrength, 0.0f, 3.0f, "%.2f");
		if (c.spaceSkyStarDensity) changed |= ImGui::SliderFloat("星の密度", c.spaceSkyStarDensity, 0.0f, 4.0f, "%.2f");
		if (c.spaceSkyHorizonGlow)
		{
			changed |= ImGui::SliderFloat("地平線に残す大気", c.spaceSkyHorizonGlow, 0.0f, 1.0f, "%.2f");
			ImGui::TextDisabled("0で完全な宇宙。少し残すと、地面が宇宙へ切り貼りされたように見えません。");
		}
		if (c.spaceSkyAmbientTint)
		{
			changed |= ImGui::SliderFloat("環境光とフォグも宇宙色へ", c.spaceSkyAmbientTint, 0.0f, 1.0f, "%.2f");
			ImGui::TextDisabled("0にすると空だけが宇宙になり、地面は青空の環境光のまま残って浮いて見えます。");
		}
		if (c.spaceSkyNebulaColorA) changed |= ImGui::ColorEdit3("星雲の色A（薄い側）", c.spaceSkyNebulaColorA, ImGuiColorEditFlags_Float);
		if (c.spaceSkyNebulaColorB) changed |= ImGui::ColorEdit3("星雲の色B（濃い側）", c.spaceSkyNebulaColorB, ImGuiColorEditFlags_Float);
		if (c.spaceSkyDeepColor) changed |= ImGui::ColorEdit3("深宇宙の下地", c.spaceSkyDeepColor, ImGuiColorEditFlags_Float);
		if (c.spaceSkyBodiesAmount)
		{
			changed |= ImGui::SliderFloat("浮かぶ天体", c.spaceSkyBodiesAmount, 0.0f, 1.0f, "%.2f");
			ImGui::TextDisabled("輪のある惑星・衛星・遠くの星・流れ星。0で出しません。");
		}
		if (c.spaceSkyBodiesVariant)
		{
			static const char* kVariants[] = { "琥珀の環の巨星", "青い氷の巨星", "紫の嵐の巨星" };
			*c.spaceSkyBodiesVariant = std::clamp(*c.spaceSkyBodiesVariant, 0, 2);
			changed |= ImGui::Combo("天体の種類", c.spaceSkyBodiesVariant, kVariants, 3);
			ImGui::TextDisabled("惑星はゲーム内の時刻で自転し、衛星が公転します。早送りで速く、巻き戻しで逆に回ります。");
		}
		if (changed) MarkDirty();
		ImGui::EndDisabled();

		if (*c.spaceSkyEnabled && !*c.weatherSkyUseShader)
		{
			ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.30f, 1.0f),
				"Sky Source が HDRI Image のままです。宇宙背景は Shader Weather Sky でだけ見えます。");
		}
	}
}

void WeatherHdriEditor::DrawWeatherSwitchSection(const FrameView& view)
{
	Context& c = m_context;
	ImGui::SeparatorText("天候の簡易切り替え");
	ImGui::TextWrapped("ここで天候プリセットを選択します。昼はBright、夜はDarkスロットを自動使用します。");

	ImGui::Checkbox("なめらかに遷移###Smooth Transition", c.weatherHdriSmoothSwitch);
	if (*c.weatherHdriSmoothSwitch)
	{
		ImGui::SameLine();
		ImGui::SetNextItemWidth(150.0f);
		ImGui::SliderFloat("秒###Seconds", c.weatherHdriTransitionSeconds, 0.05f, 10.0f, "%.2f");
	}
	ImGui::SameLine();
	ImGui::Checkbox("クイック操作時は即時反映###Instant for quick buttons", &m_instantApplyMode);

	ImGui::SetNextItemWidth(220.0f);
	if (ImGui::Combo("天候###Weather", c.weatherState, kWeatherItems, IM_ARRAYSIZE(kWeatherItems)))
	{
		*c.weatherState = std::clamp(*c.weatherState, 0, 4);
		*c.weatherHdriEditWeather = *c.weatherState;
		QueueWeatherApply(m_instantApplyMode || !*c.weatherHdriSmoothSwitch);
	}
	ImGui::SameLine();
	if (ImGui::Button("天候を適用###Apply Weather"))
	{
		QueueWeatherApply(m_instantApplyMode || !*c.weatherHdriSmoothSwitch);
	}
	ImGui::SameLine();
	if (ImGui::Button("今すぐ適用###Apply Now"))
	{
		QueueWeatherApply(true);
	}

	for (int i = 0; i < IM_ARRAYSIZE(kWeatherItems); ++i)
	{
		if (i > 0) ImGui::SameLine();
		char label[64] = {};
		std::snprintf(label, sizeof(label), "%s##WeatherPreset%d", kWeatherItems[i], i);

		const bool selectedBeforeButton = (i == *c.weatherState);
		if (selectedBeforeButton)
		{
			ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
		}

		if (ImGui::Button(label, ImVec2(86.0f, 0.0f)))
		{
			SelectWeather(i);
		}

		if (selectedBeforeButton)
		{
			ImGui::PopStyleVar();
		}
	}
}

void WeatherHdriEditor::DrawHdriSlotSection(const FrameView& view)
{
	Context& c = m_context;
	ImGui::SeparatorText("HDRIスロット");
	ImGui::TextWrapped("天候ごとに昼用Brightと夜用Darkの2つのHDRIを指定します。未設定スロットはフォールバックが有効なら手続き生成の空を使います。");
	ImGui::Checkbox("天候別HDRIを有効化###Enable Weather HDRI", c.weatherHdriEnabled);
	ImGui::SameLine();
	ImGui::Checkbox("自動適用###Auto Apply", c.weatherHdriAutoApply);
	ImGui::SameLine();
	ImGui::Checkbox("プロシージャル生成にフォールバック###Procedural fallback", c.weatherHdriUseProceduralIfMissing);

	ImGui::SetNextItemWidth(220.0f);
	if (ImGui::Combo("編集対象のスロット###Edit Slots For", c.weatherHdriEditWeather, kWeatherItems, IM_ARRAYSIZE(kWeatherItems)))
	{
		*c.weatherHdriEditWeather = std::clamp(*c.weatherHdriEditWeather, 0, 4);
	}
	ImGui::SameLine();
	if (ImGui::Button("現在の天候を使用###Use Active Weather"))
	{
		*c.weatherHdriEditWeather = std::clamp(*c.weatherState, 0, 4);
	}

	*c.weatherHdriEditWeather = std::clamp(*c.weatherHdriEditWeather, 0, 4);

	if (ImGui::BeginTable("WeatherHdriSlotTable", 4, ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp))
	{
		ImGui::TableSetupColumn("スロット###Slot", ImGuiTableColumnFlags_WidthFixed, 70.0f);
		ImGui::TableSetupColumn("状態###State", ImGuiTableColumnFlags_WidthFixed, 90.0f);
		ImGui::TableSetupColumn("パス###Path");
		ImGui::TableSetupColumn("操作###Actions", ImGuiTableColumnFlags_WidthFixed, 245.0f);
		ImGui::TableHeadersRow();

		for (int slot = 0; slot < 2; ++slot)
		{
			char* slotPath = c.getSlotPath(c.userData, *c.weatherHdriEditWeather, slot);
			if (!slotPath) continue;

			const bool exists = FileExists(slotPath);
			const bool empty = !slotPath[0];
			const bool activeSlot = (*c.weatherHdriEditWeather == view.activeWeather && slot == view.activeLightSlot);

			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted(LightSlotName(slot));
			if (activeSlot)
			{
				ImGui::TextDisabled("有効");
			}

			ImGui::TableSetColumnIndex(1);
			ImGui::TextUnformatted(exists ? "Ready" : (empty ? "Fallback" : "Missing"));

			ImGui::TableSetColumnIndex(2);
			ImGui::TextWrapped("%s", empty ? "(procedural sky)" : slotPath);

			ImGui::TableSetColumnIndex(3);
			char label[128] = {};
			std::snprintf(label, sizeof(label), "Select .hdr##WeatherHdriSelect%d%d", *c.weatherHdriEditWeather, slot);
			if (!view.hdriLoading && ImGui::SmallButton(label))
			{
				if (c.selectHdrFile && c.selectHdrFile(c.userData, slotPath, c.slotPathCapacity))
				{
					MarkDirty();
					if (c.save) c.save(c.userData);
					if (activeSlot)
					{
						QueueWeatherApply(false);
					}
				}
			}
			else if (view.hdriLoading)
			{
				ImGui::TextDisabled("読み込み中...");
			}
			ImGui::SameLine();
			std::snprintf(label, sizeof(label), "Copy Manual##WeatherHdriCopy%d%d", *c.weatherHdriEditWeather, slot);
			if (ImGui::SmallButton(label))
			{
				strncpy_s(slotPath, c.slotPathCapacity, c.pbrHdriPath, _TRUNCATE);
				MarkDirty();
				if (c.save) c.save(c.userData);
				if (activeSlot)
				{
					QueueWeatherApply(false);
				}
			}
			ImGui::SameLine();
			std::snprintf(label, sizeof(label), "Clear##WeatherHdriClear%d%d", *c.weatherHdriEditWeather, slot);
			if (ImGui::SmallButton(label))
			{
				slotPath[0] = '\0';
				MarkDirty();
				if (c.save) c.save(c.userData);
				if (activeSlot)
				{
					QueueWeatherApply(false);
				}
			}
		}

		ImGui::EndTable();
	}

	if (ImGui::Button("設定を保存###Save Settings"))
	{
		if (c.save) c.save(c.userData);
	}
	ImGui::SameLine();
	if (ImGui::Button("読み込み###Load"))
	{
		if (c.load) c.load(c.userData);
		QueueWeatherApply(true);
	}
	ImGui::SameLine();
	if (ImGui::Button("シーン環境をリセット###Reset Scene Environment"))
	{
		if (c.reset) c.reset(c.userData);
		QueueWeatherApply(true);
	}
}

// 時刻に関わる設定を変えた時は、変える前の昼/夜スロットを渡して HDRI の選び直しを判断させる。
template <class Widget>
bool WeatherHdriEditor::EditTimeSetting(Widget&& widget)
{
	const int oldSlot = std::clamp(m_context.getActiveLightSlot(m_context.userData), 0, 1);
	if (!widget()) return false;
	NotifyTimeOnlyChanged(oldSlot);
	return true;
}

void WeatherHdriEditor::DrawTimePresetSection(const FrameView& view)
{
	(void)view;
	if (!ImGui::CollapsingHeader("時刻プリセット・昼夜###Time Presets / Day-Night", ImGuiTreeNodeFlags_DefaultOpen)) return;
	DrawTimeOfDayToggles();
	DrawEnvironmentLookControls();
	DrawSunPathControls();
	DrawHdriSlotSwitchControls();
	DrawTimeJumpButtons();
}

void WeatherHdriEditor::DrawTimeOfDayToggles()
{
	Context& c = m_context;
	EditTimeSetting([&] { return ImGui::Checkbox("時刻変化を有効化###Enable Time of Day", c.timeOfDayEnabled); });
	ImGui::SameLine();
	ImGui::Checkbox("時間を自動進行###Auto Time", c.timeOfDayAutoPlay); // Time only. No HDRI requeue.
	EditTimeSetting([&] { return ImGui::Checkbox("影の方向を固定###Fixed Shadow Direction", c.timeOfDaySkyOnlyFixedLighting); });
	if (*c.timeOfDaySkyOnlyFixedLighting)
	{
		EditTimeSetting([&] { return ImGui::SliderFloat("影の基準時刻###Fixed Shadow Hour", c.timeOfDayFixedLightingHour, 0.0f, 24.0f, "%.2f"); });
		ImGui::TextDisabled("太陽・月・空の色・シーンの明るさ・IBLは時刻に連動します。影の方向だけ固定します。");
	}
	ImGui::TextDisabled("自動時刻設定は天候・時刻とともに現在のシーンJSONへ保存されます。");
}

// 見た目のプリセットと、その上からの微調整 (触ると Custom になる)。
void WeatherHdriEditor::DrawEnvironmentLookControls()
{
	Context& c = m_context;
	ImGui::SeparatorText("環境の見た目・ゲーム表現");
	static const char* kLookNames[] = { "リアル", "カートゥーン", "高コントラスト影", "明るい冒険", "ダークファンタジー", "カスタム" };
	if (c.environmentLookPreset)
	{
		*c.environmentLookPreset = std::clamp(*c.environmentLookPreset, 0, 5);
		int selectedLook = *c.environmentLookPreset;
		if (ImGui::Combo("描画スタイル###Visual Style", &selectedLook, kLookNames, IM_ARRAYSIZE(kLookNames)))
		{
			*c.environmentLookPreset = selectedLook;
			if (c.applyEnvironmentLookPreset) c.applyEnvironmentLookPreset(c.userData, selectedLook);
			MarkDirty();
		}
	}
	if (!c.environmentNightVisibility || !c.environmentShadowContrast || !c.environmentTwilightContrast || !c.environmentSaturationScale) return;
	bool customChanged = false;
	customChanged |= ImGui::SliderFloat("夜間の視認性###Night Visibility", c.environmentNightVisibility, 0.0f, 1.0f, "%.2f");
	customChanged |= ImGui::SliderFloat("影のコントラスト###Shadow Contrast", c.environmentShadowContrast, 0.55f, 1.75f, "%.2f");
	customChanged |= ImGui::SliderFloat("薄明時のコントラスト###Twilight Contrast", c.environmentTwilightContrast, 0.60f, 1.60f, "%.2f");
	customChanged |= ImGui::SliderFloat("彩度倍率###Saturation Scale", c.environmentSaturationScale, 0.60f, 1.35f, "%.2f");
	if (customChanged)
	{
		if (c.environmentLookPreset) *c.environmentLookPreset = 5;
		if (c.applyEnvironmentLookPreset) c.applyEnvironmentLookPreset(c.userData, 5);
		MarkDirty();
	}
	ImGui::TextWrapped("白っぽい影の視認性補正と朝・夕・夜の強調は「高コントラスト影」スタイルでのみ有効です。他スタイルは通常の照明を維持します。スライダーを操作するとカスタムに切り替わり専用補正は無効になります。");
}

// 時刻・時間の速さと、太陽の通り道 (白夜 / 緯度と日付)。
void WeatherHdriEditor::DrawSunPathControls()
{
	Context& c = m_context;
	EditTimeSetting([&] { return ImGui::SliderFloat("時###Hour", c.timeOfDayHour, 0.0f, 24.0f, "%.2f"); });
	// 通常の時間経過は現実と同じ 1/3600 hour/sec を基準にする。
	// その桁とゲーム的な速度の両方を1本で扱えるよう、対数スライダーにする。
	ImGui::SliderFloat("自動進行（時間／秒）###Auto Hours / Sec", c.timeOfDayAutoHoursPerSecond, 0.0001f, 4.0f, "%.4f", ImGuiSliderFlags_Logarithmic); // Time only.
	ImGui::SameLine();
	if (ImGui::SmallButton("リアルタイム###Realtime")) *c.timeOfDayAutoHoursPerSecond = 1.0f / 3600.0f;
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("1実秒 = ゲーム内1秒（1日 = 24実時間）");

	EditTimeSetting([&] { return ImGui::Checkbox("Midnight Sun (白夜)", c.timeOfDayMidnightSun); });
	if (*c.timeOfDayMidnightSun)
	{
		ImGui::TextWrapped("太陽は地平線より上を24時間で一周し、沈みません。夜が来ないため夜間の暗転と夜ダメージも発生しません。この間 Latitude / Day Of Year は使われず、軌道の高さは下のスライダーで決まります。");
		EditTimeSetting([&]
		{
			return ImGui::SliderFloat("深夜の太陽高度###Midnight Sun Elevation", c.timeOfDayMidnightSunElevationDegrees,
				AppSolarConfig::kMinMidnightSunElevationDegrees, AppSolarConfig::kMaxMidnightSunElevationDegrees, "%.1f deg");
		});
		ImGui::Text("太陽高度範囲: %.1f°～%.1f°",
			*c.timeOfDayMidnightSunElevationDegrees - AppSolarConfig::kMidnightSunSwingDegrees,
			*c.timeOfDayMidnightSunElevationDegrees + AppSolarConfig::kMidnightSunSwingDegrees);
	}
	else
	{
		EditTimeSetting([&] { return ImGui::SliderFloat("緯度###Latitude", c.timeOfDayLatitudeDegrees, -66.5f, 66.5f, "%.1f deg"); });
		EditTimeSetting([&] { return ImGui::SliderFloat("年間通算日###Day Of Year", c.timeOfDayDayOfYear, 1.0f, 365.0f, "%.0f"); });
	}
}

// 昼 / 夜 HDRI スロットの切り替え基準 (太陽の高さ か 時刻)。
void WeatherHdriEditor::DrawHdriSlotSwitchControls()
{
	Context& c = m_context;
	ImGui::SeparatorText("昼・夜のHDRIスロット");
	EditTimeSetting([&] { return ImGui::Checkbox("太陽高度でHDRIスロットを選択###Use Sun Height For HDRI Slot", c.weatherHdriUseSunHeightSwitch); });
	if (!*c.weatherHdriUseSunHeightSwitch)
	{
		EditTimeSetting([&] { return ImGui::SliderFloat("明るくなる開始時刻###Bright Start Hour", c.weatherHdriBrightStartHour, 0.0f, 24.0f, "%.2f"); });
		EditTimeSetting([&] { return ImGui::SliderFloat("暗くなる開始時刻###Dark Start Hour", c.weatherHdriDarkStartHour, 0.0f, 24.0f, "%.2f"); });
		return;
	}
	ImGui::TextWrapped("Bright/Dark HDRIは時計時刻だけでなく実際の太陽高度で選択します。昼に夜用HDRIが出ることや、夕焼け時の急な切替を防ぎます。");
	EditTimeSetting([&]
	{
		if (!ImGui::SliderFloat("太陽高度で明るさ開始を判定###Bright starts at sun height", c.weatherHdriDaySwitchSunHeight, -0.30f, 0.15f, "%.3f")) return false;
		*c.weatherHdriDaySwitchSunHeight = std::clamp(*c.weatherHdriDaySwitchSunHeight, -0.30f, 0.15f);
		return true;
	});
	EditTimeSetting([&]
	{
		if (!ImGui::SliderFloat("太陽高度で暗さ開始を判定###Dark starts at sun height", c.weatherHdriNightSwitchSunHeight, -0.35f, 0.05f, "%.3f")) return false;
		*c.weatherHdriNightSwitchSunHeight = std::clamp(*c.weatherHdriNightSwitchSunHeight, -0.35f, 0.05f);
		return true;
	});
	// 昼へ切り替わる高さは、夜へ切り替わる高さより少し上に保つ (行き来を防ぐ)。
	if (*c.weatherHdriDaySwitchSunHeight <= *c.weatherHdriNightSwitchSunHeight + 0.02f)
	{
		*c.weatherHdriDaySwitchSunHeight = *c.weatherHdriNightSwitchSunHeight + 0.02f;
	}
	ImGui::TextDisabled("推奨値はBright -0.08、Dark -0.18です。Brightは夜明け頃、Darkは夕焼けの橙色がほぼ消えた頃から有効になります。");
}

// 朝・昼・夕方・夜へすぐ移るボタン。
void WeatherHdriEditor::DrawTimeJumpButtons()
{
	Context& c = m_context;
	struct TimeJump { const char* label; float hour; };
	static const TimeJump kJumps[] = {
		{ "Morning 06:30##WeatherHdri", 6.5f }, { "Noon 12:00##WeatherHdri", 12.0f },
		{ "Sunset 17:30##WeatherHdri", 17.5f }, { "Night 22:00##WeatherHdri", 22.0f },
	};
	for (size_t i = 0; i < std::size(kJumps); ++i)
	{
		if (i > 0) ImGui::SameLine();
		EditTimeSetting([&]
		{
			if (!ImGui::Button(kJumps[i].label)) return false;
			*c.timeOfDayHour = kJumps[i].hour;
			*c.timeOfDayEnabled = true;
			return true;
		});
	}
}

void WeatherHdriEditor::DrawManualHdriSection(const FrameView& view)
{
	Context& c = m_context;
	if (ImGui::CollapsingHeader("手動HDRI###Manual HDRI"))
	{
		ImGui::InputText("現在の手動HDRIパス（.hdr）###Manual Current HDRI .hdr path", c.pbrHdriPath, c.pbrHdriPathCapacity);
		if (ImGui::Button("Asset/Environmentから手動HDRIを選択###Select Manual .hdr from Asset/Environment"))
		{
			if (c.selectHdrFile && c.selectHdrFile(c.userData, c.pbrHdriPath, c.pbrHdriPathCapacity))
			{
				MarkDirty();
				if (c.save) c.save(c.userData);
			}
		}
		ImGui::SameLine();
		if (!view.hdriLoading && ImGui::Button("手動HDRIを適用###Apply Manual HDRI"))
		{
			if (c.applyManualHdri) c.applyManualHdri(c.userData);
		}
		ImGui::SameLine();
		if (!view.hdriLoading && ImGui::Button("シェーダーによる天候の空を使用###Use Shader Weather Sky"))
		{
			if (c.useProceduralSky) c.useProceduralSky(c.userData);
		}
		else if (view.hdriLoading)
		{
			ImGui::TextDisabled("HDRI読み込み中は手動適用できません。");
		}
	}
}

void WeatherHdriEditor::DrawAdvancedSection(const FrameView& view)
{
	Context& c = m_context;
	if (ImGui::CollapsingHeader("高度な照明・スカイボックス出力###Advanced Lighting / Skybox Output"))
	{
		if (ImGui::SliderFloat("天候ブレンド###Weather Blend", c.weatherBlend, 0.0f, 1.0f, "%.2f")) { /* Lighting only. */ }
		ImGui::Text("天候状態: %s / 雲量 %.2f / 雨量 %.2f", WeatherName(*c.weatherState), *c.weatherCloudinessCurrent, *c.weatherRainCurrent);

		ImGui::SeparatorText("物理的な太陽軌道の軸");
		ImGui::TextWrapped("既定の方位は+Xが東、-Xが西、+Zが北、-Zが南、+Yが上です。緯度35・通日80では日の出はほぼ+X、日没はほぼ-Xです。");
		{
			const int oldSlot = std::clamp(c.getActiveLightSlot(c.userData), 0, 1);
			if (ImGui::SliderFloat("東の方向（ヨー角）###East Direction Yaw", c.timeOfDayAzimuthDegrees, -180.0f, 180.0f, "%.1f deg")) { NotifyTimeOnlyChanged(oldSlot); }
		}
		{
			const int oldSlot = std::clamp(c.getActiveLightSlot(c.userData), 0, 1);
			if (ImGui::Checkbox("東西を反転###Flip East / West", c.timeOfDayFlipEastWest)) { NotifyTimeOnlyChanged(oldSlot); }
		}
		ImGui::SameLine();
		{
			const int oldSlot = std::clamp(c.getActiveLightSlot(c.userData), 0, 1);
			if (ImGui::Checkbox("南北を反転###Flip North / South", c.timeOfDayFlipNorthSouth)) { NotifyTimeOnlyChanged(oldSlot); }
		}
		ImGui::SameLine();
		{
			const int oldSlot = std::clamp(c.getActiveLightSlot(c.userData), 0, 1);
			if (ImGui::Checkbox("ワールドY軸を反転###Invert World Y", c.timeOfDayInvertY)) { NotifyTimeOnlyChanged(oldSlot); }
		}

		if (ImGui::Button("プリセット：東+X／北+Z／上+Y###Preset: +X East / +Z North / +Y Up"))
		{
			const int oldSlot = std::clamp(c.getActiveLightSlot(c.userData), 0, 1);
			*c.timeOfDayAzimuthDegrees = 0.0f;
			*c.timeOfDayFlipEastWest = false;
			*c.timeOfDayFlipNorthSouth = false;
			*c.timeOfDayInvertY = false;
			NotifyTimeOnlyChanged(oldSlot);
		}
		ImGui::SameLine();
		if (ImGui::Button("プリセット：東+Z／北-X###Preset: +Z East / -X North"))
		{
			const int oldSlot = std::clamp(c.getActiveLightSlot(c.userData), 0, 1);
			*c.timeOfDayAzimuthDegrees = 90.0f;
			*c.timeOfDayFlipEastWest = false;
			*c.timeOfDayFlipNorthSouth = false;
			*c.timeOfDayInvertY = false;
			NotifyTimeOnlyChanged(oldSlot);
		}
		if (ImGui::Button("東からの日の出をテスト（06:00）###Test East Sunrise 06:00"))
		{
			const int oldSlot = std::clamp(c.getActiveLightSlot(c.userData), 0, 1);
			*c.timeOfDayHour = 6.0f;
			*c.timeOfDayEnabled = true;
			NotifyTimeOnlyChanged(oldSlot);
		}
		ImGui::SameLine();
		if (ImGui::Button("南での正午をテスト（12:00）###Test South Noon 12:00"))
		{
			const int oldSlot = std::clamp(c.getActiveLightSlot(c.userData), 0, 1);
			*c.timeOfDayHour = 12.0f;
			*c.timeOfDayEnabled = true;
			NotifyTimeOnlyChanged(oldSlot);
		}
		ImGui::SameLine();
		if (ImGui::Button("西への日没をテスト（18:00）###Test West Sunset 18:00"))
		{
			const int oldSlot = std::clamp(c.getActiveLightSlot(c.userData), 0, 1);
			*c.timeOfDayHour = 18.0f;
			*c.timeOfDayEnabled = true;
			NotifyTimeOnlyChanged(oldSlot);
		}

		if (ImGui::Checkbox("フォグに反映###Affect Fog", c.timeOfDayAffectsFog)) { /* Lighting only. */ }
		ImGui::SameLine();
		if (ImGui::Checkbox("カラーグレーディングに反映###Affect Color Grading", c.timeOfDayAffectsColorGrading)) { /* Lighting only. */ }
		if (ImGui::SliderFloat("空のオーバーレイブレンド###Sky Overlay Blend", c.timeOfDaySkyBlend, 0.0f, 1.0f, "%.2f")) { /* Lighting only. */ }
		if (ImGui::Checkbox("HDRI画像を保持###Preserve HDRI Image", c.timeOfDayPreserveHdriImage)) { /* Lighting only. */ }
		ImGui::SameLine();
		const char* hdriInfluenceLabel = *c.weatherSkyUseShader ? "HDRI Color Influence" : "HDRI Tint Limit";
		if (ImGui::SliderFloat(hdriInfluenceLabel, c.timeOfDayHdriOverlayBlend, 0.0f, 1.0f, "%.2f")) { /* Lighting only. */ }
		if (*c.weatherSkyUseShader)
		{
			ImGui::TextDisabled("シェーダー生成の空では内部で上限をかけるため、1.0でも手続き生成が主体でHDRIの色合いだけを取り込みます。");
		}
		if (ImGui::Checkbox("スカイボックスを描画###Draw Skybox", c.pbrSkyboxEnabled)) MarkDirty();
		if (ImGui::SliderFloat("IBL拡散反射###IBL Diffuse", c.pbrIblDiffuseStrength, 0.0f, 2.2f, "%.3f")) MarkDirty();
		if (ImGui::SliderFloat("IBL鏡面反射###IBL Specular", c.pbrIblSpecularStrength, 0.0f, 1.5f, "%.3f")) MarkDirty();
		if (ImGui::SliderFloat("環境露出###Environment Exposure", c.pbrEnvironmentExposure, 0.0f, 3.0f, "%.3f")) MarkDirty();
		if (ImGui::SliderFloat("スカイボックスの強度###Skybox Intensity", c.pbrSkyboxIntensity, 0.0f, 2.0f, "%.3f")) MarkDirty();
		if (ImGui::SliderFloat("HDRIのY軸回転###HDRI Rotation Y", c.pbrIblRotationYDegrees, -180.0f, 180.0f, "%.1f deg")) MarkDirty();
		if (!view.hdriLoading && ImGui::Button("IBLマップを再生成###Rebuild Real IBL Maps"))
		{
			if (c.rebuildRealIbl) c.rebuildRealIbl(c.userData);
		}
		else if (view.hdriLoading)
		{
			ImGui::TextDisabled("HDRI読み込み中は再構築できません。");
		}
	}
}

void WeatherHdriEditor::SetHdriStatusText(EnvironmentController& env, const char* text)
{
	StringUtil::CopyUtf8ToFixed(env.m_weatherHdriStatus, sizeof(env.m_weatherHdriStatus), text);
}

// EnvironmentController の設定値・操作を、この画面の Context へつなぐ。
void WeatherHdriEditor::BindEnvironment(EnvironmentController& env, HWND ownerWindow)
{
	env.m_ownerWindow = ownerWindow;
	Context weatherContext{};
	weatherContext.userData = &env;
	BindTimeOfDaySettings(weatherContext, env);
	BindWeatherSkySettings(weatherContext, env);
	BindHdriSettings(weatherContext, env);
	BindEnvironmentActions(weatherContext, env);
	SetContext(weatherContext);
}

// 時刻・太陽位置と、その見た目の調整値。
void WeatherHdriEditor::BindTimeOfDaySettings(Context& c, EnvironmentController& env)
{
	c.timeOfDayEnabled = &env.m_timeOfDayEnabled;
	c.timeOfDayAutoPlay = &env.m_timeOfDayAutoPlay;
	c.timeOfDayAffectsFog = &env.m_timeOfDayAffectsFog;
	c.timeOfDayAffectsColorGrading = &env.m_timeOfDayAffectsColorGrading;
	c.timeOfDaySkyOnlyFixedLighting = &env.m_timeOfDaySkyOnlyFixedLighting;
	c.timeOfDayFixedLightingHour = &env.m_timeOfDayFixedLightingHour;
	c.timeOfDayHour = &env.m_timeOfDayHour;
	c.timeOfDayAutoHoursPerSecond = &env.m_timeOfDayAutoHoursPerSecond;
	c.timeOfDayLatitudeDegrees = &env.m_timeOfDayLatitudeDegrees;
	c.timeOfDayDayOfYear = &env.m_timeOfDayDayOfYear;
	c.timeOfDayMidnightSun = &env.m_timeOfDayMidnightSun;
	c.timeOfDayMidnightSunElevationDegrees = &env.m_timeOfDayMidnightSunElevationDegrees;
	c.timeOfDayAzimuthDegrees = &env.m_timeOfDayAzimuthDegrees;
	c.timeOfDayFlipEastWest = &env.m_timeOfDayFlipEastWest;
	c.timeOfDayFlipNorthSouth = &env.m_timeOfDayFlipNorthSouth;
	c.timeOfDayInvertY = &env.m_timeOfDayInvertY;
	c.timeOfDaySkyBlend = &env.m_timeOfDaySkyBlend;
	c.timeOfDayPreserveHdriImage = &env.m_timeOfDayPreserveHdriImage;
	c.timeOfDayHdriOverlayBlend = &env.m_timeOfDayHdriOverlayBlend;
	c.environmentLookPreset = &env.m_environmentLookPreset;
	c.environmentNightVisibility = &env.m_environmentNightVisibility;
	c.environmentShadowContrast = &env.m_environmentShadowContrast;
	c.environmentTwilightContrast = &env.m_environmentTwilightContrast;
	c.environmentSaturationScale = &env.m_environmentSaturationScale;
}

// 天候と宇宙空。
void WeatherHdriEditor::BindWeatherSkySettings(Context& c, EnvironmentController& env)
{
	c.weatherState = &env.m_weatherState;
	c.weatherEnabled = &env.m_weatherEnabled;
	c.weatherBlend = &env.m_weatherBlend;
	c.spaceSkyEnabled = &env.m_spaceSkyEnabled;
	c.spaceSkyAmount = &env.m_spaceSkyAmount;
	c.spaceSkyNebulaStrength = &env.m_spaceSkyNebulaStrength;
	c.spaceSkyStarDensity = &env.m_spaceSkyStarDensity;
	c.spaceSkyHorizonGlow = &env.m_spaceSkyHorizonGlow;
	c.spaceSkyAmbientTint = &env.m_spaceSkyAmbientTint;
	c.spaceSkyNebulaColorA = &env.m_spaceSkyNebulaColorA.x;
	c.spaceSkyNebulaColorB = &env.m_spaceSkyNebulaColorB.x;
	c.spaceSkyDeepColor = &env.m_spaceSkyDeepColor.x;
	c.spaceSkyBodiesAmount = &env.m_spaceSkyBodiesAmount;
	c.spaceSkyBodiesVariant = &env.m_spaceSkyBodiesVariant;
	c.weatherCloudinessCurrent = &env.m_weatherCloudinessCurrent;
	c.weatherRainCurrent = &env.m_weatherRainCurrent;
	c.weatherSkyUseShader = &env.m_weatherSkyUseShader;
}

// 天候別 HDRI の切替設定と、手動 HDRI / PBR 環境光。
void WeatherHdriEditor::BindHdriSettings(Context& c, EnvironmentController& env)
{
	c.weatherHdriEnabled = &env.m_weatherHdriEnabled;
	c.weatherHdriAutoApply = &env.m_weatherHdriAutoApply;
	c.weatherHdriUseProceduralIfMissing = &env.m_weatherHdriUseProceduralIfMissing;
	c.weatherHdriUseSunHeightSwitch = &env.m_weatherHdriUseSunHeightSwitch;
	c.weatherHdriBrightStartHour = &env.m_weatherHdriBrightStartHour;
	c.weatherHdriDarkStartHour = &env.m_weatherHdriDarkStartHour;
	c.weatherHdriDaySwitchSunHeight = &env.m_weatherHdriDaySwitchSunHeight;
	c.weatherHdriNightSwitchSunHeight = &env.m_weatherHdriNightSwitchSunHeight;
	c.weatherHdriEditWeather = &env.m_weatherHdriEditWeather;
	c.weatherHdriSmoothSwitch = &env.m_weatherHdriSmoothSwitch;
	c.weatherHdriTransitionSeconds = &env.m_weatherHdriTransitionSeconds;
	c.weatherHdriTransitionActive = &env.m_weatherHdriTransitionActive;
	c.weatherHdriTransitionProgress = &env.m_weatherHdriTransitionProgress;
	c.weatherHdriStatus = env.m_weatherHdriStatus;
	c.weatherHdriStatusCapacity = sizeof(env.m_weatherHdriStatus);

	c.pbrHdriPath = env.m_pbrHdriPath;
	c.pbrHdriPathCapacity = sizeof(env.m_pbrHdriPath);
	c.pbrHdriLoaded = &env.m_pbrHdriLoaded;
	c.pbrSkyboxEnabled = &env.m_pbrSkyboxEnabled;
	c.pbrIblDiffuseStrength = &env.m_pbrIblDiffuseStrength;
	c.pbrIblSpecularStrength = &env.m_pbrIblSpecularStrength;
	c.pbrEnvironmentExposure = &env.m_pbrEnvironmentExposure;
	c.pbrSkyboxIntensity = &env.m_pbrSkyboxIntensity;
	c.pbrIblRotationYDegrees = &env.m_pbrIblRotationYDegrees;
}

// 画面のボタンなどから呼ぶ操作。userData は EnvironmentController。
void WeatherHdriEditor::BindEnvironmentActions(Context& c, EnvironmentController& env)
{
	c.getActiveLightSlot = [](void* userData) -> int
		{
			return static_cast<EnvironmentController*>(userData)->GetWeatherHdriLightSlot();
		};
	c.getCurrentHdriLabel = [](void*) -> const char*
		{
			auto& shader = ShaderManager::Instance().Standard();
			return shader.HasExternalHdriEnvironment() ? shader.GetExternalHdriPath().c_str() : "Procedural fallback";
		};
	c.isHdriLoading = [](void*) -> bool
		{
			return ShaderManager::Instance().Standard().IsHdriEnvironmentLoading();
		};
	c.isRealIblReady = [](void*) -> bool
		{
			return ShaderManager::Instance().Standard().IsRealIblReady();
		};
	c.getHdriStatus = [](void*) -> const char*
		{
			return ShaderManager::Instance().Standard().GetLastHdriStatus().c_str();
		};
	c.getSlotPath = [](void* userData, int weather, int lightSlot) -> char*
		{
			auto* env = static_cast<EnvironmentController*>(userData);
			weather = std::clamp(weather, RenderConfig::kWeatherMin, RenderConfig::kWeatherMax);
			lightSlot = std::clamp(lightSlot, 0, 1);
			return env->m_weatherHdriPaths[weather][lightSlot];
		};
	c.slotPathCapacity = sizeof(env.m_weatherHdriPaths[0][0]);
	c.fileExists = [](void*, const char* pathUtf8) -> bool
		{
			return Win32PathUtils::ProjectFileExistsUtf8NoThrow(pathUtf8);
		};
	c.selectHdrFile = [](void* userData, char* outPath, size_t outPathCapacity) -> bool
		{
			auto* env = static_cast<EnvironmentController*>(userData);
			return Win32FileDialog::OpenHdrFileDialog(env->m_ownerWindow, outPath, outPathCapacity, false);
		};
	c.markDirty = [](void* userData)
		{
			static_cast<EnvironmentController*>(userData)->MarkWeatherHdriDirty();
		};
	c.applyActive = [](void* userData)
		{
			auto* env = static_cast<EnvironmentController*>(userData);
			env->m_weatherHdriForceInstantNextApply = false;
			env->MarkWeatherHdriDirty();
			SetHdriStatusText(*env, "Weather HDRI smooth apply was queued for the next safe frame boundary.");
		};
	c.applyActiveInstant = [](void* userData)
		{
			auto* env = static_cast<EnvironmentController*>(userData);
			env->m_weatherHdriForceInstantNextApply = true;
			env->MarkWeatherHdriDirty();
			SetHdriStatusText(*env, "Weather HDRI instant apply was queued for the next safe frame boundary.");
		};
	c.save = [](void* userData)
		{
			static_cast<EnvironmentController*>(userData)->SaveWeatherHdriSettings();
		};
	c.load = [](void* userData)
		{
			static_cast<EnvironmentController*>(userData)->LoadWeatherHdriSettings();
		};
	c.reset = [](void* userData)
		{
			static_cast<EnvironmentController*>(userData)->ResetSceneEnvironmentDefaults();
		};
	c.applyManualHdri = [](void* userData)
		{
			auto* env = static_cast<EnvironmentController*>(userData);
			if (Win32PathUtils::ProjectFileExistsUtf8NoThrow(env->m_pbrHdriPath))
			{
				const int activeWeather = std::clamp(env->m_weatherEnabled ? env->m_weatherState : 0, RenderConfig::kWeatherMin, RenderConfig::kWeatherMax);
				const int activeLightSlot = std::clamp(env->GetWeatherHdriLightSlot(), RenderConfig::kWeatherLightSlotMin, RenderConfig::kWeatherLightSlotMax);
				StringUtil::CopyUtf8ToFixed(env->m_weatherHdriPaths[activeWeather][activeLightSlot], sizeof(env->m_weatherHdriPaths[activeWeather][activeLightSlot]), Win32PathUtils::MakePortableProjectPathUtf8NoThrow(env->m_pbrHdriPath));
				env->m_weatherSkyUseShader = false;
				env->m_weatherHdriEnabled = true;
				env->m_weatherHdriAutoApply = true;
				env->m_weatherHdriForceInstantNextApply = true;
				env->MarkWeatherHdriDirty();
				ShaderManager::Instance().Standard().BeginLoadHdriEnvironmentAsync(Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(env->m_pbrHdriPath));
				env->SaveWeatherHdriSettings();
				SetHdriStatusText(*env, "Manual HDRI queued and stored in the active Weather/HDRI slot. Auto Apply remains enabled for startup and time changes.");
			}
			else
			{
				SetHdriStatusText(*env, "Manual HDRI path does not exist.");
			}
		};
	c.useProceduralSky = [](void* userData)
		{
			auto* env = static_cast<EnvironmentController*>(userData);
			env->m_weatherSkyUseShader = true;
			// Hybrid mode: keep HDRI slots active for IBL/reflection, but draw the visible sky with the shader.
			env->m_weatherHdriEnabled = true;
			env->m_weatherHdriAutoApply = true;
			env->m_weatherHdriUseProceduralIfMissing = true;
			env->m_timeOfDaySkyBlend = 1.0f;
			env->m_timeOfDayPreserveHdriImage = false;
			env->m_weatherHdriForceInstantNextApply = true;
			env->MarkWeatherHdriDirty();
			env->SaveWeatherHdriSettings();
			SetHdriStatusText(*env, "Hybrid shader sky was queued. HDRI remains active for IBL/reflection and weak sky color influence.");
		};
	c.applyEnvironmentLookPreset = [](void* userData, int preset)
		{
			auto* env = static_cast<EnvironmentController*>(userData);
			env->ApplyEnvironmentLookPreset(preset);
			env->ApplyTimeOfDayToLighting();
		};
	c.rebuildRealIbl = [](void* userData)
		{
			auto* env = static_cast<EnvironmentController*>(userData);
			env->RequestRealIblRebuild();
		};
}
