#include "Pch.h"
#include "Scr/Game/Gimmick/cmp_ChainUnlockZone.h"

#include "Scr/Game/Gimmick/cmp_ChainLock.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"

namespace
{
	void LoadColor4(const Json& json, const char* key, DirectX::XMFLOAT4& out)
	{
		if (!json.contains(key) || !json[key].is_array() || json[key].size() < 4) return;
		out = { json[key][0].get<float>(), json[key][1].get<float>(),
			json[key][2].get<float>(), json[key][3].get<float>() };
	}

	void LoadColor3(const Json& json, const char* key, DirectX::XMFLOAT3& out)
	{
		if (!json.contains(key) || !json[key].is_array() || json[key].size() < 3) return;
		out = { json[key][0].get<float>(), json[key][1].get<float>(), json[key][2].get<float>() };
	}

	// 今のシーンで cmp_ChainLock を持つ Entity を、名前と位置で列挙する。
	// Inspector の選択肢と「一番近い鎖」ボタンの両方で使う。
	struct ChainCandidate
	{
		std::string name;
		DirectX::XMFLOAT3 position{};
	};

	ECS::World* CurrentWorld()
	{
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		return scene ? &scene->GetECS() : nullptr;
	}

	std::vector<ChainCandidate> CollectChainCandidates()
	{
		std::vector<ChainCandidate> out;
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene) return out;
		ECS::World& world = scene->GetECS();
		for (auto& obj : scene->GetECSGameObjects())
		{
			if (!obj.IsValid()) continue;
			const ECS::Entity entity = obj.Handle();
			if (!world.IsAlive(entity) || !world.Has<ECS::cmp_ChainLock>(entity)) continue;
			if (obj.GetName().empty()) continue;
			ChainCandidate c{ obj.GetName() };
			if (const auto* tr = world.Get<ECS::TransformComponent>(entity))
			{
				const Math::Vector3 p = tr->world.Translation();
				c.position = DirectX::XMFLOAT3(p.x, p.y, p.z);
			}
			out.push_back(std::move(c));
		}
		return out;
	}

	// この Component を持つ Entity の位置。Inspector から自分の Entity は直接分からないので、
	// 同じ Component のアドレスを探して位置を引く。
	bool FindOwnPosition(const ECS::cmp_ChainUnlockZone& self, DirectX::XMFLOAT3& outPosition)
	{
		ECS::World* world = CurrentWorld();
		if (!world) return false;
		bool found = false;
		world->View<ECS::cmp_ChainUnlockZone, ECS::TransformComponent>(
			[&](ECS::Entity, ECS::cmp_ChainUnlockZone& zone, ECS::TransformComponent& tr)
			{
				if (found || &zone != &self) return;
				const Math::Vector3 p = tr.world.Translation();
				outPosition = DirectX::XMFLOAT3(p.x, p.y, p.z);
				found = true;
			});
		return found;
	}
}

namespace ECS
{
void cmp_ChainUnlockZone::SaveData(Json& json) const
{
	json["enabled"] = m_enabled;
	json["targetChainName"] = m_targetChainName;
	json["radius"] = m_radius;
	json["heightRange"] = m_heightRange;
	json["activateDelaySeconds"] = m_activateDelaySeconds;
	json["snapToGround"] = m_snapToGround;
	json["color"] = Json::array({ m_color.x, m_color.y, m_color.z, m_color.w });
	json["deniedColor"] = Json::array({ m_deniedColor.x, m_deniedColor.y, m_deniedColor.z });
	json["rimStrength"] = m_rimStrength;
	json["dashStrength"] = m_dashStrength;
	json["beaconStrength"] = m_beaconStrength;
	json["hideAfterUnlock"] = m_hideAfterUnlock;
	json["fadeOutSeconds"] = m_fadeOutSeconds;
	json["activateEffectCue"] = m_activateEffectCue;
	json["activateSoundCue"] = m_activateSoundCue;
	json["deniedSoundCue"] = m_deniedSoundCue;
}

void cmp_ChainUnlockZone::LoadData(const Json& json)
{
	if (!json.is_object()) return;
	m_enabled = json.value("enabled", m_enabled);
	m_targetChainName = json.value("targetChainName", m_targetChainName);
	m_radius = json.value("radius", m_radius);
	m_heightRange = json.value("heightRange", m_heightRange);
	m_activateDelaySeconds = json.value("activateDelaySeconds", m_activateDelaySeconds);
	m_snapToGround = json.value("snapToGround", m_snapToGround);
	m_runtimeCenterValid = false;
	LoadColor4(json, "color", m_color);
	LoadColor3(json, "deniedColor", m_deniedColor);
	m_rimStrength = json.value("rimStrength", m_rimStrength);
	m_dashStrength = json.value("dashStrength", m_dashStrength);
	m_beaconStrength = json.value("beaconStrength", m_beaconStrength);
	m_hideAfterUnlock = json.value("hideAfterUnlock", m_hideAfterUnlock);
	m_fadeOutSeconds = json.value("fadeOutSeconds", m_fadeOutSeconds);
	m_activateEffectCue = json.value("activateEffectCue", m_activateEffectCue);
	m_activateSoundCue = json.value("activateSoundCue", m_activateSoundCue);
	m_deniedSoundCue = json.value("deniedSoundCue", m_deniedSoundCue);
	SanitizeValues();
	ResetRuntime();
	m_runtimeResolvedName.clear();   // 名前が変わっているかもしれないので引き直させる。
}

void cmp_ChainUnlockZone::ExposeToEditor()
{
	SanitizeValues();

	ImGui::Checkbox("有効###Enabled", &m_enabled);

	ImGui::SeparatorText("対象の鎖");
	const std::vector<ChainCandidate> candidates = CollectChainCandidates();
	const std::string preview = m_targetChainName.empty() ? std::string("（未設定）") : m_targetChainName;
	if (ImGui::BeginCombo("対象の鎖###Target Chain", preview.c_str()))
	{
		if (ImGui::Selectable("（未設定）", m_targetChainName.empty())) m_targetChainName.clear();
		for (const ChainCandidate& c : candidates)
		{
			if (ImGui::Selectable(c.name.c_str(), c.name == m_targetChainName)) m_targetChainName = c.name;
		}
		ImGui::EndCombo();
	}
	if (ImGui::Button("一番近い鎖を選ぶ"))
	{
		DirectX::XMFLOAT3 self{};
		if (FindOwnPosition(*this, self))
		{
			float best = FLT_MAX;
			for (const ChainCandidate& c : candidates)
			{
				const float dx = c.position.x - self.x;
				const float dy = c.position.y - self.y;
				const float dz = c.position.z - self.z;
				const float d2 = dx * dx + dy * dy + dz * dz;
				if (d2 < best) { best = d2; m_targetChainName = c.name; }
			}
		}
	}
	if (candidates.empty()) ImGui::TextDisabled("シーンに cmp_ChainLock を持つ名前付きの Entity がありません。");
	if (!m_targetChainName.empty() && !m_runtimeTargetFound)
		ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.35f, 1.0f), "「%s」という鎖が見つかりません。", m_targetChainName.c_str());
	ImGui::TextDisabled("必要な鍵・連動グループは鎖側の設定を使います。ゾーンがある鎖は、円に入った時だけ外れます。");

	ImGui::SeparatorText("判定");
	ImGui::DragFloat("円の半径", &m_radius, 0.02f, 0.2f, 50.0f, "%.2f m");
	ImGui::TextDisabled("見えている緑の円がそのまま判定の範囲です。");
	ImGui::DragFloat("高さの許容", &m_heightRange, 0.02f, 0.1f, 20.0f, "%.2f m");
	if (ImGui::Checkbox("真下の床に合わせる", &m_snapToGround)) m_runtimeCenterValid = false;
	if (m_snapToGround)
	{
		ImGui::TextDisabled(m_runtimeCenterSnapped
			? "円は真下の床（高さ %.2f m）に出ています。"
			: "真下に床が見つからないので、置いた高さに出ています。", m_runtimeCenter.y);
	}
	ImGui::DragFloat("鎖が外れるまでの間", &m_activateDelaySeconds, 0.01f, 0.0f, 5.0f, "%.2f 秒");
	ImGui::TextDisabled("円に入ってから鎖が外れるまで。この間に鍵が鎖へ飛んでいきます。");

	ImGui::SeparatorText("見た目");
	ImGui::ColorEdit3("円の色", &m_color.x);
	ImGui::DragFloat("塗りの濃さ", &m_color.w, 0.005f, 0.0f, 1.0f, "%.3f");
	ImGui::ColorEdit3("鍵が足りない時の色", &m_deniedColor.x);
	ImGui::DragFloat("外周の輪の強さ", &m_rimStrength, 0.01f, 0.0f, 4.0f, "%.2f");
	ImGui::DragFloat("回る破線の強さ", &m_dashStrength, 0.01f, 0.0f, 4.0f, "%.2f");
	ImGui::DragFloat("目印（もや・浮かぶ輪・光の柱）の強さ", &m_beaconStrength, 0.01f, 0.0f, 3.0f, "%.2f");
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("草むらで地面の円が見えにくい時の目印。0 で出さない。");
	ImGui::Checkbox("外し終わったら円を消す", &m_hideAfterUnlock);
	if (m_hideAfterUnlock) ImGui::DragFloat("消える秒数", &m_fadeOutSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");

	ImGui::SeparatorText("演出");
	ImGui::InputText("起動時のEffect Cue", &m_activateEffectCue);
	ImGui::InputText("起動時のSound Cue", &m_activateSoundCue);
	ImGui::InputText("鍵が足りない時のSound Cue", &m_deniedSoundCue);
	ImGui::TextDisabled("同じEntityの cmp_EffectEmitter / cmp_SoundEmitter のCue名です。空なら既定の音を鳴らします。");
	ImGui::TextDisabled("NodeGraph に「解放ゾーンが起動した」「解放ゾーンで鍵が足りない」の受信ノードを置いてつなぐと、音・エフェクトはノード側で鳴らし、ここのCueは使いません。");

	ImGui::SeparatorText("状態");
	const char* stateNames[] = { "待機中", "起動中", "解除済み" };
	ImGui::Text("状態: %s / プレイヤー: %s", stateNames[std::clamp(m_runtimeState, 0, 2)],
		m_runtimePlayerInside ? "円の中" : "円の外");
	ImGui::TextWrapped("%s", m_runtimeStatus.c_str());
}
} // namespace ECS

namespace HRGen_cmp_ChainUnlockZone
{
	static constexpr const char* kTypeKey = ECS_COMPONENT_TYPE_KEY(cmp_ChainUnlockZone);
	// 鎖（1098）のすぐ後ろに並べる。
	static constexpr int kOrder = 1099;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Gameplay;

	static bool Has(ECS::World& w, ECS::Entity e) { return w.Has<cmp_ChainUnlockZone>(e); }
	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e)) w.Emplace<ECS::TransformComponent>(e);
		if (!w.Has<cmp_ChainUnlockZone>(e)) w.Emplace<cmp_ChainUnlockZone>(e);
	}
	static void Remove(ECS::World& w, ECS::Entity e) { w.Remove<cmp_ChainUnlockZone>(e); }
	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<cmp_ChainUnlockZone>(e)) c->ExposeToEditor();
	}
	static bool Save(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<cmp_ChainUnlockZone>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}
	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<cmp_ChainUnlockZone>(e);
		if (!c) c = w.Emplace<cmp_ChainUnlockZone>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_ChainUnlockZone(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host, cmp_ChainUnlockZone,
		HRGen_cmp_ChainUnlockZone::kCategory,
		HRGen_cmp_ChainUnlockZone::kOrder,
		&HRGen_cmp_ChainUnlockZone::Has,
		&HRGen_cmp_ChainUnlockZone::Add,
		&HRGen_cmp_ChainUnlockZone::Remove,
		&HRGen_cmp_ChainUnlockZone::Draw);

	ECS::ECSComponentFactory::Instance().RegisterRawOwned(
		HRGen_cmp_ChainUnlockZone::kTypeKey,
		HRGen_cmp_ChainUnlockZone::kOrder,
		ownerId,
		&HRGen_cmp_ChainUnlockZone::Has,
		&HRGen_cmp_ChainUnlockZone::Add,
		&HRGen_cmp_ChainUnlockZone::Save,
		&HRGen_cmp_ChainUnlockZone::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_ChainUnlockZone::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_ChainUnlockZone::kTypeKey);
		host.Log(message.c_str());
	}
	(void)scene;
}
