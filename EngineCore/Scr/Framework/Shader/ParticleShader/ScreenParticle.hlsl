// =====================================================================
// 画面上の粒（Sprite2D パス）。ScreenParticleRenderer が実行時にコンパイルする。
//
//  VS_Cpu / PS : CPU経路。CPUが画面へ映した粒（ScreenParticleInstance）をインスタンス描画する。
//  VS_Gpu / PS : GPU経路。プールの粒（GpuScreenParticle）をここで画面へ映して描く。
//  CS_Clear / CS_Spawn / CS_Update : GPU経路の粒を消す・入れる・動かす。
//
// 構造体の並びは ScreenParticleRenderer.h の C++ 側と一致させること。
// =====================================================================

struct ScreenParticleInstance
{
	float2 center;
	float2 size;
	float4 color;
	float4 uvRect;
	float rotation;
	float3 pad;
};

struct GpuScreenParticle
{
	float3 anchor;
	float age;
	float2 offset;
	float2 velocity;
	float gravity;
	float drag;
	float life;
	float delay;
	float size0;
	float size1;
	float rotation;
	float spin;
	float4 color0;
	float4 color1;
	float swayAmplitude;
	float swayFrequency;
	float swayPhase;
	float fadeIn;
	float stretch;
	float flip;
	uint flags;
	uint drawKey;
};

static const uint kFlagFlat = 1u;
static const uint kFlagAlignToVelocity = 2u;
static const uint kDeadKey = 0xffffffffu;
static const float kTwoPi = 6.28318530718f;

// ---------------------------------------------------------------------
// 描画（SP_COMPUTE なし）。SP_GPU_PATH=1 で GPU 経路の VS を作る。
// 同じレジスターを経路ごとに別の型で使うので、#if で片方だけを宣言する。
// ---------------------------------------------------------------------
#if !defined(SP_COMPUTE)
#include "ParticleCommon.hlsli"

#if defined(SP_GPU_PATH)
StructuredBuffer<GpuScreenParticle> g_Particles : register(t0);
#else
StructuredBuffer<ScreenParticleInstance> g_Instances : register(t0);
#endif

#if !defined(SP_GPU_PATH)
VSOutput VS_Cpu(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID)
{
	const ScreenParticleInstance p = g_Instances[instanceId];
	// pad.x: カメラからの距離。0 より大きければ、深度バッファで物の裏の粒を隠す（3Dの光の粒）。
	if (p.pad.x > 0.0f && IsOccludedAt(p.center * g_Screen.zw, p.pad.x)) return CulledVertex();
	return MakeQuadVertex(vertexId, p.center, p.size, p.rotation, p.color, p.uvRect);
}

#endif

#if defined(SP_GPU_PATH)
// sys_GimmickFx の CPU 版 Draw2D と同じ計算。
VSOutput VS_Gpu(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID)
{
	if (instanceId >= g_Key.y) return CulledVertex();
	const GpuScreenParticle p = g_Particles[instanceId];
	if (p.drawKey != g_Key.x || p.delay > 0.0f || !(p.age < p.life)) return CulledVertex();

	const float4 clip = mul(float4(p.anchor, 1.0f), g_ViewProj);
	const float w = clip.w;
	if (!(w >= 0.1f)) return CulledVertex();
	const float2 ndc = clip.xy / w;
	if (abs(ndc.x) > g_Params.w || abs(ndc.y) > g_Params.w) return CulledVertex();

	const float depthScale = clamp(g_Scale.y / w, g_Scale.z, g_Scale.w);
	const float unit = g_Scale.x * depthScale;

	const float t = saturate(p.age / max(p.life, 1.0e-3f));
	const float fadeIn = p.fadeIn > 0.0f ? saturate(t / p.fadeIn) : 1.0f;
	const float fadeOut = 1.0f - t * t;
	const float ease = 1.0f - (1.0f - t) * (1.0f - t);
	const float size = (p.size0 + (p.size1 - p.size0) * ease) * g_Params.x * unit;
	if (size <= 0.5f) return CulledVertex();

	float4 color = float4(lerp(p.color0.rgb, p.color1.rgb, t), saturate(p.color0.a * fadeIn * fadeOut * g_Params.y));
	if (color.a <= 1.0e-3f) return CulledVertex();

	const float2 center = ndc * g_Screen.xy + p.offset * unit;
	float rotation = p.rotation;
	float2 extent = float2(size, (p.flags & kFlagFlat) != 0u ? size * g_Params.z : size);
	if ((p.flags & kFlagAlignToVelocity) != 0u)
	{
		const float speed = length(p.velocity);
		if (speed > 1.0e-3f) rotation = atan2(p.velocity.y, p.velocity.x);
		extent = float2(size * (1.0f + p.stretch * speed), size * 0.6f);
	}
	if (p.flip > 0.0f)
	{
		extent.x *= max(0.15f, abs(cos(p.age * p.flip + p.swayPhase)));
	}

	const float largest = max(extent.x, extent.y);
	if (largest > g_Limits.x)
	{
		color.a *= g_Limits.x / largest;
		if (largest > g_Limits.y) extent *= g_Limits.y / largest;
		if (color.a <= 1.0e-3f) return CulledVertex();
	}

	return MakeQuadVertex(vertexId, center, extent, rotation, color, float4(0.0f, 0.0f, 1.0f, 1.0f));
}

#endif
#endif // !SP_COMPUTE

// ---------------------------------------------------------------------
// GPU経路のシミュレーション（SP_COMPUTE=1）
// ---------------------------------------------------------------------
#if defined(SP_COMPUTE)
cbuffer cbSimulate : register(b0)
{
	uint g_Capacity;
	uint g_SpawnCount;
	uint g_SpawnBase;
	uint g_SimPad;
	float g_DeltaSeconds;
	float3 g_SimPad2;
};

RWStructuredBuffer<GpuScreenParticle> g_Pool : register(u0);
StructuredBuffer<GpuScreenParticle> g_Spawns : register(t0);

[numthreads(64, 1, 1)]
void CS_Clear(uint3 id : SV_DispatchThreadID)
{
	if (id.x >= g_Capacity) return;
	GpuScreenParticle p = (GpuScreenParticle)0;
	p.age = 1.0f;
	p.life = 0.0f;
	p.drawKey = kDeadKey;
	g_Pool[id.x] = p;
}

[numthreads(64, 1, 1)]
void CS_Spawn(uint3 id : SV_DispatchThreadID)
{
	if (id.x >= g_SpawnCount || g_Capacity == 0u) return;
	g_Pool[(g_SpawnBase + id.x) % g_Capacity] = g_Spawns[id.x];
}

// sys_GimmickFx の CPU 版 Simulate と同じ式。
[numthreads(64, 1, 1)]
void CS_Update(uint3 id : SV_DispatchThreadID)
{
	if (id.x >= g_Capacity) return;
	GpuScreenParticle p = g_Pool[id.x];
	if (p.drawKey == kDeadKey) return;

	const float dt = g_DeltaSeconds;
	if (p.delay > 0.0f)
	{
		// 余韻の粒は、待ちが終わるまで動かさず出さない。
		p.delay -= dt;
		g_Pool[id.x] = p;
		return;
	}

	p.age += dt;
	if (!(p.age < p.life))
	{
		p.drawKey = kDeadKey;
		g_Pool[id.x] = p;
		return;
	}

	const float damp = exp(-p.drag * dt);
	p.velocity.x *= damp;
	p.velocity.y = p.velocity.y * damp - p.gravity * dt;
	float sway = 0.0f;
	if (p.swayAmplitude > 0.0f)
	{
		sway = sin(p.age * p.swayFrequency * kTwoPi + p.swayPhase) * p.swayAmplitude;
	}
	p.offset.x += (p.velocity.x + sway) * dt;
	p.offset.y += p.velocity.y * dt;
	p.rotation += p.spin * dt;
	g_Pool[id.x] = p;
}
#endif // SP_COMPUTE
