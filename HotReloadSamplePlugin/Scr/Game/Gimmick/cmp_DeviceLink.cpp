#include "Pch.h"
#include "Scr/Game/Gimmick/cmp_DeviceLink.h"

#include <imgui_stdlib.h>

#include "Scr/Common/Render/cmp_ModelAura.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"

namespace
{
	constexpr const char* kPickerPopupId = "DeviceLinkPickTargets";

	// シーンの名前付き Entity をチェックボックスで並べ、何個でもまとめてつなげるようにする。
	// チェックボックスは押してもポップアップを閉じないので、閉じるまで続けて選べる。
	void DrawTargetPickerPopup(std::vector<std::string>& targetNames)
	{
		if (!ImGui::BeginPopup(kPickerPopupId)) return;

		static std::string s_filter;
		ImGui::TextDisabled("チェックしたEntityをすべてつなぎます。閉じるまで何個でも選べます。");
		ImGui::SetNextItemWidth(260.0f);
		ImGui::InputTextWithHint("##Filter", "名前で絞り込み", &s_filter);

		std::vector<std::string> sceneNames;
		if (BaseScene* scene = SceneManager::Instance().GetCurrentScene())
		{
			for (auto& obj : scene->GetECSGameObjects())
			{
				if (obj.IsValid() && !obj.GetName().empty()) sceneNames.push_back(obj.GetName());
			}
		}

		const bool full = targetNames.size() >= static_cast<size_t>(cmp_DeviceLink::kMaxTargets);
		std::vector<std::string> seen;
		ImGui::BeginChild("##Candidates", ImVec2(340.0f, 280.0f), true);
		for (size_t i = 0; i < sceneNames.size(); ++i)
		{
			const std::string& name = sceneNames[i];
			// 同名は最初の1つしかつながらないので、2つ目以降は選べなくして理由を出す。
			const bool duplicate = std::find(seen.begin(), seen.end(), name) != seen.end();
			seen.push_back(name);
			if (!s_filter.empty() && name.find(s_filter) == std::string::npos) continue;

			const auto it = std::find(targetNames.begin(), targetNames.end(), name);
			bool checked = !duplicate && it != targetNames.end();

			ImGui::PushID(static_cast<int>(i));
			ImGui::BeginDisabled(duplicate || (!checked && full));
			// 名前に "##" が入っていても表示が崩れないよう、ラベルは別に描く。
			if (ImGui::Checkbox("##Check", &checked))
			{
				if (checked) targetNames.push_back(name);
				else if (it != targetNames.end()) targetNames.erase(it);
			}
			ImGui::SameLine();
			ImGui::TextUnformatted(name.c_str());
			ImGui::EndDisabled();
			if (duplicate)
			{
				ImGui::SameLine();
				ImGui::TextDisabled("(同名。最初の1つだけつながります)");
			}
			ImGui::PopID();
		}
		ImGui::EndChild();

		if (ImGui::Button("すべて外す")) targetNames.clear();
		ImGui::SameLine();
		if (ImGui::Button("閉じる")) ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
	}
}

namespace ECS
{
void cmp_DeviceLink::ExposeToEditor()
{
	Sanitize();

	ImGui::Checkbox("有効###Enabled", &m_enabled);
	ImGui::TextDisabled("同じEntityの cmp_SolarCell がONの間、つなぎ先を動かして線とオーラを光らせます。");

	ImGui::SeparatorText("つなぎ先");
	ImGui::TextDisabled("1つの装置から何個でもつなげます（最大%d）。つなぎ先ごとに線が1本出ます。", kMaxTargets);
	if (ImGui::Button("シーンから選ぶ（複数可）")) ImGui::OpenPopup(kPickerPopupId);
	ImGui::SameLine();
	ImGui::Text("%d 件", static_cast<int>(m_targetNames.size()));
	DrawTargetPickerPopup(m_targetNames);

	int removeIndex = -1;
	for (int i = 0; i < static_cast<int>(m_targetNames.size()); ++i)
	{
		std::string& name = m_targetNames[static_cast<size_t>(i)];
		ImGui::PushID(i);
		ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.75f);
		ImGui::InputText("##TargetName", &name);
		ImGui::SameLine();
		if (ImGui::SmallButton("削除")) removeIndex = i;
		if (!name.empty() &&
			std::find(m_runtimeMissingNames.begin(), m_runtimeMissingNames.end(), name) != m_runtimeMissingNames.end())
		{
			ImGui::TextColored(ImVec4(1.0f, 0.42f, 0.35f, 1.0f), "「%s」はシーンに見つかりません。この先は動きません。", name.c_str());
		}
		ImGui::PopID();
	}
	if (removeIndex >= 0) m_targetNames.erase(m_targetNames.begin() + removeIndex);

	ImGui::BeginDisabled(m_targetNames.size() >= static_cast<size_t>(kMaxTargets));
	if (ImGui::Button("名前を手で追加")) m_targetNames.emplace_back();
	ImGui::EndDisabled();
	ImGui::Checkbox("子Entityもつなぐ", &m_includeChildren);
	ImGui::TextDisabled("名前で指したEntityに子があれば子もつなぎます。同名が複数あると最初の1つを使います。");
	ImGui::Text("つながっている数: %d", static_cast<int>(m_runtimeTargets.size()));
	if (!m_targetNames.empty() && m_runtimeTargets.empty())
	{
		ImGui::TextColored(ImVec4(1.0f, 0.62f, 0.30f, 1.0f), "名前に合うEntityが見つかりません。");
	}

	ImGui::SeparatorText("動かし方");
	ImGui::Checkbox("つなぎ先の Offset Mover を動かす", &m_driveOffsetMover);
	ImGui::TextDisabled("ONで Move To End、OFFで Move To Start。「一度動いたら戻さない」は Offset Mover 側で決めます。");
	ImGui::Checkbox("開始時にもう日向なら最初から動かす", &m_applyStateOnStart);

	ImGui::SeparatorText("線");
	ImGui::Checkbox("線を出す", &m_showBeam);
	ImGui::SameLine();
	ImGui::Checkbox("Edit中も出す", &m_showBeamInEditor);
	ImGui::InputText("断面の画像", &m_texturePath);
	if (m_runtimeTextureFailed)
	{
		ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f), "画像を読めませんでした。線は出ません。");
	}
	ImGui::ColorEdit4("OFFの色", &m_offColor.x);
	ImGui::ColorEdit4("ONの色", &m_onColor.x);
	ImGui::DragFloat("ONの明るさ", &m_onBrightness, 0.02f, 0.0f, 16.0f, "x%.2f");
	ImGui::DragFloat("芯の太さ", &m_coreWidth, 0.005f, 0.0f, 4.0f, "%.3f m");
	ImGui::DragFloat("光の太さ", &m_glowWidth, 0.01f, 0.0f, 8.0f, "%.2f m");
	ImGui::DragFloat("根元の高さ", &m_startHeight, 0.05f, -20.0f, 20.0f, "%.2f m");
	ImGui::DragFloat("先端の高さ", &m_endHeightOffset, 0.05f, -20.0f, 20.0f, "%.2f m");
	ImGui::DragFloat("アーチの高さ", &m_arcHeight, 0.05f, -20.0f, 50.0f, "%.2f m");
	ImGui::SliderInt("分割数", &m_segments, kMinSegments, kMaxSegments);
	ImGui::DragFloat("粒の間隔", &m_pulseSpacing, 0.05f, 0.1f, 50.0f, "%.2f m");
	ImGui::DragFloat("粒の流れる速さ", &m_flowSpeed, 0.02f, 0.0f, 20.0f, "%.2f 個/秒");
	ImGui::DragFloat("OFF中の速さ", &m_offFlowScale, 0.01f, 0.0f, 4.0f, "x%.2f");
	ImGui::DragFloat("動いている間の速さ", &m_movingFlowScale, 0.02f, 0.0f, 8.0f, "x%.2f");
	ImGui::DragFloat("切り替わる秒数", &m_switchSeconds, 0.01f, 0.0f, 5.0f, "%.2f 秒");

	ImGui::SeparatorText("オーラ");
	ImGui::Checkbox("つなぎ先のオーラを変える", &m_driveTargetAura);
	ImGui::TextDisabled("つなぎ先の cmp_ModelAura に明るさの倍率と色寄せを実行時だけ掛けます。設定値は書き換えません。");
	ImGui::DragFloat("OFFの明るさ##Aura", &m_auraOffScale, 0.01f, 0.0f, 8.0f, "x%.2f");
	ImGui::DragFloat("ONの明るさ##Aura", &m_auraOnScale, 0.01f, 0.0f, 8.0f, "x%.2f");
	ImGui::DragFloat("動いている間の上乗せ", &m_auraMovingBoost, 0.01f, 0.0f, 8.0f, "+%.2f");
	ImGui::Checkbox("ONでは線の色へ寄せる", &m_auraTintToOnColor);

	ImGui::Separator();
	ImGui::Text("状態: %s (%.2f)", m_runtimeVisualOn ? "ON" : "OFF", m_runtimeOnBlend);
	ImGui::TextWrapped("%s", m_runtimeStatus.c_str());

	Sanitize();
}

// Component / Entity を消す直前に呼ばれる。
//
// 線の頂点バッファをここで手放さずに Storage の swap-delete まで持ち越すと、
// まだ GPU が読んでいる最中にその場で解放され、Fence 待ちのまま固まる（cmp_ChainLock と同じ）。
void cmp_DeviceLink::OnBeforeDestroy(ECS::World& world, ECS::Entity /*entity*/)
{
	try
	{
		auto& device = Dx12Device::Instance();
		if (device.GetDevice())
		{
			const uint32_t frames = Dx12Device::GetFrameCount();
			for (auto& beam : m_runtimeBeams)
			{
				if (beam) device.DeferSharedRelease(std::shared_ptr<void>(beam), frames);
			}
			if (m_runtimeTexture) device.DeferSharedRelease(std::shared_ptr<void>(m_runtimeTexture), frames);
		}
	}
	catch (...)
	{
		// DX12 が畳まれた後（終了処理中）はそのまま解放してよい。
	}
	m_runtimeBeams.clear();
	m_runtimeTexture.reset();

	// つなぎ先のオーラへ掛けていた倍率と色寄せを戻す。
	// 戻さないと、装置を消した後も壁だけが暗いまま・金色のままになる。
	for (const auto& target : m_runtimeTargets)
	{
		if (!world.IsAlive(target.entity)) continue;
		if (auto* aura = world.Get<ECS::cmp_ModelAura>(target.entity)) aura->ClearRuntimeDrive();
	}
	m_runtimeTargets.clear();
}


// ---- エディタ表示・保存/読込 ----

void cmp_DeviceLink::SaveData(Json& json) const
{
	json["enabled"] = m_enabled;
	json["targetNames"] = m_targetNames;
	json["includeChildren"] = m_includeChildren;
	json["driveOffsetMover"] = m_driveOffsetMover;
	json["applyStateOnStart"] = m_applyStateOnStart;
	json["showBeam"] = m_showBeam;
	json["showBeamInEditor"] = m_showBeamInEditor;
	json["texturePath"] = m_texturePath;
	json["offColor"] = Json::array({ m_offColor.x, m_offColor.y, m_offColor.z, m_offColor.w });
	json["onColor"] = Json::array({ m_onColor.x, m_onColor.y, m_onColor.z, m_onColor.w });
	json["onBrightness"] = m_onBrightness;
	json["coreWidth"] = m_coreWidth;
	json["glowWidth"] = m_glowWidth;
	json["startHeight"] = m_startHeight;
	json["endHeightOffset"] = m_endHeightOffset;
	json["arcHeight"] = m_arcHeight;
	json["segments"] = m_segments;
	json["pulseSpacing"] = m_pulseSpacing;
	json["flowSpeed"] = m_flowSpeed;
	json["offFlowScale"] = m_offFlowScale;
	json["movingFlowScale"] = m_movingFlowScale;
	json["switchSeconds"] = m_switchSeconds;
	json["driveTargetAura"] = m_driveTargetAura;
	json["auraOffScale"] = m_auraOffScale;
	json["auraOnScale"] = m_auraOnScale;
	json["auraMovingBoost"] = m_auraMovingBoost;
	json["auraTintToOnColor"] = m_auraTintToOnColor;
}

void cmp_DeviceLink::LoadData(const Json& json)
{
	if (!json.is_object()) return;

	m_enabled = json.value("enabled", m_enabled);
	if (const auto it = json.find("targetNames"); it != json.end() && it->is_array())
	{
		m_targetNames.clear();
		for (const auto& name : *it)
		{
			if (name.is_string()) m_targetNames.push_back(name.get<std::string>());
		}
	}
	m_includeChildren = json.value("includeChildren", m_includeChildren);
	m_driveOffsetMover = json.value("driveOffsetMover", m_driveOffsetMover);
	m_applyStateOnStart = json.value("applyStateOnStart", m_applyStateOnStart);
	m_showBeam = json.value("showBeam", m_showBeam);
	m_showBeamInEditor = json.value("showBeamInEditor", m_showBeamInEditor);
	m_texturePath = json.value("texturePath", m_texturePath);
	LoadColor(json, "offColor", m_offColor);
	LoadColor(json, "onColor", m_onColor);
	m_onBrightness = json.value("onBrightness", m_onBrightness);
	m_coreWidth = json.value("coreWidth", m_coreWidth);
	m_glowWidth = json.value("glowWidth", m_glowWidth);
	m_startHeight = json.value("startHeight", m_startHeight);
	m_endHeightOffset = json.value("endHeightOffset", m_endHeightOffset);
	m_arcHeight = json.value("arcHeight", m_arcHeight);
	m_segments = json.value("segments", m_segments);
	m_pulseSpacing = json.value("pulseSpacing", m_pulseSpacing);
	m_flowSpeed = json.value("flowSpeed", m_flowSpeed);
	m_offFlowScale = json.value("offFlowScale", m_offFlowScale);
	m_movingFlowScale = json.value("movingFlowScale", m_movingFlowScale);
	m_switchSeconds = json.value("switchSeconds", m_switchSeconds);
	m_driveTargetAura = json.value("driveTargetAura", m_driveTargetAura);
	m_auraOffScale = json.value("auraOffScale", m_auraOffScale);
	m_auraOnScale = json.value("auraOnScale", m_auraOnScale);
	m_auraMovingBoost = json.value("auraMovingBoost", m_auraMovingBoost);
	m_auraTintToOnColor = json.value("auraTintToOnColor", m_auraTintToOnColor);

	Sanitize();
	ResetRuntime();
}
} // namespace ECS

namespace HRGen_cmp_DeviceLink
{
	static constexpr const char* kTypeKey = ECS_COMPONENT_TYPE_KEY(cmp_DeviceLink);
	static constexpr int kOrder = 1099;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Gameplay;

	static bool Has(ECS::World& w, ECS::Entity e) { return w.Has<cmp_DeviceLink>(e); }
	static void Add(ECS::World& w, ECS::Entity e)
	{
		// 線の根元は装置の位置から取るので Transform は必須。
		if (!w.Has<ECS::TransformComponent>(e)) w.Emplace<ECS::TransformComponent>(e);
		if (!w.Has<cmp_DeviceLink>(e)) w.Emplace<cmp_DeviceLink>(e);
	}
	static void Remove(ECS::World& w, ECS::Entity e) { w.Remove<cmp_DeviceLink>(e); }
	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<cmp_DeviceLink>(e)) c->ExposeToEditor();
	}
	static bool Save(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<cmp_DeviceLink>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}
	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<cmp_DeviceLink>(e);
		if (!c) c = w.Emplace<cmp_DeviceLink>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_DeviceLink(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host, cmp_DeviceLink,
		HRGen_cmp_DeviceLink::kCategory,
		HRGen_cmp_DeviceLink::kOrder,
		&HRGen_cmp_DeviceLink::Has,
		&HRGen_cmp_DeviceLink::Add,
		&HRGen_cmp_DeviceLink::Remove,
		&HRGen_cmp_DeviceLink::Draw);

	ECS::ECSComponentFactory::Instance().RegisterRawOwned(
		HRGen_cmp_DeviceLink::kTypeKey,
		HRGen_cmp_DeviceLink::kOrder,
		ownerId,
		&HRGen_cmp_DeviceLink::Has,
		&HRGen_cmp_DeviceLink::Add,
		&HRGen_cmp_DeviceLink::Save,
		&HRGen_cmp_DeviceLink::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_DeviceLink::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_DeviceLink::kTypeKey);
		host.Log(message.c_str());
	}
	(void)scene;
}
