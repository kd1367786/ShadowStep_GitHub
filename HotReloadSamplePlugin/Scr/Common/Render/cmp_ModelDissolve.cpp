#include "Pch.h"
#include "Scr/Common/Render/cmp_ModelDissolve.h"

#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Render/cmp_DeformableModelRenderer.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"

namespace
{
	float FiniteClamp(float value, float fallback, float lo, float hi)
	{
		if (!std::isfinite(value)) value = fallback;
		return std::clamp(value, lo, hi);
	}

	void SaveLook(Json& json, const ECS::cmp_ModelDissolve::Look& look)
	{
		json["edgeColor"] = Json::array({ look.edgeColor.x, look.edgeColor.y, look.edgeColor.z });
		json["edgeIntensity"] = look.edgeIntensity;
		json["edgeWidth"] = look.edgeWidth;
		json["sweepWeight"] = look.sweepWeight;
		json["sweep"] = look.sweep;
		json["charStrength"] = look.charStrength;
		json["noiseDensity"] = look.noiseDensity;
	}

	void LoadColor(const Json& json, const char* key, DirectX::XMFLOAT3& color)
	{
		if (!json.contains(key) || !json[key].is_array() || json[key].size() < 3) return;
		color = { json[key][0].get<float>(), json[key][1].get<float>(), json[key][2].get<float>() };
	}

	void LoadLook(const Json& json, const char* key, ECS::cmp_ModelDissolve::Look& look)
	{
		if (!json.contains(key) || !json[key].is_object()) return;
		const Json& src = json[key];
		LoadColor(src, "edgeColor", look.edgeColor);
		look.edgeIntensity = src.value("edgeIntensity", look.edgeIntensity);
		look.edgeWidth = src.value("edgeWidth", look.edgeWidth);
		look.sweepWeight = src.value("sweepWeight", look.sweepWeight);
		look.sweep = src.value("sweep", look.sweep);
		look.charStrength = src.value("charStrength", look.charStrength);
		look.noiseDensity = src.value("noiseDensity", look.noiseDensity);
	}

	void DrawLookEditor(const char* id, ECS::cmp_ModelDissolve::Look& look)
	{
		ImGui::PushID(id);
		ImGui::ColorEdit3("縁の色", &look.edgeColor.x, ImGuiColorEditFlags_Float);
		ImGui::DragFloat("縁の明るさ", &look.edgeIntensity, 0.05f, 0.0f, 32.0f, "%.2f");
		ImGui::DragFloat("縁の幅", &look.edgeWidth, 0.002f, 0.0f, 0.5f, "%.3f");
		const char* sweepItems[] = { "向きなし（ノイズだけ）", "足元から消える", "頭から消える", "フェード（アルファで薄める）" };
		ImGui::Combo("消える向き", &look.sweep, sweepItems, IM_ARRAYSIZE(sweepItems));
		ImGui::DragFloat("向きの混ぜ具合", &look.sweepWeight, 0.005f, 0.0f, 1.0f, "%.3f");
		ImGui::DragFloat("焦げの強さ", &look.charStrength, 0.005f, 0.0f, 1.0f, "%.3f");
		ImGui::DragFloat("ノイズの細かさ", &look.noiseDensity, 0.05f, 0.1f, 64.0f, "%.2f");
		ImGui::PopID();
	}
}

namespace ECS
{
	void cmp_ModelDissolve::SanitizeLook(Look& target)
	{
		target.edgeColor.x = FiniteClamp(target.edgeColor.x, 0.55f, 0.0f, 16.0f);
		target.edgeColor.y = FiniteClamp(target.edgeColor.y, 0.90f, 0.0f, 16.0f);
		target.edgeColor.z = FiniteClamp(target.edgeColor.z, 1.00f, 0.0f, 16.0f);
		target.edgeIntensity = FiniteClamp(target.edgeIntensity, 5.0f, 0.0f, 32.0f);
		target.edgeWidth = FiniteClamp(target.edgeWidth, 0.10f, 0.0f, 0.5f);
		target.sweepWeight = FiniteClamp(target.sweepWeight, 0.55f, 0.0f, 1.0f);
		target.sweep = std::clamp(target.sweep, 0, static_cast<int>(Sweep::Fade));
		target.charStrength = FiniteClamp(target.charStrength, 0.3f, 0.0f, 1.0f);
		target.noiseDensity = FiniteClamp(target.noiseDensity, 7.0f, 0.1f, 64.0f);
	}

	void cmp_ModelDissolve::Sanitize()
	{
		amount = FiniteClamp(amount, 0.0f, 0.0f, 1.0f);
		SanitizeLook(look);
		SanitizeLook(appearLook);
		SanitizeLook(vanishLook);
		SanitizeLook(restoreLook);
		sweepLocalMin = FiniteClamp(sweepLocalMin, 0.0f, -100000.0f, 100000.0f);
		sweepLocalMax = FiniteClamp(sweepLocalMax, 1.8f, -100000.0f, 100000.0f);
		vanishAlternateColor.x = FiniteClamp(vanishAlternateColor.x, 0.42f, 0.0f, 16.0f);
		vanishAlternateColor.y = FiniteClamp(vanishAlternateColor.y, 0.50f, 0.0f, 16.0f);
		vanishAlternateColor.z = FiniteClamp(vanishAlternateColor.z, 1.00f, 0.0f, 16.0f);
		appearSeconds = FiniteClamp(appearSeconds, 1.25f, 0.05f, 10.0f);
		restoreSeconds = FiniteClamp(restoreSeconds, 1.0f, 0.05f, 10.0f);
		vanishDelaySeconds = FiniteClamp(vanishDelaySeconds, 0.85f, 0.0f, 10.0f);
		vanishSeconds = FiniteClamp(vanishSeconds, 1.65f, 0.05f, 10.0f);
		if (!std::isfinite(m_timeSeconds)) m_timeSeconds = 0.0f;
	}

	void cmp_ModelDissolve::SaveData(Json& json) const
	{
		json["enabled"] = enabled;
		json["amount"] = amount;
		SaveLook(json["look"], look);
		json["useModelBounds"] = useModelBounds;
		json["sweepLocalMin"] = sweepLocalMin;
		json["sweepLocalMax"] = sweepLocalMax;
		json["driveFromExternal"] = driveFromExternal;
		SaveLook(json["appearLook"], appearLook);
		SaveLook(json["vanishLook"], vanishLook);
		SaveLook(json["restoreLook"], restoreLook);
		json["vanishAlternateColor"] = Json::array({ vanishAlternateColor.x, vanishAlternateColor.y, vanishAlternateColor.z });
		json["appearSeconds"] = appearSeconds;
		json["restoreSeconds"] = restoreSeconds;
		json["vanishDelaySeconds"] = vanishDelaySeconds;
		json["vanishSeconds"] = vanishSeconds;
	}

	void cmp_ModelDissolve::LoadData(const Json& json)
	{
		enabled = json.value("enabled", enabled);
		amount = json.value("amount", amount);
		LoadLook(json, "look", look);
		useModelBounds = json.value("useModelBounds", useModelBounds);
		sweepLocalMin = json.value("sweepLocalMin", sweepLocalMin);
		sweepLocalMax = json.value("sweepLocalMax", sweepLocalMax);
		// 旧キー（player*）で保存されたデータも読めるよう、先に旧キー、次に新キーで上書きする。
		driveFromExternal = json.value("driveFromPlayer", driveFromExternal);
		LoadLook(json, "playerStartLook", appearLook);
		LoadLook(json, "playerGameOverLook", vanishLook);
		LoadLook(json, "playerRetryLook", restoreLook);
		LoadColor(json, "playerNightGameOverColor", vanishAlternateColor);
		appearSeconds = json.value("playerStartRevealSeconds", appearSeconds);
		restoreSeconds = json.value("playerRetryRevealSeconds", restoreSeconds);
		vanishDelaySeconds = json.value("playerGameOverDelaySeconds", vanishDelaySeconds);
		vanishSeconds = json.value("playerGameOverSeconds", vanishSeconds);

		driveFromExternal = json.value("driveFromExternal", driveFromExternal);
		LoadLook(json, "appearLook", appearLook);
		LoadLook(json, "vanishLook", vanishLook);
		LoadLook(json, "restoreLook", restoreLook);
		LoadColor(json, "vanishAlternateColor", vanishAlternateColor);
		appearSeconds = json.value("appearSeconds", appearSeconds);
		restoreSeconds = json.value("restoreSeconds", restoreSeconds);
		vanishDelaySeconds = json.value("vanishDelaySeconds", vanishDelaySeconds);
		vanishSeconds = json.value("vanishSeconds", vanishSeconds);
		m_timeSeconds = 0.0f;
		ClearRuntimeDrive();
		Sanitize();
	}

	void cmp_ModelDissolve::ExposeToEditor()
	{
		Sanitize();

		ImGui::Checkbox("有効###Enabled", &enabled);
		if (m_runtimeDriven)
		{
			ImGui::TextDisabled("外部演出で動作中: 進行度 %.2f", m_runtimeAmount);
		}

		ImGui::SeparatorText("手動");
		ImGui::SliderFloat("進行度", &amount, 0.0f, 1.0f, "%.3f");
		DrawLookEditor("manual", look);

		ImGui::SeparatorText("上下の範囲");
		ImGui::Checkbox("モデルの大きさから決める", &useModelBounds);
		ImGui::BeginDisabled(useModelBounds);
		ImGui::DragFloat("下端 (ローカルY)", &sweepLocalMin, 0.01f, -100000.0f, 100000.0f, "%.3f");
		ImGui::DragFloat("上端 (ローカルY)", &sweepLocalMax, 0.01f, -100000.0f, 100000.0f, "%.3f");
		ImGui::EndDisabled();

		ImGui::SeparatorText("外部演出プリセット");
		ImGui::Checkbox("外部のSystemから駆動する", &driveFromExternal);
		ImGui::TextDisabled("ゲーム側の演出System（出現/消滅/復帰）が下のプリセットを使って進行度を動かします。");
		ImGui::BeginDisabled(!driveFromExternal);
		if (ImGui::TreeNode("出現"))
		{
			ImGui::DragFloat("現れる時間", &appearSeconds, 0.01f, 0.05f, 10.0f, "%.2f 秒");
			DrawLookEditor("start", appearLook);
			if (ImGui::SmallButton("既定に戻す##start")) appearLook = AppearPreset();
			ImGui::TreePop();
		}
		if (ImGui::TreeNode("消滅"))
		{
			ImGui::DragFloat("崩れ始めるまで", &vanishDelaySeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
			ImGui::DragFloat("崩れる時間", &vanishSeconds, 0.01f, 0.05f, 10.0f, "%.2f 秒");
			DrawLookEditor("gameover", vanishLook);
			ImGui::ColorEdit3("消滅の別色（演出Systemが切り替えて使う）", &vanishAlternateColor.x, ImGuiColorEditFlags_Float);
			if (ImGui::SmallButton("既定に戻す##gameover")) vanishLook = VanishPreset();
			ImGui::TreePop();
		}
		if (ImGui::TreeNode("復帰"))
		{
			ImGui::DragFloat("戻る時間", &restoreSeconds, 0.01f, 0.05f, 10.0f, "%.2f 秒");
			DrawLookEditor("retry", restoreLook);
			if (ImGui::SmallButton("既定に戻す##retry")) restoreLook = RestorePreset();
			ImGui::TreePop();
		}
		ImGui::EndDisabled();

		ImGui::TextWrapped(
			"本体の描画をそのまま使い、消えた画素だけを抜きます。"
			"Transform・Collider・drawPhase は変わらないので、付けても当たり判定はそのままです。"
			"「崩れる時間」は、消滅後に続く処理（シーンの再読込など）より前に消え切る長さにしてください。");
	}
}

namespace HRGen_cmp_ModelDissolve
{
	static constexpr const char* kTypeKey = ECS_COMPONENT_TYPE_KEY(cmp_ModelDissolve);
	static constexpr int kOrder = 320;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Render;

	static bool Has(ECS::World& w, ECS::Entity e) { return w.Has<ECS::cmp_ModelDissolve>(e); }
	static void Add(ECS::World& w, ECS::Entity e)
	{
		// ディゾルブは本体の描画を抜くだけなので、描くモデルが無いと何も見えない。
		if (!w.Has<ECS::cmp_ModelRenderer>(e) && !w.Has<ECS::cmp_DeformableModelRenderer>(e))
			w.Emplace<ECS::cmp_ModelRenderer>(e);
		if (!w.Has<ECS::cmp_ModelDissolve>(e)) w.Emplace<ECS::cmp_ModelDissolve>(e);
	}
	static void Remove(ECS::World& w, ECS::Entity e) { w.Remove<ECS::cmp_ModelDissolve>(e); }
	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_ModelDissolve>(e)) c->ExposeToEditor();
	}
	static bool Save(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_ModelDissolve>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}
	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_ModelDissolve>(e);
		if (!c) c = w.Emplace<ECS::cmp_ModelDissolve>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_ModelDissolve(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host, cmp_ModelDissolve,
		HRGen_cmp_ModelDissolve::kCategory,
		HRGen_cmp_ModelDissolve::kOrder,
		&HRGen_cmp_ModelDissolve::Has,
		&HRGen_cmp_ModelDissolve::Add,
		&HRGen_cmp_ModelDissolve::Remove,
		&HRGen_cmp_ModelDissolve::Draw);

	ECS::ECSComponentFactory::Instance().RegisterRawOwned(
		HRGen_cmp_ModelDissolve::kTypeKey,
		HRGen_cmp_ModelDissolve::kOrder,
		ownerId,
		&HRGen_cmp_ModelDissolve::Has,
		&HRGen_cmp_ModelDissolve::Add,
		&HRGen_cmp_ModelDissolve::Save,
		&HRGen_cmp_ModelDissolve::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_ModelDissolve::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_ModelDissolve::kTypeKey);
		host.Log(message.c_str());
	}
	(void)scene;
}
