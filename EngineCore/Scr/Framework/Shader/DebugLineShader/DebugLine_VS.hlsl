cbuffer LineCB : register(b0)
{
	float4x4 g_viewProj;
}

struct VS_IN
{
	float3 pos : POSITION;
	float4 col : COLOR;
};

struct VS_OUT
{
	float4 pos : SV_POSITION;
	float4 col : COLOR;
};

VS_OUT main(VS_IN i)
{
	VS_OUT o;
	o.pos = mul(float4(i.pos, 1.0f), g_viewProj);
	o.col = i.col;
	return o;
}
