#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

#include <DirectXMath.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"
#include "Scr/Game/Gimmick/MoverMotiveVisual.h"

// 決められた区間を往復する物理の壁 / 床。
//
// Play開始時の位置を基準に、Move Offset の分だけ動く。Transformを動かすだけで、
// cmp_Collider の Kinematic Body が sys_PhysicsCollider の同期でついてくる。
// Kinematic は重力で落ちず Dynamic を押せるので、Playerを押し戻す壁・乗れる床・
// 潰しギミックのどれにも同じ設定で使える。
//
// 時間操作との関係:
// - 加速中は System が受け取る dt が倍率込みなので、そのまま速く動く。
// - 巻き戻し中は sys_MovingWall が停止し、sys_TimeControl が記録した
//   Transform と m_runtimeCycleSeconds を書き戻す。往復の位相ごと過去へ戻る。
namespace ECS
{
struct cmp_MovingWall final : public ECS::IComponent
{
	enum class LoopMode : int
	{
		PingPong = 0,  // 端まで行ったら戻る。壁・床はこれが基本。
		Loop = 1,      // 端まで行ったら開始位置へ瞬間移動してやり直す。
		Once = 2,      // 端まで行ったら止まる。
	};

	enum class EaseMode : int
	{
		Linear = 0,      // 等速。タイミングは読みやすいが機械的。
		SmoothStep = 1,  // 端で減速。押し出しが優しくなる。
		Sine = 2,        // 常に加減速。振り子のような動き。
	};

	bool m_enabled = true;

	// ---- 動き ----
	// 開始位置からの移動量。既定はZ方向へ4m。
	DirectX::XMFLOAT3 m_moveOffset{ 0.0f, 0.0f, 4.0f };
	// ONなら Move Offset を自分のY回転で回してから使う。
	// 斜めに置いた壁を「自分の正面方向へ」動かしたい時に使う。
	bool m_offsetUsesRotation = false;
	float m_moveSpeed = 2.0f;
	int m_loopMode = static_cast<int>(LoopMode::PingPong);
	int m_easeMode = static_cast<int>(EaseMode::SmoothStep);
	float m_waitAtStartSeconds = 0.6f;
	float m_waitAtEndSeconds = 0.6f;
	// Play開始からこの秒数は動かない。
	float m_startDelaySeconds = 0.0f;
	// 往復のどこから始めるか。0=開始位置、0.5=だいたい逆位相。
	// 同じ設定の壁を並べる時、ここだけ変えると互い違いに動く。
	float m_startPhase01 = 0.0f;

	// ---- 拍子（等間隔に右・左・右・左と動く） ----
	// ONなら速度と待ち時間の代わりに、片道ごとに同じ長さ（拍）を使う。拍の頭で動き出し、
	// 拍の Move Ratio の間で移動し終え、残りは端で待つ。どの壁も Play 開始から同じ拍で数えるので、
	// 同じ拍の壁はそろって動く（開始位相 0.5 で逆向き）。加速中は拍も速くなる。
	bool m_useBeat = true;
	float m_beatSeconds = 2.0f;
	float m_beatMoveRatio = 0.55f;

	// ---- 乗っている Player（cmp_OffsetMover と同じ） ----
	bool m_carryRiders = true;
	float m_maxSubstepDistance = 0.10f;
	float m_pushPadding = 0.02f;

	// ---- エディタ表示 / 操作。実行そのものには影響しない。 ----
	// 移動経路を3Dの線で描く。選択していない壁も出るので、ステージ全体の
	// 動きを俯瞰したい時に使う。
	bool m_showPathInEditor = true;
	// 選択中の壁の「移動先」をGame Viewへ出す。到達位置と、そこでの大きさが分かる。
	bool m_showDestinationMarker = true;
	// 移動先をGizmoで直接動かす。ONの間は本体のTransform Gizmoを抑制する。
	// Alt+M で本体側のGizmoと往復できる。
	bool m_editDestinationInViewport = true;

	// ---- 動く理由の演出（見た目だけ。動き・当たり判定には影響しない。MoverMotiveVisual.h） ----
	// Play中だけ、歯車や送風機と風の筋を出し、実際の動き（速さ・向き・停止・巻き戻し）に合わせて回す。
	// 部品を作って動かすのは sys_MoverMotiveFx。
	int m_motiveVisual = static_cast<int>(MoverMotiveVisual::Style::Auto);
	float m_motiveVisualScale = 1.0f;

	// ---- 実行時状態。保存しない。 ----
	bool m_runtimeInitialized = false;
	// Play開始時のローカル位置。Editorへ戻る時にここへ復元する。
	DirectX::XMFLOAT3 m_runtimeStartPosition{ 0.0f, 0.0f, 0.0f };
	// 1サイクル内の経過秒。巻き戻しはこの1つの値を戻せば位相ごと復元できる。
	float m_runtimeCycleSeconds = 0.0f;
	float m_runtimeProgress01 = 0.0f;
	bool m_runtimeWaiting = false;
	bool m_runtimeFinished = false;
	std::string m_runtimeStatus = "未初期化";

	// Editor only. 保存しない。Gizmoが Game View の入力を握っているか。
	bool m_runtimeDestinationGizmoActive = false;
	// Inspectorのボタンから立てる要求。World座標が要る処理は sys_MovingWall 側で実行する。
	bool m_editorRequestSwapStartAndDestination = false;

	static bool IsFinite3(const DirectX::XMFLOAT3& v) noexcept
	{
		return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
	}

	float MoveDistance() const noexcept
	{
		return std::sqrt(m_moveOffset.x * m_moveOffset.x +
						 m_moveOffset.y * m_moveOffset.y +
						 m_moveOffset.z * m_moveOffset.z);
	}

	// 片道にかかる秒数。距離0や速度0でも0除算しない。
	float TravelSeconds() const noexcept
	{
		const float distance = MoveDistance();
		if (distance <= 1.0e-4f) return 0.0f;
		return distance / (std::max)(0.01f, m_moveSpeed);
	}

	// 実際に使う片道の移動秒数と、両端の待ち秒数（拍子のONで切り替わる）。
	float EffectiveTravelSeconds() const noexcept
	{
		if (MoveDistance() <= 1.0e-4f) return 0.0f;
		if (m_useBeat) return m_beatSeconds * m_beatMoveRatio;
		return TravelSeconds();
	}
	float EffectiveWaitAtStart() const noexcept
	{
		return m_useBeat ? m_beatSeconds - EffectiveTravelSeconds() : m_waitAtStartSeconds;
	}
	float EffectiveWaitAtEnd() const noexcept
	{
		return m_useBeat ? m_beatSeconds - EffectiveTravelSeconds() : m_waitAtEndSeconds;
	}

	// 1往復（またはLoop/Onceの1周）にかかる秒数。
	float CycleSeconds() const noexcept
	{
		const float travel = EffectiveTravelSeconds();
		const float base = EffectiveWaitAtStart() + travel + EffectiveWaitAtEnd();
		if (static_cast<LoopMode>(m_loopMode) == LoopMode::PingPong) return base + travel;
		return base;
	}

	void SanitizeValues() noexcept
	{
		auto fix = [](float value, float fallback, float lo, float hi)
		{
			if (!std::isfinite(value)) value = fallback;
			return std::clamp(value, lo, hi);
		};

		if (!IsFinite3(m_moveOffset)) m_moveOffset = { 0.0f, 0.0f, 4.0f };
		m_moveSpeed = fix(m_moveSpeed, 2.0f, 0.01f, 100.0f);
		m_loopMode = std::clamp(m_loopMode, 0, 2);
		m_easeMode = std::clamp(m_easeMode, 0, 2);
		m_waitAtStartSeconds = fix(m_waitAtStartSeconds, 0.6f, 0.0f, 60.0f);
		m_waitAtEndSeconds = fix(m_waitAtEndSeconds, 0.6f, 0.0f, 60.0f);
		m_startDelaySeconds = fix(m_startDelaySeconds, 0.0f, 0.0f, 60.0f);
		m_startPhase01 = fix(m_startPhase01, 0.0f, 0.0f, 1.0f);
		m_beatSeconds = fix(m_beatSeconds, 2.0f, 0.1f, 60.0f);
		m_beatMoveRatio = fix(m_beatMoveRatio, 0.55f, 0.05f, 1.0f);
		m_maxSubstepDistance = fix(m_maxSubstepDistance, 0.10f, 0.01f, 2.0f);
		m_pushPadding = fix(m_pushPadding, 0.02f, 0.0f, 1.0f);
		m_motiveVisual = MoverMotiveVisual::SanitizeStyle(m_motiveVisual);
		m_motiveVisualScale = MoverMotiveVisual::SanitizeScale(m_motiveVisualScale);
		if (!IsFinite3(m_runtimeStartPosition)) m_runtimeStartPosition = { 0.0f, 0.0f, 0.0f };
		if (!std::isfinite(m_runtimeCycleSeconds)) m_runtimeCycleSeconds = 0.0f;
		if (!std::isfinite(m_runtimeProgress01)) m_runtimeProgress01 = 0.0f;
	}

	void ResetRuntimeState() noexcept
	{
		m_runtimeInitialized = false;
		m_runtimeStartPosition = { 0.0f, 0.0f, 0.0f };
		m_runtimeCycleSeconds = 0.0f;
		m_runtimeProgress01 = 0.0f;
		m_runtimeWaiting = false;
		m_runtimeFinished = false;
		m_runtimeStatus = "未初期化";
		m_runtimeDestinationGizmoActive = false;
		m_editorRequestSwapStartAndDestination = false;
	}

	static float ApplyEase(float t, int easeMode) noexcept
	{
		t = std::clamp(t, 0.0f, 1.0f);
		switch (static_cast<EaseMode>(std::clamp(easeMode, 0, 2)))
		{
		case EaseMode::SmoothStep: return t * t * (3.0f - 2.0f * t);
		case EaseMode::Sine:       return 0.5f - 0.5f * std::cos(t * 3.14159265358979323846f);
		case EaseMode::Linear:
		default:                   return t;
		}
	}

	// サイクル内の経過秒から、開始位置(0)～終点(1)の進行度を作る。
	// 待ち時間もこの1関数に閉じ込め、実行と編集プレビューで同じ形を使う。
	float EvaluateProgress(float cycleSeconds, bool& outWaiting, bool& outFinished) const noexcept
	{
		outWaiting = false;
		outFinished = false;

		const float travel = EffectiveTravelSeconds();
		if (travel <= 0.0f)
		{
			outWaiting = true;
			return 0.0f;
		}

		const float toEndStart = EffectiveWaitAtStart();
		const float toEndFinish = toEndStart + travel;
		const float waitEndFinish = toEndFinish + EffectiveWaitAtEnd();

		if (cycleSeconds < toEndStart)
		{
			outWaiting = true;
			return 0.0f;
		}
		if (cycleSeconds < toEndFinish)
		{
			return ApplyEase((cycleSeconds - toEndStart) / travel, m_easeMode);
		}
		if (cycleSeconds < waitEndFinish)
		{
			outWaiting = true;
			outFinished = (static_cast<LoopMode>(m_loopMode) == LoopMode::Once);
			return 1.0f;
		}

		if (static_cast<LoopMode>(m_loopMode) == LoopMode::PingPong)
		{
			return ApplyEase(1.0f - (cycleSeconds - waitEndFinish) / travel, m_easeMode);
		}

		outWaiting = true;
		outFinished = (static_cast<LoopMode>(m_loopMode) == LoopMode::Once);
		return 1.0f;
	}

	// 進行度から実際のローカル位置を作る。Editorのパス表示でも同じ関数を使う。
	DirectX::XMFLOAT3 ResolveLocalPosition(const DirectX::XMFLOAT3& startPosition,
		const DirectX::XMFLOAT3& worldOffset, float progress01) const noexcept
	{
		const float t = std::clamp(progress01, 0.0f, 1.0f);
		return {
			startPosition.x + worldOffset.x * t,
			startPosition.y + worldOffset.y * t,
			startPosition.z + worldOffset.z * t,
		};
	}

	void ExposeToEditor() override;
	void SaveData(Json& json) const override;
	void LoadData(const Json& json) override;
};
} // namespace ECS

// 旧コード向けの型名。保存データ・HotReload登録キーは変更しません。
using cmp_MovingWall = ECS::cmp_MovingWall;

void Register_cmp_MovingWall(HotReload::HostContext& host, HotReload::SceneContext& scene);
