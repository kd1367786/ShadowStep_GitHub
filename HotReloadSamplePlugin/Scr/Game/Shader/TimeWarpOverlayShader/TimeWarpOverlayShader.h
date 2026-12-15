#pragma once

#include "Pch.h"

#include <DirectXMath.h>
#include <string>

#include "Scr/Common/Shader/FullscreenShader2D/HotReloadFullscreenShader2D.h"

namespace HRShader
{
	// 時間操作中の画面演出。Textureを貼らず、時計盤・時環・流線・粒子を
	// すべてPixelShader内で組み立てる。解像度が変わっても滲まない。
	class TimeWarpOverlayShader final
	{
	public:
		struct Params
		{
			// 0で完全非表示。フェードはSystem側で作る。
			float intensity = 0.0f;
			// -1=巻き戻し / 0=停止 / +1=加速。中間はダイアルのつまみ位置。
			float flow = 0.0f;
			// 実時間。時間が止まっても演出だけは流し続ける。
			float time = 0.0f;
			// 時間ゲージ。時計の外周リングの残量として出る。
			float gauge = 1.0f;
			// 再生倍率を0〜1へ正規化したもの。針と流線の速さになる。
			float speed01 = 0.0f;
			// 切り替わった瞬間の衝撃波。1→0へ落とす。
			float flash = 0.0f;
			// ゲージ残りわずか。0=余裕 / 1=空。上がるほど画面端が赤く、速く脈打つ。
			float lowGauge = 0.0f;

			float vignetteStart = 0.52f;
			float vignetteWidth = 0.60f;
			float ringDensity = 7.0f;
			float ringSpeed = 0.55f;
			float streakStrength = 0.85f;
			float clockOpacity = 0.55f;
			float clockScale = 1.0f;
			float grainStrength = 0.30f;
			float alphaScale = 1.0f;
			float centerX = 0.5f;
			float centerY = 0.5f;
			float scanlineStrength = 0.65f;
			float swirlStrength = 0.70f;

			DirectX::XMFLOAT4 rewindEdgeColor{ 0.08f, 0.32f, 0.72f, 1.0f };
			DirectX::XMFLOAT4 rewindCoreColor{ 0.52f, 0.86f, 1.00f, 1.0f };
			DirectX::XMFLOAT4 forwardEdgeColor{ 0.62f, 0.26f, 0.03f, 1.0f };
			DirectX::XMFLOAT4 forwardCoreColor{ 1.00f, 0.82f, 0.38f, 1.0f };
			DirectX::XMFLOAT4 pauseColor{ 0.34f, 0.46f, 0.62f, 1.0f };
			DirectX::XMFLOAT4 flashColor{ 0.92f, 0.97f, 1.00f, 1.0f };
		};

		TimeWarpOverlayShader() = default;
		~TimeWarpOverlayShader() = default;

		bool EnsureReady();
		void Draw(const Params& params);
		void Term();

		bool IsReady() const { return m_shader.IsReady(); }
		const std::string& GetLastError() const { return m_shader.GetLastError(); }

	private:
		FullscreenShader2D m_shader;
	};
}
