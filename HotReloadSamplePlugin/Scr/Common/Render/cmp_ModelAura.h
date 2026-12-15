#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

#include <DirectXMath.h>
#include <imgui.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/Shader/ShaderPhase.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
	// モデルの形に沿って光るオーラ。
	//
	// 本体の描画とは別に、同じモデルをオーラ専用パスへもう一度流す。
	// 頂点を法線方向へ少し押し出し、視線と面の角度から輪郭だけを additive で光らせるので、
	// モデルの形がそのままオーラの形になる。板ポリの飾りを足す方式と違い、
	// どんな形のモデルでも位置合わせが要らない。
	//
	// このゲームでプレイヤーが見落としやすい3種類のオブジェクトを、
	// 種類ごとの色・脈打ち方で見分けられるようにするのが本来の用途。
	//
	//   影だけが出る      : 本体が描かれないので、輪郭だけが空中に浮かぶ。
	//   影が出ない        : 影が無いせいで接地感が無い物。淡い縁で「これは影を落とさない」と示す。
	//   ジャンプを推奨    : 飛び乗ってほしい足場。速い脈打ちと上へ流れる帯で誘導する。
	//   空中に浮いている  : 描画専用の浮遊が入った物。ゆっくり息をする脈打ちと、
	//                       下へ落ちる帯で「地面に乗っていない」ことを示す。
	//
	// cmp_ModelRenderer / cmp_DeformableModelRenderer のどちらにも付けられる。
	// Transform・Collider・drawPhase には一切触らないので、付けても当たり判定は変わらない。
	struct cmp_ModelAura final : public IComponent
	{
		enum class Kind : int
		{
			// drawPhase から自動で決める。影だけ→ShadowOnly、影を落とさない→NoShadow。
			// どちらでもない普通のオブジェクトにはオーラを出さない。
			Auto = 0,
			ShadowOnly,
			NoShadow,
			JumpHint,
			Floating,
			// プリセットを当てず、下の数値をそのまま使う。
			Custom,
		};

		// 種類ごとの見た目。Kind を変えた時と、Override Look がOFFの時に使う。
		struct Look
		{
			DirectX::XMFLOAT3 color{ 0.42f, 0.74f, 1.0f };
			float intensity = 1.0f;
			float thickness = 0.022f;
			float rimPower = 2.6f;
			float rimFloor = 0.0f;
			float pulseHz = 0.6f;
			float pulseDepth = 0.35f;
			float flowSpeed = 0.9f;
			float flowScale = 1.6f;
			float flowStrength = 0.35f;
			float fadeStartDistance = 40.0f;
			float fadeEndDistance = 70.0f;
			bool  throughWall = false;
			bool  bloom = true;
		};

		static Look PresetFor(Kind kind)
		{
			Look look{};
			switch (kind)
			{
			case Kind::ShadowOnly:
				// 本体が描かれない。輪郭を太めに、面にも薄く乗せて立体を掴ませる。
				look.color = { 0.46f, 0.72f, 1.00f };
				look.intensity = 1.15f;
				look.thickness = 0.030f;
				look.rimPower = 1.7f;
				look.rimFloor = 0.07f;
				look.pulseHz = 0.45f;
				look.pulseDepth = 0.30f;
				look.flowSpeed = 0.7f;
				look.flowScale = 1.3f;
				look.flowStrength = 0.45f;
				break;

			case Kind::NoShadow:
				// 影が無い＝浮いて見える物。存在は示すが、主張し過ぎない淡い縁。
				look.color = { 0.58f, 1.00f, 0.80f };
				look.intensity = 0.70f;
				look.thickness = 0.018f;
				look.rimPower = 3.2f;
				look.rimFloor = 0.0f;
				look.pulseHz = 0.35f;
				look.pulseDepth = 0.25f;
				look.flowSpeed = 0.5f;
				look.flowScale = 2.2f;
				look.flowStrength = 0.25f;
				break;

			case Kind::JumpHint:
				// 飛び乗ってほしい足場。速い脈打ちと上へ流れる帯で目を引く。
				// 遠くの足場を先に見つけられるよう、既定で壁越しにも見せる。
				look.color = { 1.00f, 0.78f, 0.30f };
				look.intensity = 1.30f;
				look.thickness = 0.026f;
				look.rimPower = 2.2f;
				look.rimFloor = 0.0f;
				look.pulseHz = 1.10f;
				look.pulseDepth = 0.55f;
				look.flowSpeed = 1.60f;
				look.flowScale = 1.8f;
				look.flowStrength = 0.50f;
				look.throughWall = true;
				look.fadeStartDistance = 55.0f;
				look.fadeEndDistance = 85.0f;
				break;

			case Kind::Floating:
				// 空中に浮いている物。ゆっくり息をする脈打ちと、下へ落ちる帯。
				// 上へ流れる JumpHint と逆向きにすることで、
				// 「登れる足場」と「宙に浮いた飾り」を並べても取り違えにくい。
				look.color = { 0.74f, 0.68f, 1.00f };
				look.intensity = 0.90f;
				look.thickness = 0.024f;
				look.rimPower = 2.0f;
				look.rimFloor = 0.03f;
				look.pulseHz = 0.28f;
				look.pulseDepth = 0.45f;
				look.flowSpeed = -0.55f;
				look.flowScale = 2.6f;
				look.flowStrength = 0.55f;
				look.fadeStartDistance = 45.0f;
				look.fadeEndDistance = 75.0f;
				break;

			case Kind::Auto:
			case Kind::Custom:
			default:
				break;
			}
			return look;
		}

		bool enabled = true;
		int  kind = static_cast<int>(Kind::Auto);
		// ONにすると下の数値をそのまま使う。OFFならKindのプリセットを使う。
		// Kindを切り替えた時に数値側もプリセットで上書きされるので、
		// 「プリセットを見てから少しだけ触る」流れになる。
		bool overrideLook = false;
		Look look{};

		// 時間の進み方。時間操作ギミックで世界が止まっても、
		// 誘導のオーラは動き続けてほしいので既定は非スケール。
		bool useUnscaledTime = true;
		float timeScale = 1.0f;

		// Runtime only. 保存しない。
		float m_timeSeconds = 0.0f;
		int   m_resolvedKind = static_cast<int>(Kind::Auto);
		bool  m_resolvedVisible = false;

		// 装置（cmp_DeviceLink）などが外から実行時だけ掛ける、明るさの倍率と色寄せ。保存しない。
		// 設定値（look）を書き換えないので、Playを止めても・装置を外しても元の見た目のまま。
		float m_runtimeDriveScale = 1.0f;
		DirectX::XMFLOAT3 m_runtimeDriveColor{ 1.0f, 1.0f, 1.0f };
		float m_runtimeDriveColorBlend = 0.0f;

		void SetRuntimeDrive(float scale, const DirectX::XMFLOAT3& color, float colorBlend) noexcept
		{
			m_runtimeDriveScale = std::isfinite(scale) ? std::clamp(scale, 0.0f, 16.0f) : 1.0f;
			m_runtimeDriveColor = color;
			m_runtimeDriveColorBlend = std::isfinite(colorBlend) ? std::clamp(colorBlend, 0.0f, 1.0f) : 0.0f;
		}

		void ClearRuntimeDrive() noexcept
		{
			m_runtimeDriveScale = 1.0f;
			m_runtimeDriveColor = { 1.0f, 1.0f, 1.0f };
			m_runtimeDriveColorBlend = 0.0f;
		}

		// 描画直前に、実行時の倍率と色寄せを見た目へ掛ける。
		void ApplyRuntimeDrive(Look& target) const noexcept
		{
			const float t = std::clamp(m_runtimeDriveColorBlend, 0.0f, 1.0f);
			target.color.x += (m_runtimeDriveColor.x - target.color.x) * t;
			target.color.y += (m_runtimeDriveColor.y - target.color.y) * t;
			target.color.z += (m_runtimeDriveColor.z - target.color.z) * t;
			target.intensity *= std::max(0.0f, m_runtimeDriveScale);
		}

		Kind GetKind() const noexcept { return static_cast<Kind>(std::clamp(kind, 0, static_cast<int>(Kind::Custom))); }

		// drawPhase と浮遊指定から実際の種類を決める。
		// Shadowビットだけ＝影しか出ない。見た目ビットがあってShadowが無い＝影を落とさない。
		//
		// 判定の優先順は「本体が見えない」＞「宙に浮いている」＞「影を落とさない」。
		// 浮いている物は影も切ってあることが多いので、より具体的な浮遊の方を先に採る。
		static Kind ResolveAutoKind(DrawPhase3D drawPhase, bool floating) noexcept
		{
			const std::uint32_t bits = static_cast<std::uint32_t>(drawPhase);
			constexpr std::uint32_t kVisualBits =
				static_cast<std::uint32_t>(DrawPhase3D::Lit) |
				static_cast<std::uint32_t>(DrawPhase3D::Unlit) |
				static_cast<std::uint32_t>(DrawPhase3D::Cartoon) |
				static_cast<std::uint32_t>(DrawPhase3D::Bright);
			const bool hasShadow = (bits & static_cast<std::uint32_t>(DrawPhase3D::Shadow)) != 0u;
			const bool hasVisual = (bits & kVisualBits) != 0u;

			if (hasShadow && !hasVisual) return Kind::ShadowOnly;
			if (floating && hasVisual) return Kind::Floating;
			if (hasVisual && !hasShadow) return Kind::NoShadow;
			return Kind::Auto;
		}

		// このフレームで使う種類と、オーラを出すかどうかを決める。
		// Auto のまま「影だけでも影なしでもない」普通のオブジェクトは出さない。
		void ResolveForRenderer(DrawPhase3D drawPhase, bool floating) noexcept
		{
			const Kind requested = GetKind();
			Kind resolved = requested;
			if (requested == Kind::Auto) resolved = ResolveAutoKind(drawPhase, floating);

			m_resolvedKind = static_cast<int>(resolved);
			m_resolvedVisible = enabled && (resolved != Kind::Auto);
		}

		// 実際に使う見た目。Override Look がOFFなら種類のプリセットをそのまま返す。
		Look ResolvedLook() const
		{
			if (overrideLook) return look;
			const Kind resolved = static_cast<Kind>(std::clamp(m_resolvedKind, 0, static_cast<int>(Kind::Custom)));
			if (resolved == Kind::Custom) return look;
			return PresetFor(resolved);
		}

		void Tick(float scaledDt, float unscaledDt) noexcept
		{
			const float dt = useUnscaledTime ? unscaledDt : scaledDt;
			if (!std::isfinite(dt) || dt <= 0.0f) return;
			m_timeSeconds += std::min(dt, 0.10f) * (std::isfinite(timeScale) ? timeScale : 1.0f);
			// sin/cos の位相だけに使うので、桁が伸びる前に畳む。
			if (m_timeSeconds > 4096.0f || m_timeSeconds < -4096.0f)
				m_timeSeconds = std::fmod(m_timeSeconds, 4096.0f);
		}

		void Sanitize()
		{
			auto finiteClamp = [](float value, float fallback, float lo, float hi)
			{
				if (!std::isfinite(value)) value = fallback;
				return std::clamp(value, lo, hi);
			};
			kind = std::clamp(kind, 0, static_cast<int>(Kind::Custom));
			look.color.x = finiteClamp(look.color.x, 0.42f, 0.0f, 16.0f);
			look.color.y = finiteClamp(look.color.y, 0.74f, 0.0f, 16.0f);
			look.color.z = finiteClamp(look.color.z, 1.00f, 0.0f, 16.0f);
			look.intensity = finiteClamp(look.intensity, 1.0f, 0.0f, 16.0f);
			look.thickness = finiteClamp(look.thickness, 0.022f, 0.0f, 2.0f);
			look.rimPower = finiteClamp(look.rimPower, 2.6f, 0.05f, 16.0f);
			look.rimFloor = finiteClamp(look.rimFloor, 0.0f, 0.0f, 1.0f);
			look.pulseHz = finiteClamp(look.pulseHz, 0.6f, 0.0f, 20.0f);
			look.pulseDepth = finiteClamp(look.pulseDepth, 0.35f, 0.0f, 1.0f);
			look.flowSpeed = finiteClamp(look.flowSpeed, 0.9f, -20.0f, 20.0f);
			look.flowScale = finiteClamp(look.flowScale, 1.6f, 0.0f, 32.0f);
			look.flowStrength = finiteClamp(look.flowStrength, 0.35f, 0.0f, 1.0f);
			look.fadeStartDistance = finiteClamp(look.fadeStartDistance, 40.0f, 0.0f, 100000.0f);
			look.fadeEndDistance = finiteClamp(look.fadeEndDistance, 70.0f, 0.0f, 100000.0f);
			timeScale = finiteClamp(timeScale, 1.0f, 0.0f, 16.0f);
			if (!std::isfinite(m_timeSeconds)) m_timeSeconds = 0.0f;
		}

		void SaveData(Json& json) const override;

		void LoadData(const Json& json) override;

		void ExposeToEditor() override;
	};
}

void Register_cmp_ModelAura(HotReload::HostContext& host, HotReload::SceneContext& scene);
