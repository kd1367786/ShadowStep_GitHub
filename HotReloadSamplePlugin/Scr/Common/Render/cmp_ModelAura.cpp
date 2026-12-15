#include "Pch.h"
#include "Scr/Common/Render/cmp_ModelAura.h"

#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Render/cmp_DeformableModelRenderer.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"


// ---- エディタ表示・保存/読込 ----

void ECS::cmp_ModelAura::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["kind"] = kind;
	json["overrideLook"] = overrideLook;
	json["useUnscaledTime"] = useUnscaledTime;
	json["timeScale"] = timeScale;
	json["color"] = Json::array({ look.color.x, look.color.y, look.color.z });
	json["intensity"] = look.intensity;
	json["thickness"] = look.thickness;
	json["rimPower"] = look.rimPower;
	json["rimFloor"] = look.rimFloor;
	json["pulseHz"] = look.pulseHz;
	json["pulseDepth"] = look.pulseDepth;
	json["flowSpeed"] = look.flowSpeed;
	json["flowScale"] = look.flowScale;
	json["flowStrength"] = look.flowStrength;
	json["fadeStartDistance"] = look.fadeStartDistance;
	json["fadeEndDistance"] = look.fadeEndDistance;
	json["throughWall"] = look.throughWall;
	json["bloom"] = look.bloom;
}

void ECS::cmp_ModelAura::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	kind = json.value("kind", kind);
	overrideLook = json.value("overrideLook", overrideLook);
	useUnscaledTime = json.value("useUnscaledTime", useUnscaledTime);
	timeScale = json.value("timeScale", timeScale);
	if (json.contains("color") && json["color"].is_array() && json["color"].size() >= 3)
	{
		look.color = {
			json["color"][0].get<float>(),
			json["color"][1].get<float>(),
			json["color"][2].get<float>()
		};
	}
	look.intensity = json.value("intensity", look.intensity);
	look.thickness = json.value("thickness", look.thickness);
	look.rimPower = json.value("rimPower", look.rimPower);
	look.rimFloor = json.value("rimFloor", look.rimFloor);
	look.pulseHz = json.value("pulseHz", look.pulseHz);
	look.pulseDepth = json.value("pulseDepth", look.pulseDepth);
	look.flowSpeed = json.value("flowSpeed", look.flowSpeed);
	look.flowScale = json.value("flowScale", look.flowScale);
	look.flowStrength = json.value("flowStrength", look.flowStrength);
	look.fadeStartDistance = json.value("fadeStartDistance", look.fadeStartDistance);
	look.fadeEndDistance = json.value("fadeEndDistance", look.fadeEndDistance);
	look.throughWall = json.value("throughWall", look.throughWall);
	look.bloom = json.value("bloom", look.bloom);
	m_timeSeconds = 0.0f;
	m_resolvedKind = kind;
	m_resolvedVisible = false;
	ClearRuntimeDrive();
	Sanitize();
}

void ECS::cmp_ModelAura::ExposeToEditor()
{
	Sanitize();

	ImGui::Checkbox("有効###Enabled", &enabled);

	const char* kindItems[] = { "Auto (自動判定)", "影だけが出る", "影が出ない", "ジャンプを推奨", "空中に浮いている", "カスタム" };
	const int before = kind;
	if (ImGui::Combo("種類", &kind, kindItems, IM_ARRAYSIZE(kindItems)) && kind != before)
	{
		// 切り替えた瞬間に数値側もプリセットで揃える。
		// Override Look をONにした時、いま画面に出ている見た目から調整を始められる。
		const Kind picked = GetKind();
		if (picked != Kind::Auto && picked != Kind::Custom) look = PresetFor(picked);
	}

	if (GetKind() == Kind::Auto)
	{
		ImGui::TextWrapped(
			"drawPhase と cmp_ModelRenderer の浮遊設定を見て、"
			"影だけのオブジェクト / 空中に浮いているオブジェクト / 影を落とさないオブジェクトにだけオーラを出します。"
			"普通のオブジェクトには出ません。ジャンプ推奨は自動判定できないので、種類で明示してください。");
	}

	ImGui::Checkbox("上書き見る###Override Look", &overrideLook);
	ImGui::SameLine();
	if (ImGui::SmallButton("プリセットへ戻す"))
	{
		const Kind resolved = static_cast<Kind>(std::clamp(m_resolvedKind, 0, static_cast<int>(Kind::Custom)));
		look = PresetFor(resolved);
		overrideLook = false;
	}

	ImGui::BeginDisabled(!overrideLook && GetKind() != Kind::Custom);
	ImGui::SeparatorText("縁取り");
	ImGui::ColorEdit3("色", &look.color.x, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR);
	ImGui::DragFloat("強さ", &look.intensity, 0.01f, 0.0f, 16.0f, "%.2f");
	ImGui::DragFloat("押し出し量", &look.thickness, 0.001f, 0.0f, 2.0f, "%.3f m");
	ImGui::DragFloat("縁の鋭さ", &look.rimPower, 0.02f, 0.05f, 16.0f, "%.2f");
	ImGui::DragFloat("面に残す明るさ", &look.rimFloor, 0.005f, 0.0f, 1.0f, "%.3f");

	ImGui::SeparatorText("動き");
	ImGui::DragFloat("脈打ちの速さ", &look.pulseHz, 0.01f, 0.0f, 20.0f, "%.2f Hz");
	ImGui::DragFloat("脈打ちの深さ", &look.pulseDepth, 0.005f, 0.0f, 1.0f, "%.3f");
	ImGui::DragFloat("帯の速さ", &look.flowSpeed, 0.01f, -20.0f, 20.0f, "%.2f m/s");
	ImGui::DragFloat("帯の細かさ", &look.flowScale, 0.01f, 0.0f, 32.0f, "%.2f");
	ImGui::DragFloat("帯の強さ", &look.flowStrength, 0.005f, 0.0f, 1.0f, "%.3f");

	ImGui::SeparatorText("見え方");
	ImGui::DragFloat("消え始める距離", &look.fadeStartDistance, 0.5f, 0.0f, 100000.0f, "%.1f m");
	ImGui::DragFloat("消えきる距離", &look.fadeEndDistance, 0.5f, 0.0f, 100000.0f, "%.1f m");
	ImGui::Checkbox("壁越しに見せる", &look.throughWall);
	ImGui::SameLine();
	ImGui::Checkbox("ブルームに乗せる", &look.bloom);
	ImGui::EndDisabled();

	ImGui::SeparatorText("時間");
	ImGui::Checkbox("時間操作の影響を受けない", &useUnscaledTime);
	ImGui::DragFloat("時間の倍率", &timeScale, 0.01f, 0.0f, 16.0f, "x%.2f");

	const char* resolvedName = "出さない";
	switch (static_cast<Kind>(std::clamp(m_resolvedKind, 0, static_cast<int>(Kind::Custom))))
	{
	case Kind::ShadowOnly: resolvedName = "影だけが出る"; break;
	case Kind::NoShadow:   resolvedName = "影が出ない"; break;
	case Kind::JumpHint:   resolvedName = "ジャンプを推奨"; break;
	case Kind::Floating:   resolvedName = "空中に浮いている"; break;
	case Kind::Custom:     resolvedName = "Custom"; break;
	default: break;
	}
	ImGui::Text("いまの判定: %s / 描画: %s", resolvedName, m_resolvedVisible ? "ON" : "OFF");
	if (std::fabs(m_runtimeDriveScale - 1.0f) > 1.0e-3f || m_runtimeDriveColorBlend > 1.0e-3f)
	{
		ImGui::TextDisabled("装置から: 明るさ x%.2f / 色寄せ %.2f", m_runtimeDriveScale, m_runtimeDriveColorBlend);
	}
	ImGui::TextWrapped(
		"オーラは本体とは別に、同じモデルをもう一度描いて作ります。"
		"Transform・Collider・drawPhase は変わらないので、付けても当たり判定と影の出方はそのままです。");
}

namespace HRGen_cmp_ModelAura
{
	static constexpr const char* kTypeKey = ECS_COMPONENT_TYPE_KEY(cmp_ModelAura);
	static constexpr int kOrder = 319;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Render;

	static bool Has(ECS::World& w, ECS::Entity e) { return w.Has<ECS::cmp_ModelAura>(e); }
	static void Add(ECS::World& w, ECS::Entity e)
	{
		// オーラは元モデルをもう一度描いて作るので、描くモデルが無いと何も出ない。
		if (!w.Has<ECS::cmp_ModelRenderer>(e) && !w.Has<ECS::cmp_DeformableModelRenderer>(e))
			w.Emplace<ECS::cmp_ModelRenderer>(e);
		if (!w.Has<ECS::cmp_ModelAura>(e)) w.Emplace<ECS::cmp_ModelAura>(e);
	}
	static void Remove(ECS::World& w, ECS::Entity e) { w.Remove<ECS::cmp_ModelAura>(e); }
	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_ModelAura>(e)) c->ExposeToEditor();
	}
	static bool Save(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_ModelAura>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}
	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_ModelAura>(e);
		if (!c) c = w.Emplace<ECS::cmp_ModelAura>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_ModelAura(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host, cmp_ModelAura,
		HRGen_cmp_ModelAura::kCategory,
		HRGen_cmp_ModelAura::kOrder,
		&HRGen_cmp_ModelAura::Has,
		&HRGen_cmp_ModelAura::Add,
		&HRGen_cmp_ModelAura::Remove,
		&HRGen_cmp_ModelAura::Draw);

	ECS::ECSComponentFactory::Instance().RegisterRawOwned(
		HRGen_cmp_ModelAura::kTypeKey,
		HRGen_cmp_ModelAura::kOrder,
		ownerId,
		&HRGen_cmp_ModelAura::Has,
		&HRGen_cmp_ModelAura::Add,
		&HRGen_cmp_ModelAura::Save,
		&HRGen_cmp_ModelAura::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_ModelAura::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_ModelAura::kTypeKey);
		host.Log(message.c_str());
	}
	(void)scene;
}
