#include "Pch.h"
#include "Scr/Game/Player/Face/cmp_PlayerFace.h"

#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"

const char* PlayerFaceExpressionToString(PlayerFaceExpression e)
{
	switch (e)
	{
	case PlayerFaceExpression::Normal: return "Normal";
	case PlayerFaceExpression::Blink: return "Blink";
	case PlayerFaceExpression::Happy: return "Happy";
	case PlayerFaceExpression::Excited: return "Excited";
	case PlayerFaceExpression::Land: return "Land";
	case PlayerFaceExpression::Worried: return "Worried";
	case PlayerFaceExpression::Pain: return "Pain";
	case PlayerFaceExpression::Dead: return "Dead";
	case PlayerFaceExpression::Surprised: return "Surprised";
	case PlayerFaceExpression::Relaxed: return "Relaxed";
	case PlayerFaceExpression::Angry: return "Angry";
	case PlayerFaceExpression::Sad: return "Sad";
	case PlayerFaceExpression::Bliss: return "Bliss";
	case PlayerFaceExpression::Love: return "Love";
	case PlayerFaceExpression::Sleepy: return "Sleepy";
	case PlayerFaceExpression::Sleep: return "Sleep";
	default: return "Unknown";
	}
}

const char* PlayerFaceExpressionLabel(PlayerFaceExpression e)
{
	switch (e)
	{
	case PlayerFaceExpression::Normal: return "通常（にっこり）";
	case PlayerFaceExpression::Blink: return "まばたき";
	case PlayerFaceExpression::Happy: return "笑顔";
	case PlayerFaceExpression::Excited: return "わくわく";
	case PlayerFaceExpression::Land: return "ぎゅっ（><）";
	case PlayerFaceExpression::Worried: return "焦り";
	case PlayerFaceExpression::Pain: return "苦しい";
	case PlayerFaceExpression::Dead: return "ぐるぐる目";
	case PlayerFaceExpression::Surprised: return "びっくり";
	case PlayerFaceExpression::Relaxed: return "ほっこり（目を閉じて）";
	case PlayerFaceExpression::Angry: return "ぷんぷん";
	case PlayerFaceExpression::Sad: return "悲しい";
	case PlayerFaceExpression::Bliss: return "うっとり";
	case PlayerFaceExpression::Love: return "ハートの目";
	case PlayerFaceExpression::Sleepy: return "ねむい";
	case PlayerFaceExpression::Sleep: return "すやすや";
	default: return "?";
	}
}

namespace
{
	float FiniteClamp(float value, float fallback, float lo, float hi)
	{
		if (!std::isfinite(value)) value = fallback;
		return std::clamp(value, lo, hi);
	}

	bool ExpressionCombo(const char* label, int& value, bool allowNone)
	{
		const int count = static_cast<int>(PlayerFaceExpression::Count);
		const char* preview = (value < 0) ? "（なし）" : PlayerFaceExpressionLabel(static_cast<PlayerFaceExpression>(value));
		bool changed = false;
		if (ImGui::BeginCombo(label, preview))
		{
			if (allowNone && ImGui::Selectable("（なし）", value < 0)) { value = -1; changed = true; }
			for (int i = 0; i < count; ++i)
			{
				if (ImGui::Selectable(PlayerFaceExpressionLabel(static_cast<PlayerFaceExpression>(i)), value == i))
				{
					value = i;
					changed = true;
				}
			}
			ImGui::EndCombo();
		}
		return changed;
	}
}

namespace ECS
{
	void cmp_PlayerFace::ResetRuntime() noexcept
	{
		m_current = PlayerFaceExpression::Normal;
		m_auto = PlayerFaceExpression::Normal;
		m_currentSeconds = 0.0f;
		ClearOverride();
		m_blinkTimer = 3.0f;
		m_blinkRemaining = 0.0f;
		m_blinkQueued = false;
		m_stateInitialized = false;
		m_prevActionState = 0;
		m_landRemaining = 0.0f;
		m_fallSeconds = 0.0f;
		m_idleSeconds = 0.0f;
		m_reaction = PlayerFaceExpression::Normal;
		m_reactionRemaining = 0.0f;
		m_watchInitialized = false;
		m_exposureInitialized = false;
		m_gaugeRate = 0.0f;
		m_sunSeconds = 0.0f;
		m_shadeSeconds = 0.0f;
		m_dangerHold = 0.0f;
		m_reliefArmed = false;
		// 当てたセルはモデル側に残っているので、次のフレームで必ず当て直させる。
		m_appliedCell = -1;
	}

	void cmp_PlayerFace::Sanitize()
	{
		facePartIndex = std::clamp(facePartIndex, -1, 255);
		atlasColumns = std::clamp(atlasColumns, 1, 16);
		atlasRows = std::clamp(atlasRows, 1, 16);
		blinkIntervalMin = FiniteClamp(blinkIntervalMin, 2.2f, 0.2f, 60.0f);
		blinkIntervalMax = FiniteClamp(blinkIntervalMax, 5.5f, blinkIntervalMin, 60.0f);
		blinkSeconds = FiniteClamp(blinkSeconds, 0.12f, 0.02f, 1.0f);
		doubleBlinkChance = FiniteClamp(doubleBlinkChance, 0.2f, 0.0f, 1.0f);
		landSeconds = FiniteClamp(landSeconds, 0.28f, 0.0f, 3.0f);
		longFallSeconds = FiniteClamp(longFallSeconds, 0.75f, 0.0f, 30.0f);
		idleRelaxSeconds = FiniteClamp(idleRelaxSeconds, 8.0f, 0.0f, 600.0f);
		idleSleepSeconds = FiniteClamp(idleSleepSeconds, 20.0f, 0.0f, 600.0f);
		worriedGauge = FiniteClamp(worriedGauge, 0.12f, 0.0f, 1.0f);
		painGauge = FiniteClamp(painGauge, 0.55f, worriedGauge, 1.0f);
		worriedEdgeMargin = FiniteClamp(worriedEdgeMargin, 0.18f, 0.0f, 1.0f);
		dangerHoldSeconds = FiniteClamp(dangerHoldSeconds, 0.45f, 0.0f, 5.0f);
		minHoldSeconds = FiniteClamp(minHoldSeconds, 0.15f, 0.0f, 2.0f);
		keyPickupSeconds = FiniteClamp(keyPickupSeconds, 0.9f, 0.0f, 10.0f);
		keyUseSeconds = FiniteClamp(keyUseSeconds, 1.1f, 0.0f, 10.0f);
		checkpointSeconds = FiniteClamp(checkpointSeconds, 1.1f, 0.0f, 10.0f);
		wallBumpSeconds = FiniteClamp(wallBumpSeconds, 0.32f, 0.0f, 10.0f);
		reliefSeconds = FiniteClamp(reliefSeconds, 0.9f, 0.0f, 10.0f);
		reliefMinGauge = FiniteClamp(reliefMinGauge, 0.05f, 0.0f, 1.0f);
		editorPreview = std::clamp(editorPreview, -1, static_cast<int>(PlayerFaceExpression::Count) - 1);
	}

	void cmp_PlayerFace::SaveData(Json& json) const
	{
		json["enabled"] = enabled;
		json["facePartIndex"] = facePartIndex;
		json["atlasColumns"] = atlasColumns;
		json["atlasRows"] = atlasRows;
		json["autoExpression"] = autoExpression;
		json["blinkEnabled"] = blinkEnabled;
		json["blinkIntervalMin"] = blinkIntervalMin;
		json["blinkIntervalMax"] = blinkIntervalMax;
		json["blinkSeconds"] = blinkSeconds;
		json["doubleBlinkChance"] = doubleBlinkChance;
		json["landSeconds"] = landSeconds;
		json["longFallSeconds"] = longFallSeconds;
		json["idleRelaxSeconds"] = idleRelaxSeconds;
		json["idleSleepSeconds"] = idleSleepSeconds;
		json["worriedGauge"] = worriedGauge;
		json["painGauge"] = painGauge;
		json["worriedInSunlight"] = worriedInSunlight;
		json["worriedEdgeMargin"] = worriedEdgeMargin;
		json["dangerHoldSeconds"] = dangerHoldSeconds;
		json["minHoldSeconds"] = minHoldSeconds;
		json["reactionsEnabled"] = reactionsEnabled;
		json["keyPickupSeconds"] = keyPickupSeconds;
		json["keyUseSeconds"] = keyUseSeconds;
		json["checkpointSeconds"] = checkpointSeconds;
		json["wallBumpSeconds"] = wallBumpSeconds;
		json["reliefSeconds"] = reliefSeconds;
		json["reliefMinGauge"] = reliefMinGauge;
	}

	void cmp_PlayerFace::LoadData(const Json& json)
	{
		enabled = json.value("enabled", enabled);
		facePartIndex = json.value("facePartIndex", facePartIndex);
		atlasColumns = json.value("atlasColumns", atlasColumns);
		atlasRows = json.value("atlasRows", atlasRows);
		autoExpression = json.value("autoExpression", autoExpression);
		blinkEnabled = json.value("blinkEnabled", blinkEnabled);
		blinkIntervalMin = json.value("blinkIntervalMin", blinkIntervalMin);
		blinkIntervalMax = json.value("blinkIntervalMax", blinkIntervalMax);
		blinkSeconds = json.value("blinkSeconds", blinkSeconds);
		doubleBlinkChance = json.value("doubleBlinkChance", doubleBlinkChance);
		landSeconds = json.value("landSeconds", landSeconds);
		longFallSeconds = json.value("longFallSeconds", longFallSeconds);
		idleRelaxSeconds = json.value("idleRelaxSeconds", idleRelaxSeconds);
		idleSleepSeconds = json.value("idleSleepSeconds", idleSleepSeconds);
		worriedGauge = json.value("worriedGauge", worriedGauge);
		painGauge = json.value("painGauge", painGauge);
		worriedInSunlight = json.value("worriedInSunlight", worriedInSunlight);
		worriedEdgeMargin = json.value("worriedEdgeMargin", worriedEdgeMargin);
		dangerHoldSeconds = json.value("dangerHoldSeconds", dangerHoldSeconds);
		minHoldSeconds = json.value("minHoldSeconds", minHoldSeconds);
		reactionsEnabled = json.value("reactionsEnabled", reactionsEnabled);
		keyPickupSeconds = json.value("keyPickupSeconds", keyPickupSeconds);
		keyUseSeconds = json.value("keyUseSeconds", keyUseSeconds);
		checkpointSeconds = json.value("checkpointSeconds", checkpointSeconds);
		wallBumpSeconds = json.value("wallBumpSeconds", wallBumpSeconds);
		reliefSeconds = json.value("reliefSeconds", reliefSeconds);
		reliefMinGauge = json.value("reliefMinGauge", reliefMinGauge);
		ResetRuntime();
		Sanitize();
	}

	void cmp_PlayerFace::ExposeToEditor()
	{
		Sanitize();

		ImGui::Checkbox("有効###Enabled", &enabled);
		ImGui::Text("いまの表情: %s", PlayerFaceExpressionLabel(m_current));
		if (m_overrideActive)
		{
			if (m_overrideRemaining > 0.0f)
				ImGui::TextDisabled("ノード指定: %s（残り %.1f 秒）", PlayerFaceExpressionLabel(m_override), m_overrideRemaining);
			else
				ImGui::TextDisabled("ノード指定: %s（自動へ戻すまで）", PlayerFaceExpressionLabel(m_override));
			if (ImGui::SmallButton("自動へ戻す")) ClearOverride();
		}
		ImGui::TextDisabled("%s", m_status.c_str());

		ImGui::SeparatorText("プレビュー（Edit 中）");
		ExpressionCombo("表示する表情", editorPreview, true);

		ImGui::SeparatorText("自動の表情");
		ImGui::Checkbox("状況に合わせて自動で変える", &autoExpression);
		ImGui::BeginDisabled(!autoExpression);
		ImGui::DragFloat("焦り顔になるゲージ", &worriedGauge, 0.005f, 0.0f, 1.0f, "%.2f");
		ImGui::DragFloat("苦しい顔になるゲージ", &painGauge, 0.005f, 0.0f, 1.0f, "%.2f");
		ImGui::Checkbox("日向にいる間は焦り顔", &worriedInSunlight);
		ImGui::DragFloat("影の端で焦る余裕", &worriedEdgeMargin, 0.005f, 0.0f, 1.0f, "%.2f");
		ImGui::DragFloat("日向を離れても焦りを保つ", &dangerHoldSeconds, 0.01f, 0.0f, 5.0f, "%.2f 秒");
		ImGui::DragFloat("着地の顔の時間", &landSeconds, 0.01f, 0.0f, 3.0f, "%.2f 秒");
		ImGui::DragFloat("びっくりする落下時間", &longFallSeconds, 0.01f, 0.0f, 30.0f, "%.2f 秒");
		ImGui::DragFloat("放置でゆったり顔", &idleRelaxSeconds, 0.1f, 0.0f, 600.0f, "%.1f 秒");
		ImGui::DragFloat("放置で眠る", &idleSleepSeconds, 0.1f, 0.0f, 600.0f, "%.1f 秒");
		ImGui::DragFloat("最低表示時間", &minHoldSeconds, 0.005f, 0.0f, 2.0f, "%.2f 秒");
		ImGui::EndDisabled();

		ImGui::SeparatorText("ちょっとした反応");
		ImGui::Checkbox("反応する###Reactions", &reactionsEnabled);
		ImGui::BeginDisabled(!reactionsEnabled || !autoExpression);
		ImGui::DragFloat("鍵を拾った（わくわく）", &keyPickupSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
		ImGui::DragFloat("鍵を使った（笑顔）", &keyUseSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
		ImGui::DragFloat("チェックポイント（笑顔）", &checkpointSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
		ImGui::DragFloat("壁にぶつかった（ぎゅっ）", &wallBumpSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
		ImGui::DragFloat("影に戻ってほっとした", &reliefSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
		ImGui::DragFloat("ほっとするゲージの下限", &reliefMinGauge, 0.005f, 0.0f, 1.0f, "%.2f");
		ImGui::TextDisabled("0 秒にすると、その反応はしません。");
		ImGui::EndDisabled();

		ImGui::SeparatorText("まばたき");
		ImGui::Checkbox("まばたきする", &blinkEnabled);
		ImGui::BeginDisabled(!blinkEnabled);
		ImGui::DragFloatRange2("間隔", &blinkIntervalMin, &blinkIntervalMax, 0.05f, 0.2f, 60.0f, "%.2f 秒", "%.2f 秒");
		ImGui::DragFloat("閉じている時間", &blinkSeconds, 0.005f, 0.02f, 1.0f, "%.2f 秒");
		ImGui::SliderFloat("2回続ける確率", &doubleBlinkChance, 0.0f, 1.0f, "%.2f");
		ImGui::EndDisabled();

		if (ImGui::TreeNode("顔パーツ・アトラス"))
		{
			ImGui::InputInt("顔パーツ番号（-1=最後）", &facePartIndex);
			ImGui::InputInt("アトラスの列", &atlasColumns);
			ImGui::InputInt("アトラスの行", &atlasRows);
			ImGui::TextWrapped(
				"顔は Gost2.gltf の顔パーツに PlayerFace_Atlas.png を貼っています。"
				"表情を描き直す時は gost/make_player_face.py を編集して実行してください。");
			ImGui::TreePop();
		}

		ImGui::TextWrapped(
			"優先順: ゲームオーバー > クリア > ノード指定 > 苦しい > 焦り > ちょっとした反応 > 着地 > ジャンプ/落下/滑空 > 放置（ゆったり→眠る） > 通常（まばたき）。"
			"汗・怒りマーク・キラキラ・Z・鼻ちょうちんは顔ではなく 2D エフェクト（sys_PlayerEmote）で出ます。"
			"NodeGraph の「Player Face」ノードで好きな表情を指定できます。");
		Sanitize();
	}
}

namespace HRGen_cmp_PlayerFace
{
	static constexpr const char* kTypeKey = ECS_COMPONENT_TYPE_KEY(cmp_PlayerFace);
	static constexpr int kOrder = 101;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Render;

	static bool Has(ECS::World& w, ECS::Entity e) { return w.Has<ECS::cmp_PlayerFace>(e); }
	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::cmp_PlayerFace>(e)) w.Emplace<ECS::cmp_PlayerFace>(e);
	}
	static void Remove(ECS::World& w, ECS::Entity e) { w.Remove<ECS::cmp_PlayerFace>(e); }
	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_PlayerFace>(e)) c->ExposeToEditor();
	}
	static bool Save(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_PlayerFace>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}
	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_PlayerFace>(e);
		if (!c) c = w.Emplace<ECS::cmp_PlayerFace>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_PlayerFace(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host, cmp_PlayerFace,
		HRGen_cmp_PlayerFace::kCategory,
		HRGen_cmp_PlayerFace::kOrder,
		&HRGen_cmp_PlayerFace::Has,
		&HRGen_cmp_PlayerFace::Add,
		&HRGen_cmp_PlayerFace::Remove,
		&HRGen_cmp_PlayerFace::Draw);

	ECS::ECSComponentFactory::Instance().RegisterRawOwned(
		HRGen_cmp_PlayerFace::kTypeKey,
		HRGen_cmp_PlayerFace::kOrder,
		ownerId,
		&HRGen_cmp_PlayerFace::Has,
		&HRGen_cmp_PlayerFace::Add,
		&HRGen_cmp_PlayerFace::Save,
		&HRGen_cmp_PlayerFace::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_PlayerFace::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_PlayerFace::kTypeKey);
		host.Log(message.c_str());
	}
	(void)scene;
}
