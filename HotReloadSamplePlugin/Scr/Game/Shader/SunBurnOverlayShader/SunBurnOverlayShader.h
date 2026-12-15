#pragma once

#include "Pch.h"

#include <DirectXMath.h>
#include <string>

#include "Scr/Common/Shader/FullscreenShader2D/HotReloadFullscreenShader2D.h"

namespace HRShader
{
	class SunBurnOverlayShader final
	{
	public:
		struct Params
		{
			float intensity = 0.0f;
			float gauge = 0.0f;
			float time = 0.0f;
			float edgeWidth = 0.34f;
			float centerClear = 0.34f;
			float noiseScale = 18.0f;
			float flickerSpeed = 8.0f;
			float crackStrength = 0.55f;
			float heatStrength = 0.35f;
			float pulseStrength = 0.18f;
			float alphaScale = 1.0f;
			float hazardBlend = 0.0f; // 0=日向焼け / 1=夜の侵食
			float combinedHazard = 0.0f; // 日向ダメージと夜ダメージが同時なら1
			float nightWarningProgress = 0.0f;
			float nightDangerProgress = 0.0f;
			float nightState = 0.0f; // 0=Off / 1=Warning / 2=Danger
			float nightIndicatorOpacity = 1.0f;
			float nightIndicatorScale = 1.12f;
			float nightIndicatorY = 0.105f;
			DirectX::XMFLOAT4 burnColor{ 1.0f, 0.24f, 0.02f, 1.0f };
			DirectX::XMFLOAT4 coreColor{ 1.0f, 0.92f, 0.28f, 1.0f };
			DirectX::XMFLOAT4 darkColor{ 0.10f, 0.018f, 0.0f, 1.0f };
			DirectX::XMFLOAT4 nightEdgeColor{ 0.12f, 0.34f, 0.88f, 1.0f };
			DirectX::XMFLOAT4 nightCoreColor{ 0.40f, 0.58f, 1.00f, 1.0f };
			DirectX::XMFLOAT4 nightDarkColor{ 0.030f, 0.040f, 0.140f, 1.0f };
		};

		SunBurnOverlayShader() = default;
		~SunBurnOverlayShader() = default;

		bool EnsureReady();
		void Draw(const Params& params);
		void Term();

		bool IsReady() const { return m_shader.IsReady(); }
		const std::string& GetLastError() const { return m_shader.GetLastError(); }

	private:
		FullscreenShader2D m_shader;
	};
}
