#include "../../inc_ShaderHeader.hlsli"

struct PSInput
{
	float4 pos : SV_POSITION;
	float4 col : COLOR;
	float2 uv : TEXCOORD0;
	float useTex : TEXCOORD1;

	float3 emissive : TEXCOORD2;
	float4 vfxEffectParams : TEXCOORD3;
	float4 vfxEffectColor : TEXCOORD4;
	float4 axisFadeParam : TEXCOORD5;
	float4 dissolveCoord : TEXCOORD6;
	nointerpolation float4 dissolveParam : TEXCOORD7;
	nointerpolation float4 dissolveColor : TEXCOORD8;
};

Texture2D g_tex0 : register(t0);
SamplerState g_samp0 : register(s0);

int ResolveVfxEffectMode(float encodedMode)
{
	if (encodedMode < 99.5f || encodedMode > 106.5f) return 0;
	return (int)round(encodedMode - 100.0f);
}

// mode 6: 敵の視界コーン。濃淡はすべてここで作る。
//
// メッシュ側から届く値:
//   uv.x    = 扇の左端0 〜 右端1（角度方向）
//   uv.y    = 兵士からの実距離 / 視界距離（0..1）
//             壁で切られた方向は1未満で終わる。実距離なので、
//             近い壁ぎわは濃いまま、遠い場所だけが薄くなる。
//   rimMask = 扇の中心0 〜 外周1（頂点アルファ）
//
// params: x=モード, y=手前側の濃さ, z=時間(秒), w=警戒度0..1
// extra : x=視界端に残す濃さ, y=フェードの効き方, z=スキャン強度, w=縁取り強度
float4 ComputeVisionConeShading(float2 uv, float rimMask, float4 params, float4 extra)
{
	const float baseAlpha = saturate(params.y);
	const float time = params.z;
	const float alert = saturate(params.w);
	const float farAlpha = saturate(extra.x);
	const float fadeCurve = clamp(extra.y, 0.25f, 8.0f);
	const float scanStrength = saturate(extra.z);
	const float rimStrength = saturate(extra.w);

	// 兵士からの実距離。これが濃さの基準。
	const float distance01 = saturate(uv.y);

	// 角度方向。扇の両端だけを滑らかに落とす。
	// ピクセル単位で出すので、セグメント境界の縞が出ない。
	const float edge = min(uv.x, 1.0f - uv.x);
	const float angularFade = smoothstep(0.0f, 0.05f, edge);

	// 距離フェード。遠いほど薄い。
	// 手前を1、視界距離の端を farAlpha として素直に落とす。
	// fadeCurve が大きいほど、手前は濃いまま遠くで一気に薄くなる。
	float distanceFade = lerp(1.0f, farAlpha, pow(distance01, fadeCurve));
	// 足元の一点に色が溜まるのを避ける。
	distanceFade *= smoothstep(0.0f, 0.04f, distance01);

	// 扇の外周だけ細く縁取る。壁で切られた場所の輪郭が読める。
	const float rim = smoothstep(0.72f, 1.0f, rimMask) * rimStrength;

	// 外側へ流れるスキャン。警戒時は速くする。
	const float scanSpeed = lerp(0.55f, 1.7f, alert);
	const float scanWave = frac(distance01 * 2.0f - time * scanSpeed);
	const float scan = smoothstep(0.88f, 1.0f, scanWave) * scanStrength * lerp(0.7f, 1.4f, alert);

	// 面・縁・スキャンのすべてに距離フェードを掛ける。
	// 縁やスキャンだけが遠くで残ると「遠いほど薄い」が崩れるため。
	float alpha = baseAlpha + (rim + scan) * baseAlpha;
	alpha *= angularFade * distanceFade;

	// 縁とスキャンだけ白側へ寄せて、面との区別を付ける。
	float3 rgb = 1.0f + (rim * 0.9f + scan * 1.2f) * lerp(0.30f, 0.65f, alert);

	return float4(rgb, saturate(alpha));
}

float3 ApplyVfxEffectShader(float3 sourceColor, float4 params, float4 effectColor)
{
	const int mode = ResolveVfxEffectMode(params.x);
	const float strength = saturate(params.y);
	float3 filtered = sourceColor;

	if (mode == 1)
	{
		const float contrast = clamp(params.z, 0.10f, 4.0f);
		const float brightness = clamp(params.w, -1.0f, 1.0f);
		float luminance = dot(sourceColor, float3(0.2126f, 0.7152f, 0.0722f));
		luminance = saturate((luminance - 0.5f) * contrast + 0.5f + brightness);
		filtered = luminance.xxx;
	}
	else if (mode == 2)
	{
		const float bands = clamp(round(params.z), 2.0f, 8.0f);
		const float saturation = clamp(params.w, 0.0f, 2.0f);
		const float luminance = dot(sourceColor, float3(0.2126f, 0.7152f, 0.0722f));
		float3 saturatedColor = lerp(luminance.xxx, sourceColor, saturation);
		const float steps = max(bands - 1.0f, 1.0f);
		filtered = round(saturate(saturatedColor) * steps) / steps;
	}
	else if (mode == 3)
	{
		const float levels = clamp(round(params.z), 2.0f, 16.0f);
		const float steps = max(levels - 1.0f, 1.0f);
		filtered = round(saturate(sourceColor) * steps) / steps;
	}
	else if (mode == 4)
	{
		filtered = 1.0f - saturate(sourceColor);
	}
	else if (mode == 5)
	{
		filtered = saturate(effectColor.rgb);
	}

	return lerp(sourceColor, filtered, strength);
}

float4 main(PSInput input) : SV_TARGET
{
	// 視界コーンはテクスチャもライティングも使わず、UVから全部シェーダーで作る。
	if (ResolveVfxEffectMode(input.vfxEffectParams.x) == 6)
	{
		// input.col = obj.color * 頂点カラー。
		// 頂点カラーRGBは白なので col.rgb はコーン色そのもの。
		// 頂点アルファには扇の外周マスクを入れてあり、obj.color.a は1で渡す。
		float4 cone = ComputeVisionConeShading(
			input.uv, saturate(input.col.a), input.vfxEffectParams, input.vfxEffectColor);
		cone.rgb *= input.col.rgb;
		return cone;
	}

	float4 base = input.col;

	if (input.useTex > 0.5f)
	{
		float4 tex = g_tex0.Sample(g_samp0, input.uv);

		// useTex == 3 はアルファを持たないVFX flipbook用。
		// 黒背景を透明として扱えるよう、RGBの最大輝度から実行時アルファを作る。
		// Alpha Blendで元RGBの明るさが二重に掛からないよう、RGBは派生Alphaで正規化する。
		if (input.useTex > 2.5f)
		{
			float derivedAlpha = saturate(max(tex.r, max(tex.g, tex.b)));
			tex.rgb = (derivedAlpha > 1.0e-5f) ? saturate(tex.rgb / derivedAlpha) : 0.0f;
			tex.a = derivedAlpha;
		}

		base *= tex;

		if (input.useTex < 1.5f)
		{
			clip(base.a - 0.5f);
		}
	}

	// ディゾルブ。切り抜き判定の後に掛け、消える縁の手前だけを焦がしてから発光を足す。
	const float2 dissolve = ApplyDissolve(input.dissolveCoord, input.dissolveParam, input.pos.xy);
	base.rgb *= 1.0f - dissolve.y;

	base.rgb = ApplyVfxEffectShader(base.rgb, input.vfxEffectParams, input.vfxEffectColor);
	if (ResolveVfxEffectMode(input.vfxEffectParams.x) == 5)
	{
		base.a *= lerp(1.0f, saturate(input.vfxEffectColor.a), saturate(input.vfxEffectParams.y));
	}

	base.rgb += input.emissive * gEmissiveStrength;
	base.rgb += input.dissolveColor.rgb * dissolve.x;
	// 軸フェード。切り抜き判定の後に掛けるので、形は保ったまま薄くなる。
	ApplyAxisFade(input.axisFadeParam, base.a, input.pos.xy);
	return base;
}
// Rebuild marker: LocalEnvironmentZone haze layout v2.
