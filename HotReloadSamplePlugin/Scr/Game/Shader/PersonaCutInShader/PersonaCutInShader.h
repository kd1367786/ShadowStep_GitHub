#pragma once

#include "Pch.h"

#include <DirectXMath.h>
#include <string>

#include "Scr/Common/Shader/FullscreenShader2D/HotReloadFullscreenShader2D.h"

namespace HRShader
{
	// ステージセレクトの「日向と影」の版面。
	//
	// ModelCaptureRenderer がその場で描いたプレイヤー（本物のモデルとアニメーション）を、
	// 平面のグラフィックとして組む。
	//   1. 左下の光源から主役を通って右上へ抜ける光の帯
	//   2. 光の先の壁に落ちる、主役の大きな影（窓の外）
	//   3. 窓より下の無地の面。ステージセレクトの文字（sys_GameMenu）の下敷きなので、模様を入れない
	//   4. 残像・ずらし影・白フチ・階調を落とした本体
	// 影・フチ・残像は、描いた絵のアルファからすべて作る。
	class PersonaCutInShader final
	{
	public:
		struct Params
		{
			float time = 0.0f;
			float opacity = 1.0f;

			// ---- 本体 ----
			// 画面中心が原点、縦を1とした座標。+Yが下。高さは描いた正方形の一辺。
			DirectX::XMFLOAT2 ghostCenter{ -0.56f, -0.03f };
			float ghostHeight = 0.78f;
			float ghostRotationDegrees = 4.0f;

			// ---- 壁の影 ----
			DirectX::XMFLOAT2 echoCenter{ 0.45f, -0.45f };
			float echoHeight = 2.0f;
			float echoRotationDegrees = -8.0f;
			float echoStrength = 0.8f;
			float echoWindowKeep = 0.22f;

			// ---- 光 ----
			DirectX::XMFLOAT2 sunPosition{ -1.25f, 0.28f };
			float beamHalfAngleDegrees = 10.0f;
			float beamStrength = 0.24f;
			float beamSlats = 1.0f;
			float windowBeamKeep = 0.35f;

			// ---- 文字の下敷き ----
			// 水平な上辺から下（と、窓の下縁より下）を、模様の無い1色で塗る。
			// ステージセレクトの文字は横一列に並ぶので、上辺は傾けない。傾けると必ず文字を横切る。
			float plateTop = 0.392f;
			float plateLineWidth = 0.0035f;
			float plateStrength = 1.0f;
			// この高さから下では、光の帯と壁の影を消していく。下の文字の後ろを静かにする。
			float calmStart = 0.10f;
			float calmEnd = 0.22f;

			// ---- 階調 ----
			// inkThreshold はテクスチャの明るさ、残り2つは光の当たり具合(0..1)で切る。
			float inkThreshold = 0.16f;
			float darkThreshold = 0.48f;
			float lightThreshold = 0.74f;
			float halftoneScale = 150.0f;
			float fresnelRim = 0.6f;

			// ---- 縁取り ----
			float outlineWidth = 0.009f;
			float rimWidth = 0.010f;
			DirectX::XMFLOAT2 dropOffset{ 0.022f, -0.012f };
			float dropStrength = 1.0f;

			// ---- ワールド切り替えの影 ----
			// 主役を描けない時（モデルが無い等）でも、影の演出だけは出す。
			bool hasGhost = true;
			// 影があふれ出す点（主役の足元）と、今の半径。半径0で影なし。
			DirectX::XMFLOAT2 floodOrigin{ 0.0f, 0.0f };
			float floodRadius = 0.0f;
			// 足元の影だまり（楕円の横半径・縦半径）。
			float poolRadiusX = 0.0f;
			float poolRadiusY = 0.0f;
			// 影だまりに触れた瞬間からの波紋。負で無し。
			float ripple = -1.0f;
			// 影だまりの面より下の主役を隠す。沈む・浮かぶ途中だけ立てる。
			bool clipAtPool = false;
			DirectX::XMFLOAT4 floodColor{ 0.012f, 0.004f, 0.030f, 1.0f };

			// ---- 反応 ----
			float kick = 0.0f;
			float kickDirection = 1.0f;
			float trailStrength = 0.65f;
			float flash = 0.0f;

			// ---- ふれあい ----
			// 本体の伸び縮み（足元を支点。1で等倍）。壁の影には効かせない。
			float squashX = 1.0f;
			float squashY = 1.0f;
			// カーソルが乗っている 0..1。白フチを少し太らせ、光の色へ寄せる。
			float hover = 0.0f;

			// ---- 窓（cmp_PersonaBackdrop と同じ値） ----
			float windowHalfHeight = 0.0f;
			float windowCenterY = 0.0f;
			float windowAngleDegrees = -6.0f;
			float windowEdgeWidth = 0.012f;
			float windowJag = 0.0f;

			DirectX::XMFLOAT4 plateColor{ 0.020f, 0.008f, 0.045f, 1.0f };
			DirectX::XMFLOAT4 inkColor{ 0.030f, 0.015f, 0.070f, 1.0f };
			DirectX::XMFLOAT4 darkColor{ 0.16f, 0.10f, 0.34f, 1.0f };
			DirectX::XMFLOAT4 midColor{ 0.50f, 0.42f, 0.80f, 1.0f };
			DirectX::XMFLOAT4 lightColor{ 0.94f, 0.92f, 1.00f, 1.0f };
			DirectX::XMFLOAT4 outlineColor{ 1.00f, 1.00f, 1.00f, 1.0f };
			DirectX::XMFLOAT4 rimColor{ 1.00f, 0.88f, 0.60f, 1.0f };
			DirectX::XMFLOAT4 accentColor{ 0.62f, 0.30f, 1.00f, 1.0f };
			DirectX::XMFLOAT4 beamColor{ 1.00f, 0.86f, 0.58f, 1.0f };
			DirectX::XMFLOAT4 echoColor{ 0.008f, 0.004f, 0.020f, 1.0f };
		};

		PersonaCutInShader() = default;
		~PersonaCutInShader() = default;

		bool EnsureReady();
		// capture は ModelCaptureRenderer の出力（R:光 G:地の明るさ B:輪郭 A:被覆）。
		void Draw(const Params& params, ID3D12DescriptorHeap* srvHeap, D3D12_GPU_DESCRIPTOR_HANDLE capture);
		void Term();

		bool IsReady() const { return m_shader.IsReady(); }
		const std::string& GetLastError() const { return m_shader.GetLastError(); }

	private:
		FullscreenShader2D m_shader;
	};
}
