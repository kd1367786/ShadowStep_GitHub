#include "Pch.h"
#include "Scr/Common/Particle/WorldParticleSystem.h"

#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"

using namespace DirectX;

namespace
{
	// そよ風（以前の sys_AmbientMotes と同じ値）。
	constexpr float kBreezeSpeed = 0.22f;
	constexpr float kBreezeVerticalSpeed = 0.07f;
	constexpr float kBreezeSpatialFreq = 0.45f;   // 1/m
	constexpr float kBreezeTemporalFreq = 0.18f;  // 1/秒
	constexpr float kSurfaceLift = 0.02f;         // 当たった面から浮かせる距離
	constexpr float kFriction = 0.85f;
	// 粒ごとに、そよ風の場を読む位置をずらす量（m / rad）。
	// 風の場は波長が約14mとゆるやかなので、1か所から出た粒が同じ位置で風を読むと、全部が同じ向きへ流れる
	// （プレイヤーの足元の光が一方向にだけ広がって見える）。swayPhase（0..2π）で読む位置を
	// 1波長ほど散らし、粒ごとに違う向きの風に乗せる。1粒の中では風は滑らかに変わるので、揺れ方は変わらない。
	constexpr float kBreezeSampleSpreadX = 2.3f;
	constexpr float kBreezeSampleSpreadZ = 3.1f;

	float Saturate(float v) { return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f; }

	float SmoothStep(float edge0, float edge1, float x)
	{
		const float t = Saturate((x - edge0) / (edge1 - edge0));
		return t * t * (3.0f - 2.0f * t);
	}

	XMFLOAT3 Add(const XMFLOAT3& a, const XMFLOAT3& b) { return XMFLOAT3(a.x + b.x, a.y + b.y, a.z + b.z); }
	XMFLOAT3 Sub(const XMFLOAT3& a, const XMFLOAT3& b) { return XMFLOAT3(a.x - b.x, a.y - b.y, a.z - b.z); }
	XMFLOAT3 Scale(const XMFLOAT3& a, float s) { return XMFLOAT3(a.x * s, a.y * s, a.z * s); }
	float Length(const XMFLOAT3& a) { return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z); }
	XMFLOAT3 LerpColor(const XMFLOAT3& a, const XMFLOAT3& b, float t)
	{
		t = Saturate(t);
		return XMFLOAT3(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t);
	}

	ScreenParticleRenderer& Renderer() { return ShaderManager::Instance().ScreenParticles(); }

	bool Project(const GlowView& view, const XMFLOAT3& p, float& x, float& y, float& depth)
	{
		const XMVECTOR clip = XMVector4Transform(XMVectorSet(p.x, p.y, p.z, 1.0f), XMLoadFloat4x4(&view.viewProjection));
		const float w = XMVectorGetW(clip);
		if (!std::isfinite(w) || w < 0.15f) return false;
		const float ndcX = XMVectorGetX(clip) / w;
		const float ndcY = XMVectorGetY(clip) / w;
		if (std::fabs(ndcX) > 1.3f || std::fabs(ndcY) > 1.3f) return false;
		x = ndcX * view.halfWidth;
		y = ndcY * view.halfHeight;
		depth = w;
		return true;
	}
}

// =====================================================================
// GlowView
// =====================================================================
bool GlowView::BuildFromActiveCamera()
{
	const Camera* camera = Camera::GetActiveCamera();
	if (!camera) return false;
	const XMMATRIX proj = static_cast<XMMATRIX>(camera->GetProjMatrix());
	XMStoreFloat4x4(&viewProjection, static_cast<XMMATRIX>(camera->GetCameraViewMatrix()) * proj);
	halfWidth = Sprite2DCanvas::Width() * 0.5f;
	halfHeight = Sprite2DCanvas::Height() * 0.5f;
	const auto& p = camera->GetProjMatrix();
	focalPixels = p._22 * halfHeight;
	proj33 = p._33;
	proj43 = p._43;
	return std::isfinite(focalPixels) && focalPixels > 0.0f;
}

void GlowView::FillDrawParams(GlowDrawParams& out) const
{
	out.viewProjection = viewProjection;
	out.focalPixels = focalPixels;
	out.proj33 = proj33;
	out.proj43 = proj43;
}

// =====================================================================
// 動かす（GPU版は WorldParticle.hlsl に同じ式がある）
// =====================================================================
XMFLOAT3 WorldParticleMath::BreezeAt(const XMFLOAT3& p, float time, float strength)
{
	if (strength <= 0.0f) return XMFLOAT3(0.0f, 0.0f, 0.0f);
	const float t = time * kBreezeTemporalFreq * XM_2PI;
	const float k = kBreezeSpatialFreq;
	return Scale(XMFLOAT3(
		kBreezeSpeed * std::sin(p.z * k + t),
		kBreezeVerticalSpeed * std::sin((p.x + p.z) * k * 0.8f + t * 1.3f),
		kBreezeSpeed * std::cos(p.x * k + t * 0.8f)), strength);
}

void WorldParticleMath::Step(WorldParticle& s, float dt, float time, float breeze, const WorldParticleRaycast* raycast)
{
	s.age += dt;
	const float damp = std::exp(-s.drag * dt);
	// 抵抗は空気に対してかかる。漂う光は、止まるのではなくそよ風の速さへ寄っていく。
	const XMFLOAT3 samplePos(
		s.position.x + s.swayPhase * kBreezeSampleSpreadX,
		s.position.y,
		s.position.z + s.swayPhase * kBreezeSampleSpreadZ);
	const XMFLOAT3 air = s.floating ? BreezeAt(samplePos, time, breeze) : XMFLOAT3(0.0f, 0.0f, 0.0f);
	s.velocity.x = air.x + (s.velocity.x - air.x) * damp;
	s.velocity.y = air.y + (s.velocity.y - air.y) * damp - s.gravity * dt;
	s.velocity.z = air.z + (s.velocity.z - air.z) * damp;
	if (s.sway > 0.0f)
	{
		// 3軸を別々の波で揺らす。横は大きく、縦は控えめにして、ふわふわ漂って見せる。
		const float w = s.age * s.swayFrequency * XM_2PI + s.swayPhase;
		s.velocity.x += std::sin(w) * s.sway * dt;
		s.velocity.y += std::sin(w * 0.71f + 1.3f) * s.sway * 0.4f * dt;
		s.velocity.z += std::cos(w * 1.13f + 0.6f) * s.sway * dt;
	}
	const XMFLOAT3 next = Add(s.position, Scale(s.velocity, dt));

	if (s.bounce && raycast && *raycast)
	{
		const XMFLOAT3 move = Sub(next, s.position);
		XMFLOAT3 hitPoint{};
		XMFLOAT3 n{};
		if (Length(move) >= 1.0e-4f && (*raycast)(s.position, next, hitPoint, n))
		{
			const float nLen = Length(n);
			if (std::isfinite(nLen) && nLen >= 1.0e-4f)
			{
				n = Scale(n, 1.0f / nLen);
				// 裏面に当たった時も、来た側へ跳ね返す。
				if (n.x * move.x + n.y * move.y + n.z * move.z > 0.0f) n = Scale(n, -1.0f);
				const float vn = s.velocity.x * n.x + s.velocity.y * n.y + s.velocity.z * n.z;
				if (vn < 0.0f)
				{
					const XMFLOAT3 normalPart = Scale(n, vn);
					const XMFLOAT3 tangentPart = Sub(s.velocity, normalPart);
					s.velocity = Add(Scale(tangentPart, kFriction), Scale(normalPart, -s.restitution));
				}
				s.position = Add(hitPoint, Scale(n, kSurfaceLift));
				// 強く当たった時だけ光らせる（床を転がっている間は光らない）。
				const float hitSpeed = Length(s.velocity);
				if (hitSpeed > 0.6f) s.flash = (std::max)(s.flash, Saturate(hitSpeed / 3.0f));
				s.flash = (std::max)(0.0f, s.flash - dt * 4.0f);
				return;
			}
		}
	}
	s.position = next;
	s.flash = (std::max)(0.0f, s.flash - dt * 4.0f);
}

GpuWorldParticle WorldParticleMath::ToGpu(const WorldParticle& p)
{
	GpuWorldParticle g{};
	g.position = p.position;
	g.age = p.age;
	g.velocity = p.velocity;
	g.life = p.life;
	g.color = p.color;
	g.radius = p.radius;
	g.gravity = p.gravity;
	g.drag = p.drag;
	g.sway = p.sway;
	g.swayFrequency = p.swayFrequency;
	g.swayPhase = p.swayPhase;
	g.flags = p.floating ? GpuWorldParticleFlags::Floating : 0u;
	g.flash = p.flash;
	return g;
}

// =====================================================================
// CPU版
// =====================================================================
void CpuWorldParticleSystem::SetCapacity(std::size_t capacity)
{
	m_capacity = (std::max)(capacity, std::size_t(1));
	while (m_particles.size() > m_capacity) m_particles.pop_front();
}

void CpuWorldParticleSystem::Add(const WorldParticle& p)
{
	if (m_particles.size() >= m_capacity) m_particles.pop_front();
	m_particles.push_back(p);
}

void CpuWorldParticleSystem::Simulate(float dt, float time, float breeze, const WorldParticleRaycast* raycast)
{
	if (dt > 0.0f)
	{
		for (WorldParticle& p : m_particles) WorldParticleMath::Step(p, dt, time, breeze, raycast);
	}
	m_particles.erase(std::remove_if(m_particles.begin(), m_particles.end(),
		[](const WorldParticle& p) { return p.age >= p.life; }), m_particles.end());
}

void CpuWorldParticleSystem::Draw(const GlowView& view, Texture& texture, const WorldGlowStyle& style)
{
	if (m_particles.empty()) return;
	const float brightness = (std::max)(style.brightness, 0.0f);
	const float sizeScale = (std::max)(style.sizeScale, 0.01f);

	// 以前の CollectSparks と同じ計算。
	m_items.clear();
	for (const WorldParticle& s : m_particles)
	{
		float x = 0.0f, y = 0.0f, depth = 0.0f;
		if (!Project(view, s.position, x, y, depth)) continue;
		const float t = Saturate(s.age / (std::max)(s.life, 1.0e-3f));
		const float fadeIn = s.floating ? SmoothStep(0.0f, 0.15f, t) : Saturate(t / 0.08f);
		const float fadeOut = s.floating ? 1.0f - SmoothStep(0.55f, 1.0f, t) : 1.0f - t * t;
		const float twinkle = s.floating ? 0.78f + 0.22f * std::sin(s.age * 2.2f + s.swayPhase * 3.0f) : 1.0f;
		const float alpha = brightness * fadeIn * fadeOut * twinkle * SmoothStep(0.4f, 1.5f, depth) * (1.0f + s.flash * 0.6f);
		if (alpha <= 0.01f) continue;
		const float shrink = s.floating ? 0.3f : 0.5f;
		const float worldRadius = s.radius * sizeScale * (1.0f - shrink * t) * (1.0f + s.flash * 0.8f);
		const float radius = std::clamp(worldRadius * view.focalPixels / depth, 0.8f, 60.0f);
		const XMFLOAT3 color = LerpColor(s.color, XMFLOAT3(1.0f, 1.0f, 1.0f), (std::max)((1.0f - t) * 0.35f, s.flash));

		float stretch = 0.0f;
		float angle = 0.0f;
		if (Length(s.velocity) > 0.6f)
		{
			float px = 0.0f, py = 0.0f, pd = 0.0f;
			if (Project(view, Sub(s.position, Scale(s.velocity, 0.05f)), px, py, pd))
			{
				const float dx = x - px;
				const float dy = y - py;
				stretch = (std::min)(std::sqrt(dx * dx + dy * dy), radius * 5.0f);
				angle = std::atan2(dy, dx);
			}
		}

		// 1粒 = ふわっと広がる光 + 明るい芯。芯は白へ寄せて、光っているように見せる。
		DrawItem item{};
		item.depth = depth;
		const float occlusionDepth = style.occlusion ? depth : 0.0f;
		const float haloSize = radius * 5.0f;
		const float haloAlpha = Saturate(alpha * 0.22f);
		if (haloAlpha > 0.004f)
		{
			item.hasHalo = true;
			item.halo.center = XMFLOAT2(x, y);
			item.halo.size = XMFLOAT2(haloSize + stretch, haloSize);
			item.halo.color = XMFLOAT4(color.x, color.y, color.z, haloAlpha);
			item.halo.rotation = angle;
			item.halo.occlusionDepth = occlusionDepth;
		}
		const float coreSize = radius * 1.8f;
		const float coreAlpha = Saturate(alpha);
		if (coreAlpha > 0.004f)
		{
			const XMFLOAT3 c = LerpColor(color, XMFLOAT3(1.0f, 1.0f, 1.0f), 0.45f);
			item.hasCore = true;
			item.core.center = XMFLOAT2(x, y);
			item.core.size = XMFLOAT2(coreSize + stretch, coreSize);
			item.core.color = XMFLOAT4(c.x, c.y, c.z, coreAlpha);
			item.core.rotation = angle;
			item.core.occlusionDepth = occlusionDepth;
		}
		if (item.hasHalo || item.hasCore) m_items.push_back(item);
	}
	if (m_items.empty()) return;

	// 奥から手前へ（通常のアルファで重ねるので順番が見た目に効く）。並べた順のまま1回で描く。
	std::sort(m_items.begin(), m_items.end(), [](const DrawItem& a, const DrawItem& b) { return a.depth > b.depth; });
	m_instances.clear();
	for (const DrawItem& item : m_items)
	{
		if (item.hasHalo) m_instances.push_back(item.halo);
		if (item.hasCore) m_instances.push_back(item.core);
	}

	auto& renderer = Renderer();
	if (renderer.IsReady())
	{
		const float proj[2] = { view.proj33, view.proj43 };
		renderer.DrawInstances(texture, m_instances.data(), static_cast<std::uint32_t>(m_instances.size()), false, proj);
		renderer.EndBatch();
		return;
	}
	// レンダラーが使えない時だけ、以前と同じ1枚ずつの描画（深度では隠さない）。
	auto& sprite = ShaderManager::Instance().Sprite2D();
	for (const ScreenParticleInstance& inst : m_instances)
	{
		const XMFLOAT4 rect(0.0f, 0.0f, inst.size.x, inst.size.y);
		const XMMATRIX world = XMMatrixRotationZ(inst.rotation) * XMMatrixTranslation(inst.center.x, inst.center.y, 0.0f);
		sprite.DrawRegionVfx(texture, &rect, &inst.uvRect, &inst.color, world, false);
	}
}

// =====================================================================
// GPU版
// =====================================================================
GpuWorldParticleSystem::~GpuWorldParticleSystem()
{
	if (m_pool != ScreenParticleRenderer::kInvalidPool)
	{
		try { Renderer().DestroyGpuPool(m_pool); }
		catch (...) {}
		m_pool = ScreenParticleRenderer::kInvalidPool;
	}
}

void GpuWorldParticleSystem::SetCapacity(std::uint32_t capacity)
{
	capacity = std::clamp(capacity, 64u, 1u << 20);
	if (capacity == m_capacity) return;
	m_capacity = capacity;
	if (m_pool != ScreenParticleRenderer::kInvalidPool)
	{
		Renderer().DestroyGpuPool(m_pool);
		m_pool = ScreenParticleRenderer::kInvalidPool;
	}
	m_pending.clear();
	m_expiry.clear();
}

bool GpuWorldParticleSystem::EnsurePool()
{
	if (m_pool != ScreenParticleRenderer::kInvalidPool) return true;
	if (!Renderer().IsReady()) return false;
	m_pool = Renderer().CreateGpuPool(m_capacity, GpuPoolKind::World);
	return m_pool != ScreenParticleRenderer::kInvalidPool;
}

void GpuWorldParticleSystem::Add(const WorldParticle& p)
{
	if (m_pending.size() >= m_capacity) m_pending.erase(m_pending.begin());
	m_pending.push_back(WorldParticleMath::ToGpu(p));
	m_expiry.push_back(m_time + (std::max)(p.life - p.age, 0.0f) + 0.1f);
	if (m_expiry.size() > m_capacity) m_expiry.pop_front();
}

void GpuWorldParticleSystem::Advance(float dt)
{
	if (!std::isfinite(dt) || dt <= 0.0f) return;
	m_time += dt;
	m_pendingDt = (std::min)(m_pendingDt + dt, 0.25f);
	m_expiry.erase(std::remove_if(m_expiry.begin(), m_expiry.end(), [this](float t) { return t <= m_time; }), m_expiry.end());
}

void GpuWorldParticleSystem::Clear()
{
	m_pending.clear();
	m_expiry.clear();
	m_pendingDt = 0.0f;
	m_clearRequested = true;
}

void GpuWorldParticleSystem::Draw(const GlowView& view, Texture& texture, const WorldGlowStyle& style, float breeze)
{
	if (!EnsurePool()) return;
	auto& renderer = Renderer();
	if (m_clearRequested)
	{
		renderer.ClearGpuPool(m_pool);
		m_clearRequested = false;
	}
	if (!m_pending.empty() || m_pendingDt > 0.0f)
	{
		GpuWorldSimParams sim{};
		sim.dt = m_pendingDt;
		sim.time = m_time;
		sim.breezeStrength = breeze;
		renderer.SimulateWorldPool(m_pool, m_pending.data(), static_cast<std::uint32_t>(m_pending.size()), sim);
		m_pending.clear();
		m_pendingDt = 0.0f;
	}
	if (!m_expiry.empty())
	{
		GlowDrawParams params{};
		view.FillDrawParams(params);
		params.brightness = (std::max)(style.brightness, 0.0f);
		params.sizeScale = (std::max)(style.sizeScale, 0.01f);
		params.time = m_time;
		params.occlusion = style.occlusion;
		renderer.DrawWorldPool(m_pool, texture, params);
	}
	renderer.EndBatch();
}
