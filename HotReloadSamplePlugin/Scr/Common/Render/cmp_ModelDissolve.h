#pragma once

#include <algorithm>
#include <cmath>

#include <DirectXMath.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
	// モデルがノイズ状に崩れて消える／現れるディゾルブ。
	//
	// 描画は sys_RenderTransform が本体を描く時に StandardShader の Dissolve スコープで包むだけで、
	// 別パスでもう一度描くわけではない。消えた画素は clip で抜くので、Lit / Unlit / Cartoon と影のどれでも同じ形に崩れる。
	//
	// 「外部演出プリセット」（出現 / 消滅 / 復帰）は、ゲーム側の演出 System が driveFromExternal の時に使う。
	// 外部から駆動されていない時は、Inspector の「進行度」だけで動く。
	struct cmp_ModelDissolve final : public IComponent
	{
		enum class Sweep : int
		{
			// 上下の順番を使わず、ノイズだけで全身がまだらに崩れる。
			None = 0,
			// 足元から消える（逆再生すると頭から現れる）。
			BottomFirst,
			// 頭から消える（逆再生すると足元から現れる）。
			TopFirst,
			// 崩さずに、全体を均一に薄めて消す（アルファのフェード）。縁の光・焦げ・ノイズは使わない。
			// オーラも本体と一緒に薄める。
			Fade,
		};

		struct Look
		{
			DirectX::XMFLOAT3 edgeColor{ 0.55f, 0.90f, 1.00f };
			float edgeIntensity = 5.0f;
			// 光る縁の幅。大きいほど縁が太い。
			float edgeWidth = 0.10f;
			// 上下の順番の混ぜ具合。0でノイズだけ、1で上下の順番だけ。
			float sweepWeight = 0.55f;
			int   sweep = static_cast<int>(Sweep::BottomFirst);
			// 縁の手前を焦がす強さ。
			float charStrength = 0.3f;
			// モデルの高さあたりのノイズの粒の数。
			float noiseDensity = 7.0f;
		};

		static Look AppearPreset()
		{
			// 足元から頭へ、光の縁が1本の線になって昇りながら現れる。
			// 「頭から消える」を逆再生すると足元から現れる。上下の順番を強く効かせ、ノイズは縁を少し揺らす程度にする
			// （ノイズが強いと、体のあちこちが同時にまだらに現れて上下に分かれて見える）。
			Look look{};
			look.edgeColor = { 0.55f, 0.90f, 1.00f };
			look.edgeIntensity = 5.0f;
			look.edgeWidth = 0.07f;
			look.sweepWeight = 0.88f;
			look.sweep = static_cast<int>(Sweep::TopFirst);
			look.charStrength = 0.10f;
			look.noiseDensity = 5.0f;
			return look;
		}

		static Look VanishPreset()
		{
			// 頭から焦げるように崩れ落ちる。
			Look look{};
			look.edgeColor = { 1.00f, 0.42f, 0.12f };
			look.edgeIntensity = 7.0f;
			look.edgeWidth = 0.09f;
			look.sweepWeight = 0.45f;
			look.sweep = static_cast<int>(Sweep::TopFirst);
			look.charStrength = 0.85f;
			look.noiseDensity = 8.0f;
			return look;
		}

		static Look RestorePreset()
		{
			// 足元から戻る。出現と同じく上下の順番を強めにして、体が上下に分かれて戻らないようにする。
			Look look{};
			look.edgeColor = { 0.72f, 0.46f, 1.00f };
			look.edgeIntensity = 5.5f;
			look.edgeWidth = 0.08f;
			look.sweepWeight = 0.8f;
			look.sweep = static_cast<int>(Sweep::TopFirst);
			look.charStrength = 0.2f;
			look.noiseDensity = 8.0f;
			return look;
		}

		bool enabled = true;

		// 手動の進行度。0で全部見える、1で全部消える。外部の演出Systemが駆動している間はそちらが優先される。
		float amount = 0.0f;
		Look look{};

		// 上下の範囲をモデルの大きさ（ローカルAABB）から決める。OFFなら下の値をそのまま使う。
		bool  useModelBounds = true;
		float sweepLocalMin = 0.0f;
		float sweepLocalMax = 1.8f;

		// ---- 外部演出プリセット（ゲーム側の演出Systemが使う） ----
		bool  driveFromExternal = true;
		Look  appearLook = AppearPreset();
		Look  vanishLook = VanishPreset();
		Look  restoreLook = RestorePreset();
		// 消滅の別色。演出Systemが状況に応じて縁の色をこちらへ切り替える。
		DirectX::XMFLOAT3 vanishAlternateColor{ 0.42f, 0.50f, 1.00f };
		float appearSeconds = 1.25f;
		float restoreSeconds = 1.0f;
		// 消滅を始めるまでの待ち時間と、消え切るまでの時間。
		float vanishDelaySeconds = 0.85f;
		float vanishSeconds = 1.65f;

		// Runtime only. 保存しない。
		float m_timeSeconds = 0.0f;
		bool  m_runtimeDriven = false;
		float m_runtimeAmount = 0.0f;
		Look  m_runtimeLook{};

		void SetRuntimeDrive(float runtimeAmount, const Look& runtimeLook) noexcept
		{
			m_runtimeDriven = true;
			m_runtimeAmount = std::isfinite(runtimeAmount) ? std::clamp(runtimeAmount, 0.0f, 1.0f) : 0.0f;
			m_runtimeLook = runtimeLook;
		}

		void ClearRuntimeDrive() noexcept
		{
			m_runtimeDriven = false;
			m_runtimeAmount = 0.0f;
		}

		float ResolvedAmount() const noexcept
		{
			if (!enabled) return 0.0f;
			const float value = m_runtimeDriven ? m_runtimeAmount : amount;
			return std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : 0.0f;
		}

		const Look& ResolvedLook() const noexcept { return m_runtimeDriven ? m_runtimeLook : look; }

		void Tick(float unscaledDt) noexcept
		{
			if (!std::isfinite(unscaledDt) || unscaledDt <= 0.0f) return;
			m_timeSeconds += std::min(unscaledDt, 0.10f);
			// ノイズを流すだけなので、桁が伸びる前に畳む。
			if (m_timeSeconds > 4096.0f) m_timeSeconds = std::fmod(m_timeSeconds, 4096.0f);
		}

		static void SanitizeLook(Look& target);
		void Sanitize();

		void SaveData(Json& json) const override;
		void LoadData(const Json& json) override;
		void ExposeToEditor() override;
	};
}

void Register_cmp_ModelDissolve(HotReload::HostContext& host, HotReload::SceneContext& scene);
