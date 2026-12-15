#include "Pch.h"
#include "Scr/Common/Particle/ScreenParticleSystem.h"

#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"

using namespace DirectX;

namespace
{
	float Saturate(float v)
	{
		return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f;
	}

	ScreenParticleRenderer& Renderer()
	{
		return ShaderManager::Instance().ScreenParticles();
	}

	// レンダラーが使えない時（初期化失敗）だけ使う、以前と同じ1枚ずつの描画。
	void DrawInstancesFallback(Texture& texture, const std::vector<ScreenParticleInstance>& instances, bool additive)
	{
		auto& sprite = ShaderManager::Instance().Sprite2D();
		sprite.SetAdditiveBlend(additive);
		for (const ScreenParticleInstance& inst : instances)
		{
			const XMFLOAT4 rect(0.0f, 0.0f, inst.size.x, inst.size.y);
			const XMMATRIX world = XMMatrixRotationZ(inst.rotation) * XMMatrixTranslation(inst.center.x, inst.center.y, 0.0f);
			sprite.DrawRegionVfx(texture, &rect, &inst.uvRect, &inst.color, world, false);
		}
		sprite.SetAdditiveBlend(false);
	}
}

// =====================================================================
// ScreenParticleView
// =====================================================================
bool ScreenParticleView::BuildFromActiveCamera()
{
	const Camera* camera = Camera::GetActiveCamera();
	if (!camera) return false;

	const XMMATRIX vp = static_cast<XMMATRIX>(camera->GetCameraViewMatrix()) * static_cast<XMMATRIX>(camera->GetProjMatrix());
	XMStoreFloat4x4(&viewProjection, vp);
	const float width = Sprite2DCanvas::Width();
	const float height = Sprite2DCanvas::Height();
	halfWidth = width * 0.5f;
	halfHeight = height * 0.5f;
	canvasHeight = height;
	uiScale = height / 1080.0f;
	return true;
}

// =====================================================================
// 動かす・映す（CPU版。GPU版は ScreenParticle.hlsl に同じ式がある）
// =====================================================================
void ScreenParticleMath::Step(ScreenParticle& p, float dt)
{
	if (p.delay > 0.0f)
	{
		// 余韻の粒は、待ちが終わるまで動かさず出さない。
		p.delay -= dt;
		return;
	}
	p.age += dt;
	const float damp = std::exp(-p.drag * dt);
	p.velocity.x *= damp;
	p.velocity.y = p.velocity.y * damp - p.gravity * dt;
	float sway = 0.0f;
	if (p.swayAmplitude > 0.0f)
	{
		sway = std::sin(p.age * p.swayFrequency * XM_2PI + p.swayPhase) * p.swayAmplitude;
	}
	p.offset.x += (p.velocity.x + sway) * dt;
	p.offset.y += p.velocity.y * dt;
	p.rotation += p.spin * dt;
}

bool ScreenParticleMath::Project(const ScreenParticle& p, const ScreenParticleView& view, const ScreenParticleStyle& style, ScreenParticleInstance& out)
{
	if (p.delay > 0.0f || !(p.age < p.life)) return false;

	const XMVECTOR clip = XMVector4Transform(XMVectorSet(p.anchor.x, p.anchor.y, p.anchor.z, 1.0f), XMLoadFloat4x4(&view.viewProjection));
	const float w = XMVectorGetW(clip);
	if (!std::isfinite(w) || w < 0.1f) return false;
	const float ndcX = XMVectorGetX(clip) / w;
	const float ndcY = XMVectorGetY(clip) / w;
	if (std::fabs(ndcX) > view.ndcCull || std::fabs(ndcY) > view.ndcCull) return false;

	// 近い粒は少し大きく、遠いと小さく。2Dの見た目を保つため幅は抑える。
	const float depthScale = std::clamp(view.referenceDepth / w, style.depthScaleMin, style.depthScaleMax);
	const float unit = style.unitPixels * depthScale;

	const float t = Saturate(p.age / (std::max)(p.life, 1.0e-3f));
	const float fadeIn = p.fadeIn > 0.0f ? Saturate(t / p.fadeIn) : 1.0f;
	const float fadeOut = 1.0f - t * t;
	const float size = (p.size0 + (p.size1 - p.size0) * (1.0f - (1.0f - t) * (1.0f - t))) * view.sizeScale * unit;
	if (size <= 0.5f) return false;

	XMFLOAT4 color(
		p.color0.x + (p.color1.x - p.color0.x) * t,
		p.color0.y + (p.color1.y - p.color0.y) * t,
		p.color0.z + (p.color1.z - p.color0.z) * t,
		Saturate(p.color0.w * fadeIn * fadeOut * view.alphaScale));
	if (color.w <= 1.0e-3f) return false;

	const float x = ndcX * view.halfWidth + p.offset.x * unit;
	const float y = ndcY * view.halfHeight + p.offset.y * unit;
	float rotation = p.rotation;
	float sizeX = size;
	float sizeY = p.flat ? size * view.flatSquash : size;
	if (p.alignToVelocity)
	{
		// 流れ星の筋: 動く向きへ回し、速いほど長く伸ばす。
		const float speed = std::sqrt(p.velocity.x * p.velocity.x + p.velocity.y * p.velocity.y);
		if (speed > 1.0e-3f) rotation = std::atan2(p.velocity.y, p.velocity.x);
		sizeX = size * (1.0f + p.stretch * speed);
		sizeY = size * 0.6f;
	}
	if (p.flip > 0.0f)
	{
		// 裏返る: 横幅だけを cos で縮めて、板がくるくる回るように見せる。
		sizeX *= (std::max)(0.15f, std::fabs(std::cos(p.age * p.flip + p.swayPhase)));
	}
	// 大きすぎる粒は薄くし、上限で頭打ちにする（HUD ごと塗りつぶさないように）。
	const float largest = (std::max)(sizeX, sizeY);
	if (largest > style.softLimitPixels)
	{
		color.w *= style.softLimitPixels / largest;
		if (largest > style.hardLimitPixels)
		{
			const float k = style.hardLimitPixels / largest;
			sizeX *= k;
			sizeY *= k;
		}
		if (color.w <= 1.0e-3f) return false;
	}

	out.center = XMFLOAT2(x, y);
	out.size = XMFLOAT2(sizeX, sizeY);
	out.color = color;
	out.uvRect = XMFLOAT4(0.0f, 0.0f, 1.0f, 1.0f);
	out.rotation = rotation;
	return true;
}

GpuScreenParticle ScreenParticleMath::ToGpu(const ScreenParticle& p)
{
	GpuScreenParticle g{};
	g.anchor = p.anchor;
	g.age = p.age;
	g.offset = p.offset;
	g.velocity = p.velocity;
	g.gravity = p.gravity;
	g.drag = p.drag;
	g.life = p.life;
	g.delay = p.delay;
	g.size0 = p.size0;
	g.size1 = p.size1;
	g.rotation = p.rotation;
	g.spin = p.spin;
	g.color0 = p.color0;
	g.color1 = p.color1;
	g.swayAmplitude = p.swayAmplitude;
	g.swayFrequency = p.swayFrequency;
	g.swayPhase = p.swayPhase;
	g.fadeIn = p.fadeIn;
	g.stretch = p.stretch;
	g.flip = p.flip;
	g.flags = (p.flat ? GpuScreenParticleFlags::Flat : 0u) | (p.alignToVelocity ? GpuScreenParticleFlags::AlignToVelocity : 0u);
	g.drawKey = p.DrawKey();
	return g;
}

// =====================================================================
// CPU版
// =====================================================================
void CpuScreenParticleSystem::SetCapacity(std::size_t capacity)
{
	m_capacity = (std::max)(capacity, std::size_t(1));
	while (m_particles.size() > m_capacity) m_particles.pop_front();
}

void CpuScreenParticleSystem::Add(const ScreenParticle& p)
{
	if (m_particles.size() >= m_capacity) m_particles.pop_front();
	m_particles.push_back(p);
}

void CpuScreenParticleSystem::Simulate(float dt)
{
	for (ScreenParticle& p : m_particles) ScreenParticleMath::Step(p, dt);
	m_particles.erase(std::remove_if(m_particles.begin(), m_particles.end(),
		[](const ScreenParticle& p) { return p.age >= p.life; }), m_particles.end());
}

void CpuScreenParticleSystem::Draw(const ScreenParticleView& view, const ScreenParticleDrawPass* passes, std::size_t passCount)
{
	if (m_particles.empty() || !passes || passCount == 0) return;

	// パスごとに振り分ける（粒の配列は1回だけ見る）。
	if (m_buckets.size() < passCount) m_buckets.resize(passCount);
	for (std::size_t i = 0; i < passCount; ++i) m_buckets[i].clear();
	m_passIndex.clear();
	for (std::size_t i = 0; i < passCount; ++i)
	{
		if (passes[i].texture) m_passIndex.emplace(passes[i].key, i);
	}

	ScreenParticleInstance inst{};
	for (const ScreenParticle& p : m_particles)
	{
		const auto it = m_passIndex.find(p.DrawKey());
		if (it == m_passIndex.end()) continue;
		if (ScreenParticleMath::Project(p, view, passes[it->second].style, inst))
			m_buckets[it->second].push_back(inst);
	}

	auto& renderer = Renderer();
	const bool batched = renderer.IsReady();
	for (std::size_t i = 0; i < passCount; ++i)
	{
		const auto& bucket = m_buckets[i];
		if (bucket.empty() || !passes[i].texture) continue;
		if (batched)
			renderer.DrawInstances(*passes[i].texture, bucket.data(), static_cast<std::uint32_t>(bucket.size()), passes[i].additive);
		else
			DrawInstancesFallback(*passes[i].texture, bucket, passes[i].additive);
	}
	renderer.EndBatch();
}

// =====================================================================
// GPU版
// =====================================================================
GpuScreenParticleSystem::~GpuScreenParticleSystem()
{
	if (m_pool != ScreenParticleRenderer::kInvalidPool)
	{
		try { Renderer().DestroyGpuPool(m_pool); }
		catch (...) {}
		m_pool = ScreenParticleRenderer::kInvalidPool;
	}
}

bool GpuScreenParticleSystem::IsSupported()
{
	return Renderer().IsReady();
}

void GpuScreenParticleSystem::SetCapacity(std::uint32_t capacity)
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
	m_aliveUntil.clear();
	m_expiry.clear();
}

bool GpuScreenParticleSystem::EnsurePool()
{
	if (m_pool != ScreenParticleRenderer::kInvalidPool) return true;
	if (!IsSupported()) return false;
	m_pool = Renderer().CreateGpuPool(m_capacity);
	return m_pool != ScreenParticleRenderer::kInvalidPool;
}

void GpuScreenParticleSystem::Add(const ScreenParticle& p)
{
	// 描かれないフレームが続いても溜まり続けないよう、容量までにする（古い方を捨てる）。
	if (m_pending.size() >= m_capacity) m_pending.erase(m_pending.begin());
	m_pending.push_back(ScreenParticleMath::ToGpu(p));

	const float until = m_time + (std::max)(p.delay, 0.0f) + (std::max)(p.life - p.age, 0.0f) + 0.1f;
	float& alive = m_aliveUntil[p.DrawKey()];
	alive = (std::max)(alive, until);
	m_expiry.push_back(until);
	if (m_expiry.size() > m_capacity) m_expiry.pop_front();
}

void GpuScreenParticleSystem::Advance(float dt)
{
	if (!std::isfinite(dt) || dt <= 0.0f) return;
	m_time += dt;
	// 描かれないフレームが長く続いた後に一気に進めると粒が飛ぶので、溜める時間は抑える。
	m_pendingDt = (std::min)(m_pendingDt + dt, 0.25f);
	m_expiry.erase(std::remove_if(m_expiry.begin(), m_expiry.end(), [this](float t) { return t <= m_time; }), m_expiry.end());
}

void GpuScreenParticleSystem::Clear()
{
	m_pending.clear();
	m_aliveUntil.clear();
	m_expiry.clear();
	m_pendingDt = 0.0f;
	m_clearRequested = true;
}

void GpuScreenParticleSystem::Draw(const ScreenParticleView& view, const ScreenParticleDrawPass* passes, std::size_t passCount)
{
	if (!EnsurePool()) return;
	auto& renderer = Renderer();

	if (m_clearRequested)
	{
		renderer.ClearGpuPool(m_pool);
		m_clearRequested = false;
	}

	// 新しい粒を入れて、溜まった時間だけ動かす（このフレームで最初の1回だけ）。
	if (!m_pending.empty() || m_pendingDt > 0.0f)
	{
		renderer.SimulateGpuPool(m_pool, m_pending.data(), static_cast<std::uint32_t>(m_pending.size()), m_pendingDt);
		m_pending.clear();
		m_pendingDt = 0.0f;
	}

	if (passes && passCount > 0)
	{
		GpuScreenParticleDrawParams params{};
		params.viewProjection = view.viewProjection;
		params.referenceDepth = view.referenceDepth;
		params.sizeScale = view.sizeScale;
		params.alphaScale = view.alphaScale;
		params.flatSquash = view.flatSquash;
		params.ndcCull = view.ndcCull;
		for (std::size_t i = 0; i < passCount; ++i)
		{
			const ScreenParticleDrawPass& pass = passes[i];
			if (!pass.texture) continue;
			const auto it = m_aliveUntil.find(pass.key);
			if (it == m_aliveUntil.end() || it->second <= m_time) continue;
			params.drawKey = pass.key;
			params.unitPixels = pass.style.unitPixels;
			params.depthScaleMin = pass.style.depthScaleMin;
			params.depthScaleMax = pass.style.depthScaleMax;
			params.softLimitPixels = pass.style.softLimitPixels;
			params.hardLimitPixels = pass.style.hardLimitPixels;
			renderer.DrawGpuPool(m_pool, *pass.texture, params, pass.additive);
		}
	}
	renderer.EndBatch();
}
