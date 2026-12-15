#pragma once

#include "Scr/Common/Camera/TpsCamera/cmp_TpsCamera.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

// PlayerCameraはTPSカメラの互換派生。
// 挙動の本体はcmp_TpsCamera/sys_TpsCameraへ集約し、旧Sceneの保存データはそのまま読める。
namespace ECS
{
struct cmp_PlayerCamera final : public cmp_TpsCamera
{
	cmp_PlayerCamera()
	{
		m_targetMode = Target_FirstPlayerThenSelf;
		// Playerの微小な垂直変位も毎フレーム追従する。ジャンプ頂点付近でDeadZoneに
		// 引っ掛かるとCameraだけ数フレーム止まり、再開時に落下が段階的に見える。
		m_targetDeadZone = 0.0f;
		// 既存PlayerCameraはcmp_MouseCursor側でカーソル固定/非表示を管理する。
		// TPS/FPS単体の中央固定RawInputとは分け、既存Sceneの操作感と負荷を戻す。
		m_lockCursorInPlay = false;
		m_hideCursorWhileLocked = false;
		// カメラとプレイヤーの間に物が挟まらないよう、物の手前へ寄る。
		// 太い球で先読みして物が視線に近づく段階から少しずつ寄り始め、ばねでなめらかに寄って・なめらかに戻る。
		// 先読みが間に合わない時（素早く回した時など）も、視線を遮る物の向こうには残らない。
		m_collisionKeepDistanceBehindOccluders = false;
		m_collisionPullInSmoothTime = 0.10f;
		m_collisionReleaseSmoothTime = 0.50f;
		m_collisionAnticipationRadius = 0.90f;
		m_collisionRotationLookAhead = 0.25f;
	}

	~cmp_PlayerCamera() override = default;

	// ---- シースルー ----
	// プレイヤーが壁の裏などに隠れて見えなくなった時、カメラとプレイヤーの間にある物を
	// プレイヤーの周りだけ透かす。描画は RuntimeSeeThrough 経由で StandardShader が行う。
	// 隠れたかどうかは、カメラからプレイヤーの足元・胴・頭へ飛ばす3本のレイで判定する。
	bool  m_seeThroughEnabled = true;
	float m_seeThroughRadius = 1.6f;      // プレイヤーの奥行きで測った、透かす円の半径（m）
	float m_seeThroughMinAlpha = 0.12f;   // 円の中心で残す濃さ。0 で完全に抜く
	float m_seeThroughSoftness = 0.45f;   // 円の縁をぼかす幅（半径に対する比率）
	float m_seeThroughFadeIn = 6.0f;      // 隠れた時に濃さが 1 になるまでの速さ（1/秒）
	float m_seeThroughFadeOut = 3.0f;     // 見えた時に戻る速さ（1/秒）
	float m_seeThroughHoldSeconds = 0.25f; // 見えてから戻し始めるまでの猶予。境目でのちらつき防止

	// ---- 追従（3Dアクションの定番の付き方。マリオのカメラが手本） ----
	// ・横: 動き出しはプレイヤーが先に動き、カメラは少し遅れて付いてくる（画面の中心から少しずれる）。
	//       走っている間も少し遅れて付く。止まった時は短く減速して止まり、長く流れ続けない。
	//       ①動いた距離に合わせて付く点（m_followMoveLagDistance だけ遅れる）
	//       ②その点へ短い時間（m_followSettleTime）でなめらかに寄る、の二段。
	// ・縦: ジャンプ中は踏み切った地面の高さに留まり、着地してから少し間を置いて新しい高さへ合わせる。
	//       ただし高く跳びすぎた / 下へ落ちた時は、画面から外れないようにその分だけ付いていく。
	// 計算は PlayerCameraFollow（ゲーム側）。共通の TPS カメラには追従点として渡す。
	bool  m_smartFollowEnabled = true;
	float m_followMoveLagDistance = 0.60f;      // 動いた距離に合わせて付く点の遅れ（m）。止まってもこの分は戻らない
	float m_followSettleTime = 0.15f;           // その点へ寄る時間（秒）。走行中の遅れが増え、止まった時の余韻になる
	float m_followMaxHorizontalLag = 2.20f;     // 横に置いていかれる最大距離（m）
	float m_followLandingDelay = 0.10f;         // 着地してから高さを合わせ始めるまでの間（秒）
	float m_followLandingSmoothTime = 0.45f;    // 着地後に高さを合わせる速さ（秒）
	float m_followAirUpMargin = 2.20f;          // 踏み切った高さからこれ以上上がったら、上へ付いていく（m）
	float m_followAirDownMargin = 0.80f;        // 踏み切った高さからこれ以上下がったら、下へ付いていく（m）
	float m_followOutOfRangeSmoothTime = 0.12f; // 上の範囲を超えた時に付いていく速さ（秒）

	// Runtime only. 保存しない。
	bool  m_runtimeFollowValid = false;
	DirectX::SimpleMath::Vector3 m_runtimeFollowAnchor = DirectX::SimpleMath::Vector3::Zero;
	DirectX::SimpleMath::Vector3 m_runtimeFollowVelocity = DirectX::SimpleMath::Vector3::Zero; // ばねの速さ（xz: 余韻 / y: 高さ）
	DirectX::SimpleMath::Vector3 m_runtimeFollowLeash = DirectX::SimpleMath::Vector3::Zero;    // 動いた距離に合わせて付く点（xz のみ使用）
	DirectX::SimpleMath::Vector3 m_runtimeFollowPrevFeet = DirectX::SimpleMath::Vector3::Zero; // 前フレームの足元。動いた距離を測る
	float m_runtimeFollowGroundY = 0.0f;         // 最後に立っていた地面の高さ（高さを合わせる目標）
	bool  m_runtimeFollowGrounded = true;
	float m_runtimeFollowGroundedSeconds = 0.0f; // 接地してからの秒数。着地の間に使う
	float m_runtimeFollowAirSeconds = 0.0f;      // 接地が途切れてからの秒数。短い途切れを無視するのに使う
	float m_runtimeSeeThroughStrength = 0.0f;
	float m_runtimeSeeThroughHold = 0.0f;
	bool  m_runtimeSeeThroughOccluded = false;

	void ExposeToEditor() override;

	void SaveData(Json& json) const override;

	void LoadData(const Json& json) override;
};
} // namespace ECS

// 旧コード向けの型名。保存データ・HotReload登録キーは変更しません。
using cmp_PlayerCamera = ECS::cmp_PlayerCamera;

void Register_cmp_PlayerCamera(HotReload::HostContext& host, HotReload::SceneContext& scene);
