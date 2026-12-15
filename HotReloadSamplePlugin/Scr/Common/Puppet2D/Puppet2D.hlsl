// Puppet2D: パーツのメッシュを描く。
// 頂点は CPU 側でクリップ座標まで直してある。出力は乗算済みアルファ。

Texture2D    g_Tex     : register(t0);
SamplerState g_Sampler : register(s0);

struct VSInput
{
	float2 pos   : POSITION;
	float2 uv    : TEXCOORD;
	float  alpha : COLOR;
};

struct VSOutput
{
	float4 pos   : SV_POSITION;
	float2 uv    : TEXCOORD0;
	float  alpha : COLOR;
};

VSOutput VSMain(VSInput input)
{
	VSOutput o;
	o.pos = float4(input.pos, 0.0f, 1.0f);
	o.uv = input.uv;
	o.alpha = input.alpha;
	return o;
}

float4 PSMain(VSOutput input) : SV_TARGET
{
	float4 c = g_Tex.Sample(g_Sampler, input.uv);
	float a = saturate(c.a * input.alpha);
	return float4(c.rgb * a, a);
}
