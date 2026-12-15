#pragma once

#include "Pch.h"

#include <d3d12.h>
#include <wrl/client.h>
#include <cstdint>
#include <string>

#include "Framework/Graphics/Resources/RenderTarget.h"
#include "Scr/Common/Shader/FullscreenShader2D/HotReloadFullscreenShader2D.h"

namespace HRShader
{
	// 湾曲UI用のオフスクリーン面。
	//
	// 使い方は Sprite2D パスの途中で挟む。
	//   1. Begin()  … 描画先をこの面へ切り替えて透明でクリアする
	//   2. 対象の2D UIを普通に描く
	//   3. Composite() … 元のRTVへ戻し、この面を歪めながら1枚で合成する
	//
	// 帯も文字も「一度ラスタライズしてから同じ関数で歪める」ため、
	// 文字の内部まで連続的に曲がる。短冊分割では出せない部分。
	class CurvedUiSurface final
	{
	public:
		struct WarpParams
		{
			float centerX = 0.0f;
			float curveDepth = 90.0f;
			float halfWidth = 640.0f;
			float curveSkew = 0.25f;
			float linearRise = 60.0f;
			float waveAmplitude = 16.0f;
			float waveFrequency = 2.2f;
			float wavePhase = 0.6f;
			float thicknessWave = 0.20f;
			float thicknessWaveFrequency = 2.6f;
			float thicknessWavePhase = 0.0f;

			float anchorY = 255.0f;   // 太さの基準線。ここを軸に縦方向へ拡縮する。
			float thicknessLeft = 1.45f;
			float thicknessRight = 0.35f;
			float thicknessPower = 1.35f;
			float waistPosition = 0.62f;
			float waistDepth = 0.22f;
			float waistWidth = 0.16f;
			float thicknessAnchor = 0.0f;
		};

		CurvedUiSurface() = default;
		~CurvedUiSurface();

		CurvedUiSurface(const CurvedUiSurface&) = delete;
		CurvedUiSurface& operator=(const CurvedUiSurface&) = delete;

		// 画面サイズが変わっていれば作り直す。描く直前に毎回呼んでよい。
		bool EnsureReady(uint32_t width, uint32_t height);
		void Term();

		bool IsReady() const { return m_ready; }
		const std::string& GetLastError() const { return m_lastError; }

		// オフスクリーンへ切り替える。戻り値falseなら何も変更していない。
		bool Begin();
		// 元のRTVへ戻して歪めて合成する。Begin()がtrueを返した時だけ呼ぶこと。
		void Composite(const WarpParams& params);

	private:
		bool CreateSrv();

		bool m_ready = false;
		bool m_active = false;
		uint32_t m_width = 0;
		uint32_t m_height = 0;
		std::string m_lastError;

		RenderTarget m_rt;
		Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_srvHeap;
		D3D12_GPU_DESCRIPTOR_HANDLE m_srvGpu{};
		FullscreenShader2D m_warp;
	};
}
