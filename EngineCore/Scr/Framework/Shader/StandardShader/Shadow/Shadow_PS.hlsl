#include "../../inc_ShaderHeader.hlsli"

Texture2D g_baseTex : register(t0);
SamplerState g_samp : register(s0);

struct PSInput
{
	float4 pos : SV_POSITION;
	float2 uv : TEXCOORD0;
	float useTex : TEXCOORD1;
	float4 dissolveCoord : TEXCOORD2;
	nointerpolation float4 dissolveParam : TEXCOORD3;
	nointerpolation float4 dissolveColor : TEXCOORD4;
};

void main(PSInput input)
{
	if (input.useTex > 0.5f && input.useTex < 1.5f)
	{
		float a = g_baseTex.Sample(g_samp, input.uv).a;
		clip(a - 0.5f);
	}
	// ディゾルブで消えた部分は影も落とさない。体だけ消えて影が残るのを防ぐ。
	ApplyDissolve(input.dissolveCoord, input.dissolveParam, input.pos.xy);
}
// Rebuild marker: LocalEnvironmentZone haze layout v2.
