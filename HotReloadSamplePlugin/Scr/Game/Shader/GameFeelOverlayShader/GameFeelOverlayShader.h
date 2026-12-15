#pragma once

#include "Pch.h"

#include <DirectXMath.h>
#include <string>

#include "Scr/Common/Shader/FullscreenShader2D/HotReloadFullscreenShader2D.h"

namespace HRShader
{
	// ゲーム中の手応えを画面へ足す全画面オーバーレイ。
	// 画面の閃光・画面端の脈動・危険時の暗転・シネマ風の上下帯を1パスで描く。
	// Textureは使わない。値が全部0なら discard して何も描かない。
	class GameFeelOverlayShader final
	{
	public:
		struct Params
		{
			// 0..1。画面全体へ一瞬かかる光。端ほど少し強い。
			float flash = 0.0f;
			// 0..1。画面の縁だけが光る脈動。
			float edge = 0.0f;
			// 0..1。縁から暗く沈む（ゲームオーバーなど）。
			float danger = 0.0f;
			// 0..1。上下の黒帯の出具合。1で letterboxHeight まで出る。
			float letterbox = 0.0f;
			// 画面の高さに対する帯1本の割合。
			float letterboxHeight = 0.11f;
			// 実時間。粒と揺らぎに使う。
			float time = 0.0f;

			DirectX::XMFLOAT4 flashColor{ 1.0f, 1.0f, 1.0f, 1.0f };
			DirectX::XMFLOAT4 edgeColor{ 1.0f, 0.85f, 0.45f, 1.0f };
			DirectX::XMFLOAT4 dangerColor{ 0.10f, 0.0f, 0.02f, 1.0f };
		};

		bool EnsureReady();
		void Draw(const Params& params);
		void Term();

		bool IsReady() const { return m_shader.IsReady(); }
		const std::string& GetLastError() const { return m_shader.GetLastError(); }

	private:
		FullscreenShader2D m_shader;
	};
}
