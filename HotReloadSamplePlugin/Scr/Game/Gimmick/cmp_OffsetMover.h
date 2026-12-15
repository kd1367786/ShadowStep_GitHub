#pragma once

#include <algorithm>
#include <cmath>
#include <string>

#include <DirectXMath.h>
#include <imgui.h>
#include <imgui_stdlib.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"
#include "Scr/Game/Gimmick/MoverMotiveVisual.h"

// 合図を受けたときだけ、決めた距離だけ動いて止まるオブジェクト。
//
// cmp_MovingWall との違いは「自分では動き出さない」こと。
// Move To End / Move To Start ノードで動かし、Reached End / Reached Start を
// 受けて次の処理へつなぐ。日向スイッチ（cmp_SolarCell）や鍵（cmp_KeyItem）から
// 扉・床・柵を動かすのはこれを使う。
//
//   [Receive SolarCell.On ] → [Move To End]    日が当たったら開く
//   [Receive SolarCell.Off] → [Move To Start]  日が陰ったら閉じる
//
// Transform のローカル位置だけを書き、cmp_Collider の Kinematic Body は
// sys_PhysicsCollider の同期でついてくる。この点も cmp_MovingWall と同じ。
namespace ECS
{
struct cmp_OffsetMover final : public ECS::IComponent
{
	enum class State : int
	{
		AtStart = 0,     // 開始位置で停止。
		MovingToEnd = 1,
		AtEnd = 2,       // 移動先で停止。
		MovingToStart = 3,
	};

	enum class EaseMode : int
	{
		Linear = 0,      // 等速。
		SmoothStep = 1,  // 端で減速。押し出しが優しい。
		Sine = 2,        // 常に加減速。
	};

	bool m_enabled = true;

	// ---- 動き ----
	// 開始位置からの移動量。
	DirectX::XMFLOAT3 m_moveOffset{ 0.0f, 3.0f, 0.0f };
	// ONなら Move Offset を自分の回転で回してから使う。
	// 斜めに置いた扉を「自分の正面へ」動かしたい時に使う。
	bool m_offsetUsesRotation = false;
	// 片道にかける秒数。距離ではなく秒で決めるので、
	// 移動量を変えても演出の尺が崩れない。
	float m_moveSeconds = 1.20f;
	int m_easeMode = static_cast<int>(EaseMode::SmoothStep);

	// ---- 戻り方 ----
	// 0より大きいと、移動先へ着いてからこの秒数で自動的に開始位置へ戻る。
	// 0なら Move To Start を受けるまで戻らない。
	float m_autoReturnSeconds = 0.0f;
	// ONにすると、一度動いたら Move To Start を無視する。開けたままの扉向け。
	bool m_latchAtEnd = false;
	// Play開始時に移動先から始める。閉じるところを見せたい時に使う。
	bool m_startAtEnd = false;

	// ---- すり抜け防止 ----
	// Player は自分の移動で床や壁を押し返す作りなので、相手が1フレームで
	// 押し返せる距離（床0.6m / 壁0.1m程度）より大きく動くと内側へ入ってすり抜ける。
	// ONにすると、動く量を細かく刻みながら、上に乗っている Player を一緒に運び、
	// 進行方向にいる Player を押し出す。形はモデルの境界ボックスで見る。
	bool m_preventTunneling = true;
	// 上に乗っている Player を一緒に運ぶ。上下にも水平にも効く。
	bool m_carryRiders = true;
	// 1回で進める最大距離。小さいほど細い床でも抜けにくいが、判定回数が増える。
	float m_maxSubstepDistance = 0.10f;
	// 境界ボックスの余白。モデルの見た目より少し大きく押したい時に上げる。
	float m_pushPadding = 0.02f;

	// ---- 成長に合わせて動く ----
	// ONにすると合図（Move To End / Start）ではなく、名前で指定した cmp_TreeGrowth の育ち具合に
	// 進行度を合わせ続ける。芽 = 開始位置、満開 = 移動先。木と同じく時刻だけで決まるので、
	// 時間を進めれば上がり、巻き戻せば下がる。枯れた木は縮むのに合わせて開始位置へ戻る。
	// 木の成長は時間操作で一気に変わることがあるため、追いかける速さは「片道の秒数」で上限を付ける
	// （乗っている Player を運びながら動くので、瞬間移動して置き去りにしない）。
	bool m_followGrowth = false;
	std::string m_growthEntityName = "成長の木";
	// 何に合わせて動くか。
	//   VisibleStage : 木の見た目がその段階のモデルへ切り替わった瞬間に、片道の秒数で移動先へ動く（既定）。
	//                  苗のうちは開始位置で待ち、枯れ木になる・巻き戻して苗へ戻ると開始位置へ戻る。
	//   Continuous   : 内部の育ち具合（0〜1）に合わせて少しずつ動く。苗の見た目のままでも動き出すので、
	//                  段階モデルを使わない木（大きさだけで育つ木）向け。
	enum class GrowthTrigger : int
	{
		VisibleStage = 0,
		Continuous = 1,
	};
	int m_growthTrigger = static_cast<int>(GrowthTrigger::VisibleStage);
	// VisibleStage 用。この段階（0 = 最初の段階）以上の見た目になったら移動先へ。-1 なら最後の段階（育ちきった木）。
	int m_growthTriggerStage = -1;
	// 育ち具合のこの範囲だけで動く。0〜1 なら芽から満開まで全部を使う。
	// 例: 0.5〜1.0 なら若木になるまでは開始位置のまま、そこから満開で移動先へ。
	float m_growthFrom = 0.0f;
	float m_growthTo = 1.0f;
	// 枯れたら開始位置へ戻す。OFFなら枯れても移動先のまま。
	bool m_growthWitherReturns = true;

	// ---- エディタ表示 ----
	// 移動先を3Dの線とマーカーで描く。
	bool m_showDestinationMarker = true;

	// ---- 動く理由の演出（見た目だけ。動き・当たり判定には影響しない。MoverMotiveVisual.h） ----
	// Play中だけ、歯車や送風機と風の筋を出し、実際の動き（速さ・向き・停止・巻き戻し）に合わせて回す。
	// 部品を作って動かすのは sys_MoverMotiveFx。
	int m_motiveVisual = static_cast<int>(MoverMotiveVisual::Style::Auto);
	float m_motiveVisualScale = 1.0f;

	// ---- 実行時状態。保存しない。 ----
	bool m_runtimeInitialized = false;
	DirectX::XMFLOAT3 m_runtimeStartPosition{ 0.0f, 0.0f, 0.0f };
	int m_runtimeState = static_cast<int>(State::AtStart);
	// 0=開始位置、1=移動先。
	float m_runtimeProgress01 = 0.0f;
	float m_runtimeAutoReturnTimer = 0.0f;
	bool m_runtimeLatched = false;
	// 到達した瞬間だけ立つ。System が Signal を出したらすぐ落とす。
	bool m_runtimeReachedEndThisFrame = false;
	bool m_runtimeReachedStartThisFrame = false;
	bool m_runtimeStartedThisFrame = false;
	// 成長に合わせて動く時の追いかける先（0〜1）。名前の引き直しを毎フレームしないよう Entity も覚える。
	float m_runtimeGrowthTarget01 = 0.0f;
	ECS::Entity m_runtimeGrowthEntity{};
	bool m_runtimeGrowthEntityResolved = false;
	// Play開始・読み込み直後の1回だけ、木の今の育ち具合へその場で合わせる（下から登ってくるのを見せない）。
	bool m_runtimeGrowthSnapped = false;
	std::string m_runtimeStatus = "未初期化";

	State GetState() const noexcept
	{
		return static_cast<State>(std::clamp(m_runtimeState, 0, 3));
	}

	bool IsAtEnd() const noexcept { return GetState() == State::AtEnd; }
	bool IsAtStart() const noexcept { return GetState() == State::AtStart; }
	bool IsMoving() const noexcept
	{
		const State s = GetState();
		return s == State::MovingToEnd || s == State::MovingToStart;
	}

	// ---- ノード / 他システムから呼ぶ操作 ----
	void MoveToEnd()
	{
		if (!m_enabled) return;
		if (GetState() == State::AtEnd || GetState() == State::MovingToEnd) return;
		m_runtimeState = static_cast<int>(State::MovingToEnd);
		m_runtimeStartedThisFrame = true;
		m_runtimeStatus = "移動先へ";
	}

	void MoveToStart()
	{
		if (!m_enabled) return;
		// ラッチ済みなら戻さない。開けたままの扉のための指定。
		if (m_latchAtEnd && m_runtimeLatched) return;
		if (GetState() == State::AtStart || GetState() == State::MovingToStart) return;
		m_runtimeState = static_cast<int>(State::MovingToStart);
		m_runtimeStartedThisFrame = true;
		m_runtimeStatus = "開始位置へ";
	}

	void Toggle()
	{
		if (IsAtEnd() || GetState() == State::MovingToEnd) MoveToStart();
		else MoveToEnd();
	}

	// 演出を挟まずその場で切り替える。ロード直後の状態合わせに使う。
	void SnapToEnd()
	{
		m_runtimeState = static_cast<int>(State::AtEnd);
		m_runtimeProgress01 = 1.0f;
		m_runtimeAutoReturnTimer = 0.0f;
		m_runtimeStatus = "移動先（即時）";
	}

	void SnapToStart()
	{
		m_runtimeState = static_cast<int>(State::AtStart);
		m_runtimeProgress01 = 0.0f;
		m_runtimeAutoReturnTimer = 0.0f;
		m_runtimeLatched = false;
		m_runtimeStatus = "開始位置（即時）";
	}

	float Ease(float t) const noexcept
	{
		t = std::clamp(std::isfinite(t) ? t : 0.0f, 0.0f, 1.0f);
		switch (static_cast<EaseMode>(std::clamp(m_easeMode, 0, 2)))
		{
		case EaseMode::SmoothStep: return t * t * (3.0f - 2.0f * t);
		case EaseMode::Sine:       return 0.5f - 0.5f * std::cos(t * 3.14159265358979323846f);
		case EaseMode::Linear:
		default:                   return t;
		}
	}

	// 進行度からローカル位置を出す。
	DirectX::XMFLOAT3 ResolveLocalPosition(
		const DirectX::XMFLOAT3& startPosition,
		const DirectX::XMFLOAT3& offset,
		float progress01) const noexcept
	{
		const float t = Ease(progress01);
		return DirectX::XMFLOAT3(
			startPosition.x + offset.x * t,
			startPosition.y + offset.y * t,
			startPosition.z + offset.z * t);
	}

	float MoveDistance() const noexcept
	{
		return std::sqrt(m_moveOffset.x * m_moveOffset.x +
						 m_moveOffset.y * m_moveOffset.y +
						 m_moveOffset.z * m_moveOffset.z);
	}

	void SanitizeValues() noexcept
	{
		auto fix = [](float value, float fallback, float lo, float hi)
		{
			if (!std::isfinite(value)) value = fallback;
			return std::clamp(value, lo, hi);
		};
		m_moveOffset.x = fix(m_moveOffset.x, 0.0f, -10000.0f, 10000.0f);
		m_moveOffset.y = fix(m_moveOffset.y, 3.0f, -10000.0f, 10000.0f);
		m_moveOffset.z = fix(m_moveOffset.z, 0.0f, -10000.0f, 10000.0f);
		m_moveSeconds = fix(m_moveSeconds, 1.2f, 0.01f, 120.0f);
		m_autoReturnSeconds = fix(m_autoReturnSeconds, 0.0f, 0.0f, 600.0f);
		m_maxSubstepDistance = fix(m_maxSubstepDistance, 0.10f, 0.01f, 2.0f);
		m_pushPadding = fix(m_pushPadding, 0.02f, 0.0f, 1.0f);
		m_growthFrom = fix(m_growthFrom, 0.0f, 0.0f, 1.0f);
		m_growthTo = fix(m_growthTo, 1.0f, 0.0f, 1.0f);
		m_growthTrigger = std::clamp(m_growthTrigger, 0, 1);
		m_growthTriggerStage = std::clamp(m_growthTriggerStage, -1, 7);
		m_easeMode = std::clamp(m_easeMode, 0, 2);
		m_motiveVisual = MoverMotiveVisual::SanitizeStyle(m_motiveVisual);
		m_motiveVisualScale = MoverMotiveVisual::SanitizeScale(m_motiveVisualScale);
		m_runtimeState = std::clamp(m_runtimeState, 0, 3);
		m_runtimeProgress01 = fix(m_runtimeProgress01, 0.0f, 0.0f, 1.0f);
		m_runtimeAutoReturnTimer = fix(m_runtimeAutoReturnTimer, 0.0f, 0.0f, 100000.0f);
	}

	void ResetRuntime() noexcept
	{
		m_runtimeInitialized = false;
		m_runtimeState = static_cast<int>(State::AtStart);
		m_runtimeProgress01 = 0.0f;
		m_runtimeAutoReturnTimer = 0.0f;
		m_runtimeLatched = false;
		m_runtimeReachedEndThisFrame = false;
		m_runtimeReachedStartThisFrame = false;
		m_runtimeStartedThisFrame = false;
		m_runtimeGrowthTarget01 = 0.0f;
		m_runtimeGrowthEntity = {};
		m_runtimeGrowthEntityResolved = false;
		m_runtimeGrowthSnapped = false;
		m_runtimeStatus = "未初期化";
	}

	void SaveData(Json& json) const override;

	void LoadData(const Json& json) override;

	void ExposeToEditor() override;
};
} // namespace ECS

// 旧ソース互換: ホットリロードの登録キーは従来の文字列名を維持する。
using cmp_OffsetMover = ECS::cmp_OffsetMover;

void Register_cmp_OffsetMover(HotReload::HostContext& host, HotReload::SceneContext& scene);
