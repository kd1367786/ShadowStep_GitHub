#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <vector>

#include <DirectXMath.h>

#include "Framework/Graphics/Particles/ScreenParticleRenderer.h"

class Texture;

// =====================================================================
// 3Dの光の粒（ワールド空間）。プレイヤーの軌跡・ジャンプの輪・着地の光・霊気などに使う。
//
// 粒はワールドの中を飛び、毎フレーム画面へ映して「光の広がり + 芯」の2枚で描く
// （以前の sys_AmbientMotes の軌跡と同じ見た目）。物の裏の粒は深度バッファで隠す。
//
//  - CPU版: CPUで動かす。壁や床で跳ね返せる（物理エンジンへのレイ）。粒を奥から手前へ並べて描く。
//  - GPU版: Compute Shader で動かす。物理エンジンに問い合わせられないので跳ね返らない。
//           粒が多い常時の演出（霊気など）向き。
// =====================================================================

struct WorldParticle
{
	DirectX::XMFLOAT3 position{};
	DirectX::XMFLOAT3 velocity{};
	float age = 0.0f;
	float life = 1.0f;
	float radius = 0.05f;       // 光の芯の半径（m）
	float gravity = 0.0f;       // 下向きの加速度（負なら昇る）
	float drag = 1.0f;
	float restitution = 0.55f;  // 跳ね返る強さ（CPU版で bounce の時だけ）
	float flash = 0.0f;         // 跳ねた瞬間に明るくなる量（0..1）
	DirectX::XMFLOAT3 color{ 1.0f, 1.0f, 1.0f };
	bool floating = false;      // 空中に漂う光（そよ風に乗る・ゆっくり灯って消える）
	bool bounce = false;        // 壁や床で跳ね返る（CPU版だけ）
	float sway = 0.0f;
	float swayFrequency = 0.5f;
	float swayPhase = 0.0f;
};

// 1フレームの描画条件。
struct GlowView
{
	DirectX::XMFLOAT4X4 viewProjection{};
	float halfWidth = 640.0f;
	float halfHeight = 360.0f;
	float focalPixels = 1.0f;   // 1m先の1mが2Dキャンバスの何単位になるか
	float proj33 = 1.0f;
	float proj43 = 0.0f;

	bool BuildFromActiveCamera();
	void FillDrawParams(GlowDrawParams& out) const;
};

// 当たり判定。from から to へ動く間に何かに当たったら、当たった点と面の向きを返す。
using WorldParticleRaycast = std::function<bool(const DirectX::XMFLOAT3& from, const DirectX::XMFLOAT3& to,
	DirectX::XMFLOAT3& hitPoint, DirectX::XMFLOAT3& hitNormal)>;

namespace WorldParticleMath
{
	// その場所の空気の流れ（そよ風）。GPU版の BreezeAt と同じ式。
	DirectX::XMFLOAT3 BreezeAt(const DirectX::XMFLOAT3& p, float time, float strength);
	// 1フレーム分動かす。raycast があり bounce の粒なら、壁や床で跳ね返す。
	void Step(WorldParticle& p, float dt, float time, float breeze, const WorldParticleRaycast* raycast);
	GpuWorldParticle ToGpu(const WorldParticle& p);
}

// 見た目の共通設定（明るさ・大きさの倍率・深度で隠すか）。
struct WorldGlowStyle
{
	float brightness = 1.0f;
	float sizeScale = 1.0f;
	bool occlusion = true;
};

class CpuWorldParticleSystem
{
public:
	explicit CpuWorldParticleSystem(std::size_t capacity = 1000) : m_capacity(capacity) {}

	void SetCapacity(std::size_t capacity);
	std::size_t Capacity() const { return m_capacity; }
	std::size_t Count() const { return m_particles.size(); }

	void Add(const WorldParticle& p);
	void Simulate(float dt, float time, float breeze, const WorldParticleRaycast* raycast);
	void Clear() { m_particles.clear(); }

	// 奥から手前へ並べて、1回のドローコールで描く。最後に SpriteShader の状態へ戻す。
	void Draw(const GlowView& view, Texture& texture, const WorldGlowStyle& style);

private:
	struct DrawItem
	{
		float depth = 0.0f;
		ScreenParticleInstance halo{};
		ScreenParticleInstance core{};
		bool hasHalo = false;
		bool hasCore = false;
	};

	std::size_t m_capacity = 1000;
	std::deque<WorldParticle> m_particles;
	std::vector<DrawItem> m_items;
	std::vector<ScreenParticleInstance> m_instances;
};

class GpuWorldParticleSystem
{
public:
	explicit GpuWorldParticleSystem(std::uint32_t capacity = 2048) : m_capacity(capacity) {}
	~GpuWorldParticleSystem();
	GpuWorldParticleSystem(const GpuWorldParticleSystem&) = delete;
	GpuWorldParticleSystem& operator=(const GpuWorldParticleSystem&) = delete;

	void SetCapacity(std::uint32_t capacity);
	std::uint32_t Capacity() const { return m_capacity; }

	void Add(const WorldParticle& p);
	void Advance(float dt);
	void Clear();
	std::size_t ApproxCount() const { return m_expiry.size() + m_pending.size(); }

	// 新しい粒を入れて動かし（このフレームで最初の1回だけ）、1回のドローコールで描く。
	void Draw(const GlowView& view, Texture& texture, const WorldGlowStyle& style, float breeze);

private:
	bool EnsurePool();

	std::uint32_t m_capacity = 2048;
	ScreenParticleRenderer::PoolHandle m_pool = ScreenParticleRenderer::kInvalidPool;
	std::vector<GpuWorldParticle> m_pending;
	float m_pendingDt = 0.0f;
	float m_time = 0.0f;
	bool m_clearRequested = false;
	std::deque<float> m_expiry;
};
