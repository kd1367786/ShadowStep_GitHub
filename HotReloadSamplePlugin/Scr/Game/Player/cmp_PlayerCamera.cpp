#include "Pch.h"
#include "cmp_PlayerCamera.h"

#include "Framework/ECS/Components/Move/TransformComponent.h"


// ---- エディタ表示・保存/読込 ----

void ECS::cmp_PlayerCamera::ExposeToEditor()
{
	DrawTpsCameraEditor("PlayerCamera / TPS Camera継承", true);
	ImGui::TextDisabled("新規にPlayer制限なしのTPS視点を作る時は cmp_TpsCamera を使ってください。");

	ImGui::SeparatorText("追従（遊びを持たせ、着地してから高さを合わせる）");
	ImGui::Checkbox("なめらかに追従##SmartFollow", &m_smartFollowEnabled);
	ImGui::SetItemTooltip("横は少し遅れて付いていき、止まった時は短く減速して止まります。\n"
		"縦はジャンプ中は動かさず、着地してから新しい高さへ合わせます。\n"
		"OFFならプレイヤーにぴったり付きます（従来の動き）。");
	if (m_smartFollowEnabled)
	{
		ImGui::DragFloat("動いた距離に対する遅れ##SmartFollow", &m_followMoveLagDistance, 0.01f, 0.0f, 2.0f, "%.2f m");
		ImGui::SetItemTooltip("プレイヤーが動いた距離に合わせて付く点の遅れです。止まってもこの分は戻りません。");
		ImGui::DragFloat("止まる時の余韻##SmartFollow", &m_followSettleTime, 0.005f, 0.0f, 0.6f, "%.2f s");
		ImGui::SetItemTooltip("カメラが上の点へ寄る時間です。大きいほど走行中の遅れが増え、止まった時に長く流れます。\n"
			"走行中の遅れ ≒ 上の遅れ + 速さ × この秒数。0.1〜0.25 秒くらいが目安です。");
		ImGui::DragFloat("横に離れる上限##SmartFollow", &m_followMaxHorizontalLag, 0.02f, 0.0f, 6.0f, "%.2f m");
		ImGui::DragFloat("着地してから合わせ始めるまで##SmartFollow", &m_followLandingDelay, 0.005f, 0.0f, 1.0f, "%.2f s");
		ImGui::DragFloat("着地後に高さを合わせる##SmartFollow", &m_followLandingSmoothTime, 0.005f, 0.0f, 2.0f, "%.2f s");
		ImGui::DragFloat("ジャンプ中に上へ付いていく高さ##SmartFollow", &m_followAirUpMargin, 0.02f, 0.0f, 10.0f, "%.2f m");
		ImGui::DragFloat("落下中に下へ付いていく深さ##SmartFollow", &m_followAirDownMargin, 0.02f, 0.0f, 10.0f, "%.2f m");
		ImGui::DragFloat("範囲を超えた時の速さ##SmartFollow", &m_followOutOfRangeSmoothTime, 0.005f, 0.0f, 1.0f, "%.2f s");
		ImGui::Text("状態: %s  地面の高さ %.2f m", m_runtimeFollowGrounded ? "接地" : "空中", m_runtimeFollowGroundY);
	}

	ImGui::SeparatorText("シースルー（隠れた時に手前を透かす）");
	ImGui::Checkbox("有効##SeeThrough", &m_seeThroughEnabled);
	ImGui::DragFloat("半径 (m)##SeeThrough", &m_seeThroughRadius, 0.02f, 0.3f, 6.0f, "%.2f");
	ImGui::SliderFloat("中心の濃さ##SeeThrough", &m_seeThroughMinAlpha, 0.0f, 1.0f, "%.2f");
	ImGui::SliderFloat("縁のぼかし##SeeThrough", &m_seeThroughSoftness, 0.0f, 1.0f, "%.2f");
	ImGui::DragFloat("透け始める速さ##SeeThrough", &m_seeThroughFadeIn, 0.1f, 0.5f, 30.0f, "%.1f /s");
	ImGui::DragFloat("戻る速さ##SeeThrough", &m_seeThroughFadeOut, 0.1f, 0.5f, 30.0f, "%.1f /s");
	ImGui::DragFloat("戻すまでの猶予##SeeThrough", &m_seeThroughHoldSeconds, 0.01f, 0.0f, 2.0f, "%.2f s");
	ImGui::Text("状態: %s  濃さ %.2f", m_runtimeSeeThroughOccluded ? "隠れている" : "見えている", m_runtimeSeeThroughStrength);
}

void ECS::cmp_PlayerCamera::SaveData(Json& json) const
{
	SaveTpsData(json);
	json["lockCursorInPlay"] = false;
	json["hideCursorWhileLocked"] = false;
	json["enableCollisionSphereCast"] = m_enableCollisionSphereCast;
	json["playerCameraCompat"] = true;
	json["seeThroughEnabled"] = m_seeThroughEnabled;
	json["seeThroughRadius"] = m_seeThroughRadius;
	json["seeThroughMinAlpha"] = m_seeThroughMinAlpha;
	json["seeThroughSoftness"] = m_seeThroughSoftness;
	json["seeThroughFadeIn"] = m_seeThroughFadeIn;
	json["seeThroughFadeOut"] = m_seeThroughFadeOut;
	json["seeThroughHoldSeconds"] = m_seeThroughHoldSeconds;
	json["smartFollowEnabled"] = m_smartFollowEnabled;
	json["followMoveLagDistance"] = m_followMoveLagDistance;
	json["followSettleTime"] = m_followSettleTime;
	json["followLandingDelay"] = m_followLandingDelay;
	json["followMaxHorizontalLag"] = m_followMaxHorizontalLag;
	json["followLandingSmoothTime"] = m_followLandingSmoothTime;
	json["followAirUpMargin"] = m_followAirUpMargin;
	json["followAirDownMargin"] = m_followAirDownMargin;
	json["followOutOfRangeSmoothTime"] = m_followOutOfRangeSmoothTime;
}

void ECS::cmp_PlayerCamera::LoadData(const Json& json)
{
	LoadTpsData(json);
	// 旧データには無いので、無ければ既定値（有効）のまま。
	m_seeThroughEnabled = json.value("seeThroughEnabled", m_seeThroughEnabled);
	m_seeThroughRadius = json.value("seeThroughRadius", m_seeThroughRadius);
	m_seeThroughMinAlpha = json.value("seeThroughMinAlpha", m_seeThroughMinAlpha);
	m_seeThroughSoftness = json.value("seeThroughSoftness", m_seeThroughSoftness);
	m_seeThroughFadeIn = json.value("seeThroughFadeIn", m_seeThroughFadeIn);
	m_seeThroughFadeOut = json.value("seeThroughFadeOut", m_seeThroughFadeOut);
	m_seeThroughHoldSeconds = json.value("seeThroughHoldSeconds", m_seeThroughHoldSeconds);
	// 旧データには無いので、既存ステージも新しい追従（既定値）になる。
	m_smartFollowEnabled = json.value("smartFollowEnabled", m_smartFollowEnabled);
	// 旧データの followDeadZoneRadius / followHorizontalSmoothTime / followRecenterSmoothTime は使わない
	// （時間で動く追従をやめ、動いた距離で付く追従にしたため）。
	m_followMoveLagDistance = json.value("followMoveLagDistance", m_followMoveLagDistance);
	m_followSettleTime = json.value("followSettleTime", m_followSettleTime);
	m_followLandingDelay = json.value("followLandingDelay", m_followLandingDelay);
	m_followMaxHorizontalLag = json.value("followMaxHorizontalLag", m_followMaxHorizontalLag);
	m_followLandingSmoothTime = json.value("followLandingSmoothTime", m_followLandingSmoothTime);
	m_followAirUpMargin = json.value("followAirUpMargin", m_followAirUpMargin);
	m_followAirDownMargin = json.value("followAirDownMargin", m_followAirDownMargin);
	m_followOutOfRangeSmoothTime = json.value("followOutOfRangeSmoothTime", m_followOutOfRangeSmoothTime);
	m_runtimeFollowValid = false;
	if (!json.contains("targetMode"))
	{
		// 旧PlayerCamera保存データは従来通りPlayerを優先する。
		m_targetMode = Target_FirstPlayerThenSelf;
	}

	// PlayerCameraは既存方式へ戻す。Play中のマウス入力は常に読むが、
	// OSカーソル固定はcmp_MouseCursorに任せる。
	m_lockCursorInPlay = false;
	m_hideCursorWhileLocked = false;
	// PlayerCamera is used by Stage/World. Keep camera-volume collision enabled so the camera
	// cannot slip into buildings at corners even when the center ray itself is clear.
	m_enableCollisionSphereCast = true;
	// Legacy PlayerCamera JSON saved Trigger=true and a small target dead zone. Both can make
	// a correct ballistic fall look stepped: event volumes change camera distance and the
	// target anchor pauses for several tiny Y updates. PlayerCamera always uses the stable
	// physical-only behavior; generic cmp_TpsCamera can still opt into Trigger collision.
	m_collisionUseTrigger = false;
	m_targetDeadZone = 0.0f;
}

namespace HRGen_cmp_PlayerCamera
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_PlayerCamera);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 1000;
	static constexpr ECS::Editor::ComponentCategory kCategory =
		ECS::Editor::ComponentCategory::Camera;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<cmp_PlayerCamera>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e))
		{
			w.Emplace<ECS::TransformComponent>(e);
		}
		if (!w.Has<cmp_PlayerCamera>(e)) w.Emplace<cmp_PlayerCamera>(e);
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<cmp_PlayerCamera>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<cmp_PlayerCamera>(e))
		{
			c->ExposeToEditor();
			c->DrawEditorPreviewControls(e, "cmp_PlayerCamera");
		}
	}
}

void Register_cmp_PlayerCamera(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_PlayerCamera,
		HRGen_cmp_PlayerCamera::kCategory,
		HRGen_cmp_PlayerCamera::kOrder,
		&HRGen_cmp_PlayerCamera::Has,
		&HRGen_cmp_PlayerCamera::Add,
		&HRGen_cmp_PlayerCamera::Remove,
		&HRGen_cmp_PlayerCamera::Draw);

	HOTRELOAD_REGISTER_ECS_COMPONENT_FACTORY_AUTO(cmp_PlayerCamera, HRGen_cmp_PlayerCamera::kOrder, ownerId);
	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_PlayerCamera::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_PlayerCamera::kTypeKey);
		host.Log(message.c_str());
	}
	(void)scene;
}
