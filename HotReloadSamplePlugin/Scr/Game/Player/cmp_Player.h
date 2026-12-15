#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <DirectXMath.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"
#include "Framework/Physics/PhysicsTypes.h"
#include "Framework/Platform/Win32FileDialog.h"

class ModelData;

enum class PlayerActionState : uint8_t
{
	Wait = 0,
	Walk = 1,
	Jump = 2,
};

inline const char* PlayerActionStateToString(PlayerActionState state)
{
	switch (state)
	{
	case PlayerActionState::Wait: return "Wait";
	case PlayerActionState::Walk: return "Walk";
	case PlayerActionState::Jump: return "Jump";
	default: return "Unknown";
	}
}

namespace ECS
{
struct cmp_Player final : public ECS::IComponent
{
	// 移動速度。
	float m_moveSpeed = 5.f;

	// ジャンプ力。
	float m_jumpPower = 10.f;
	// Legacy serialized jump-profile fields. Runtime movement uses a standard ballistic jump:
	// jumpPower is the initial Y velocity and m_gravity is applied continuously every substep.
	float m_jumpRiseGravityScale = 1.0f;
	float m_jumpApexGravityScale = 1.0f;
	float m_jumpFallGravityScale = 1.0f;
	float m_jumpApexVelocityRange = 0.0f;
	float m_jumpFallSpeedLimit = -35.0f;

	// プレイヤー専用の接地・落下制御。
	// 足元レイ1本で地面を確認し、Y軸カプセルCastで移動先の衝突を調べる。
	bool m_characterControllerEnabled = true;
	bool m_inputMoveEnabled = true;
	// WASD入力をPlayerCameraの水平向き基準に変換する。
	// true: W=カメラ前方 / S=カメラ後方 / A,D=カメラ左右。
	bool m_cameraRelativeMove = true;
	// 移動中だけ、モデルの向きを移動方向へ合わせる。
	bool m_rotateToMoveDirection = true;
	// trueなら進行方向へ即座に向かず、指定速度で徐々に回転する。
	bool m_smoothRotateToMoveDirection = true;
	// 進行方向へ向く速さ。大きいほど素早く向く。0以下なら即時回転。
	float m_rotateToMoveDirectionSpeedDeg = 540.0f;
	// この角度以下の差は直接合わせ、細かい揺れを防ぐ。
	float m_rotateToMoveDirectionSnapAngleDeg = 0.5f;
	// モデルの正面が+Zではない場合に補正する角度。
	// このプロジェクトのプレイヤーモデルは実表示が逆向きなので、sys_Player側で180度補正したうえでこの値を足す。
	float m_modelForwardYawOffsetDeg = 0.0f;
	bool m_useFootPositionAsOrigin = true;
	float m_capsuleRadius = 0.35f;
	float m_capsuleHeight = 1.10f;          // Bullet規約の円柱部分の高さ。全高は height + radius * 2。
	float m_capsuleSkinWidth = 0.035f;

	// ノード用の登録Collider。cmp_Playerは移動をCapsuleCastで行うため、
	// 通常はPhysicsWorld内に「Player本体の常時Trigger」が無い。
	// ONにすると軽いTrigger Capsuleを登録し、Collision CueからPlayerとして判定できる。
	bool m_registerNodeCollider = true;
	uint16_t m_nodeCollisionGroup = static_cast<uint16_t>(Physics::CollisionGroup::Trigger);
	uint16_t m_nodeCollisionMask = static_cast<uint16_t>(Physics::CollisionGroup::All);
	uint32_t m_nodeCollisionTypeMask = static_cast<uint32_t>(Physics::CollisionType::Player);

	float m_stepHeight = 0.32f;
	float m_groundSnapDistance = 0.16f;
	float m_groundRayUpOffset = 0.18f;
	// Scene/JSONロード直後はTerrain・Model Mesh ColliderのRuntime生成が数フレーム遅れる場合がある。
	// 生成完了前に重力を開始すると開始地点から地形下へ落ちるため、床候補のRuntimeを待ってから動かす。
	bool m_waitForGroundColliderRuntime = true;
	float m_initialGroundSearchDistance = 4.0f;
	float m_groundRuntimeCheckIntervalSeconds = 0.10f;
	float m_maxSlopeAngleDeg = 45.0f;
	float m_gravity = -24.0f;
	float m_terminalFallSpeed = -80.0f;
	float m_airControl = 0.45f;

	// ---- 浮遊感（ゴーストらしい動き）----
	// 計算は Movement/PlayerFloatMotion。OFFなら従来の一定重力・即時の横移動に戻る。
	bool  m_floatEnabled = true;
	// ジャンプの頂点付近（縦の速さがこの範囲）では重力を弱め、ふわっと滞空させる。
	// 頂点の範囲は変えずに重力だけ弱めているので、届く高さはほとんど変わらない（+8cm程度）。
	float m_floatApexVelocityRange = 2.4f;
	float m_floatApexGravityScale = 0.32f;
	// 落下中の重力の倍率と、落下の最高速度（この速さへなめらかに近づき、超えない）。
	float m_floatFallGravityScale = 0.58f;
	float m_floatFallSpeedLimit = -10.0f;
	// 落下中にジャンプボタンを押し続けると、ゆっくり降りる（滑空）。続けられる秒数に上限がある。
	bool  m_floatGlideEnabled = true;
	float m_floatGlideFallSpeed = -2.4f;
	float m_floatGlideMaxSeconds = 1.2f;
	// 横移動の慣性。目標の速さへ寄るまでの秒数（入力あり）と、止まるまでの秒数（入力なし）。
	// 空中は長めにして、手を離してもふわっと流れるようにする。最高速度は従来と同じ。
	float m_floatGroundAccelSeconds = 0.07f;
	float m_floatGroundDecelSeconds = 0.10f;
	float m_floatAirAccelSeconds = 0.25f;
	float m_floatAirDecelSeconds = 0.95f;

	// Player移動用カプセルが衝突対象にするGroup。
	// 「当たり判定だけ」は Trigger なので、初期状態でも壁として止まれるよう Trigger も含める。
	uint16_t m_characterCollisionMask =
		static_cast<uint16_t>(Physics::CollisionGroup::Default) |
		static_cast<uint16_t>(Physics::CollisionGroup::Static) |
		static_cast<uint16_t>(Physics::CollisionGroup::Trigger);

	// Playerの移動・押し出しが壁として扱うCollisionType。
	// Event/Sensor/Player等を含めると、ノード用Triggerやステージポイントで
	// 入力なしでも押し出されて動くため、床・通常壁・押し出し用Bumpに限定する。
	uint32_t m_characterBlockTypeMask =
		static_cast<uint32_t>(Physics::CollisionType::Default) |
		static_cast<uint32_t>(Physics::CollisionType::Ground) |
		static_cast<uint32_t>(Physics::CollisionType::Bump);

	// 足元レイが地面として扱うCollisionType。
	// 初期値は通常の床タグだけに絞る。Sensor/Damage/Eventまで床扱いすると、空中で吸い付く原因になる。
	uint32_t m_groundTypeMask =
		static_cast<uint32_t>(Physics::CollisionType::Ground) |
		static_cast<uint32_t>(Physics::CollisionType::Default);

	// 接地スナップ安定化。
	// Raycastのhit.point.yが三角形境界やBullet精度で微小に揺れても、静止中のTPSカメラへ伝播させない。
	bool m_stabilizeGroundSnap = true;
	float m_groundSnapStableEpsilon = 0.004f;

	// ---- 消失ゲージ設定（保存する）----
	// 日向で増加、影で減少。1.0f でゲームオーバー。
	float m_disappearanceIncreaseSpeed = 0.25f;
	float m_disappearanceDecreaseSpeed = 0.5f;

	// ---- 行動ステート設定（保存する）----
	bool m_actionStateNodeSignalEnabled = true;


	// ---- 実行時状態（保存しない）----
	bool m_grounded = false;
	bool m_groundInitialized = false;
	bool m_groundRuntimeReadyCached = false;
	bool m_groundRuntimeEverReady = false;
	uint64_t m_groundRuntimePhysicsEpoch = 0;
	float m_groundRuntimeCheckTimer = 0.0f;
	// Runtime only. If async ground BVH creation overlaps gameplay, gravity must keep advancing.
	// The start foot height is retained only so a floor crossed before the BVH became queryable
	// can be recovered exactly when collision comes online.
	bool m_groundRuntimeBallisticFallbackActive = false;
	float m_groundRuntimeBallisticStartFootY = 0.0f;
	// Runtime only. ステージ開始（初回・リトライ）で地面のColliderがまだ無い間、その場で待った秒数。
	// 待たずに落とすと、地面より先に落下死判定へ入って倒れ、リトライのたびに同じ事が起きて抜けられなくなる。
	float m_groundRuntimeSpawnHoldSeconds = 0.0f;
	bool m_hitWall = false;
	DirectX::XMFLOAT3 m_groundNormal{ 0.0f, 1.0f, 0.0f };
	DirectX::XMFLOAT3 m_wallNormal{ 0.0f, 0.0f, 0.0f };
	float m_wallContactTimer = 0.0f;
	float m_verticalVelocity = 0.0f;
	// Runtime only. 浮遊感の横の慣性（XZ、m/秒）と滑空の状態。
	DirectX::XMFLOAT3 m_runtimeHorizontalVelocity{ 0.0f, 0.0f, 0.0f };
	bool m_runtimeGliding = false;
	float m_runtimeGlideSeconds = 0.0f;
	bool m_jumpGravityProfileActive = false; // Runtime only. Authored jump in progress; retained name for source compatibility.
	float m_jumpAirTimeSeconds = 0.0f; // Runtime only. Prevents broad ground probes from ending a jump early.
	float m_jumpDescendingTimeSeconds = 0.0f; // Runtime only. Used only by exact downward-crossing landing.
	float m_lastGroundHitDistance = -1.0f;
	bool m_stableGroundYValid = false;
	float m_stableGroundY = 0.0f;
	// Runtime only. 今立っている床の Collider（Bullet の user ポインタ）。比べるだけで中身は読まない。
	// 動く床が「この Player は自分に乗っている」と判断するのに使う。モデルの境界ボックスだけで見ると、
	// 見た目と Collider がずれた床では乗っているのに運ばれず、床だけが先に動いてめり込んでいた。
	void* m_runtimeGroundUser = nullptr;
	// Runtime only. このフレーム、動く床・壁に運ばれた / 押された。
	// Controller は入力なし・接地中でも壁めり込みの解消を行う（運ばれて壁へ入ったままにしない）。
	bool m_runtimeMovedByMover = false;

	// Runtime diagnostics for the character controller (not serialized).
	// Landing mode: 0=None, 1=bounded airborne crossing, 2=grounded settle snap.
	float m_debugControllerFrameStartY = 0.0f;
	float m_debugControllerFrameEndY = 0.0f;
	float m_debugAuthorizedMinY = 0.0f;
	float m_debugVerticalSimulationDt = 0.0f;
	float m_debugVerticalAcceleration = 0.0f;
	float m_debugVerticalMoveY = 0.0f;
	bool m_debugAirborneVerticalGuardTriggered = false;
	// 床・坂・壁に埋まって外へ出した回数（Play 中の累計。確認用）。
	int m_debugEmbeddedRecoveryCount = 0;
	int m_debugLastLandingMode = 0;

	PlayerActionState m_actionState = PlayerActionState::Wait;
	PlayerActionState m_lastActionState = PlayerActionState::Wait;
	bool m_actionStateInitialized = false;
	bool m_actionStateChanged = false;

	bool m_goal = false;   // sys_Goal がGoal接触時に true にする
	// クリアの合図（Player State.Clear.Enter）を出したか。Runtime only。
	// m_goal の間は毎フレーム同じ分岐を通るので、合図は入った1回だけにする（クリアの音が鳴り直し続けていた）。
	bool m_runtimeClearSignalSent = false;
	bool m_shadow = true;  // sys_Player が毎フレーム更新。true=影の中 / false=日向

	float m_disappearanceGauge = 0.0f;  // UI 表示用 0.0f〜1.0f
	bool m_gameOver = false;

	// 影判定を行う。
	bool m_shadowCheckEnabled = true;

	// 描画が使っているシャドウマップを引いて影判定する。
	//
	// ON（既定）: GPU に問い合わせる。遮蔽物は「描画されたメッシュ」なので、
	//   Collider の無い装飾物・地形ディテール・アルファテストの葉なども正しく影になる。
	//   ライトを何灯増やしても判定コストは1ディスパッチのまま。
	//   ただし結果は数フレーム遅れる（消滅ゲージは秒単位なので実用上問題にならない）。
	//
	// OFF: 従来の物理レイキャスト。即時だが Collider を持つ物しか遮蔽できないため、
	//   見た目が日陰でも日向判定になることがある。
	bool m_shadowUseShadowMapQuery = true;
	// シャドウマップ判定のしきい値。この値より明るければ日向とみなす。
	// 描画の影の濃さ(gShadowStrength)を通した後の値なので、0.5前後が目安。
	float m_shadowMapQueryLitThreshold = 0.5f;
	// シャドウマップからこの点の遮蔽率を読めたか。Inspector 確認用。
	// 結果が届いていない間と、どのカスケードにも入っていない間は false。
	bool m_shadowMapQueryResultValid = false;
	float m_shadowMapQuerySunVisibility = 1.0f;
	float m_shadowMapQueryOtherLightVisibility = 0.0f;
	// RuntimeShadowQuery::Push が返した先頭の添字。保存しない。
	uint32_t m_shadowQueryIndex = UINT32_MAX;

	// --- 安全マージン ---
	// 中心1点だけだと「影の中か否か」しか分からず、境界がどれだけ近いかも
	// どちらへ逃げれば安全かも分からない。周囲もまとめて問い合わせて、
	// 段階的な警告と逃げる方向を出せるようにする。
	// 判定パスは64点まで同じコストなので、点数を増やしても実質タダ。
	//
	// 周囲サンプルの半径。境界の接近を感じ取るため中心判定より広めに取る。
	float m_shadowMarginSampleRadius = 1.2f;
	// 0=境界ぎりぎり / 1=完全に影の奥。UIの段階警告に使う。
	float m_shadowSafetyMargin = 1.0f;
	// 最も影が深い方向（XZ、正規化済み）。危険時の誘導表示に使う。
	DirectX::XMFLOAT2 m_shadowSafestDirection{ 0.0f, 0.0f };
	bool m_shadowSafestDirectionValid = false;
	// 境界上で日向/影がぱたぱた切り替わるのを防ぐ。
	// 一度影と判定したら、この分だけ明るくならないと日向へ戻さない。
	float m_shadowLitHysteresis = 0.08f;

	// --- 安全境界の表示 ---
	// 太陽が動くと影も動くので、どこまでが安全なのかが分からなくなる。
	// プレイヤーの周囲の地面を「影＝安全 / 日向＝危険」で塗り分けて見せる。
	// 判定と同じ ComputeShadow を使うので、見えている境界がそのまま安全境界になる。
	bool m_shadowSafeZoneOverlayEnabled = true;
	float m_shadowSafeZoneOverlayRadius = 12.0f;
	// 境界の帯の幅（遮蔽率の単位）。この幅の中だけを濃く塗る。
	// 全面を塗ると画面全体が色被りして、肝心の境界が読めなくなる。
	float m_shadowSafeZoneBandWidth = 0.22f;
	// 帯から離れた場所に残す塗りの割合。0で境界付近だけ塗る。
	float m_shadowSafeZoneFarFillRatio = 0.0f;
	// 安全側（影）の色。
	DirectX::XMFLOAT4 m_shadowSafeZoneSafeColor{ 0.25f, 0.60f, 1.00f, 0.10f };
	// 危険側（日向）の色。
	DirectX::XMFLOAT4 m_shadowSafeZoneDangerColor{ 1.00f, 0.55f, 0.10f, 0.12f };
	// 境界線の色。ここが「セーフの端」。塗りを薄くしてもこの線は残る。
	DirectX::XMFLOAT4 m_shadowSafeZoneEdgeColor{ 1.00f, 0.92f, 0.50f, 0.85f };

	// 判定する高さ（足元から）。地面に見えている影と判定を合わせるため、足元の近くで見る。
	// 高くすると、太陽が斜めの時に「地面の影の端」と「判定の影の端」がずれる
	// （0.9m だと約1.2m ずれ、影の上に立っているのに日向判定になった）。
	float m_shadowRayHeightOffset = 0.25f;

	// 自分自身のコライダー内からレイが始まらないように、太陽方向へ少しずらす。
	float m_shadowRayStartOffset = 0.25f;

	// 太陽方向へ確認する最大距離。遠すぎる遮蔽物を拾う場合は小さくする。
	float m_shadowRayDistance = 120.0f;

	// 中央1本だけだと細い壁や判定位置ずれで外れるため、中心+周囲4点も確認する。
	bool m_shadowUseMultiSample = true;
	float m_shadowRaySampleRadius = 0.35f;
	// 地形端で周囲1本だけが掠った場合を安全判定にしない。5点時は0.60で3点以上を要求する。
	float m_shadowRequiredBlockedSampleRatio = 0.60f;

	// 影を作る対象のCollisionGroup。
	// 前回はTriggerを除外していたため、「当たり判定だけ」で置いた床・壁・影用Colliderを拾えなかった。
	uint16_t m_shadowCollisionMask =
		static_cast<uint16_t>(Physics::CollisionGroup::Default) |
		static_cast<uint16_t>(Physics::CollisionGroup::Static) |
		static_cast<uint16_t>(Physics::CollisionGroup::Trigger);

	// 影を作る対象のCollisionType。基本は全部対象にする。
	uint32_t m_shadowTypeMask = static_cast<uint32_t>(Physics::CollisionType::All);

	// 影を落とすライトすべてを判定に使う。
	// OFFなら従来どおり主平行光（太陽）1方向だけを見る。
	// ONのときは、影を落とす全ライトから遮蔽されている場所だけが「影の中」になる。
	// 描画で影が出ないライト（castVisualShadowがOFF）は判定にも入らないため、
	// 見た目と判定が食い違わない。
	bool m_shadowConsiderAllLights = true;
	// 判定に使ったライトの本数と、そのうち遮蔽されていた本数。Inspector確認用。
	int m_shadowLightRayCount = 0;
	int m_shadowBlockedLightCount = 0;

	// 太陽が地平線より下に近い場合は、直射日光がない扱いで shadow=true にする。
	bool m_shadowTreatNightAsShadow = true;
	float m_shadowSunHeightThreshold = -0.03f;

	// Game Light Emitter / Shadow Zone を太陽判定へ統合する。
	bool m_gameplayLightingZonesEnabled = true;

	// デバッグ表示用。最後に遮蔽物へ当たった距離。未ヒットなら -1。
	float m_shadowHitDistance = -1.0f;
	int m_shadowBlockedSamples = 0;
	int m_shadowTotalSamples = 0;

	// Game Light / Shadow Zone のRuntime状態。保存しない。
	bool m_inSafeZone = false;
	bool m_inDangerZone = false;
	bool m_prevInSafeZone = false;
	bool m_prevInDangerZone = false;
	int m_activeGameLightCount = 0;
	int m_blockedGameLightCount = 0;
	int m_activeShadowZoneCount = 0;
	int m_lightingZonePriority = 0;
	float m_gameLightDamageSpeed = 0.0f;
	float m_gameLightExposure = 0.0f;
	// Runtime only: cmp_TimeControllerの共通夜判定をPlayer側へ反映した状態。
	// EngineCoreやsys_TimeControl本体へPlayer依存を持たせない。
	bool m_nightWarningActive = false;
	float m_nightWarningProgress = 0.0f;
	bool m_nightDangerActive = false;
	float m_nightDangerFactor = 0.0f;
	float m_nightShadowVisibility = 1.0f;
	float m_nightDamageSpeed = 0.0f;
	bool m_nightDamageAppliedThisFrame = false;
	std::string m_lightingZoneStatus = "Zoneなし";

	void ExposeToEditor() override;

	void EditorSection_Move();


	void EditorSection_Collision();


	void EditorSection_Hazard();



	void SaveData(Json& json) const override;

	void LoadData(const Json& json) override;
};
} // namespace ECS

// 旧コード向けの型名。保存データ・HotReload登録キーは変更しません。
using cmp_Player = ECS::cmp_Player;

void Register_cmp_Player(HotReload::HostContext& host, HotReload::SceneContext& scene);
