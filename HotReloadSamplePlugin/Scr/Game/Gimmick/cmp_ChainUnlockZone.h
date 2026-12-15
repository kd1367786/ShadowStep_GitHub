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

// 鎖（cmp_ChainLock）を外す「解放ゾーン」。地面に緑の円を描き、
// 合う鍵を持ったプレイヤーが円に入ると、鍵が鎖へ飛んでいって鎖が外れる。
//
// 鎖に近づくだけで外れる従来の方式だと、「どこまで近づけば外れるか」が見えない。
// ゾーンを置くと鍵を使う場所が円ではっきり示され、円の外では鎖は外れなくなる
// （対象の鎖は cmp_ChainLock::IsZoneControlled() が true になる）。
//
// 置き方: 空の Entity にこの Component を付け、円を出したい地面へ移動して、
// 「対象の鎖」に鎖の Entity 名を選ぶ。必要な鍵・連動グループ・色は鎖側の設定をそのまま使う。
//
// 判定・演出の処理は ChainUnlockZoneLogic（sys_KeyChain から呼ぶ）、
// 地面の円は RuntimeGroundIndicators の UnlockZone、
// 光の粒は sys_GimmickFx が受け持つ。ここはデータと Inspector だけを持つ。
namespace ECS
{
struct cmp_ChainUnlockZone final : public ECS::IComponent
{
	enum class State : int
	{
		Waiting = 0,     // 円に入るのを待っている。
		Activating = 1,  // 鍵が鎖へ飛んでいる途中。この後で鎖が外れる。
		Done = 2,        // 鎖を外し終わった（または別の手段で外れた）。
	};

	bool m_enabled = true;

	// ---- 対象 ----
	// 外したい鎖の Entity 名。
	std::string m_targetChainName;

	// ---- 判定 ----
	// 円の半径。これがそのまま判定の範囲になる（見えている円＝外れる範囲）。
	float m_radius = 1.20f;
	// 円の中心からの高さの許容。プレイヤーの足元がこの範囲にあれば「入った」とみなす。
	float m_heightRange = 1.50f;
	// 円に入ってから鎖が外れるまでの秒数。この間に鍵が鎖へ飛んでいく。
	float m_activateDelaySeconds = 0.40f;
	// ON なら、置いた位置の真下の床に円を合わせる（Entity の高さを床ぴったりにしなくてよい）。
	// 床が見つからなければ置いた位置のまま。
	bool m_snapToGround = true;

	// ---- 見た目 ----
	// rgb = 円の色、a = 塗りの濃さ。
	DirectX::XMFLOAT4 m_color{ 0.25f, 1.00f, 0.45f, 0.16f };
	// 鍵が足りないまま入った時に、輪を一瞬この色にする。
	DirectX::XMFLOAT3 m_deniedColor{ 1.00f, 0.32f, 0.22f };
	float m_rimStrength = 0.90f;
	float m_dashStrength = 0.55f;
	// 草むらでも場所が分かる目印（立ちのぼるもや・浮かぶ輪・光の柱）の強さ。0 で出さない。
	// 地面の円は草に埋もれるので、草より高い所に出す。
	float m_beaconStrength = 1.0f;
	// 外し終わったら円を消す。
	bool m_hideAfterUnlock = true;
	float m_fadeOutSeconds = 1.00f;

	// ---- 合図で鳴らすもの ----
	// 同じ Entity の cmp_EffectEmitter / cmp_SoundEmitter にある Cue 名。
	// Sound Cue が空なら既定の起動音 / 拒否音を鳴らす。
	std::string m_activateEffectCue;
	std::string m_activateSoundCue;
	std::string m_deniedSoundCue;

	// ---- 実行時状態。保存しない。 ----
	int m_runtimeState = static_cast<int>(State::Waiting);
	ECS::Entity m_runtimeTarget{};
	std::string m_runtimeResolvedName;   // m_runtimeTarget を引いた時の名前。変わったら引き直す。
	bool m_runtimeTargetFound = false;
	bool m_runtimePlayerInside = false;
	// 0..1。プレイヤーが入っている / 起動済みで 1 へ寄る。円の明るさに使う。
	float m_runtimeActivation = 0.0f;
	float m_runtimeActivateTimer = 0.0f;
	// 起動の波の進み。0..1 の間だけ地面を走る。負なら出ていない。
	float m_runtimeBurst01 = -1.0f;
	// 拒否表示の残り秒数。
	float m_runtimeDeniedTimer = 0.0f;
	float m_runtimeTimeSeconds = 0.0f;
	// 0..1。外し終わった後のフェードに使う。
	float m_runtimeVisibility = 1.0f;
	bool m_runtimeActivatedThisFrame = false;
	bool m_runtimeDeniedThisFrame = false;
	std::string m_runtimeStatus = "待機中";
	// 床に合わせた後の円の中心（ChainUnlockZoneLogic が決める）。置いた位置が動いた時だけ探し直す。
	DirectX::XMFLOAT3 m_runtimeCenter{ 0.0f, 0.0f, 0.0f };
	DirectX::XMFLOAT3 m_runtimeCenterSource{ 0.0f, 0.0f, 0.0f };
	bool m_runtimeCenterValid = false;
	bool m_runtimeCenterSnapped = false;

	State GetState() const noexcept { return static_cast<State>(std::clamp(m_runtimeState, 0, 2)); }
	bool IsWaiting() const noexcept { return GetState() == State::Waiting; }
	bool IsVisible() const noexcept { return m_enabled && m_runtimeVisibility > 1.0e-3f; }

	void SetState(State state) noexcept { m_runtimeState = static_cast<int>(state); }

	// 半径の目安から、地面の輪の太さを決める。大きい円ほど少し太くする。
	float RimThickness() const noexcept { return 0.07f + m_radius * 0.025f; }

	void SanitizeValues() noexcept
	{
		auto fix = [](float value, float fallback, float lo, float hi)
		{
			if (!std::isfinite(value)) value = fallback;
			return std::clamp(value, lo, hi);
		};
		m_radius = fix(m_radius, 1.2f, 0.20f, 50.0f);
		m_heightRange = fix(m_heightRange, 1.5f, 0.10f, 20.0f);
		m_activateDelaySeconds = fix(m_activateDelaySeconds, 0.4f, 0.0f, 5.0f);
		m_color.x = fix(m_color.x, 0.25f, 0.0f, 4.0f);
		m_color.y = fix(m_color.y, 1.00f, 0.0f, 4.0f);
		m_color.z = fix(m_color.z, 0.45f, 0.0f, 4.0f);
		m_color.w = fix(m_color.w, 0.16f, 0.0f, 1.0f);
		m_deniedColor.x = fix(m_deniedColor.x, 1.0f, 0.0f, 4.0f);
		m_deniedColor.y = fix(m_deniedColor.y, 0.32f, 0.0f, 4.0f);
		m_deniedColor.z = fix(m_deniedColor.z, 0.22f, 0.0f, 4.0f);
		m_rimStrength = fix(m_rimStrength, 0.9f, 0.0f, 4.0f);
		m_dashStrength = fix(m_dashStrength, 0.55f, 0.0f, 4.0f);
		m_beaconStrength = fix(m_beaconStrength, 1.0f, 0.0f, 3.0f);
		m_fadeOutSeconds = fix(m_fadeOutSeconds, 1.0f, 0.0f, 10.0f);
		m_runtimeState = std::clamp(m_runtimeState, 0, 2);
		m_runtimeActivation = fix(m_runtimeActivation, 0.0f, 0.0f, 1.0f);
		m_runtimeVisibility = fix(m_runtimeVisibility, 1.0f, 0.0f, 1.0f);
		if (!std::isfinite(m_runtimeTimeSeconds) || m_runtimeTimeSeconds > 10000.0f) m_runtimeTimeSeconds = 0.0f;
	}

	// Play 開始前の状態へ戻す。対象の鎖の解決結果は残す（Edit 中も Inspector に出すため）。
	void ResetRuntime() noexcept
	{
		m_runtimeState = static_cast<int>(State::Waiting);
		m_runtimePlayerInside = false;
		m_runtimeActivation = 0.0f;
		m_runtimeActivateTimer = 0.0f;
		m_runtimeBurst01 = -1.0f;
		m_runtimeDeniedTimer = 0.0f;
		m_runtimeVisibility = 1.0f;
		m_runtimeActivatedThisFrame = false;
		m_runtimeDeniedThisFrame = false;
		m_runtimeStatus = "待機中";
	}

	void SaveData(Json& json) const override;
	void LoadData(const Json& json) override;
	void ExposeToEditor() override;
};
} // namespace ECS

// 旧ソース互換と同じ流儀で、ホットリロードの登録キーはグローバル名で持つ。
using cmp_ChainUnlockZone = ECS::cmp_ChainUnlockZone;

void Register_cmp_ChainUnlockZone(HotReload::HostContext& host, HotReload::SceneContext& scene);
