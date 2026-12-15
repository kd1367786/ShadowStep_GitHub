#include "Pch.h"
#include "Scr/Game/Gimmick/cmp_KeyItem.h"

#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"


// ---- エディタ表示・保存/読込 ----

namespace ECS
{
void cmp_KeyItem::SaveData(Json& json) const
{
	json["enabled"] = m_enabled;
	json["keyId"] = m_keyId;
	json["applyKeyColor"] = m_applyKeyColor;
	json["keyColor"] = Json::array({ m_keyColor.x, m_keyColor.y, m_keyColor.z, m_keyColor.w });
	json["tintModel"] = m_tintModel;
	json["followSpacing"] = m_followSpacing;
	json["pickupRadius"] = m_pickupRadius;
	json["pickupHeightOffset"] = m_pickupHeightOffset;
	json["pickupHeightRange"] = m_pickupHeightRange;
	json["canDrop"] = m_canDrop;
	json["followDistance"] = m_followDistance;
	json["followHeight"] = m_followHeight;
	json["followSmoothing"] = m_followSmoothing;
	json["bobAmplitude"] = m_bobAmplitude;
	json["bobHz"] = m_bobHz;
	json["spinDegreesPerSecond"] = m_spinDegreesPerSecond;
	json["consumeOnUnlock"] = m_consumeOnUnlock;
	json["useSeconds"] = m_useSeconds;
	json["pickupEffectCue"] = m_pickupEffectCue;
	json["pickupSoundCue"] = m_pickupSoundCue;
	json["useEffectCue"] = m_useEffectCue;
	json["useSoundCue"] = m_useSoundCue;
	json["pickupPopSeconds"] = m_pickupPopSeconds;
}

void cmp_KeyItem::LoadData(const Json& json)
{
	if (!json.is_object()) return;
	m_enabled = json.value("enabled", m_enabled);
	m_keyId = json.value("keyId", m_keyId);
	// 項目の無い古いデータは色を塗らない。置いてある鍵の見た目を変えないため。
	m_applyKeyColor = json.value("applyKeyColor", false);
	if (json.contains("keyColor") && json["keyColor"].is_array() && json["keyColor"].size() >= 4)
	{
		m_keyColor = {
			json["keyColor"][0].get<float>(), json["keyColor"][1].get<float>(),
			json["keyColor"][2].get<float>(), json["keyColor"][3].get<float>()
		};
	}
	m_tintModel = json.value("tintModel", m_tintModel);
	m_followSpacing = json.value("followSpacing", m_followSpacing);
	m_pickupRadius = json.value("pickupRadius", m_pickupRadius);
	m_pickupHeightOffset = json.value("pickupHeightOffset", m_pickupHeightOffset);
	m_pickupHeightRange = json.value("pickupHeightRange", m_pickupHeightRange);
	m_canDrop = json.value("canDrop", m_canDrop);
	m_followDistance = json.value("followDistance", m_followDistance);
	m_followHeight = json.value("followHeight", m_followHeight);
	m_followSmoothing = json.value("followSmoothing", m_followSmoothing);
	m_bobAmplitude = json.value("bobAmplitude", m_bobAmplitude);
	m_bobHz = json.value("bobHz", m_bobHz);
	m_spinDegreesPerSecond = json.value("spinDegreesPerSecond", m_spinDegreesPerSecond);
	m_consumeOnUnlock = json.value("consumeOnUnlock", m_consumeOnUnlock);
	m_useSeconds = json.value("useSeconds", m_useSeconds);
	m_pickupEffectCue = json.value("pickupEffectCue", m_pickupEffectCue);
	m_pickupSoundCue = json.value("pickupSoundCue", m_pickupSoundCue);
	m_useEffectCue = json.value("useEffectCue", m_useEffectCue);
	m_useSoundCue = json.value("useSoundCue", m_useSoundCue);
	m_pickupPopSeconds = json.value("pickupPopSeconds", m_pickupPopSeconds);
	SanitizeValues();
	ResetRuntime();
}

void cmp_KeyItem::ExposeToEditor()
{
	SanitizeValues();

	ImGui::Checkbox("有効###Enabled", &m_enabled);
	ImGui::InputText("キー Id###Key Id", &m_keyId);
	ImGui::TextDisabled("鎖側の Key Id と一致した鍵で外せます。空なら万能鍵です。");

	ImGui::Checkbox("鍵の色を使う", &m_applyKeyColor);
	if (m_applyKeyColor)
	{
		ImGui::ColorEdit4("鍵の色", &m_keyColor.x);
		for (size_t i = 0; i < std::size(kColorPresets); ++i)
		{
			if (i > 0) ImGui::SameLine();
			if (ImGui::SmallButton(kColorPresets[i].name)) m_keyColor = kColorPresets[i].color;
		}
		ImGui::Checkbox("モデルも鍵の色で染める", &m_tintModel);
		ImGui::TextDisabled("同じEntityの cmp_ModelAura をこの色にします。鎖の「鍵の色に合わせる」もこの色を使います。");
	}

	ImGui::SeparatorText("拾う");
	ImGui::DragFloat("拾える距離（横）", &m_pickupRadius, 0.05f, 0.05f, 50.0f, "%.2f m");
	ImGui::DragFloat("判定点の高さ", &m_pickupHeightOffset, 0.05f, -20.0f, 20.0f, "%.2f m");
	ImGui::DragFloat("拾える高さ（縦）", &m_pickupHeightRange, 0.05f, 0.05f, 50.0f, "%.2f m");
	ImGui::TextDisabled("横は距離、縦は高さの差で見ます。浮かせた鍵でも足元から拾えます。");
	ImGui::Checkbox("置き直せる", &m_canDrop);
	ImGui::TextDisabled("鍵に cmp_Collider は要りません。付けると壁として扱われ、"
		"プレイヤーが押し出されて拾えなくなります。");

	ImGui::SeparatorText("ついてくる");
	ImGui::DragFloat("後ろの距離", &m_followDistance, 0.05f, 0.05f, 20.0f, "%.2f m");
	ImGui::DragFloat("浮かせる高さ", &m_followHeight, 0.05f, -10.0f, 10.0f, "%.2f m");
	ImGui::DragFloat("寄り方の速さ", &m_followSmoothing, 0.1f, 0.5f, 60.0f, "%.1f");
	ImGui::DragFloat("複数持った時の間隔", &m_followSpacing, 0.05f, 0.0f, 10.0f, "%.2f m");
	ImGui::TextDisabled("鍵を何本も持つと、拾った順に列になって並びます。");
	ImGui::DragFloat("上下の揺れ幅", &m_bobAmplitude, 0.01f, 0.0f, 5.0f, "%.2f m");
	ImGui::DragFloat("上下の速さ", &m_bobHz, 0.01f, 0.0f, 20.0f, "%.2f Hz");
	ImGui::DragFloat("置いてある間の回転", &m_spinDegreesPerSecond, 1.0f, -1440.0f, 1440.0f, "%.0f deg/s");
	ImGui::TextDisabled("プレイヤーが通った跡を辿ります。角を曲がっても壁を突っ切りません。");

	ImGui::SeparatorText("演出");
	ImGui::InputText("拾った時のEffect Cue", &m_pickupEffectCue);
	ImGui::InputText("拾った時のSound Cue", &m_pickupSoundCue);
	ImGui::InputText("使った時のEffect Cue", &m_useEffectCue);
	ImGui::InputText("使った時のSound Cue", &m_useSoundCue);
	ImGui::TextDisabled("同じEntityの cmp_EffectEmitter / cmp_SoundEmitter のCue名です。ノードが無い時はこれで鳴ります。");
	ImGui::TextDisabled("NodeGraph に「鍵を拾った」「鍵を使った」の受信ノードを置いてつなぐと、音・エフェクトはノード側で鳴らし、ここのCueは使いません。");
	ImGui::DragFloat("拾った時にふくらむ秒数", &m_pickupPopSeconds, 0.01f, 0.0f, 5.0f, "%.2f 秒");

	ImGui::SeparatorText("使った後");
	ImGui::Checkbox("鎖を外したら消える", &m_consumeOnUnlock);
	if (m_consumeOnUnlock)
	{
		ImGui::DragFloat("吸い込まれる秒数", &m_useSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
		ImGui::TextDisabled("外した鎖の中心へ吸い込まれ、回りながら縮んで消えます。");
	}

	ImGui::SeparatorText("動作確認");
	if (ImGui::Button("落とす###Drop")) Drop();
	ImGui::SameLine();
	if (ImGui::Button("再出現###Respawn")) RequestRespawn();

	const char* stateNames[] = { "置かれている", "追従中", "使用済み" };
	ImGui::Text("状態: %s", stateNames[std::clamp(m_runtimeState, 0, 2)]);
	if (IsHeld()) ImGui::Text("列の位置: %d 番目", m_runtimeQueueIndex + 1);
	ImGui::Text("通過点: %d / %d", m_runtimeTrailCount, kTrailCapacity);
	ImGui::TextWrapped("%s", m_runtimeStatus.c_str());
}
} // namespace ECS

namespace HRGen_cmp_KeyItem
{
	static constexpr const char* kTypeKey = ECS_COMPONENT_TYPE_KEY(cmp_KeyItem);
	static constexpr int kOrder = 1097;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Gameplay;

	static bool Has(ECS::World& w, ECS::Entity e) { return w.Has<cmp_KeyItem>(e); }
	static void Add(ECS::World& w, ECS::Entity e)
	{
		// 位置を書いて追従させるので Transform は必須。
		if (!w.Has<ECS::TransformComponent>(e)) w.Emplace<ECS::TransformComponent>(e);
		if (!w.Has<cmp_KeyItem>(e)) w.Emplace<cmp_KeyItem>(e);
	}
	static void Remove(ECS::World& w, ECS::Entity e) { w.Remove<cmp_KeyItem>(e); }
	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<cmp_KeyItem>(e)) c->ExposeToEditor();
	}
	static bool Save(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<cmp_KeyItem>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}
	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<cmp_KeyItem>(e);
		if (!c) c = w.Emplace<cmp_KeyItem>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_KeyItem(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host, cmp_KeyItem,
		HRGen_cmp_KeyItem::kCategory,
		HRGen_cmp_KeyItem::kOrder,
		&HRGen_cmp_KeyItem::Has,
		&HRGen_cmp_KeyItem::Add,
		&HRGen_cmp_KeyItem::Remove,
		&HRGen_cmp_KeyItem::Draw);

	ECS::ECSComponentFactory::Instance().RegisterRawOwned(
		HRGen_cmp_KeyItem::kTypeKey,
		HRGen_cmp_KeyItem::kOrder,
		ownerId,
		&HRGen_cmp_KeyItem::Has,
		&HRGen_cmp_KeyItem::Add,
		&HRGen_cmp_KeyItem::Save,
		&HRGen_cmp_KeyItem::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_KeyItem::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_KeyItem::kTypeKey);
		host.Log(message.c_str());
	}
	(void)scene;
}
