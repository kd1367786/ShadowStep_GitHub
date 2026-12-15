#include "../../inc_ShaderHeader.hlsli"

struct PSInput
{
	float4 pos : SV_POSITION;
	float4 col : COLOR;
	float2 uv : TEXCOORD0;
	float useTex : TEXCOORD1;
	float3 emissive : TEXCOORD2;
	// ディゾルブを読むため、VS/MS 出力と同じ並びで途中の要素も宣言しておく。
	float4 vfxEffectParams : TEXCOORD3;
	float4 vfxEffectColor : TEXCOORD4;
	float4 axisFadeParam : TEXCOORD5;
	float4 dissolveCoord : TEXCOORD6;
	nointerpolation float4 dissolveParam : TEXCOORD7;
	nointerpolation float4 dissolveColor : TEXCOORD8;
};

Texture2D g_tex0 : register(t0);
SamplerState g_samp0 : register(s0);

// BrightMaskは「発光だけ」出す
float4 main(PSInput input) : SV_TARGET
{
	// Cutout(アルファテスト)だけは生かす
	if (input.useTex > 0.5f)
	{
		float a = g_tex0.Sample(g_samp0, input.uv).a;

		if (input.useTex < 1.5f)
		{
			clip(a - 0.5f);
		}
	}

	// 消えた部分が光り続けないよう、本体と同じ所で切り抜き、縁の発光もブルームへ乗せる。
	const float2 dissolve = ApplyDissolve(input.dissolveCoord, input.dissolveParam, input.pos.xy);

	float3 e = input.emissive * gEmissiveStrength + input.dissolveColor.rgb * dissolve.x;
	return float4(e, 1.0f);
}
// Rebuild marker: LocalEnvironmentZone haze layout v2.
