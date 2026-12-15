#include "Pch.h"
#include "Scr/Game/Gimmick/cmp_ChainLock.h"

#include "Scr/Common/Physics/cmp_Collider.h"
#include "Scr/Common/Render/cmp_ModelAura.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"

// Component / Entity を消す直前に呼ばれる。
//
// 頂点バッファやテクスチャをここで手放さずに Storage の swap-delete まで持ち越すと、
// まだ GPU が読んでいる最中のリソースがその場で解放され、次のフレームで
// デバイスが落ちて Fence 待ちのまま固まる。Dx12Device の遅延解放へ預ければ、
// GPU が使い終わったフレームで安全に解放される。
namespace ECS
{
void cmp_ChainLock::OnBeforeDestroy(ECS::World& world, ECS::Entity entity)
{
	try
	{
		auto& device = Dx12Device::Instance();
		if (device.GetDevice())
		{
			const uint32_t frames = Dx12Device::GetFrameCount();
			if (m_polygon) device.DeferSharedRelease(std::shared_ptr<void>(m_polygon), frames);
			if (m_texture) device.DeferSharedRelease(std::shared_ptr<void>(m_texture), frames);
		}
	}
	catch (...)
	{
		// DX12 が畳まれた後（終了処理中）はそのまま解放してよい。
	}

	m_polygon.reset();
	m_texture.reset();
	m_meshDirty = true;
	m_textureDirty = true;

	// 鎖が外れた状態のまま消された時のために、切ってあった当たり判定とオーラを戻す。
	// 戻さないと「鎖を消したらすり抜ける壁が残った」という分かりにくい状態になる。
	if (!world.IsAlive(entity)) return;
	if (m_disableTargetColliderOnUnlock)
	{
		// version は上げない。上げると「設定が変わった」扱いになり、
		// 大きいStatic Mesh Colliderの再構築が即座に走ってEditorが止まる。
		// enabled を戻すだけで、sys_PhysicsCollider が次のフレームに作り直す。
		if (auto* collider = world.Get<ECS::cmp_Collider>(entity); collider && !collider->enabled)
		{
			collider->enabled = true;
		}
	}
	if (m_disableTargetAuraOnUnlock)
	{
		if (auto* aura = world.Get<ECS::cmp_ModelAura>(entity)) aura->enabled = true;
	}
}


// ---- エディタ表示・保存/読込 ----

void cmp_ChainLock::SaveData(Json& json) const
{
	json["enabled"] = m_enabled;
	json["requiredKeyId"] = m_requiredKeyId;
	json["unlockRadius"] = m_unlockRadius;
	json["unlockHeightOffset"] = m_unlockHeightOffset;
	json["unlockWithoutKey"] = m_unlockWithoutKey;
	json["useBoxDistance"] = m_useBoxDistance;
	json["groupId"] = m_groupId;
	json["autoUnlockSpot"] = m_autoUnlockSpot;
	json["autoUnlockSpotRadius"] = m_autoUnlockSpotRadius;
	json["autoFitFromModel"] = m_autoFitFromModel;
	json["padding"] = m_padding;
	json["manualHalfExtents"] = Json::array({ m_manualHalfExtents.x, m_manualHalfExtents.y, m_manualHalfExtents.z });
	json["centerOffset"] = Json::array({ m_centerOffset.x, m_centerOffset.y, m_centerOffset.z });
	json["texturePath"] = m_texturePath;
	json["color"] = Json::array({ m_color.x, m_color.y, m_color.z, m_color.w });
	json["useKeyColor"] = m_useKeyColor;
	json["drawPhase"] = static_cast<std::uint32_t>(m_drawPhase);
	json["tileByWorldSize"] = m_tileByWorldSize;
	json["tilesPerMeter"] = m_tilesPerMeter;
	json["unlockSeconds"] = m_unlockSeconds;
	json["burstOnUnlock"] = m_burstOnUnlock;
	json["shakeWhenKeyMissing"] = m_shakeWhenKeyMissing;
	json["lockedPulse"] = m_lockedPulse;
	json["lockedPulseHz"] = m_lockedPulseHz;
	json["lockedPulseDepth"] = m_lockedPulseDepth;
	json["disableTargetAuraOnUnlock"] = m_disableTargetAuraOnUnlock;
	json["disableTargetColliderOnUnlock"] = m_disableTargetColliderOnUnlock;
	json["moveTargetOnUnlock"] = m_moveTargetOnUnlock;
	json["freezeGimmicksWhileLocked"] = m_freezeGimmicksWhileLocked;
	json["unlockEffectCue"] = m_unlockEffectCue;
	json["unlockSoundCue"] = m_unlockSoundCue;
	json["openEffectCue"] = m_openEffectCue;
	json["openSoundCue"] = m_openSoundCue;
}

void cmp_ChainLock::LoadData(const Json& json)
{
	if (!json.is_object()) return;
	m_enabled = json.value("enabled", m_enabled);
	m_requiredKeyId = json.value("requiredKeyId", m_requiredKeyId);
	m_unlockRadius = json.value("unlockRadius", m_unlockRadius);
	m_unlockHeightOffset = json.value("unlockHeightOffset", m_unlockHeightOffset);
	m_unlockWithoutKey = json.value("unlockWithoutKey", m_unlockWithoutKey);
	m_useBoxDistance = json.value("useBoxDistance", m_useBoxDistance);
	m_groupId = json.value("groupId", m_groupId);
	// 旧データには無い。既定は OFF（鎖の目の前に円が出て「近づいたら外れた」に見えるため）。
	// 鎖は置いた解放ゾーン（cmp_ChainUnlockZone）で外すのが基本。
	m_autoUnlockSpot = json.value("autoUnlockSpot", m_autoUnlockSpot);
	m_autoUnlockSpotRadius = json.value("autoUnlockSpotRadius", m_autoUnlockSpotRadius);
	m_autoFitFromModel = json.value("autoFitFromModel", m_autoFitFromModel);
	m_padding = json.value("padding", m_padding);
	LoadVec3(json, "manualHalfExtents", m_manualHalfExtents);
	LoadVec3(json, "centerOffset", m_centerOffset);
	m_texturePath = json.value("texturePath", m_texturePath);
	if (json.contains("color") && json["color"].is_array() && json["color"].size() >= 4)
	{
		m_color = {
			json["color"][0].get<float>(), json["color"][1].get<float>(),
			json["color"][2].get<float>(), json["color"][3].get<float>()
		};
	}
	// 項目の無い古いデータは色を変えない。
	m_useKeyColor = json.value("useKeyColor", false);
	m_drawPhase = static_cast<DrawPhase3D>(json.value("drawPhase", static_cast<std::uint32_t>(m_drawPhase)));
	m_tileByWorldSize = json.value("tileByWorldSize", m_tileByWorldSize);
	m_tilesPerMeter = json.value("tilesPerMeter", m_tilesPerMeter);
	m_unlockSeconds = json.value("unlockSeconds", m_unlockSeconds);
	m_burstOnUnlock = json.value("burstOnUnlock", m_burstOnUnlock);
	m_shakeWhenKeyMissing = json.value("shakeWhenKeyMissing", m_shakeWhenKeyMissing);
	m_lockedPulse = json.value("lockedPulse", m_lockedPulse);
	m_lockedPulseHz = json.value("lockedPulseHz", m_lockedPulseHz);
	m_lockedPulseDepth = json.value("lockedPulseDepth", m_lockedPulseDepth);
	m_disableTargetAuraOnUnlock = json.value("disableTargetAuraOnUnlock", m_disableTargetAuraOnUnlock);
	m_disableTargetColliderOnUnlock = json.value("disableTargetColliderOnUnlock", m_disableTargetColliderOnUnlock);
	m_moveTargetOnUnlock = json.value("moveTargetOnUnlock", m_moveTargetOnUnlock);
	// 項目が無い古いデータは止めない。既存の鍵壁の動きを変えないため。
	m_freezeGimmicksWhileLocked = json.value("freezeGimmicksWhileLocked", false);
	m_unlockEffectCue = json.value("unlockEffectCue", m_unlockEffectCue);
	m_unlockSoundCue = json.value("unlockSoundCue", m_unlockSoundCue);
	m_openEffectCue = json.value("openEffectCue", m_openEffectCue);
	m_openSoundCue = json.value("openSoundCue", m_openSoundCue);
	SanitizeValues();
	ResetRuntime();
	m_textureDirty = true;
}

void cmp_ChainLock::ExposeToEditor()
{
	SanitizeValues();

	ImGui::Checkbox("有効###Enabled", &m_enabled);
	ImGui::InputText("必須キー Id###Required Key Id", &m_requiredKeyId);
	ImGui::TextDisabled("この Id の鍵を持って解放ゾーンに入ると外れます。空ならどの鍵でも外せます。");

	ImGui::SeparatorText("外れる条件");
	ImGui::TextDisabled("鎖に近づくだけでは外れません。解放ゾーン（cmp_ChainUnlockZone）の円に入った時だけ外れます。");
	if (m_runtimeUnlockZoneCount > 0)
	{
		ImGui::TextColored(ImVec4(0.45f, 1.0f, 0.55f, 1.0f),
			"解放ゾーンに任されています（%d）。ゾーンの緑の円に入った時だけ外れます。", m_runtimeUnlockZoneCount);
		ImGui::TextDisabled("連動グループの相手にゾーンがある場合も、この鎖はゾーン任せになります。");
	}
	else
	{
		ImGui::Checkbox("解除スポット（緑の円）を鎖の手前に自動で出す", &m_autoUnlockSpot);
		ImGui::SetItemTooltip("ゾーンを置き忘れた時の予備です。鎖の足元、鍵が置いてある側に緑の円を出します。\n"
			"円が鎖のすぐ手前に出るので、普段は cmp_ChainUnlockZone を離れた場所に置いてください。");
		if (m_autoUnlockSpot)
		{
			ImGui::DragFloat("円の半径##AutoSpot", &m_autoUnlockSpotRadius, 0.02f, 0.3f, 10.0f, "%.2f m");
			if (m_runtimeAutoSpotByGroup)
				ImGui::TextDisabled("連動グループの別の鎖が出す円に任せています。");
		}
		else
		{
			ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.35f, 1.0f),
				"解放ゾーンがありません。このままでは鍵を持っていても外れません。");
			ImGui::TextDisabled("空の Entity に cmp_ChainUnlockZone を付け、「対象の鎖」にこの鎖を選んでください。");
		}
	}
	ImGui::InputText("連動グループ", &m_groupId);
	ImGui::TextDisabled("同じ文字の鎖はまとめて外れます。門を2枚に分けても鍵1本で開きます。");
	ImGui::Checkbox("鍵なしでも外れる（確認用）", &m_unlockWithoutKey);

	ImGui::SeparatorText("箱の大きさ");
	ImGui::Checkbox("モデルに合わせる", &m_autoFitFromModel);
	if (m_autoFitFromModel)
	{
		ImGui::DragFloat("余白", &m_padding, 0.005f, -1.0f, 10.0f, "%.3f m");
		ImGui::TextDisabled("同じEntityの cmp_ModelRenderer の境界から求めます。現在 %.2f x %.2f x %.2f m",
			m_runtimeHalfExtents.x * 2.0f, m_runtimeHalfExtents.y * 2.0f, m_runtimeHalfExtents.z * 2.0f);
	}
	else
	{
		if (ImGui::DragFloat3("半サイズ", &m_manualHalfExtents.x, 0.01f, 0.01f, 500.0f)) m_meshDirty = true;
	}
	if (ImGui::DragFloat3("中心オフセット", &m_centerOffset.x, 0.01f)) m_meshDirty = true;

	ImGui::SeparatorText("見た目");
	if (ImGui::InputText("画像パス", &m_texturePath))
	{
		m_textureDirty = true;
		m_editorLastTextureLoadFailed = false;
	}
	if (m_editorLastTextureLoadFailed) ImGui::TextDisabled("画像を読めませんでした。パスと拡張子を確認してください。");
	ImGui::ColorEdit4("色", &m_color.x);
	ImGui::Checkbox("鍵の色に合わせる", &m_useKeyColor);
	if (m_useKeyColor)
	{
		if (m_requiredKeyId.empty())
			ImGui::TextDisabled("Required Key Id が空なので、上の色のままです。");
		else if (!m_runtimeHasKeyColor)
			ImGui::TextDisabled("キー Id「%s」で色を持つ鍵が見つかりません。上の色で描きます。", m_requiredKeyId.c_str());
		else
			ImGui::TextDisabled("キー Id「%s」の鍵と同じ色で描きます。", m_requiredKeyId.c_str());
	}
	if (ImGui::Checkbox("実寸に合わせてタイルする", &m_tileByWorldSize)) m_meshDirty = true;
	if (m_tileByWorldSize)
	{
		if (ImGui::DragFloat("1mあたりの回数", &m_tilesPerMeter, 0.01f, 0.01f, 64.0f, "%.2f")) m_meshDirty = true;
		ImGui::TextDisabled("細長いモデルでも鎖が引き伸ばされません。");
	}
	ImGui::DragFloat("解除演出の秒数", &m_unlockSeconds, 0.01f, 0.0f, 30.0f, "%.2f 秒");
	ImGui::Checkbox("弾けて消す", &m_burstOnUnlock);
	ImGui::Checkbox("鍵が足りない時に揺らす", &m_shakeWhenKeyMissing);
	ImGui::Checkbox("施錠中は明滅させる", &m_lockedPulse);
	if (m_lockedPulse)
	{
		ImGui::DragFloat("明滅の速さ", &m_lockedPulseHz, 0.01f, 0.0f, 20.0f, "%.2f Hz");
		ImGui::DragFloat("明滅の深さ", &m_lockedPulseDepth, 0.01f, 0.0f, 1.0f, "%.2f");
	}
	ImGui::Checkbox("外れたら対象のオーラを消す", &m_disableTargetAuraOnUnlock);
	ImGui::Checkbox("外れたら対象の当たり判定も切る", &m_disableTargetColliderOnUnlock);
	ImGui::Checkbox("外れたら Offset Mover を動かす", &m_moveTargetOnUnlock);
	ImGui::TextDisabled("同じEntityに cmp_OffsetMover があれば、外れ終わった時に Move To End します。");
	ImGui::Checkbox("施錠中はギミックを止める", &m_freezeGimmicksWhileLocked);
	ImGui::TextDisabled("同じEntityの Solar Cell / Offset Mover / Moving Wall / Tree Growth / Time Layer を、"
		"鎖が消え終わるまで動かしません。日向で動く壁に使う時は「外れたら Offset Mover を動かす」をOFFにします。");

	ImGui::SeparatorText("演出");
	ImGui::InputText("外れた時のEffect Cue", &m_unlockEffectCue);
	ImGui::InputText("外れた時のSound Cue", &m_unlockSoundCue);
	ImGui::InputText("開く時のEffect Cue", &m_openEffectCue);
	ImGui::InputText("開く時のSound Cue", &m_openSoundCue);
	ImGui::TextDisabled("同じEntityの cmp_EffectEmitter / cmp_SoundEmitter のCue名です。ノードが無い時はこれで鳴ります。");
	ImGui::TextDisabled("NodeGraph に「鎖が外れた」「鎖が消えて扉が開いた」の受信ノードを置いてつなぐと、音・エフェクトはノード側で鳴らし、ここのCueは使いません。");

	ImGui::SeparatorText("動作確認");
	if (ImGui::Button("固定解除###Unlock")) Unlock();
	ImGui::SameLine();
	if (ImGui::Button("固定###Lock")) Lock();

	const char* stateNames[] = { "施錠中", "解除中", "解除済み" };
	ImGui::Text("状態: %s (見え方 %.2f)", stateNames[std::clamp(m_runtimeState, 0, 2)], m_runtimeVisibility);
	ImGui::Text("プレイヤー接近: %s / 鍵: %s",
		m_runtimePlayerNear ? "はい" : "いいえ",
		m_runtimeKeyReady ? "条件を満たす" : "足りない");
	ImGui::TextWrapped("%s", m_runtimeStatus.c_str());
}
} // namespace ECS

namespace HRGen_cmp_ChainLock
{
	static constexpr const char* kTypeKey = ECS_COMPONENT_TYPE_KEY(cmp_ChainLock);
	static constexpr int kOrder = 1098;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Gameplay;

	static bool Has(ECS::World& w, ECS::Entity e) { return w.Has<cmp_ChainLock>(e); }
	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e)) w.Emplace<ECS::TransformComponent>(e);
		// 箱の大きさはモデルの境界から取るので、無ければ先に付けておく。
		if (!w.Has<ECS::cmp_ModelRenderer>(e)) w.Emplace<ECS::cmp_ModelRenderer>(e);
		if (!w.Has<cmp_ChainLock>(e)) w.Emplace<cmp_ChainLock>(e);
	}
	static void Remove(ECS::World& w, ECS::Entity e) { w.Remove<cmp_ChainLock>(e); }
	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<cmp_ChainLock>(e)) c->ExposeToEditor();
	}
	static bool Save(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<cmp_ChainLock>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}
	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<cmp_ChainLock>(e);
		if (!c) c = w.Emplace<cmp_ChainLock>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_ChainLock(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host, cmp_ChainLock,
		HRGen_cmp_ChainLock::kCategory,
		HRGen_cmp_ChainLock::kOrder,
		&HRGen_cmp_ChainLock::Has,
		&HRGen_cmp_ChainLock::Add,
		&HRGen_cmp_ChainLock::Remove,
		&HRGen_cmp_ChainLock::Draw);

	ECS::ECSComponentFactory::Instance().RegisterRawOwned(
		HRGen_cmp_ChainLock::kTypeKey,
		HRGen_cmp_ChainLock::kOrder,
		ownerId,
		&HRGen_cmp_ChainLock::Has,
		&HRGen_cmp_ChainLock::Add,
		&HRGen_cmp_ChainLock::Save,
		&HRGen_cmp_ChainLock::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_ChainLock::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_ChainLock::kTypeKey);
		host.Log(message.c_str());
	}
	(void)scene;
}
