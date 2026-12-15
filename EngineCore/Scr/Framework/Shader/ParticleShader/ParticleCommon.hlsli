#ifndef PARTICLE_COMMON_HLSLI
#define PARTICLE_COMMON_HLSLI

// =====================================================================
// 粒の描画（Sprite2D パス）で共通の定数・頂点の作り方・深度での隠れ判定・PS。
// ScreenParticle.hlsl（画面上の粒）と WorldParticle.hlsl（3Dの光の粒・漂う光）が使う。
// 定数の並びは ScreenParticleRenderer.cpp の GraphicsConstants と一致させること。
// =====================================================================

cbuffer cbParticleDraw : register(b0)
{
	float4x4 g_ViewProj;  // 転置済み（mul(float4, M) で使う）
	float4 g_Screen;      // x: 画面幅/2, y: 画面高さ/2, z: 1/x, w: 1/y（仮想キャンバスのピクセル）
	float4 g_Scale;       // x: 2Dの単位のピクセル数, y: 基準距離, z: 距離の倍率の下限, w: 上限
	float4 g_Params;      // x: 大きさの倍率, y: 透明度の倍率, z: 輪のつぶし, w: 画面外の判定
	float4 g_Limits;      // x: 薄くし始める大きさ, y: 大きさの上限（ピクセル）
	uint4 g_Key;          // x: 描く粒の drawKey, y: 描く粒の数（プールの容量）
	float4 g_Depth;       // x: proj._33, y: proj._43, z: 深度で隠すか(1/0), w: 隠す時の余裕(m)
	float4 g_Glow;        // x: 1m先の1mのピクセル数, y: 明るさ, z: 大きさの倍率, w: 時刻(秒)
	float4 g_FieldCenter; // 漂う光の箱の中心。w: 流れの時計（時間操作で進み方が変わる）
	float4 g_FieldExtents;// 漂う光の箱の半分の大きさ
	float4 g_Palette[4];  // 漂う光の色
};

Texture2D g_Tex : register(t1);
Texture2D<float> g_SceneDepth : register(t2);
SamplerState g_Sampler : register(s0);

struct VSOutput
{
	float4 Pos : SV_POSITION;
	float2 UV : TEXCOORD0;
	float4 Color : COLOR0;
};

// SpriteShader と同じ並び（TRIANGLESTRIP: 左上 → 右上 → 左下 → 右下）。
static const float2 kCorner[4] =
{
	float2(-0.5f,  0.5f),
	float2( 0.5f,  0.5f),
	float2(-0.5f, -0.5f),
	float2( 0.5f, -0.5f),
};
static const float2 kCornerUv[4] =
{
	float2(0.0f, 0.0f),
	float2(1.0f, 0.0f),
	float2(0.0f, 1.0f),
	float2(1.0f, 1.0f),
};

VSOutput MakeQuadVertex(uint vertexId, float2 center, float2 size, float rotation, float4 color, float4 uvRect)
{
	const float2 corner = kCorner[vertexId & 3u] * size;
	float s, c;
	sincos(rotation, s, c);
	// XMMatrixRotationZ（行ベクトル）と同じ向き。
	const float2 rotated = float2(corner.x * c - corner.y * s, corner.x * s + corner.y * c);
	const float2 pixel = center + rotated;

	VSOutput o;
	o.Pos = float4(pixel * g_Screen.zw, 0.0f, 1.0f);
	o.UV = lerp(uvRect.xy, uvRect.zw, kCornerUv[vertexId & 3u]);
	o.Color = color;
	return o;
}

VSOutput CulledVertex()
{
	// 3頂点とも同じ位置にして三角形をつぶす（ラスタライズされない）。
	VSOutput o;
	o.Pos = float4(0.0f, 0.0f, -2.0f, 1.0f);
	o.UV = 0.0f;
	o.Color = 0.0f;
	return o;
}

// 画面上の位置（NDC）にある、カメラからの距離 viewDepth の点が、シーンの物の裏にあるか。
// 以前のレイ判定（カメラから粒までの 97% の所までに壁があれば隠す）と同じ考え方を、深度バッファで行う。
bool IsOccludedAt(float2 ndc, float viewDepth)
{
	if (g_Depth.z < 0.5f || !(viewDepth > 0.0f)) return false;
	if (abs(ndc.x) > 1.0f || abs(ndc.y) > 1.0f) return false;
	uint w, h;
	g_SceneDepth.GetDimensions(w, h);
	if (w == 0u || h == 0u) return false;
	const int2 px = int2(
		clamp((int)((ndc.x * 0.5f + 0.5f) * (float)w), 0, (int)w - 1),
		clamp((int)((0.5f - ndc.y * 0.5f) * (float)h), 0, (int)h - 1));
	const float d = g_SceneDepth.Load(int3(px, 0));
	if (d >= 0.99999f) return false; // 空（何も描かれていない）
	const float denom = d - g_Depth.x;
	if (abs(denom) < 1.0e-6f) return false;
	const float sceneDepth = g_Depth.y / denom;
	return viewDepth * 0.97f - g_Depth.w > sceneDepth;
}

float SmoothStepF(float edge0, float edge1, float x)
{
	const float t = saturate((x - edge0) / (edge1 - edge0));
	return t * t * (3.0f - 2.0f * t);
}

float4 PS(VSOutput input) : SV_TARGET
{
	return g_Tex.Sample(g_Sampler, input.UV) * input.Color;
}

#endif // PARTICLE_COMMON_HLSLI
