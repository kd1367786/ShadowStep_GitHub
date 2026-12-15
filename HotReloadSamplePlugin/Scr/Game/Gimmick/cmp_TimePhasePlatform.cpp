#include "Pch.h"
#include "Scr/Game/Gimmick/cmp_TimePhasePlatform.h"

#include <imgui_stdlib.h>

#include "Scr/Common/Physics/cmp_Collider.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"

void ECS::cmp_TimePhasePlatform::ExposeToEditor()
{
	SanitizeValues();
	ImGui::Checkbox("有効", &m_enabled);
	ImGui::TextWrapped("選んだ時間操作の間だけ現れて乗れる足場です。ふだんは点線の枠だけが見えます。操作をやめると少し点滅してから消えます。");

	const char* kPhases[] = { "早送りの間だけ（オレンジ）", "巻き戻しの間だけ（青）" };
	const int previousPhase = m_phase;
	if (ImGui::Combo("現れる時", &m_phase, kPhases, IM_ARRAYSIZE(kPhases)) && m_phase != previousPhase)
	{
		// 標準のモデルのままなら、選んだ時間操作の色のモデルへ替える（自分で替えたモデルは触らない）。
		if (m_solidModelPath == DefaultSolidModel(previousPhase)) m_solidModelPath = DefaultSolidModel(m_phase);
		if (m_frameModelPath == DefaultFrameModel(previousPhase)) m_frameModelPath = DefaultFrameModel(m_phase);
		m_editorApplyModelRequest = true;
	}
	ImGui::DragFloat("ふくらむ秒数", &m_appearSeconds, 0.01f, 0.0f, 3.0f, "%.2f sec");
	ImGui::DragFloat("やめた後に残る秒数", &m_graceSeconds, 0.01f, 0.0f, 5.0f, "%.2f sec");
	ImGui::SetItemTooltip("時間操作をやめた後、点滅しながら乗れる時間。乗っている Player が逃げる猶予です。");

	ImGui::SeparatorText("見る人へ向ける");
	ImGui::Checkbox("矢印を見る人へ向ける", &m_faceViewer);
	ImGui::SetItemTooltip("中央の矢印と円だけを回して、どこから見ても 早送り=右向き / 巻き戻し=左向き の矢印にします。\n"
		"床の本体（見た目・当たり判定）は置いた向きのまま回しません。\n"
		"矢印を分けられるのは標準の実体モデルだけです。ほかのモデルでは何も回しません。");
	if (m_faceViewer)
	{
		const char* kReferences[] = { "カメラ（画面の向き）", "プレイヤーの位置" };
		ImGui::Combo("向きの基準", &m_viewerReference, kReferences, IM_ARRAYSIZE(kReferences));
		ImGui::Checkbox("乗れる間は向きを止める", &m_holdFacingWhileSolid);
		ImGui::SetItemTooltip("ONなら、現れた瞬間に見る人へ向きを合わせ、乗れる間はそのまま止めます。\n"
			"OFF（既定）なら、乗れる間もカメラ（またはプレイヤー）を追い続けます。");
		ImGui::Checkbox("90度ずつ回す", &m_snapQuarterTurns);
		ImGui::SetItemTooltip("OFF（既定）なら滑らかに回り、矢印が常に真横を向きます。\nONなら90度ずつ回り、矢印が常に四角い床の辺と平行になります。");
		ImGui::DragFloat("回る速さ", &m_turnSharpness, 0.1f, 0.5f, 60.0f, "%.1f");
		ImGui::TextDisabled("Play中に反映されます。現在の回転: %.0f 度", DirectX::XMConvertToDegrees(m_runtimeFacingYaw));
	}

	ImGui::SeparatorText("モデル");
	if (ImGui::InputText("乗れる間", &m_solidModelPath)) m_editorApplyModelRequest = true;
	ImGui::InputText("乗れない間（枠）", &m_frameModelPath);
	if (ImGui::Button("標準のモデルに戻す"))
	{
		m_solidModelPath = DefaultSolidModel(m_phase);
		m_frameModelPath = DefaultFrameModel(m_phase);
		m_editorApplyModelRequest = true;
	}
	ImGui::TextDisabled("当たり判定はこの Entity の Collider（Box）。標準モデルは Half Extents 1.2 / 0.18 / 1.2。");

	ImGui::SeparatorText("状態");
	ImGui::Text("%s", m_runtimeSolid ? "乗れる" : "乗れない");
	ImGui::TextWrapped("状態: %s", m_runtimeStatus.c_str());
}

void ECS::cmp_TimePhasePlatform::SaveData(Json& json) const
{
	json["enabled"] = m_enabled;
	json["phase"] = m_phase;
	json["appearSeconds"] = m_appearSeconds;
	json["graceSeconds"] = m_graceSeconds;
	json["solidModelPath"] = m_solidModelPath;
	json["frameModelPath"] = m_frameModelPath;
	json["faceViewer"] = m_faceViewer;
	json["viewerReference"] = m_viewerReference;
	json["holdFacingWhileSolid"] = m_holdFacingWhileSolid;
	json["snapQuarterTurns"] = m_snapQuarterTurns;
	json["turnSharpness"] = m_turnSharpness;
}

void ECS::cmp_TimePhasePlatform::LoadData(const Json& json)
{
	m_enabled = json.value("enabled", m_enabled);
	m_phase = json.value("phase", m_phase);
	m_appearSeconds = json.value("appearSeconds", m_appearSeconds);
	m_graceSeconds = json.value("graceSeconds", m_graceSeconds);
	// 項目の無い既存ステージも、見る人へ向ける（既定値のまま）。
	m_faceViewer = json.value("faceViewer", m_faceViewer);
	m_viewerReference = json.value("viewerReference", m_viewerReference);
	m_holdFacingWhileSolid = json.value("holdFacingWhileSolid", m_holdFacingWhileSolid);
	m_snapQuarterTurns = json.value("snapQuarterTurns", m_snapQuarterTurns);
	m_turnSharpness = json.value("turnSharpness", m_turnSharpness);
	SanitizeValues();
	m_solidModelPath = json.value("solidModelPath", std::string(DefaultSolidModel(m_phase)));
	m_frameModelPath = json.value("frameModelPath", std::string(DefaultFrameModel(m_phase)));
	ResetRuntimeState();
}

namespace HRGen_cmp_TimePhasePlatform
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_TimePhasePlatform);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 1097;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Gameplay;

	static bool Has(ECS::World& w, ECS::Entity e) { return w.Has<cmp_TimePhasePlatform>(e); }

	// 追加しただけで「早送りの間だけ乗れる足場」として成立する状態で作る。
	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e)) w.Emplace<ECS::TransformComponent>(e);
		auto* platform = w.Has<cmp_TimePhasePlatform>(e) ? w.Get<cmp_TimePhasePlatform>(e) : w.Emplace<cmp_TimePhasePlatform>(e);

		// 乗れる床の Collider。Static で置き、出し入れは enabled で行う。
		if (!w.Has<ECS::cmp_Collider>(e))
		{
			if (auto* collider = w.Emplace<ECS::cmp_Collider>(e))
			{
				collider->isTrigger = false;
				collider->bodyMode = ECS::ColliderBodyMode::Static;
				collider->group = Physics::CollisionGroup::Static;
				collider->typeMask =
					static_cast<uint32_t>(Physics::CollisionType::Default) |
					static_cast<uint32_t>(Physics::CollisionType::Ground);
				collider->shape = Physics::ShapeDesc::MakeBox(1.2f, 0.18f, 1.2f);
				collider->uiShapeDraft = collider->shape;
				++collider->version;
			}
		}

		// 見た目。モデルが無ければ標準の足場を付ける。
		auto* renderer = w.Has<ECS::cmp_ModelRenderer>(e) ? w.Get<ECS::cmp_ModelRenderer>(e) : w.Emplace<ECS::cmp_ModelRenderer>(e);
		if (renderer && platform && !renderer->HasModel()) renderer->LoadModelFromPath(platform->m_solidModelPath);
	}

	static void Remove(ECS::World& w, ECS::Entity e) { w.Remove<cmp_TimePhasePlatform>(e); }

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<cmp_TimePhasePlatform>(e)) c->ExposeToEditor();
	}

	static bool Save(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<cmp_TimePhasePlatform>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<cmp_TimePhasePlatform>(e);
		if (!c) c = w.Emplace<cmp_TimePhasePlatform>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_TimePhasePlatform(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_TimePhasePlatform,
		HRGen_cmp_TimePhasePlatform::kCategory,
		HRGen_cmp_TimePhasePlatform::kOrder,
		&HRGen_cmp_TimePhasePlatform::Has,
		&HRGen_cmp_TimePhasePlatform::Add,
		&HRGen_cmp_TimePhasePlatform::Remove,
		&HRGen_cmp_TimePhasePlatform::Draw);

	ECS::ECSComponentFactory::Instance().RegisterRawOwned(
		HRGen_cmp_TimePhasePlatform::kTypeKey,
		HRGen_cmp_TimePhasePlatform::kOrder,
		ownerId,
		&HRGen_cmp_TimePhasePlatform::Has,
		&HRGen_cmp_TimePhasePlatform::Add,
		&HRGen_cmp_TimePhasePlatform::Save,
		&HRGen_cmp_TimePhasePlatform::Load,
		&HRGen_cmp_TimePhasePlatform::Remove);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_TimePhasePlatform::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_TimePhasePlatform::kTypeKey);
		host.Log(message.c_str());
	}
	(void)scene;
}
