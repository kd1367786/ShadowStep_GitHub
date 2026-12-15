#include "Pch.h"
#include "Scr/Game/Gimmick/cmp_OffsetMover.h"

#include "Scr/Common/Physics/cmp_Collider.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"


// ---- エディタ表示・保存/読込 ----

namespace ECS
{
void cmp_OffsetMover::SaveData(Json& json) const
{
	json["enabled"] = m_enabled;
	json["moveOffset"] = Json::array({ m_moveOffset.x, m_moveOffset.y, m_moveOffset.z });
	json["offsetUsesRotation"] = m_offsetUsesRotation;
	json["moveSeconds"] = m_moveSeconds;
	json["easeMode"] = m_easeMode;
	json["autoReturnSeconds"] = m_autoReturnSeconds;
	json["latchAtEnd"] = m_latchAtEnd;
	json["startAtEnd"] = m_startAtEnd;
	json["preventTunneling"] = m_preventTunneling;
	json["carryRiders"] = m_carryRiders;
	json["maxSubstepDistance"] = m_maxSubstepDistance;
	json["pushPadding"] = m_pushPadding;
	json["showDestinationMarker"] = m_showDestinationMarker;
	json["followGrowth"] = m_followGrowth;
	json["growthEntityName"] = m_growthEntityName;
	json["growthFrom"] = m_growthFrom;
	json["growthTo"] = m_growthTo;
	json["growthWitherReturns"] = m_growthWitherReturns;
	json["growthTrigger"] = m_growthTrigger;
	json["growthTriggerStage"] = m_growthTriggerStage;
	json["motiveVisual"] = m_motiveVisual;
	json["motiveVisualScale"] = m_motiveVisualScale;
}

void cmp_OffsetMover::LoadData(const Json& json)
{
	if (!json.is_object()) return;
	m_enabled = json.value("enabled", m_enabled);
	if (json.contains("moveOffset") && json["moveOffset"].is_array() && json["moveOffset"].size() >= 3)
	{
		m_moveOffset = {
			json["moveOffset"][0].get<float>(),
			json["moveOffset"][1].get<float>(),
			json["moveOffset"][2].get<float>()
		};
	}
	m_offsetUsesRotation = json.value("offsetUsesRotation", m_offsetUsesRotation);
	m_moveSeconds = json.value("moveSeconds", m_moveSeconds);
	m_easeMode = json.value("easeMode", m_easeMode);
	m_autoReturnSeconds = json.value("autoReturnSeconds", m_autoReturnSeconds);
	m_latchAtEnd = json.value("latchAtEnd", m_latchAtEnd);
	m_startAtEnd = json.value("startAtEnd", m_startAtEnd);
	m_preventTunneling = json.value("preventTunneling", m_preventTunneling);
	m_carryRiders = json.value("carryRiders", m_carryRiders);
	m_maxSubstepDistance = json.value("maxSubstepDistance", m_maxSubstepDistance);
	m_pushPadding = json.value("pushPadding", m_pushPadding);
	m_showDestinationMarker = json.value("showDestinationMarker", m_showDestinationMarker);
	m_followGrowth = json.value("followGrowth", m_followGrowth);
	m_growthEntityName = json.value("growthEntityName", m_growthEntityName);
	m_growthFrom = json.value("growthFrom", m_growthFrom);
	m_growthTo = json.value("growthTo", m_growthTo);
	m_growthWitherReturns = json.value("growthWitherReturns", m_growthWitherReturns);
	m_growthTrigger = json.value("growthTrigger", m_growthTrigger);
	m_growthTriggerStage = json.value("growthTriggerStage", m_growthTriggerStage);
	// 演出の指定が無い古いデータは「自動」のまま読む。
	m_motiveVisual = json.value("motiveVisual", m_motiveVisual);
	m_motiveVisualScale = json.value("motiveVisualScale", m_motiveVisualScale);
	SanitizeValues();
	ResetRuntime();
}

void cmp_OffsetMover::ExposeToEditor()
{
	SanitizeValues();

	ImGui::Checkbox("有効###Enabled", &m_enabled);
	ImGui::TextDisabled("合図を受けた時だけ動きます。ノードは Move To End / Move To Start です。");

	ImGui::SeparatorText("動き");
	ImGui::DragFloat3("移動オフセット###Move Offset", &m_moveOffset.x, 0.05f);
	ImGui::TextDisabled("開始位置からのワールドでの移動量。距離 %.2f m", MoveDistance());
	ImGui::TextDisabled("親を回転・拡縮していても、この数字どおりの向きと距離で動きます。");
	ImGui::Checkbox("自分の回転で方向を決める", &m_offsetUsesRotation);
	ImGui::DragFloat("片道の秒数", &m_moveSeconds, 0.01f, 0.01f, 120.0f, "%.2f 秒");
	const char* easeItems[] = { "Linear / 等速", "SmoothStep / 端で減速", "Sine / 常に加減速" };
	ImGui::Combo("速度カーブ", &m_easeMode, easeItems, IM_ARRAYSIZE(easeItems));

	ImGui::SeparatorText("成長に合わせて動く");
	ImGui::Checkbox("木の育ち具合で動かす", &m_followGrowth);
	ImGui::BeginDisabled(!m_followGrowth);
	ImGui::InputText("木のEntity名", &m_growthEntityName);
	const char* triggerItems[] = { "見た目が育ったら動く（段階）", "育ち具合に合わせて少しずつ" };
	ImGui::Combo("動き出すきっかけ", &m_growthTrigger, triggerItems, IM_ARRAYSIZE(triggerItems));
	if (m_growthTrigger == static_cast<int>(GrowthTrigger::VisibleStage))
	{
		ImGui::DragInt("この段階になったら", &m_growthTriggerStage, 0.05f, -1, 7, m_growthTriggerStage < 0 ? "最後の段階" : "段階 %d");
		ImGui::TextDisabled("苗のうちは動かず、木のモデルへ切り替わった瞬間に動き出します。");
	}
	else
	{
		ImGui::DragFloatRange2("使う育ち具合", &m_growthFrom, &m_growthTo, 0.005f, 0.0f, 1.0f, "%.2f", "%.2f");
	}
	ImGui::Checkbox("枯れたら開始位置へ戻す", &m_growthWitherReturns);
	ImGui::TextDisabled("芽 = 開始位置 / 満開 = 移動先。片道の秒数が追いかける速さの上限になります。");
	if (m_followGrowth)
	{
		ImGui::Text("木: %s / 追いかける先 %.2f",
			m_runtimeGrowthEntityResolved ? "見つかった" : "未解決", m_runtimeGrowthTarget01);
	}
	ImGui::EndDisabled();

	ImGui::SeparatorText("戻り方");
	ImGui::DragFloat("自動で戻るまで", &m_autoReturnSeconds, 0.05f, 0.0f, 600.0f, "%.2f 秒");
	ImGui::TextDisabled("0なら Move To Start を受けるまで戻りません。");
	ImGui::Checkbox("一度動いたら戻さない", &m_latchAtEnd);
	ImGui::Checkbox("移動先から始める", &m_startAtEnd);

	ImGui::SeparatorText("すり抜け防止");
	ImGui::Checkbox("すり抜けを防ぐ", &m_preventTunneling);
	ImGui::BeginDisabled(!m_preventTunneling);
	ImGui::Checkbox("乗っている Player を運ぶ", &m_carryRiders);
	ImGui::DragFloat("1回で進める最大距離", &m_maxSubstepDistance, 0.005f, 0.01f, 2.0f, "%.3f m");
	ImGui::DragFloat("押し出しの余白", &m_pushPadding, 0.005f, 0.0f, 1.0f, "%.3f m");
	ImGui::TextDisabled("形はモデルの境界ボックスで見ます。箱型の床・壁・扉向けです。");
	ImGui::EndDisabled();

	ImGui::Checkbox("移動先マーカーを表示", &m_showDestinationMarker);

	MoverMotiveVisual::DrawInspector(m_motiveVisual, m_motiveVisualScale);

	ImGui::SeparatorText("動作確認");
	if (ImGui::Button("移動へ終了###Move To End")) MoveToEnd();
	ImGui::SameLine();
	if (ImGui::Button("移動へ開始###Move To Start")) MoveToStart();
	ImGui::SameLine();
	if (ImGui::Button("切り替え###Toggle")) Toggle();

	const char* stateNames[] = { "開始位置", "移動先へ移動中", "移動先", "開始位置へ移動中" };
	ImGui::Text("状態: %s (%.2f)", stateNames[std::clamp(m_runtimeState, 0, 3)], m_runtimeProgress01);
	if (m_latchAtEnd && m_runtimeLatched) ImGui::TextDisabled("ラッチ済み。もう戻りません。");
	if (m_autoReturnSeconds > 0.0f && IsAtEnd())
	{
		ImGui::Text("自動で戻るまで: %.2f 秒", std::max(0.0f, m_autoReturnSeconds - m_runtimeAutoReturnTimer));
	}
	ImGui::TextWrapped("%s", m_runtimeStatus.c_str());
}
} // namespace ECS

namespace HRGen_cmp_OffsetMover
{
	static constexpr const char* kTypeKey = ECS_COMPONENT_TYPE_KEY(cmp_OffsetMover);
	static constexpr int kOrder = 1096;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Gameplay;

	static bool Has(ECS::World& w, ECS::Entity e) { return w.Has<cmp_OffsetMover>(e); }
	static void Add(ECS::World& w, ECS::Entity e)
	{
		// ローカル位置を書いて動かすので Transform は必須。
		if (!w.Has<ECS::TransformComponent>(e)) w.Emplace<ECS::TransformComponent>(e);
		if (!w.Has<cmp_OffsetMover>(e)) w.Emplace<cmp_OffsetMover>(e);
	}
	static void Remove(ECS::World& w, ECS::Entity e) { w.Remove<cmp_OffsetMover>(e); }
	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<cmp_OffsetMover>(e)) c->ExposeToEditor();
	}
	static bool Save(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<cmp_OffsetMover>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}
	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<cmp_OffsetMover>(e);
		if (!c) c = w.Emplace<cmp_OffsetMover>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_OffsetMover(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host, cmp_OffsetMover,
		HRGen_cmp_OffsetMover::kCategory,
		HRGen_cmp_OffsetMover::kOrder,
		&HRGen_cmp_OffsetMover::Has,
		&HRGen_cmp_OffsetMover::Add,
		&HRGen_cmp_OffsetMover::Remove,
		&HRGen_cmp_OffsetMover::Draw);

	ECS::ECSComponentFactory::Instance().RegisterRawOwned(
		HRGen_cmp_OffsetMover::kTypeKey,
		HRGen_cmp_OffsetMover::kOrder,
		ownerId,
		&HRGen_cmp_OffsetMover::Has,
		&HRGen_cmp_OffsetMover::Add,
		&HRGen_cmp_OffsetMover::Save,
		&HRGen_cmp_OffsetMover::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_OffsetMover::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_OffsetMover::kTypeKey);
		host.Log(message.c_str());
	}
	(void)scene;
}
