#include "Pch.h"
#include "Scr/Game/Gimmick/cmp_MovingWall.h"

#include "Scr/Common/Physics/cmp_Collider.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"

namespace
{
	void LoadVec3(const Json& json, const char* key, DirectX::XMFLOAT3& out)
	{
		if (!json.contains(key) || !json[key].is_array() || json[key].size() < 3) return;
		if (json[key][0].is_number()) out.x = json[key][0].get<float>();
		if (json[key][1].is_number()) out.y = json[key][1].get<float>();
		if (json[key][2].is_number()) out.z = json[key][2].get<float>();
	}
}

void ECS::cmp_MovingWall::ExposeToEditor()
{
	SanitizeValues();

	ImGui::Checkbox("有効", &m_enabled);

	ImGui::SeparatorText("移動");
	ImGui::DragFloat3("移動オフセット###Move Offset", &m_moveOffset.x, 0.05f, -500.0f, 500.0f, "%.2f m");
	ImGui::SetItemTooltip("Play開始位置からのワールドでの移動量です。親を回転・拡縮していても、この向きと距離で動きます。0にすると動きません。");
	ImGui::Checkbox("自分の回転で方向を決める", &m_offsetUsesRotation);
	ImGui::SetItemTooltip("ONならMove Offsetを自分のワールドでの向きで回してから使います。斜めに置いた壁を正面方向へ動かす時に使います。");
	ImGui::Checkbox("拍子で動く（等間隔）", &m_useBeat);
	ImGui::SetItemTooltip("ONなら片道ごとに同じ長さの拍で、右・左・右・左と等間隔に動きます。速度と待ち時間は使いません。");
	if (m_useBeat)
	{
		ImGui::DragFloat("1拍（片道）の長さ", &m_beatSeconds, 0.05f, 0.1f, 60.0f, "%.2f sec");
		ImGui::SliderFloat("拍の中で動く割合", &m_beatMoveRatio, 0.05f, 1.0f, "%.2f");
		ImGui::SetItemTooltip("拍の頭からこの割合の間で端まで動き、残りは端で待ちます。");
	}
	else
	{
		ImGui::DragFloat("速度", &m_moveSpeed, 0.05f, 0.01f, 100.0f, "%.2f m/s");
	}

	const char* kLoopItems[] = { "往復 / PingPong", "繰り返し / Loop（端で瞬間移動）", "1回だけ / Once" };
	ImGui::Combo("往復の仕方", &m_loopMode, kLoopItems, IM_ARRAYSIZE(kLoopItems));
	if (static_cast<LoopMode>(m_loopMode) == LoopMode::Loop)
	{
		ImGui::TextDisabled("Loopは端から開始位置へ瞬間移動します。壁として使うとPlayerをすり抜けることがあります。");
	}

	const char* kEaseItems[] = { "Linear / 等速", "SmoothStep / 端で減速", "Sine / 常に加減速" };
	ImGui::Combo("速度カーブ", &m_easeMode, kEaseItems, IM_ARRAYSIZE(kEaseItems));

	if (!m_useBeat)
	{
		ImGui::DragFloat("開始位置で待つ", &m_waitAtStartSeconds, 0.05f, 0.0f, 60.0f, "%.2f sec");
		ImGui::DragFloat("終点で待つ", &m_waitAtEndSeconds, 0.05f, 0.0f, 60.0f, "%.2f sec");
	}
	ImGui::DragFloat("開始を遅らせる", &m_startDelaySeconds, 0.05f, 0.0f, 60.0f, "%.2f sec");
	ImGui::SliderFloat("開始位相", &m_startPhase01, 0.0f, 1.0f, "%.2f");
	ImGui::SetItemTooltip("同じ設定の壁を並べる時、ここだけ変えると互い違いに動きます。0.5でだいたい逆位相です。");

	ImGui::SeparatorText("乗っている Player");
	ImGui::Checkbox("乗っている Player を運ぶ", &m_carryRiders);
	ImGui::SetItemTooltip("上に立っている Player を一緒に動かします。横からぶつかった Player は押し出します。");
	ImGui::DragFloat("1回で進める最大距離", &m_maxSubstepDistance, 0.005f, 0.01f, 2.0f, "%.3f m");
	ImGui::DragFloat("押し出しの余白", &m_pushPadding, 0.005f, 0.0f, 1.0f, "%.3f m");

	ImGui::SeparatorText("移動先の編集");
	ImGui::Checkbox("移動先をGizmoで動かす (Alt+M)", &m_editDestinationInViewport);
	ImGui::SetItemTooltip("ONの間はGame Viewに移動先のGizmoが出ます。本体のTransform Gizmoは一時的に隠れます。Alt+Mで切り替えできます。");
	ImGui::Checkbox("移動先マーカーを表示", &m_showDestinationMarker);
	ImGui::SetItemTooltip("選択中の壁の移動先に、破線・座標ラベル・到達時の大きさを出します。");
	ImGui::Checkbox("移動経路を線で表示", &m_showPathInEditor);
	ImGui::SetItemTooltip("選択していない壁にも3Dの経路線を出します。ステージ全体の動きを俯瞰する用です。");

	if (ImGui::Button("開始位置と移動先を入れ替える"))
	{
		// 実際の入れ替えはWorld座標を解決できる sys_MovingWall 側で行う。
		m_editorRequestSwapStartAndDestination = true;
	}
	ImGui::SetItemTooltip("本体を移動先へ動かし、移動オフセットを反転します。逆向きに置いてしまった時に使います。");
	ImGui::SameLine();
	if (ImGui::Button("移動オフセットを反転"))
	{
		m_moveOffset = { -m_moveOffset.x, -m_moveOffset.y, -m_moveOffset.z };
	}
	ImGui::SetItemTooltip("本体はそのままで、移動先だけ反対側へ移します。");

	ImGui::Text("移動先までの距離: %.2f m", MoveDistance());
	if (m_runtimeDestinationGizmoActive)
	{
		ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.05f, 1.0f), "移動先Gizmoを操作中（本体のGizmoは抑制中）");
	}
	else if (m_editDestinationInViewport && MoveDistance() <= 1.0e-4f)
	{
		ImGui::TextDisabled("Move Offsetが0なので移動先Gizmoは出ません。まず値を入れてください。");
	}

	MoverMotiveVisual::DrawInspector(m_motiveVisual, m_motiveVisualScale);

	ImGui::SeparatorText("状態");
	const float travel = EffectiveTravelSeconds();
	ImGui::Text("片道 %.2f m / %.2f 秒 / 1周 %.2f 秒", MoveDistance(), travel, CycleSeconds());
	ImGui::Text("進行度 %.3f / %s%s",
		m_runtimeProgress01,
		m_runtimeWaiting ? "待機中" : "移動中",
		m_runtimeFinished ? " / 終了" : "");
	ImGui::ProgressBar(std::clamp(m_runtimeProgress01, 0.0f, 1.0f), ImVec2(0.0f, 0.0f));
	ImGui::TextWrapped("状態: %s", m_runtimeStatus.c_str());

	ImGui::TextDisabled("cmp_Collider の Body Mode は Kinematic にしてください。Static だと動いても当たりが付いてきません。");
	ImGui::TextDisabled("種類 Mask: Default(1)+Bump(4) = Playerも敵も通れない壁 / Ground(2) を足すと乗れる床。");
}

void ECS::cmp_MovingWall::SaveData(Json& json) const
{
	json["enabled"] = m_enabled;
	json["moveOffset"] = Json::array({ m_moveOffset.x, m_moveOffset.y, m_moveOffset.z });
	json["offsetUsesRotation"] = m_offsetUsesRotation;
	json["moveSpeed"] = m_moveSpeed;
	json["loopMode"] = m_loopMode;
	json["easeMode"] = m_easeMode;
	json["waitAtStartSeconds"] = m_waitAtStartSeconds;
	json["waitAtEndSeconds"] = m_waitAtEndSeconds;
	json["startDelaySeconds"] = m_startDelaySeconds;
	json["startPhase01"] = m_startPhase01;
	json["useBeat"] = m_useBeat;
	json["beatSeconds"] = m_beatSeconds;
	json["beatMoveRatio"] = m_beatMoveRatio;
	json["carryRiders"] = m_carryRiders;
	json["maxSubstepDistance"] = m_maxSubstepDistance;
	json["pushPadding"] = m_pushPadding;
	json["showPathInEditor"] = m_showPathInEditor;
	json["showDestinationMarker"] = m_showDestinationMarker;
	json["editDestinationInViewport"] = m_editDestinationInViewport;
	json["motiveVisual"] = m_motiveVisual;
	json["motiveVisualScale"] = m_motiveVisualScale;
}

void ECS::cmp_MovingWall::LoadData(const Json& json)
{
	m_enabled = json.value("enabled", m_enabled);
	LoadVec3(json, "moveOffset", m_moveOffset);
	m_offsetUsesRotation = json.value("offsetUsesRotation", m_offsetUsesRotation);
	m_moveSpeed = json.value("moveSpeed", m_moveSpeed);
	m_loopMode = json.value("loopMode", m_loopMode);
	m_easeMode = json.value("easeMode", m_easeMode);
	m_waitAtStartSeconds = json.value("waitAtStartSeconds", m_waitAtStartSeconds);
	m_waitAtEndSeconds = json.value("waitAtEndSeconds", m_waitAtEndSeconds);
	m_startDelaySeconds = json.value("startDelaySeconds", m_startDelaySeconds);
	m_startPhase01 = json.value("startPhase01", m_startPhase01);
	m_useBeat = json.value("useBeat", m_useBeat);
	m_beatSeconds = json.value("beatSeconds", m_beatSeconds);
	m_beatMoveRatio = json.value("beatMoveRatio", m_beatMoveRatio);
	m_carryRiders = json.value("carryRiders", m_carryRiders);
	m_maxSubstepDistance = json.value("maxSubstepDistance", m_maxSubstepDistance);
	m_pushPadding = json.value("pushPadding", m_pushPadding);
	m_showPathInEditor = json.value("showPathInEditor", m_showPathInEditor);
	m_showDestinationMarker = json.value("showDestinationMarker", m_showDestinationMarker);
	m_editDestinationInViewport = json.value("editDestinationInViewport", m_editDestinationInViewport);
	// 演出の指定が無い古いデータは「自動」のまま読む。
	m_motiveVisual = json.value("motiveVisual", m_motiveVisual);
	m_motiveVisualScale = json.value("motiveVisualScale", m_motiveVisualScale);

	SanitizeValues();
	ResetRuntimeState();
}

namespace HRGen_cmp_MovingWall
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_MovingWall);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 1095;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Gameplay;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<cmp_MovingWall>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e))
		{
			w.Emplace<ECS::TransformComponent>(e);
		}

		// 追加しただけで「押し返す動く壁」として成立する状態で作る。
		// Kinematic は重力で落ちず、Dynamic と Player の押し出しを受け止める。
		if (!w.Has<ECS::cmp_Collider>(e))
		{
			if (auto* collider = w.Emplace<ECS::cmp_Collider>(e))
			{
				collider->isTrigger = false;
				collider->bodyMode = ECS::ColliderBodyMode::Kinematic;
				collider->group = Physics::CollisionGroup::Static;
				// Bump は cmp_Player の Block Type Mask、Default は敵の巡回/経路探索が
				// 障害物として見るビット。両方立てて「Playerも敵も通れない壁」にする。
				collider->typeMask =
					static_cast<uint32_t>(Physics::CollisionType::Default) |
					static_cast<uint32_t>(Physics::CollisionType::Bump);
				collider->shape = Physics::ShapeDesc::MakeBox(1.5f, 1.0f, 0.35f);
				collider->uiShapeDraft = collider->shape;
				++collider->version;
			}
		}

		if (!w.Has<cmp_MovingWall>(e))
		{
			w.Emplace<cmp_MovingWall>(e);
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<cmp_MovingWall>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<cmp_MovingWall>(e))
		{
			c->ExposeToEditor();
		}
	}

	static bool Save(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<cmp_MovingWall>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<cmp_MovingWall>(e);
		if (!c) c = w.Emplace<cmp_MovingWall>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_MovingWall(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_MovingWall,
		HRGen_cmp_MovingWall::kCategory,
		HRGen_cmp_MovingWall::kOrder,
		&HRGen_cmp_MovingWall::Has,
		&HRGen_cmp_MovingWall::Add,
		&HRGen_cmp_MovingWall::Remove,
		&HRGen_cmp_MovingWall::Draw);

	ECS::ECSComponentFactory::Instance().RegisterRawOwned(
		HRGen_cmp_MovingWall::kTypeKey,
		HRGen_cmp_MovingWall::kOrder,
		ownerId,
		&HRGen_cmp_MovingWall::Has,
		&HRGen_cmp_MovingWall::Add,
		&HRGen_cmp_MovingWall::Save,
		&HRGen_cmp_MovingWall::Load,
		&HRGen_cmp_MovingWall::Remove);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_MovingWall::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_MovingWall::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
