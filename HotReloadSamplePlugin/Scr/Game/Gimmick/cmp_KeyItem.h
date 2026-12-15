#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <string>

#include <DirectXMath.h>
#include <imgui.h>
#include <imgui_stdlib.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

// 触れると拾えて、拾った後はプレイヤーの後ろをついてくる鍵。
//
// 拾い判定は距離だけで行う。Colliderを足すとGroup/Mask/Triggerの設定を
// 間違えたときに拾えなくなるが、鍵は小さな置き物なので半径判定で十分。
// Playerの移動・押し出しにも一切関わらない。
//
// 追従は「プレイヤーが通った跡」を辿る方式。単純に後方へ回り込ませると、
// プレイヤーが振り向いた瞬間に鍵が壁の中を突っ切ってしまう。
// 通った点を順に辿れば、角を曲がっても後ろから素直について来る。
//
// 鎖（cmp_ChainLock）は Key Id が一致する鍵を持っている時だけ外れる。
// Key Id が空の鍵はどの鎖にも使える「万能鍵」になる。
namespace ECS
{
struct cmp_KeyItem final : public ECS::IComponent
{
	enum class State : int
	{
		Idle = 0,   // 置かれている。拾われ待ち。
		Held = 1,   // プレイヤーが持っている。後ろをついてくる。
		Used = 2,   // 鎖に使われて消えた。
	};

	// 追従用に覚えておくプレイヤーの通過点の数。
	static constexpr int kTrailCapacity = 64;

	bool m_enabled = true;

	// ---- 鍵の種類 ----
	// 鎖側の Key Id と一致した時だけ外せる。空なら万能鍵。
	std::string m_keyId;
	// 鍵の色。ONなら同じ Entity の cmp_ModelAura（と、指定があればモデル）をこの色にする。
	// 鎖側の「鍵の色に合わせる」もこの色を拾うので、同じ Key Id の鍵と鎖が同じ色になる。
	bool m_applyKeyColor = true;
	DirectX::XMFLOAT4 m_keyColor{ 1.00f, 0.80f, 0.32f, 1.0f };
	// モデルの色も鍵の色で染める。金色のモデルを赤く見せたい時など。
	bool m_tintModel = true;

	// ---- 拾う ----
	// 横（XZ）の距離。縦は下の許容幅で別に見るので、円柱で判定する。
	//
	// 球で判定すると、プレイヤーの原点が足元にある場合（cmp_Player の
	// 「足元を原点にする」がON）に、浮かせた鍵との縦の差だけで半径を使い切ってしまい、
	// 目の前に立っても拾えない。横と縦を分ければ置き方に左右されない。
	float m_pickupRadius = 1.20f;
	// 判定点をEntityの位置から持ち上げる高さ。円柱の中心の高さになる。
	float m_pickupHeightOffset = 0.50f;
	// 縦の許容幅。この中心から上下それぞれこの距離まで届く。
	float m_pickupHeightRange = 2.00f;
	// 拾った後にもう一度置き直せるか。falseなら Drop ノードを繋いでも落とせない。
	bool m_canDrop = true;

	// ---- ついてくる ----
	// プレイヤーからこの距離だけ後ろの通過点へ行く。
	float m_followDistance = 1.40f;
	// 通過点からの持ち上げ量。プレイヤーの腰くらいに浮かせると見やすい。
	float m_followHeight = 0.85f;
	// 目標点への寄り方。大きいほどきびきび追う。
	float m_followSmoothing = 9.0f;
	// 鍵を複数持った時、拾った順に列になって並ぶ間隔。2本目は「後ろの距離 + 間隔」の所へ行く。
	float m_followSpacing = 0.90f;
	// 追従中もふわふわ上下させる。0で止まる。
	float m_bobAmplitude = 0.10f;
	float m_bobHz = 0.85f;
	// 置かれている間の回転。見つけてもらいやすくする。
	float m_spinDegreesPerSecond = 45.0f;

	// ---- 合図で鳴らすもの ----
	// 同じ Entity の cmp_EffectEmitter / cmp_SoundEmitter にある Cue 名。
	// 空なら何も鳴らさない。ノードを1本も引かずに演出を付けられるようにしてある。
	std::string m_pickupEffectCue;
	std::string m_pickupSoundCue;
	std::string m_useEffectCue;
	std::string m_useSoundCue;
	// 拾った瞬間に一度ふくらむ演出の秒数。0で消える。
	float m_pickupPopSeconds = 0.35f;

	// ---- 使われた後 ----
	// 鎖を外した時にこの鍵を消す。falseなら何度でも使える。
	bool m_consumeOnUnlock = true;
	// 鎖へ吸い込まれて消えるまでの秒数。0なら即座に消える。
	float m_useSeconds = 0.50f;

	// ---- 実行時状態。保存しない。 ----
	int m_runtimeState = static_cast<int>(State::Idle);
	ECS::Entity m_runtimeHolder{};
	// 拾った順番。同じプレイヤーが持つ鍵の並び順と、鎖に使う鍵の優先順に使う。
	uint64_t m_runtimePickupOrder = 0;
	// 列の何番目か（0 = 先頭）。System が毎フレーム決める。
	int m_runtimeQueueIndex = 0;
	bool m_runtimeInitialized = false;
	// Play開始時のローカル位置。Editorへ戻る時と Respawn でここへ返す。
	DirectX::XMFLOAT3 m_runtimeStartPosition{ 0.0f, 0.0f, 0.0f };
	float m_runtimeTimeSeconds = 0.0f;
	float m_runtimeSpinRadians = 0.0f;
	// 追従の通過点リング。index が次に書き込む位置。
	std::array<DirectX::XMFLOAT3, kTrailCapacity> m_runtimeTrail{};
	int m_runtimeTrailCount = 0;
	int m_runtimeTrailHead = 0;
	// 合図はSystemが1回だけ流す。
	bool m_runtimePickedUpThisFrame = false;
	bool m_runtimeDroppedThisFrame = false;
	bool m_runtimeUsedThisFrame = false;
	// Play開始時の大きさ。吸い込まれる演出で縮めた後、ここへ戻す。
	DirectX::XMFLOAT3 m_runtimeBaseScale{ 1.0f, 1.0f, 1.0f };
	// 使われてから消えるまでの進み具合。
	float m_runtimeUseTimer = 0.0f;
	// 拾った瞬間のふくらみの残り秒数。
	float m_runtimePopTimer = 0.0f;
	// カメラに近づいた時に縮める倍率（1 = そのまま）。急に変わらないよう System がなめらかに寄せる。
	float m_runtimeCameraShrink = 1.0f;
	// 吸い込まれる先（外した鎖の中心）。無ければその場で縮む。
	DirectX::XMFLOAT3 m_runtimeUseTargetWorld{ 0.0f, 0.0f, 0.0f };
	bool m_runtimeHasUseTarget = false;
	// モデルを消した後かどうか。戻す時に見に来る。
	bool m_runtimeModelHidden = false;
	// Respawn ノードから戻す要求。Systemが位置と大きさを戻す。
	bool m_runtimeRespawnRequested = false;
	std::string m_runtimeStatus = "未初期化";

	State GetState() const noexcept { return static_cast<State>(std::clamp(m_runtimeState, 0, 2)); }
	bool IsHeld() const noexcept { return GetState() == State::Held; }
	bool IsIdle() const noexcept { return GetState() == State::Idle; }
	bool IsUsed() const noexcept { return GetState() == State::Used; }

	// 鎖から呼ぶ。この鍵で外せるか。
	bool MatchesKeyId(const std::string& requiredId) const
	{
		return KeyMatchScore(requiredId) > 0;
	}

	// 鎖に使う鍵の選び方。大きいほど優先。0 なら使えない。
	// 色つきの鍵を持っている時に、別の鎖で先に使われてしまわないようにする。
	//   Id指定の鎖 : Idが一致する鍵(2) > 万能鍵(1)
	//   Id無しの鎖 : 万能鍵(2) > 色つきの鍵(1)
	int KeyMatchScore(const std::string& requiredId) const
	{
		if (requiredId.empty()) return m_keyId.empty() ? 2 : 1;
		if (m_keyId == requiredId) return 2;
		return m_keyId.empty() ? 1 : 0;
	}

	// よく使う色。Inspector のボタンから選ぶ。
	struct ColorPreset
	{
		const char* name;
		DirectX::XMFLOAT4 color;
	};
	static constexpr ColorPreset kColorPresets[] = {
		{ "金", { 1.00f, 0.80f, 0.32f, 1.0f } },
		{ "赤", { 1.00f, 0.30f, 0.26f, 1.0f } },
		{ "青", { 0.32f, 0.62f, 1.00f, 1.0f } },
		{ "緑", { 0.40f, 0.95f, 0.45f, 1.0f } },
		{ "紫", { 0.78f, 0.45f, 1.00f, 1.0f } },
		{ "白", { 0.95f, 0.95f, 1.00f, 1.0f } },
	};

	void PickUp(ECS::Entity holder)
	{
		if (!m_enabled || IsUsed()) return;
		if (IsHeld()) return;
		m_runtimeState = static_cast<int>(State::Held);
		m_runtimeHolder = holder;
		m_runtimeQueueIndex = 0;
		m_runtimeTrailCount = 0;
		m_runtimeTrailHead = 0;
		m_runtimePickedUpThisFrame = true;
		m_runtimePopTimer = m_pickupPopSeconds;
		m_runtimeStatus = "追従中";
	}

	void Drop()
	{
		if (!IsHeld() || !m_canDrop) return;
		m_runtimeState = static_cast<int>(State::Idle);
		m_runtimeHolder = {};
		m_runtimeDroppedThisFrame = true;
		m_runtimeStatus = "その場に置いた";
	}

	// 鎖に使われた。consumeOnUnlock が false なら持ったまま。
	// absorbTarget を渡すと、そこへ吸い込まれながら消える。
	void ConsumeForUnlock(const DirectX::XMFLOAT3* absorbTarget = nullptr)
	{
		m_runtimeUsedThisFrame = true;
		if (!m_consumeOnUnlock)
		{
			m_runtimeStatus = "使用（消えない鍵）";
			return;
		}
		m_runtimeState = static_cast<int>(State::Used);
		m_runtimeHolder = {};
		m_runtimeUseTimer = 0.0f;
		m_runtimeHasUseTarget = (absorbTarget != nullptr);
		if (absorbTarget) m_runtimeUseTargetWorld = *absorbTarget;
		m_runtimeStatus = "使用済み";
	}

	// 置かれていた場所へ戻す。リトライやノードから使う。
	// 位置と大きさを実際に戻すのは System。使用済みの鍵もここで復活する。
	void RequestRespawn()
	{
		m_runtimeState = static_cast<int>(State::Idle);
		m_runtimeHolder = {};
		m_runtimeTrailCount = 0;
		m_runtimeTrailHead = 0;
		m_runtimeUseTimer = 0.0f;
		m_runtimeHasUseTarget = false;
		m_runtimeRespawnRequested = true;
		m_runtimeStatus = "開始位置へ戻す";
	}

	// 通過点を積む。前の点から十分離れた時だけ足すので、
	// その場で足踏みしても点が埋まらない。
	void PushTrailPoint(const DirectX::XMFLOAT3& p, float minStep)
	{
		if (m_runtimeTrailCount > 0)
		{
			const DirectX::XMFLOAT3& last = m_runtimeTrail[static_cast<size_t>(LastTrailIndex())];
			const float dx = p.x - last.x;
			const float dy = p.y - last.y;
			const float dz = p.z - last.z;
			if (dx * dx + dy * dy + dz * dz < minStep * minStep) return;
		}
		m_runtimeTrail[static_cast<size_t>(m_runtimeTrailHead)] = p;
		m_runtimeTrailHead = (m_runtimeTrailHead + 1) % kTrailCapacity;
		if (m_runtimeTrailCount < kTrailCapacity) ++m_runtimeTrailCount;
	}

	int LastTrailIndex() const noexcept
	{
		return (m_runtimeTrailHead - 1 + kTrailCapacity) % kTrailCapacity;
	}

	// 新しい方から距離をたどり、followDistance だけ後ろの点を返す。
	// 点が足りなければ一番古い点を返す。
	bool ResolveTrailPoint(float distance, DirectX::XMFLOAT3& out) const
	{
		if (m_runtimeTrailCount <= 0) return false;

		int index = LastTrailIndex();
		DirectX::XMFLOAT3 current = m_runtimeTrail[static_cast<size_t>(index)];
		float travelled = 0.0f;

		for (int step = 1; step < m_runtimeTrailCount; ++step)
		{
			const int prevIndex = (index - 1 + kTrailCapacity) % kTrailCapacity;
			const DirectX::XMFLOAT3 prev = m_runtimeTrail[static_cast<size_t>(prevIndex)];
			const float dx = current.x - prev.x;
			const float dy = current.y - prev.y;
			const float dz = current.z - prev.z;
			const float segment = std::sqrt(dx * dx + dy * dy + dz * dz);

			if (travelled + segment >= distance)
			{
				// 区間の途中で目標距離に届いた。線形に補間して滑らかにする。
				const float remain = distance - travelled;
				const float t = (segment > 1.0e-5f) ? (remain / segment) : 0.0f;
				out = DirectX::XMFLOAT3(
					current.x + (prev.x - current.x) * t,
					current.y + (prev.y - current.y) * t,
					current.z + (prev.z - current.z) * t);
				return true;
			}

			travelled += segment;
			current = prev;
			index = prevIndex;
		}

		// まだ十分歩いていない。一番古い点まで下がる。
		out = current;
		return true;
	}

	void SanitizeValues() noexcept
	{
		auto fix = [](float value, float fallback, float lo, float hi)
		{
			if (!std::isfinite(value)) value = fallback;
			return std::clamp(value, lo, hi);
		};
		m_pickupRadius = fix(m_pickupRadius, 1.2f, 0.05f, 50.0f);
		m_pickupHeightOffset = fix(m_pickupHeightOffset, 0.5f, -20.0f, 20.0f);
		m_pickupHeightRange = fix(m_pickupHeightRange, 2.0f, 0.05f, 50.0f);
		m_pickupPopSeconds = fix(m_pickupPopSeconds, 0.35f, 0.0f, 5.0f);
		m_runtimePopTimer = fix(m_runtimePopTimer, 0.0f, 0.0f, 5.0f);
		m_followDistance = fix(m_followDistance, 1.4f, 0.05f, 20.0f);
		m_followHeight = fix(m_followHeight, 0.85f, -10.0f, 10.0f);
		m_followSmoothing = fix(m_followSmoothing, 9.0f, 0.5f, 60.0f);
		m_followSpacing = fix(m_followSpacing, 0.9f, 0.0f, 10.0f);
		m_keyColor.x = fix(m_keyColor.x, 1.0f, 0.0f, 16.0f);
		m_keyColor.y = fix(m_keyColor.y, 0.8f, 0.0f, 16.0f);
		m_keyColor.z = fix(m_keyColor.z, 0.32f, 0.0f, 16.0f);
		m_keyColor.w = fix(m_keyColor.w, 1.0f, 0.0f, 1.0f);
		m_bobAmplitude = fix(m_bobAmplitude, 0.1f, 0.0f, 5.0f);
		m_bobHz = fix(m_bobHz, 0.85f, 0.0f, 20.0f);
		m_spinDegreesPerSecond = fix(m_spinDegreesPerSecond, 45.0f, -1440.0f, 1440.0f);
		m_useSeconds = fix(m_useSeconds, 0.5f, 0.0f, 10.0f);
		m_runtimeState = std::clamp(m_runtimeState, 0, 2);
		m_runtimeTrailCount = std::clamp(m_runtimeTrailCount, 0, kTrailCapacity);
		m_runtimeTrailHead = std::clamp(m_runtimeTrailHead, 0, kTrailCapacity - 1);
		if (!std::isfinite(m_runtimeTimeSeconds)) m_runtimeTimeSeconds = 0.0f;
	}

	void ResetRuntime() noexcept
	{
		m_runtimeState = static_cast<int>(State::Idle);
		m_runtimeHolder = {};
		m_runtimePickupOrder = 0;
		m_runtimeQueueIndex = 0;
		m_runtimeInitialized = false;
		m_runtimeTimeSeconds = 0.0f;
		m_runtimeSpinRadians = 0.0f;
		m_runtimeTrailCount = 0;
		m_runtimeTrailHead = 0;
		m_runtimePickedUpThisFrame = false;
		m_runtimeDroppedThisFrame = false;
		m_runtimeUsedThisFrame = false;
		m_runtimeUseTimer = 0.0f;
		m_runtimePopTimer = 0.0f;
		m_runtimeCameraShrink = 1.0f;
		m_runtimeHasUseTarget = false;
		m_runtimeRespawnRequested = false;
		m_runtimeStatus = "未初期化";
	}

	void SaveData(Json& json) const override;

	void LoadData(const Json& json) override;

	void ExposeToEditor() override;
};
} // namespace ECS

// 旧ソース互換: ホットリロードの登録キーは従来の文字列名を維持する。
using cmp_KeyItem = ECS::cmp_KeyItem;

void Register_cmp_KeyItem(HotReload::HostContext& host, HotReload::SceneContext& scene);
