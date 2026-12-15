cbuffer cbHotReloadFullscreen : register(b0)
{
	// data0: flash, edge, danger, letterbox
	float4 g_Data0;
	// data1: letterboxHeight, time, aspect, unused
	float4 g_Data1;
	float4 g_Data2;
	float4 g_Data3;
	float4 g_Data4;
	float4 g_FlashColor;
	float4 g_EdgeColor;
	float4 g_DangerColor;
	float4 g_Unused3;
	float4 g_Unused4;
	float4 g_Unused5;
};

struct PSInput
{
	float4 Pos : SV_POSITION;
	float2 UV  : TEXCOORD0;
};

float Hash21(float2 p)
{
	p = frac(p * float2(123.34f, 456.21f));
	p += dot(p, p + 45.32f);
	return frac(p.x * p.y);
}

// 下の層の上へ、straight alpha の色を重ねる。
float4 Over(float4 dst, float3 rgb, float a)
{
	a = saturate(a);
	float outA = a + dst.a * (1.0f - a);
	float3 outRgb = (rgb * a + dst.rgb * dst.a * (1.0f - a)) / max(outA, 1.0e-4f);
	return float4(outRgb, outA);
}

float4 main(PSInput input) : SV_TARGET
{
	float flash = saturate(g_Data0.x);
	float edge = saturate(g_Data0.y);
	float danger = saturate(g_Data0.z);
	float letterbox = saturate(g_Data0.w);
	float barHeight = clamp(g_Data1.x, 0.0f, 0.35f);
	float time = g_Data1.y;

	if (flash + edge + danger + letterbox <= 0.002f) discard;

	float2 uv = input.UV;

	// 画面の形（超楕円）で縁からの近さを測る。16:9でも上下だけ抜けない。
	float2 e = (uv - 0.5f) * 2.0f;
	float2 q = e * e;
	q *= q;
	float rim = pow(q.x + q.y, 0.25f);

	// 縁を低周波で揺らして、機械的な円に見せない。
	float wobble = sin(atan2(e.y, e.x) * 5.0f + time * 1.7f) * 0.035f
				 + sin(atan2(e.y, e.x) * 11.0f - time * 2.3f) * 0.018f;
	float rimW = rim + wobble;

	float grain = (Hash21(uv * 913.0f + frac(time * 7.13f)) - 0.5f) * 0.06f;

	float4 col = float4(0.0f, 0.0f, 0.0f, 0.0f);

	// 危険: 縁から暗く沈める。中央は薄く残して視界を奪い切らない。
	if (danger > 0.001f)
	{
		float d = danger * (0.28f + 0.72f * smoothstep(0.25f, 1.05f, rimW));
		col = Over(col, g_DangerColor.rgb, d * g_DangerColor.a);
	}

	// 縁の脈動: 画面の枠だけが光って、中央のプレイは邪魔しない。
	if (edge > 0.001f)
	{
		float band = smoothstep(0.55f, 1.10f, rimW + grain);
		col = Over(col, g_EdgeColor.rgb, edge * band * 0.85f * g_EdgeColor.a);
	}

	// 閃光: 全体へ一瞬。端ほど少し強くして、中央の視認性を残す。
	if (flash > 0.001f)
	{
		float f = flash * (0.50f + 0.50f * smoothstep(0.0f, 1.15f, rim));
		col = Over(col, g_FlashColor.rgb, f * g_FlashColor.a);
	}

	// 上下の帯。出ている量に合わせて外から伸びる。境目だけ1px程度ぼかす。
	if (letterbox > 0.001f && barHeight > 0.0f)
	{
		float h = barHeight * letterbox;
		float soft = 0.0015f;
		float bar = 1.0f - smoothstep(h - soft, h + soft, min(uv.y, 1.0f - uv.y));
		col = Over(col, float3(0.0f, 0.0f, 0.0f), bar);
	}

	if (col.a <= 0.002f) discard;
	return col;
}
