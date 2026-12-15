#pragma once

#include <cstdint>
#include <string>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

#include "Scr/Game/Player/Face/PlayerFaceAtlas.h"

// プレイヤー（ゴースト）の表情の設定と実行時の状態。
// 表情の並び・当て方は PlayerFaceAtlas.h、決め方は sys_PlayerFace.h を参照。

namespace ECS
{
struct cmp_PlayerFace final : public ECS::IComponent
{
	bool enabled = true;

	// ---- 顔パーツとアトラス ----
	// 表情を貼っているメッシュパーツの番号。-1 なら最後のパーツ（make_player_face.py は顔を最後へ足す）。
	int facePartIndex = -1;
	int atlasColumns = 4;
	int atlasRows = 4;

	// ---- 自動の表情 ----
	// OFF なら、ノードで指定した表情か通常顔だけになる。
	bool autoExpression = true;

	bool blinkEnabled = true;
	float blinkIntervalMin = 2.2f;
	float blinkIntervalMax = 5.5f;
	float blinkSeconds = 0.12f;
	// この確率で2回続けてまばたきする。
	float doubleBlinkChance = 0.2f;

	// 着地した後、ぎゅっとした顔を見せる時間。
	float landSeconds = 0.28f;
	// ジャンプで落ち始めてからこの秒数を過ぎたら、びっくり顔にする（滑空中は除く）。
	float longFallSeconds = 0.75f;
	// 止まったままこの秒数が過ぎたら、目を閉じたほっこり顔にする。0 以下で無効。
	float idleRelaxSeconds = 8.0f;
	// さらに止まったままこの秒数が過ぎたら、眠ってしまう（すやすや。Z と鼻ちょうちんは sys_PlayerEmote）。0 以下で無効。
	float idleSleepSeconds = 20.0f;

	// 消失ゲージがこの値以上なら焦り顔 / 苦しい顔。
	float worriedGauge = 0.12f;
	float painGauge = 0.55f;
	// 日向にいる間はゲージが小さくても焦り顔にする。
	bool worriedInSunlight = true;
	// 影の端（安全マージン）がこの値より小さいと焦り顔にする。0 以下で無効。
	float worriedEdgeMargin = 0.18f;
	// 日向から離れても、この秒数は焦り・苦しい顔を保つ。
	// 影の判定（GPU の問い合わせ）は結果が届かないフレームに一瞬「影」へ倒れるので、それで顔が戻らないようにする。
	// 影に入ってこの秒数が過ぎ、ゲージが実際に減り始めたら「ほっとした」顔になる。
	float dangerHoldSeconds = 0.45f;

	// ---- ちょっとした反応（一瞬だけ見せる顔）----
	// 危険（焦り・苦しい）より弱く、着地・ジャンプより強い。
	bool reactionsEnabled = true;
	float keyPickupSeconds = 0.9f;     // 鍵を拾った → わくわく
	float keyUseSeconds = 1.1f;        // 鍵を使った → 笑顔
	float checkpointSeconds = 1.1f;    // チェックポイントを有効にした → 笑顔
	float wallBumpSeconds = 0.32f;     // 壁にぶつかった → ぎゅっ
	float reliefSeconds = 0.9f;        // 日向から影へ戻ってほっとした → ほっこり
	// これ以上ゲージが溜まっていた時だけ「ほっとした」顔にする。
	float reliefMinGauge = 0.05f;

	// 表情が細かく行ったり来たりしないよう、切り替わってから最低この秒数は保つ（ゲームオーバー・クリア・ノード指定は即時）。
	float minHoldSeconds = 0.15f;

	// Edit 中に Inspector で見るための表情。-1 なら通常顔。保存しない。
	int editorPreview = -1;

	// ---- 実行時（保存しない）----
	PlayerFaceExpression m_current = PlayerFaceExpression::Normal;
	PlayerFaceExpression m_auto = PlayerFaceExpression::Normal;
	float m_currentSeconds = 0.0f;

	bool m_overrideActive = false;
	PlayerFaceExpression m_override = PlayerFaceExpression::Normal;
	// 0 以下なら、自動へ戻す指示が来るまでずっと。
	float m_overrideRemaining = 0.0f;
	// ゲームオーバー・クリアの顔より優先するか。
	bool m_overrideBeatsResult = false;

	float m_blinkTimer = 3.0f;
	float m_blinkRemaining = 0.0f;
	bool m_blinkQueued = false;
	uint32_t m_random = 0x9E3779B9u;

	bool m_stateInitialized = false;
	int m_prevActionState = 0;
	float m_landRemaining = 0.0f;
	float m_fallSeconds = 0.0f;
	float m_idleSeconds = 0.0f;

	// ちょっとした反応。新しい反応が来たら上書きする。
	PlayerFaceExpression m_reaction = PlayerFaceExpression::Normal;
	float m_reactionRemaining = 0.0f;
	// 反応のきっかけを見張るための前回の値。最初の1フレームはきっかけにしない（シーン開始時の状態で反応しない）。
	bool m_watchInitialized = false;
	int m_prevKeysHeld = 0;
	int m_prevKeysUsed = 0;
	uint64_t m_prevCheckpointRevision = 0;
	bool m_prevCheckpointValid = false;
	bool m_prevHitWall = false;
	bool m_prevInSun = false;
	float m_prevGauge = 0.0f;

	// 危険の続き具合（日向・ゲージの増減。一瞬の判定の揺れは無視する）
	bool m_exposureInitialized = false;
	float m_rateGauge = 0.0f;       // ゲージの増え方を測るための前回の値
	float m_gaugeRate = 0.0f;       // ゲージの増え方（1秒あたり。なめらかにしたもの）
	float m_sunSeconds = 0.0f;      // 日向に続けている秒数
	float m_shadeSeconds = 0.0f;    // 影に続けている秒数
	float m_dangerHold = 0.0f;      // 焦り・苦しい顔を保つ残り秒
	bool m_reliefArmed = false;     // 日向でゲージが溜まった（影に戻ったら「ほっとした」顔にする）

	void React(PlayerFaceExpression e, float seconds) noexcept
	{
		if (seconds <= 0.0f) return;
		m_reaction = e;
		m_reactionRemaining = seconds;
	}

	// 最後に適用したモデルとセル。モデルが読み直されたら当て直す。
	const void* m_appliedModel = nullptr;
	int m_appliedPart = -1;
	int m_appliedCell = -1;
	std::string m_status = "未適用";

	void SetOverride(PlayerFaceExpression e, float seconds, bool beatsResult = false) noexcept
	{
		m_overrideActive = true;
		m_override = e;
		m_overrideRemaining = seconds;
		m_overrideBeatsResult = beatsResult;
	}

	void ClearOverride() noexcept
	{
		m_overrideActive = false;
		m_overrideRemaining = 0.0f;
		m_overrideBeatsResult = false;
	}

	void ResetRuntime() noexcept;
	void Sanitize();

	void SaveData(Json& json) const override;
	void LoadData(const Json& json) override;
	void ExposeToEditor() override;
};
} // namespace ECS

using cmp_PlayerFace = ECS::cmp_PlayerFace;

void Register_cmp_PlayerFace(HotReload::HostContext& host, HotReload::SceneContext& scene);
