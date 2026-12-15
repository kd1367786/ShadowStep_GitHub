// ゲームプレイ用の日向判定。
//
// 物理レイキャストではなく、描画が実際に使っているシャドウマップを引く。
// 影のサンプリング関数は DeferredShadowSampling.hlsli を共有しているので、
// 「見た目は日陰なのにゲーム判定は日向」という食い違いが原理的に起きない。
//
// 物理レイ方式は Collider を持つ物しか遮蔽物にできなかったため、
// Collider の無い装飾メッシュ・地形ディテール・アルファテストの葉などが
// 影を落としているのに判定を素通りしていた。
//
// コストの性質も変わる。レイ方式は「ライト数 x サンプル数」本の
// レイキャストが要ったが、こちらはライトを何灯増やしても
// 1ディスパッチのまま。シャドウマップは描画用に既に作られている。

#include "../DeferredLightingShader/DeferredShadowSampling.hlsli"

struct ShadowQueryPoint
{
	float3 worldPos;
	float  pad0;
	float3 normal;
	float  pad1;
};

StructuredBuffer<ShadowQueryPoint> gQueryPoints : register(t11);
// x = 太陽の可視率（1で完全に日向、0で完全な影）
// y = 太陽以外で影を落とすライトのうち、最も強く届いているものの可視率
// z = シャドウマップがこの点の情報を持っていたか（1=持っていた / 0=範囲外）
// w = 予約
RWStructuredBuffer<float4> gQueryResults : register(u0);

cbuffer ShadowQueryCB : register(b3)
{
	uint  gQueryCount;
	float gSunAboveHorizon;   // 1で太陽が判定に効く。夜はCPU側が0にする。
	float2 gShadowQueryPad;
};

#define SHADOW_QUERY_THREADS 64

[numthreads(SHADOW_QUERY_THREADS, 1, 1)]
void main(uint3 dispatchThreadId : SV_DispatchThreadID)
{
	const uint index = dispatchThreadId.x;
	if (index >= gQueryCount) return;

	const ShadowQueryPoint query = gQueryPoints[index];
	const float3 worldPos = query.worldPos;

	// 法線はシャドウの Normal Offset にしか使わない。
	// 判定点はキャラの胴体付近なので、真上を既定にしておく。
	float3 normal = query.normal;
	const float normalLengthSq = dot(normal, normal);
	normal = (normalLengthSq > 1.0e-8f) ? normalize(normal) : float3(0.0f, 1.0f, 0.0f);

	// --- 主平行光（太陽）---
	// 描画と同じシャドウマップを引くが、カスケードの選び方だけは変える。
	// 描画はカメラからの奥行きで選ぶので、同じ場所でもカメラを動かすと結果が変わる。
	// 判定は「その点を含む一番細かいカスケード」で選ぶ（関数側のコメント参照）。
	//
	// どのカスケードにも入っていない点は sunShadowDataValid=0 で返す。
	// 「日向」ではなく「分からなかった」なので、CPU側が別の方法へ切り替える。
	float sunShadowDataValid = 0.0f;
	float sunVisibility =
		ComputeShadowVisibilityForGameplayEx(worldPos, normal, sunShadowDataValid) * saturate(gSunAboveHorizon);

	// --- 太陽以外で影を落とすライト ---
	// 1灯でも届いていればそこは照らされている。
	// 影を落とさないライト（shadowStrength <= 0）は描画でも影が出ないので判定にも入れない。
	// 見た目と判定を食い違わせないため。
	float otherLightVisibility = 0.0f;

	[loop]
	for (int i = 1; i < min(gLightCount, MaxLights); ++i)
	{
		PointLight light = gLights[i];
		if (light.shadowStrength <= 0.0f) continue;
		if (light.intensity <= 0.0f) continue;

		if (light.range < 0.0f)
		{
			// 追加の平行光。距離減衰が無いので、強度だけで届いているかを見る。
			otherLightVisibility = max(
				otherLightVisibility,
				ComputeExtraDirectionalShadowVisibility(worldPos, normal, light)
					* ComputeLightReach(light, 1.0f));
			continue;
		}

		// Point / Spot。届いていないライトは判定に含めない。
		const float3 toLight = light.position - worldPos;
		const float distance = length(toLight);
		if (distance >= light.range) continue;

		// 描画と同じ距離減衰。ただし判定に使うのは減衰そのものではなく、
		// それに intensity を掛けた「実際の明るさ」。
		//
		// 減衰だけで判定すると (1 - d/range)^2 が Range の半分で 0.25 まで落ち、
		// 明るいライトの真下に立っていてもしきい値 0.5 に届かず日陰扱いになる。
		// これが cmp_Light の影でプレイヤー判定が動かなかった原因。
		const float radial = saturate(1.0f - distance / max(light.range, 1.0e-4f));
		const float attenuation = radial * radial * ComputeSpotAttenuation(light, worldPos);
		if (attenuation <= 1.0e-5f) continue;

		const float reach = ComputeLightReach(light, attenuation);
		if (reach <= 1.0e-4f) continue;

		const float visibility = ComputePointShadowVisibility(worldPos, normal, light);
		otherLightVisibility = max(otherLightVisibility, visibility * reach);
	}

	gQueryResults[index] = float4(
		saturate(sunVisibility), saturate(otherLightVisibility), sunShadowDataValid, 0.0f);
}
