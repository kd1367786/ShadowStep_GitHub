#pragma once

#include "Pch.h"

#include <array>
#include <DirectXMath.h>
#include <string>

#include "Scr/Common/Shader/FullscreenShader2D/HotReloadFullscreenShader2D.h"

namespace HRShader
{
	// ステージセレクトのゴースト（3Dモデル）の、ふれあいのエフェクトを描く。
	//   Draw      : 粒（人魂・キラキラ・Zzz・怒りマーク・汗・鼻ちょうちん）
	//   DrawTrail : なでた手の軌跡（光の筋）
	// 動きは PersonaGhostBrain が決め、このクラスは渡された位置と大きさで描くだけ。
	class PersonaGhostFxShader final
	{
	public:
		enum class ParticleType : int
		{
			Wisp = 0,    // 人魂
			Sparkle = 1, // キラキラ
			Sleep = 2,   // Z
			Anger = 3,   // 怒りマーク
			Sweat = 4,   // 汗
			// 鼻ちょうちん。粒の座標 (kBubbleNoseX, kBubbleNoseY)（大きさ単位）が付け根（鼻）になる。
			Bubble = 5,
			BubblePop = 6,        // はじける。alpha が残り（1→0）
			BubbleMirrored = 7,   // 左右反転（顔が左を向いている時）
			BubblePopMirrored = 8,
		};
		// 鼻ちょうちんの付け根（鼻）の、粒の中心からの位置（大きさ単位、+Y が下）。
		static constexpr float kBubbleNoseX = -0.98f;
		static constexpr float kBubbleNoseY = 0.54f;

		// 位置はゴーストの中心からの相対（ゴーストの高さを1、+Yが下）。
		struct Particle
		{
			DirectX::XMFLOAT2 position{ 0.0f, 0.0f };
			float size = 0.0f;  // 0で無し
			ParticleType type = ParticleType::Wisp;
			float alpha = 1.0f;
			// 粒ごとの色違い 0..1（キラキラ・Z の色、鼻ちょうちんの虹色）。生まれた時に決めて変えない。
			float seed = 0.0f;
		};
		static constexpr int kMaxParticles = 18;

		// 軌跡の点（画面座標）。age は 0..1 で、1 で消える。connect なら1つ前の点と線でつなぐ。
		struct TrailPoint
		{
			DirectX::XMFLOAT2 position{ 0.0f, 0.0f };
			float age = 0.0f;
			bool connect = false;
		};
		static constexpr int kMaxTrail = 18;

		struct TrailParams
		{
			float time = 0.0f;
			float opacity = 1.0f;
			DirectX::XMFLOAT4 trailColor{ 0.85f, 0.75f, 1.0f, 1.0f };
			std::array<TrailPoint, kMaxTrail> trail{};
			int trailCount = 0;
		};

		struct Params
		{
			float time = 0.0f;
			float opacity = 1.0f;
			DirectX::XMFLOAT2 center{ -0.58f, -0.11f };
			float height = 0.46f;
			DirectX::XMFLOAT4 wispColor{ 0.72f, 0.55f, 1.0f, 1.0f };
			DirectX::XMFLOAT4 sparkleColor{ 1.0f, 0.95f, 0.72f, 1.0f };
			DirectX::XMFLOAT4 inkColor{ 0.03f, 0.015f, 0.07f, 1.0f };
			std::array<Particle, kMaxParticles> particles{};
			int count = 0;
		};

		PersonaGhostFxShader() = default;
		~PersonaGhostFxShader() = default;

		bool EnsureReady();
		// srv は何でもよい（シェーダーは読まない）。全画面2Dの土台がテクスチャ付きの描画でだけ大きい定数を渡せるため。
		void Draw(const Params& params, ID3D12DescriptorHeap* srvHeap, D3D12_GPU_DESCRIPTOR_HANDLE dummySrv);
		void DrawTrail(const TrailParams& params, ID3D12DescriptorHeap* srvHeap, D3D12_GPU_DESCRIPTOR_HANDLE dummySrv);
		void Term();

	private:
		FullscreenShader2D m_shader;
	};

	// 鼻ちょうちんの動き。眠っている間、寝息に合わせてふくらみ・しぼみ、何回かに1回はじける。起きたらはじける。
	// ステージセレクトのゴースト（PersonaGhostBrain）とステージのプレイヤー（sys_PlayerEmote）が使う。
	struct GhostNoseBubble
	{
		static constexpr float kBreathSeconds = 2.6f;   // 寝息1回の長さ
		static constexpr float kPopSeconds = 0.28f;
		// 一番ふくらんだ時の大きさ（粒の大きさ。半径はこの 0.74 倍）。高さ 1 に対する割合。
		static constexpr float kMaxSize = 0.095f;

		float scale = 0.0f;       // 0..1（0で無し）
		float pop = -1.0f;        // はじけている途中 0..1、はじけていなければ -1
		float phase = 0.0f;       // 寝息の回数
		float popAt = 4.5f;       // この回数のふくらみ切った所ではじける
		float cooldown = 0.0f;    // はじけてから次にふくらみ始めるまで
		uint32_t random = 0x7F4A7C15u;

		void Reset() { scale = 0.0f; pop = -1.0f; phase = 0.0f; popAt = 4.5f; cooldown = 0.0f; }

		void Update(float dt, bool sleeping)
		{
			if (!(dt >= 0.0f)) dt = 0.0f;
			if (pop >= 0.0f)
			{
				pop += dt / kPopSeconds;
				if (pop >= 1.0f) { pop = -1.0f; cooldown = 0.9f; }
			}
			if (!sleeping)
			{
				if (scale > 0.12f && pop < 0.0f) pop = 0.0f;
				scale = 0.0f; phase = 0.0f; cooldown = 0.0f;
				return;
			}
			if (pop >= 0.0f || cooldown > 0.0f)
			{
				cooldown = (cooldown > dt) ? cooldown - dt : 0.0f;
				scale = 0.0f; phase = 0.0f;
				return;
			}
			phase += dt / kBreathSeconds;
			// 吸って大きく・吐いて小さく。ふくらみ始めの半周は 0 から育てる。
			const float breath = 0.5f - 0.5f * std::cos(6.2831853f * phase);
			const float grow = (std::min)(1.0f, phase / 0.5f);
			scale = grow * (0.40f + 0.60f * breath);
			if (phase >= popAt)
			{
				pop = 0.0f; scale = 0.0f; phase = 0.0f;
				// 次は 3〜5 回目のふくらみ切った所（x.5）で
				uint32_t x = random ? random : 0x9E3779B9u;
				x ^= x << 13; x ^= x >> 17; x ^= x << 5; random = x;
				popAt = 3.5f + static_cast<float>(x % 3u);
			}
		}

		// 粒として足す。付け根（粒の座標の kBubbleNose）が nose に来るように置く。
		// nose は粒と同じ座標（中心からの相対、高さ1、+Yが下）。side は顔の右が画面の右なら +1。
		static void Append(PersonaGhostFxShader::Params& pp, float bubbleScale, float bubblePop,
			const DirectX::XMFLOAT2& nose, float side, float maxSize = kMaxSize)
		{
			using Fx = PersonaGhostFxShader;
			if (pp.count >= Fx::kMaxParticles) return;
			const bool popping = bubblePop >= 0.0f;
			if (!popping && bubbleScale <= 0.001f) return;
			const float size = maxSize * (popping ? 0.85f : bubbleScale);
			const float s = (side < 0.0f) ? -1.0f : 1.0f;
			auto& b = pp.particles[static_cast<size_t>(pp.count++)];
			b.position = { nose.x - Fx::kBubbleNoseX * s * size, nose.y - Fx::kBubbleNoseY * size };
			b.size = size;
			b.seed = 0.0f;
			b.type = popping ? (s > 0.0f ? Fx::ParticleType::BubblePop : Fx::ParticleType::BubblePopMirrored)
				: (s > 0.0f ? Fx::ParticleType::Bubble : Fx::ParticleType::BubbleMirrored);
			const float a = 1.0f - bubblePop;
			b.alpha = popping ? (a < 0.0f ? 0.0f : (a > 1.0f ? 1.0f : a)) : 1.0f;
		}
	};
}
