#include "../../inc_ShaderHeader.hlsli"

Texture2D g_baseTex : register(t0);
SamplerState g_samp : register(s0);

struct PSInput
{
	float4 pos : SV_POSITION;
	float3 worldPos : POSITION;
	float3 normal : NORMAL;
	float2 uv : TEXCOORD0;
	float useTex : TEXCOORD1;
	nointerpolation float4 aura0 : TEXCOORD2;
	nointerpolation float4 aura1 : TEXCOORD3;
	nointerpolation float4 aura2 : TEXCOORD4;
	nointerpolation float4 aura3 : TEXCOORD5;
};

float4 main(PSInput input) : SV_TARGET
{
	if (input.aura0.x < 0.5f) discard;

	// 葉や柵のような切り抜き画像は、画像の形どおりにオーラを出す。
	if (input.useTex > 0.5f)
	{
		float4 texCol = g_baseTex.Sample(g_samp, input.uv);
		clip(texCol.a - 0.08f);
	}

	float3 viewDir = CamPos - input.worldPos;
	float camDistance = length(viewDir);
	float3 V = (camDistance > 1.0e-5f) ? (viewDir / camDistance) : float3(0.0f, 0.0f, 1.0f);
	float3 N = normalize(input.normal);

	// 縁取り。視線と面が平行に近いほど強い＝モデルの輪郭に沿って光る。
	float facing = saturate(abs(dot(N, V)));
	float rimPower = max(input.aura0.z, 0.05f);
	float rim = pow(saturate(1.0f - facing), rimPower);
	rim = saturate(rim + input.aura3.w * (1.0f - rim));

	// 脈打ち。深さ0なら一定の明るさのまま。
	float timeSec = input.aura1.w;
	float pulsePhase = timeSec * input.aura2.x * 6.2831853f;
	float pulseDepth = saturate(input.aura2.y);
	float pulse = 1.0f - pulseDepth * 0.5f * (1.0f - cos(pulsePhase));

	// ワールドYに沿って上へ流れる帯。エネルギーが立ち上る見た目を作る。
	float flowStrength = saturate(input.aura3.z);
	float bandPhase = (input.worldPos.y * input.aura2.w) - (timeSec * input.aura2.z);
	float band = 0.5f + 0.5f * sin(bandPhase * 6.2831853f);
	float flow = lerp(1.0f, 0.35f + 0.65f * band, flowStrength);

	// カメラ距離での消え方。終了が開始以下なら距離では消さない。
	float fadeStart = input.aura3.x;
	float fadeEnd = input.aura3.y;
	float distanceFade = 1.0f;
	if (fadeEnd > fadeStart + 1.0e-3f)
	{
		distanceFade = 1.0f - saturate((camDistance - fadeStart) / (fadeEnd - fadeStart));
	}

	float strength = rim * pulse * flow * distanceFade * max(input.aura0.w, 0.0f);
	if (strength <= 1.0e-4f) discard;

	// additive（ONE/ONE）なので、濃さは色に掛けてから出す。
	return float4(input.aura1.rgb * strength, strength);
}
