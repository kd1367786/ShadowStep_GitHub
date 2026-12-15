// =====================================================================
// 3Dの光の粒（ワールド空間）と、空中を漂う光の場（GPU）。ScreenParticleRenderer が実行時にコンパイルする。
//
//  VS_World / PS          : GPUの光の粒（軌跡・霊気など）。1粒 = 光の広がり + 芯 の2枚。
//  VS_Mote / PS (WP_MOTE) : 漂う光の粒。
//  CS_WorldClear / CS_WorldSpawn / CS_WorldUpdate (WP_COMPUTE)        : 光の粒を消す・入れる・動かす。
//  CS_MoteSeed / CS_MoteUpdate (WP_COMPUTE + WP_MOTE)                : 漂う光をまく・動かす。
//
// 見た目と動きは、以前の sys_AmbientMotes（CPU）と同じ式。違いは次の2つだけ。
//  - 壁や床の裏の判定は、物理エンジンへのレイの代わりに深度バッファで行う（毎フレーム全部の粒を調べられる）。
//  - GPUでは物理エンジンに問い合わせられないので、壁や床で跳ね返らない。
//
// 構造体の並びは ScreenParticleRenderer.h の C++ 側と一致させること。
// =====================================================================

struct GpuWorldParticle
{
	float3 position;
	float age;
	float3 velocity;
	float life;
	float3 color;
	float radius;
	float gravity;
	float drag;
	float sway;
	float swayFrequency;
	float swayPhase;
	uint flags;
	float flash;
	float pad;
};

struct GpuMote
{
	float3 home;
	float excite;
	float3 offset;
	float visibility;
	float3 offsetVelocity;
	float radius;
	float3 drift;
	float phase;
	float twinkleSpeed;
	float wanderFrequency;
	float wanderAmplitude;
	uint color;
};

static const uint kFlagFloating = 1u;
static const float kTwoPi = 6.28318530718f;

// =====================================================================
// 描画
// =====================================================================
#if !defined(WP_COMPUTE)
#include "ParticleCommon.hlsli"

#if defined(WP_MOTE)
StructuredBuffer<GpuMote> g_Motes : register(t0);
#else
StructuredBuffer<GpuWorldParticle> g_World : register(t0);
#endif

// ワールドの点を2Dキャンバスへ映す。カメラのすぐ後ろ・画面の外は描かない。
bool ProjectGlow(float3 p, out float2 pixel, out float2 ndc, out float depth)
{
	const float4 clip = mul(float4(p, 1.0f), g_ViewProj);
	depth = clip.w;
	pixel = 0.0f;
	ndc = 0.0f;
	if (!(depth >= 0.15f)) return false;
	ndc = clip.xy / depth;
	if (abs(ndc.x) > 1.3f || abs(ndc.y) > 1.3f) return false;
	pixel = ndc * g_Screen.xy;
	return true;
}

// 1粒 = ふわっと広がる光（layer 0）+ 明るい芯（layer 1）。芯は白へ寄せて、光っているように見せる。
VSOutput GlowVertex(uint vertexId, uint layer, float2 pixel, float radius, float stretch, float angle, float alpha, float blur, float3 color)
{
	float size;
	float a;
	float3 c;
	if (layer == 0u)
	{
		// 光の広がり。手前でぼけた粒は大きく薄く。
		size = radius * (5.0f + blur * 4.0f);
		a = saturate(alpha * (0.22f - blur * 0.08f));
		c = color;
	}
	else
	{
		size = radius * (1.8f + blur * 1.5f);
		a = saturate(alpha * (1.0f - blur * 0.65f));
		c = lerp(color, float3(1.0f, 1.0f, 1.0f), 0.45f);
	}
	if (a <= 0.004f) return CulledVertex();
	return MakeQuadVertex(vertexId, pixel, float2(size + stretch, size), angle, float4(c, a), float4(0.0f, 0.0f, 1.0f, 1.0f));
}

// 動いている向きへ伸ばす長さと角度（少し前の位置を映して、画面上の差から求める）。
void StretchToward(float3 position, float3 back, float2 pixel, float maxLength, inout float stretch, inout float angle)
{
	float2 backPixel, backNdc;
	float backDepth;
	if (ProjectGlow(back, backPixel, backNdc, backDepth))
	{
		const float2 d = pixel - backPixel;
		stretch = min(length(d), maxLength);
		angle = atan2(d.y, d.x);
	}
}

#if !defined(WP_MOTE)
// 軌跡・輪・着地・霊気の光。以前の CollectSparks と同じ計算。
VSOutput VS_World(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID)
{
	const uint index = instanceId >> 1;
	const uint layer = instanceId & 1u;
	if (index >= g_Key.y) return CulledVertex();
	const GpuWorldParticle s = g_World[index];
	if (!(s.age < s.life)) return CulledVertex();

	float2 pixel, ndc;
	float depth;
	if (!ProjectGlow(s.position, pixel, ndc, depth)) return CulledVertex();
	if (IsOccludedAt(ndc, depth)) return CulledVertex();

	const bool floating = (s.flags & kFlagFloating) != 0u;
	const float t = saturate(s.age / max(s.life, 1.0e-3f));
	// 漂う光はゆっくり灯り、寿命の後半で溶けるように消える。飛び散る光は素早く出て早めに薄れる。
	const float fadeIn = floating ? SmoothStepF(0.0f, 0.15f, t) : saturate(t / 0.08f);
	const float fadeOut = floating ? 1.0f - SmoothStepF(0.55f, 1.0f, t) : 1.0f - t * t;
	const float twinkle = floating ? 0.78f + 0.22f * sin(s.age * 2.2f + s.swayPhase * 3.0f) : 1.0f;
	const float alpha = g_Glow.y * fadeIn * fadeOut * twinkle * SmoothStepF(0.4f, 1.5f, depth) * (1.0f + s.flash * 0.6f);
	if (alpha <= 0.01f) return CulledVertex();

	const float shrink = floating ? 0.3f : 0.5f;
	const float worldRadius = s.radius * g_Glow.z * (1.0f - shrink * t) * (1.0f + s.flash * 0.8f);
	const float radius = clamp(worldRadius * g_Glow.x / depth, 0.8f, 60.0f);
	const float3 color = lerp(s.color, float3(1.0f, 1.0f, 1.0f), max((1.0f - t) * 0.35f, s.flash));

	float stretch = 0.0f;
	float angle = 0.0f;
	if (length(s.velocity) > 0.6f)
		StretchToward(s.position, s.position - s.velocity * 0.05f, pixel, radius * 5.0f, stretch, angle);

	return GlowVertex(vertexId, layer, pixel, radius, stretch, angle, alpha, 0.0f, color);
}
#else
// 漂う光の粒。以前の CollectMotes と同じ計算。
VSOutput VS_Mote(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID)
{
	const uint index = instanceId >> 1;
	const uint layer = instanceId & 1u;
	if (index >= g_Key.y) return CulledVertex();
	const GpuMote m = g_Motes[index];
	if (m.visibility <= 0.01f) return CulledVertex();
	const float3 at = m.home + m.offset;

	float2 pixel, ndc;
	float depth;
	if (!ProjectGlow(at, pixel, ndc, depth)) return CulledVertex();

	const float3 ext = g_FieldExtents.xyz;
	const float farDistance = ext.x * 1.6f;
	// 箱の縁に近い粒は薄くして、回り込む瞬間を見せない。
	const float3 d = abs(m.home - g_FieldCenter.xyz) / ext;
	const float edge = max(d.x, max(d.y, d.z));
	const float edgeFade = 1.0f - SmoothStepF(0.72f, 1.0f, edge);
	// カメラのすぐ前は大きくなりすぎるので消し、遠くは霞ませる。
	const float nearFade = SmoothStepF(0.5f, 2.2f, depth);
	const float farFade = 1.0f - SmoothStepF(farDistance * 0.5f, farDistance, depth);
	// 早送り・巻き戻し中は瞬きも速くする。
	const float twinkleTime = g_FieldCenter.w + g_Glow.w * 0.15f;
	const float twinkle = 0.6f + 0.4f * sin(twinkleTime * m.twinkleSpeed * 2.0f + m.phase);

	float alpha = g_Glow.y * edgeFade * nearFade * farFade * twinkle * m.visibility * (0.75f + 0.6f * m.excite);
	if (alpha <= 0.01f) return CulledVertex();

	const float worldRadius = m.radius * g_Glow.z * (1.0f + m.excite * 0.9f);
	float radius = worldRadius * g_Glow.x / depth;
	if (radius < 0.8f)
	{
		// 遠すぎて点より小さい粒は、大きさの代わりに明るさを落とす。
		alpha *= radius / 0.8f;
		radius = 0.8f;
	}
	radius = min(radius, 80.0f);
	// 手前の粒はピントを外してぼかす（被写界深度）。
	const float blur = 1.0f - SmoothStepF(1.2f, 4.0f, depth);
	const float3 color = lerp(g_Palette[m.color & 3u].rgb, float3(1.0f, 1.0f, 1.0f), m.excite * 0.55f);

	float stretch = 0.0f;
	float angle = 0.0f;
	if (length(m.offsetVelocity) > 0.4f)
		StretchToward(at, at - m.offsetVelocity * 0.07f, pixel, radius * 6.0f, stretch, angle);

	return GlowVertex(vertexId, layer, pixel, radius, stretch, angle, alpha, blur, color);
}
#endif
#endif // !WP_COMPUTE

// =====================================================================
// シミュレーション
// =====================================================================
#if defined(WP_COMPUTE)
cbuffer cbWorldSim : register(b0)
{
	uint4 g_Counts;        // x: 容量, y: 新しい粒の数 / 漂う光の数, z: 入れ始める位置, w: 衝撃波の数
	float4 g_Time;         // x: dt, y: 流れの dt（時間操作込み）, z: 流れの時計, w: 時刻
	float4 g_Breeze;       // x: そよ風の強さ, y: プレイヤーがいるか, z: かき回す強さ, w: かき回す範囲
	float4 g_FieldCenter;
	float4 g_FieldExtents;
	float4 g_Chest;        // プレイヤーの胸の位置
	float4 g_PlayerVel;    // プレイヤーの速度
	float4 g_Shock[4];     // xyz: 衝撃波の中心, w: 強さ
	float4 g_ShockRadius;  // 衝撃波の半径
	float4x4 g_SimViewProj;// 転置済み
	float4 g_SimDepth;     // x: proj._33, y: proj._43, z: 深度で隠すか, w: 余裕
	float4 g_PaletteWeights;
	uint4 g_Seed;
};

Texture2D<float> g_SimSceneDepth : register(t1);

float3 BreezeAt(float3 p)
{
	// その場所の空気の流れ（そよ風）。ゆっくり向きを変えながら渦を巻く。
	const float strength = g_Breeze.x;
	if (strength <= 0.0f) return 0.0f;
	const float t = g_Time.w * 0.18f * kTwoPi;
	const float k = 0.45f;
	return float3(
		0.22f * sin(p.z * k + t),
		0.07f * sin((p.x + p.z) * k * 0.8f + t * 1.3f),
		0.22f * cos(p.x * k + t * 0.8f)) * strength;
}

#if !defined(WP_MOTE)
RWStructuredBuffer<GpuWorldParticle> g_Pool : register(u0);
StructuredBuffer<GpuWorldParticle> g_Spawns : register(t0);

[numthreads(64, 1, 1)]
void CS_WorldClear(uint3 id : SV_DispatchThreadID)
{
	if (id.x >= g_Counts.x) return;
	GpuWorldParticle p = (GpuWorldParticle)0;
	p.age = 1.0f;
	p.life = 0.0f;
	g_Pool[id.x] = p;
}

[numthreads(64, 1, 1)]
void CS_WorldSpawn(uint3 id : SV_DispatchThreadID)
{
	if (id.x >= g_Counts.y || g_Counts.x == 0u) return;
	g_Pool[(g_Counts.z + id.x) % g_Counts.x] = g_Spawns[id.x];
}

// 以前の SimulateSparks と同じ式（跳ね返りだけ無い）。
[numthreads(64, 1, 1)]
void CS_WorldUpdate(uint3 id : SV_DispatchThreadID)
{
	if (id.x >= g_Counts.x) return;
	GpuWorldParticle s = g_Pool[id.x];
	if (!(s.age < s.life)) return;

	const float dt = g_Time.x;
	s.age += dt;
	const float damp = exp(-s.drag * dt);
	// 抵抗は空気に対してかかる。漂う光は、止まるのではなくそよ風の速さへ寄っていく。
	// 粒ごとに風を読む位置をずらす（CPU版 WorldParticleMath::Step と同じ。同じ向きへ一斉に流れないように）。
	const float3 samplePos = s.position + float3(s.swayPhase * 2.3f, 0.0f, s.swayPhase * 3.1f);
	const float3 air = (s.flags & kFlagFloating) != 0u ? BreezeAt(samplePos) : float3(0.0f, 0.0f, 0.0f);
	s.velocity.x = air.x + (s.velocity.x - air.x) * damp;
	s.velocity.y = air.y + (s.velocity.y - air.y) * damp - s.gravity * dt;
	s.velocity.z = air.z + (s.velocity.z - air.z) * damp;
	if (s.sway > 0.0f)
	{
		// 3軸を別々の波で揺らす。横は大きく、縦は控えめにして、ふわふわ漂って見せる。
		const float w = s.age * s.swayFrequency * kTwoPi + s.swayPhase;
		s.velocity.x += sin(w) * s.sway * dt;
		s.velocity.y += sin(w * 0.71f + 1.3f) * s.sway * 0.4f * dt;
		s.velocity.z += cos(w * 1.13f + 0.6f) * s.sway * dt;
	}
	s.position += s.velocity * dt;
	s.flash = max(0.0f, s.flash - dt * 4.0f);
	g_Pool[id.x] = s;
}
#else
RWStructuredBuffer<GpuMote> g_Motes : register(u0);

uint Hash(uint x)
{
	x ^= x >> 16;
	x *= 0x7feb352du;
	x ^= x >> 15;
	x *= 0x846ca68bu;
	x ^= x >> 16;
	return x;
}

float Rand(inout uint state, float lo, float hi)
{
	state = Hash(state);
	return lerp(lo, hi, (float)(state & 0x00ffffffu) / 16777216.0f);
}

// 深度バッファで、カメラから見て物の裏にあるか（以前の CheckOcclusion のレイ判定の代わり）。
bool IsOccludedWorld(float3 p)
{
	if (g_SimDepth.z < 0.5f) return false;
	const float4 clip = mul(float4(p, 1.0f), g_SimViewProj);
	const float viewDepth = clip.w;
	if (!(viewDepth > 0.15f)) return false;
	const float2 ndc = clip.xy / viewDepth;
	if (abs(ndc.x) > 1.0f || abs(ndc.y) > 1.0f) return false;
	uint w, h;
	g_SimSceneDepth.GetDimensions(w, h);
	if (w == 0u || h == 0u) return false;
	const int2 px = int2(
		clamp((int)((ndc.x * 0.5f + 0.5f) * (float)w), 0, (int)w - 1),
		clamp((int)((0.5f - ndc.y * 0.5f) * (float)h), 0, (int)h - 1));
	const float d = g_SimSceneDepth.Load(int3(px, 0));
	if (d >= 0.99999f) return false;
	const float denom = d - g_SimDepth.x;
	if (abs(denom) < 1.0e-6f) return false;
	const float sceneDepth = g_SimDepth.y / denom;
	return viewDepth * 0.97f - g_SimDepth.w > sceneDepth;
}

// 以前の InitMote と同じ分布。
[numthreads(64, 1, 1)]
void CS_MoteSeed(uint3 id : SV_DispatchThreadID)
{
	if (id.x >= g_Counts.x) return;
	uint state = Hash(id.x * 9781u + g_Seed.x * 6271u + 1u);
	const float3 c = g_FieldCenter.xyz;
	const float3 e = g_FieldExtents.xyz;

	GpuMote m = (GpuMote)0;
	m.home = float3(c.x + Rand(state, -e.x, e.x), c.y + Rand(state, -e.y, e.y), c.z + Rand(state, -e.z, e.z));
	// 小さい粒を多く、大きい粒を少なく。大きい粒がところどころにあると奥行きが読みやすい。
	const float s = Rand(state, 0.0f, 1.0f);
	m.radius = 0.022f + 0.07f * s * s * s;
	m.drift = float3(Rand(state, -0.06f, 0.06f), Rand(state, 0.04f, 0.22f), Rand(state, -0.06f, 0.06f));
	m.phase = Rand(state, 0.0f, kTwoPi);
	m.twinkleSpeed = Rand(state, 0.6f, 2.4f);
	m.wanderFrequency = Rand(state, 0.12f, 0.45f);
	m.wanderAmplitude = Rand(state, 0.05f, 0.25f);
	// 色の出やすさ（金と水色が主役）。
	float r = Rand(state, 0.0f, 1.0f);
	uint color = 0u;
	[unroll] for (uint i = 0u; i < 4u; ++i)
	{
		r -= g_PaletteWeights[i];
		if (r <= 0.0f) { color = i; break; }
	}
	m.color = color;
	m.visibility = 0.0f;
	g_Motes[id.x] = m;
}

float WrapAxis(float v, float c, float e, inout bool wrapped)
{
	const float d = v - c;
	if (d > e) { v -= 2.0f * e * ceil((d - e) / (2.0f * e)); wrapped = true; }
	else if (d < -e) { v += 2.0f * e * ceil((-d - e) / (2.0f * e)); wrapped = true; }
	return v;
}

// 以前の SimulateMotes + Shockwave + 遮蔽判定と同じ式（かき回された粒の壁での跳ね返りだけ無い）。
[numthreads(64, 1, 1)]
void CS_MoteUpdate(uint3 id : SV_DispatchThreadID)
{
	if (id.x >= g_Counts.y) return;
	GpuMote m = g_Motes[id.x];
	const float dt = g_Time.x;
	const float flowDt = g_Time.y;

	// ゆっくり昇りながら、横へふらふら揺れる。
	const float wt = g_Time.z * m.wanderFrequency * kTwoPi + m.phase;
	m.home.x += (m.drift.x + sin(wt) * m.wanderAmplitude) * flowDt;
	m.home.y += (m.drift.y + sin(wt * 0.7f + 1.3f) * m.wanderAmplitude * 0.4f) * flowDt;
	m.home.z += (m.drift.z + cos(wt * 0.83f + m.phase) * m.wanderAmplitude) * flowDt;

	// 箱から出た粒を反対側へ回す。回った粒は見えない所から出てくるよう、いったん透明にする。
	bool wrapped = false;
	m.home.x = WrapAxis(m.home.x, g_FieldCenter.x, g_FieldExtents.x, wrapped);
	m.home.y = WrapAxis(m.home.y, g_FieldCenter.y, g_FieldExtents.y, wrapped);
	m.home.z = WrapAxis(m.home.z, g_FieldCenter.z, g_FieldExtents.z, wrapped);
	if (wrapped)
	{
		m.offset = 0.0f;
		m.offsetVelocity = 0.0f;
		m.excite = 0.0f;
		m.visibility = 0.0f;
		g_Motes[id.x] = m;
		return;
	}

	const float interaction = g_Breeze.z;
	if (g_Breeze.y > 0.5f && interaction > 0.0f)
	{
		const float radius = max(g_Breeze.w, 0.1f);
		const float3 vel = g_PlayerVel.xyz;
		const float speed = length(vel);
		const float3 hVel = float3(vel.x, 0.0f, vel.z);
		const float hSpeed = length(hVel);
		// 立っているだけでも少しだけ避ける。走るほど強くかき回す。
		const float speedFactor = 0.25f + saturate(speed / 6.0f);
		const float3 rel = (m.home + m.offset) - g_Chest.xyz;
		const float dist = length(rel);
		if (dist < radius && dist > 1.0e-4f)
		{
			const float fall = 1.0f - dist / radius;
			const float3 dir = rel / dist;
			// 押しのける。
			float3 force = dir * (fall * fall * 9.0f * speedFactor);
			// 走った向きへ引きずる（通った後ろに光の渦が残る）。
			force += vel * (fall * 1.8f);
			// 体のまわりを回り込む。
			if (hSpeed > 0.2f)
			{
				const float3 tangent = float3(-dir.z, 0.0f, dir.x);
				const float side = (tangent.x * hVel.x + tangent.z * hVel.z) >= 0.0f ? 1.0f : -1.0f;
				force += tangent * (side * fall * hSpeed * 0.9f);
			}
			m.offsetVelocity += force * (dt * interaction);
			m.excite = max(m.excite, fall * saturate(0.3f + speed / 5.0f));
		}
	}

	// 着地・ジャンプの衝撃波。まわりの粒を外へ弾いて光らせる。
	for (uint i = 0u; i < min(g_Counts.w, 4u); ++i)
	{
		const float3 rel = (m.home + m.offset) - g_Shock[i].xyz;
		const float dist = length(rel);
		const float shockRadius = g_ShockRadius[i];
		if (dist >= shockRadius || dist < 1.0e-4f) continue;
		const float fall = 1.0f - dist / shockRadius;
		float3 dir = rel / dist;
		dir.y = dir.y * 0.5f + 0.35f;
		m.offsetVelocity += dir * (fall * g_Shock[i].w * interaction);
		m.excite = max(m.excite, fall);
	}

	// ばねで元の位置へ戻る。少しだけ行き過ぎて揺れるくらいの減衰。
	const float k = 2.6f;
	const float damping = 2.0f;
	m.offsetVelocity += (m.offset * -k + m.offsetVelocity * -damping) * dt;
	m.offset += m.offsetVelocity * dt;
	const float offsetLength = length(m.offset);
	if (offsetLength > 5.0f) m.offset *= 5.0f / offsetLength;

	m.excite = max(0.0f, m.excite - dt * 0.7f);

	const float target = IsOccludedWorld(m.home + m.offset) ? 0.0f : 1.0f;
	m.visibility += (target - m.visibility) * min(1.0f, dt * 7.0f);
	g_Motes[id.x] = m;
}
#endif
#endif // WP_COMPUTE
