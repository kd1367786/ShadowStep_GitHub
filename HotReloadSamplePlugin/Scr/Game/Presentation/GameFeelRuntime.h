#pragma once

#include <DirectXMath.h>

#include "Framework/Core/AppMath.h"

// ゲーム中の「手応え」をまとめて出す窓口。
//
// カメラの揺れ・画面の閃光・画面端の脈動・危険時の暗転・シネマ風の上下帯を、
// どの System からでも1行で呼べるようにする。実体は sys_GameFeel.cpp。
//
// 鍵・鎖・日向装置・木の成長・チェックポイント・被弾・ゲームオーバー・ゴール・時間操作の切り替えは
// sys_GameFeel が状態の変化を見て自動で呼ぶので、各ギミック側は何もしなくてよい。
// 新しい演出を足したい時だけ、ここの関数を直接呼ぶ。
namespace GameFeelRuntime
{
	struct Settings
	{
		bool enabled = true;

		// ---- カメラの揺れ ----
		bool shakeEnabled = true;
		// 全体の強さ。0で揺れない。
		float shakeScale = 1.2f;
		// Trauma=1 の時の最大角度（度）と最大移動量（m）。実際は Trauma^2 倍。
		float maxYawDegrees = 1.4f;
		float maxPitchDegrees = 1.1f;
		float maxRollDegrees = 1.8f;
		float maxOffsetMeters = 0.05f;
		float shakeFrequency = 17.0f;
		// Trauma が1秒で減る量。
		float traumaDecayPerSecond = 1.7f;

		// ---- 画面のオーバーレイ ----
		bool overlayEnabled = true;
		float flashScale = 1.35f;
		float edgeScale = 1.3f;

		// ---- 距離で弱める ----
		// ギミックの演出は、プレイヤーから遠いほど弱くする。
		float falloffNear = 7.0f;
		float falloffFar = 32.0f;

		// ---- ゴール ----
		bool letterboxOnGoal = true;
		float letterboxHeight = 0.11f;
		float letterboxSeconds = 0.55f;
	};

	Settings& GetSettings();

	// カメラの揺れを足す。0..1。複数回呼ぶと積み上がる（上限1）。
	void AddTrauma(float amount);
	// このフレームだけ、揺れの下限を持ち上げる（地鳴りのような継続する揺れ）。毎フレーム呼ぶ。
	void SetRumble(float amount);
	// 画面全体の閃光。strength 0..1、seconds で消える。
	void Flash(const DirectX::XMFLOAT3& color, float strength, float seconds);
	// 画面の縁だけが光る脈動。
	void EdgePulse(const DirectX::XMFLOAT3& color, float strength, float seconds);
	// 縁から暗く沈める目標値。0..1。徐々に追いつく。
	void SetDanger(float target01);
	// 上下の帯の目標値。0..1。
	void SetLetterbox(float target01);

	// 位置 worldPos から見て、プレイヤー（いなければカメラ）までの距離で 0..1 の係数を返す。
	float DistanceFalloff(const DirectX::XMFLOAT3& worldPos);

	// sys_Camera がカメラ行列へ揺れを掛ける。ゲーム中以外は world をそのまま返す。
	Math::Matrix ApplyCameraShake(const Math::Matrix& cameraWorld);

	// ---- 死亡演出 ----
	// 倒れた瞬間に sys_GameFeel が呼ぶ。focus はカメラが寄っていく先（プレイヤーの胸のあたり）。
	// cause: 0=力尽きた・落下 / 1=日の光 / 2=夜の闇。色の付き方が変わる。
	void BeginDeathCinematic(const DirectX::XMFLOAT3& focus, int cause);
	// 倒れている間、プレイヤーの位置を毎フレーム渡す（落下死なら落ちていく先も追う）。
	void UpdateDeathFocus(const DirectX::XMFLOAT3& focus);
	void EndDeathCinematic();
	bool IsDeathCinematicActive();
	// sys_Camera が揺れより先に掛ける。倒れたプレイヤーへ寄りながら回り込み、少し傾ける。
	// 死亡演出中以外は cameraWorld をそのまま返す。
	Math::Matrix ApplyDeathCamera(const Math::Matrix& cameraWorld);

	// 全部を止めて0へ戻す。シーン切り替え・Play終了時。
	void ResetAll();
}
