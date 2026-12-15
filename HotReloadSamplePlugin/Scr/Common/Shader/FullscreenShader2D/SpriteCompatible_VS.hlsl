cbuffer cbSprite : register(b0)
{
	float4x4 g_mWorldProj;
	float4   g_Color;
};

struct VSInput
{
	float3 Pos : POSITION;
	float2 UV  : TEXCOORD0;
};

struct VSOutput
{
	float4 Pos : SV_POSITION;
	float2 UV  : TEXCOORD0;
};

VSOutput main(VSInput input)
{
	VSOutput o;
	o.Pos = mul(float4(input.Pos, 1.0f), g_mWorldProj);
	o.UV = input.UV;
	return o;
}
