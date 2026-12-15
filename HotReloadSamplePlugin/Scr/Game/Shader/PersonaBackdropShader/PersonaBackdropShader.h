#pragma once

#include "Pch.h"

#include <DirectXMath.h>
#include <string>

#include "Scr/Common/Shader/FullscreenShader2D/HotReloadFullscreenShader2D.h"

namespace HRShader
{
	// ステージセレクト用の全画面背景。
	//
	// 斜めストライプ・ハーフトーン・放射バーストを別々の速度で流し、
	// 平面のグラフィックだけで画面を作る。3D背景の代わりに敷く前提なので、
	// Sprite2Dパスの中でも cmp_SpriteRenderer より前に描く。
	//
	// 選択が変わった瞬間のリングと、決定時のフラッシュを内蔵している。
	// どちらも0へ減衰する値を渡すだけで出るので、演出側はタイマーを持たなくてよい。
	class PersonaBackdropShader final
	{
	public:
		struct Params
		{
			float time = 0.0f;
			// 画面をどれだけ覆うか。1で3D描画を完全に隠す。
			float opacity = 1.0f;

			// ---- 斜めストライプ ----
			float stripeAngleDegrees = -22.0f;
			// 帯1本ぶんの幅。画面高さを1とした比率。
			float stripeWidth = 0.24f;
			float stripeScrollSpeed = 0.055f;
			// 帯の縁のぼけ幅。0に近いほど版画のようにパキッと切れる。
			float stripeSoftness = 0.06f;
			float stripeStrength = 1.0f;

			// ---- ハーフトーン ----
			float halftoneScale = 26.0f;
			float halftoneStrength = 0.55f;
			float halftoneScrollSpeed = 0.09f;

			// ---- 放射バースト ----
			float burstStrength = 0.45f;
			float burstSpinSpeed = 0.10f;
			float burstCenterX = -0.18f;
			float burstCenterY = 0.06f;
			float rayCount = 14.0f;

			// ---- 仕上げ ----
			float vignetteStrength = 0.55f;
			float grainStrength = 0.035f;

			// 選択が変わった瞬間に1を入れて0へ落とす。中心から輪が広がる。
			float selectionKick = 0.0f;
			// 決定時に1を入れて0へ落とす。画面全体がフラッシュ色へ寄る。
			float flashPulse = 0.0f;

			// 中心を丸く抜いて後ろの3Dを見せる。0で抜かない。
			float holeRadius = 0.0f;
			float holeSoftness = 0.18f;

			// 画面を横切る傾いた帯を抜いて後ろの3Dを見せる。0で窓なし。
			float windowHalfHeight = 0.0f;
			float windowCenterY = 0.0f;
			float windowAngleDegrees = -6.0f;
			float windowSoftness = 0.003f;
			// 窓の縁の太さ。flashColor で塗る。
			float windowEdgeWidth = 0.012f;
			float windowJag = 0.0f;
			// 窓の中へ accentColor を乗せる量。
			float windowTintStrength = 0.25f;

			DirectX::XMFLOAT4 backColor{ 0.055f, 0.020f, 0.035f, 1.0f };
			DirectX::XMFLOAT4 stripeColor{ 0.85f, 0.055f, 0.085f, 1.0f };
			DirectX::XMFLOAT4 halftoneColor{ 0.10f, 0.030f, 0.045f, 1.0f };
			DirectX::XMFLOAT4 accentColor{ 1.00f, 0.20f, 0.16f, 1.0f };
			DirectX::XMFLOAT4 flashColor{ 1.00f, 0.97f, 0.92f, 1.0f };
		};

		PersonaBackdropShader() = default;
		~PersonaBackdropShader() = default;

		bool EnsureReady();
		void Draw(const Params& params);
		void Term();

		bool IsReady() const { return m_shader.IsReady(); }
		const std::string& GetLastError() const { return m_shader.GetLastError(); }

	private:
		FullscreenShader2D m_shader;
	};
}
