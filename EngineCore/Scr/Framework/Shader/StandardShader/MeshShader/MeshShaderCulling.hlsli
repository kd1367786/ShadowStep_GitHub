#ifndef STANDARD_SHADER_MESH_SHADER_CULLING_HLSLI
#define STANDARD_SHADER_MESH_SHADER_CULLING_HLSLI

#include "MeshShaderTypes.hlsli"

float EstimateMeshletWorldScale(float4x4 world)
{
	float sx = length(float3(world._11, world._12, world._13));
	float sy = length(float3(world._21, world._22, world._23));
	float sz = length(float3(world._31, world._32, world._33));
	return max(max(max(sx, sy), sz), 1.0e-4f);
}

bool IsSphereInsideActiveFrustum(float3 worldCenter, float worldRadius)
{
	if (g_FrustumCullParams.x < 0.5f)
		return true;

	const float radius = worldRadius + max(g_FrustumCullParams.y, 0.0f);

	[unroll]
	for (int i = 0; i < 6; ++i)
	{
		const float distanceToPlane = dot(g_FrustumPlanes[i].xyz, worldCenter) + g_FrustumPlanes[i].w;
		if (distanceToPlane < -radius)
			return false;
	}

	return true;
}

// 前フレームの HZB で「完全に隠れている」Meshlet を落とす。
// HZB は 1 フレーム遅れなので、判定は必ず mHzbViewProj（構築時の ViewProj）で行い、
// 迷ったら必ず「見える」を返す保守的な作りにしてある。誤って落とすと物が消えるため。
bool IsSphereOccludedByHzb(float3 worldCenter, float worldRadius)
{
	// g_FrustumCullParams.z が HZB カリングの有効フラグ。
	if (g_FrustumCullParams.z < 0.5f)
		return false;

	const float mipCount = g_HzbParams.x;
	const float2 hzbSize = g_HzbParams.yz;
	if (mipCount < 1.0f || hzbSize.x < 1.0f || hzbSize.y < 1.0f)
		return false;

	// 1 フレーム遅れ分のカメラ移動を吸収するため、半径を少し膨らませる。
	const float radius = worldRadius * max(g_HzbParams.w, 1.0f);

	// 球を囲む軸並行ボックスの 8 頂点を前フレーム clip 空間へ落とし、
	// 画面上の矩形と「最も手前の深度」を求める。
	float3 ndcMin = float3(1.0e30f, 1.0e30f, 1.0e30f);
	float3 ndcMax = float3(-1.0e30f, -1.0e30f, -1.0e30f);

	[unroll]
	for (int i = 0; i < 8; ++i)
	{
		const float3 corner = worldCenter + float3(
			(i & 1) ? radius : -radius,
			(i & 2) ? radius : -radius,
			(i & 4) ? radius : -radius);

		const float4 clip = mul(float4(corner, 1.0f), mHzbViewProj);

		// near 平面をまたぐ場合は screen 矩形が破綻するので、可視扱いにして諦める。
		if (clip.w <= 1.0e-4f)
			return false;

		const float3 ndc = clip.xyz / clip.w;
		ndcMin = min(ndcMin, ndc);
		ndcMax = max(ndcMax, ndc);
	}

	// 画面外は frustum culling 側の担当。ここでは判断しない。
	if (ndcMax.x < -1.0f || ndcMin.x > 1.0f || ndcMax.y < -1.0f || ndcMin.y > 1.0f)
		return false;

	// カメラより手前に食い込んでいる場合も可視扱い。
	if (ndcMin.z <= 0.0f)
		return false;

	// NDC -> UV（Y 反転）。
	float2 uvMin = float2(ndcMin.x * 0.5f + 0.5f, -ndcMax.y * 0.5f + 0.5f);
	float2 uvMax = float2(ndcMax.x * 0.5f + 0.5f, -ndcMin.y * 0.5f + 0.5f);
	uvMin = saturate(uvMin);
	uvMax = saturate(uvMax);

	// 矩形が 2x2 テクセル以内に収まる mip を選ぶ。4 タップで矩形全体を覆える。
	const float2 sizePixels = (uvMax - uvMin) * hzbSize;
	float mip = ceil(log2(max(max(sizePixels.x, sizePixels.y), 1.0f)));
	mip = clamp(mip, 0.0f, mipCount - 1.0f);

	const int mipLevel = (int)mip;
	const int2 mipSize = max(int2(1, 1), int2(hzbSize) >> mipLevel);
	const int2 p0 = clamp(int2(uvMin * (float2)mipSize), int2(0, 0), mipSize - 1);
	const int2 p1 = clamp(int2(uvMax * (float2)mipSize), int2(0, 0), mipSize - 1);

	// HZB は領域内の「最も奥の深度」を持つ。
	// 球の最前面がそれより奥なら、その矩形のどのピクセルにも手前の遮蔽物がある。
	float occluderDepth = g_HzbDepth.Load(int3(p0.x, p0.y, mipLevel));
	occluderDepth = max(occluderDepth, g_HzbDepth.Load(int3(p1.x, p0.y, mipLevel)));
	occluderDepth = max(occluderDepth, g_HzbDepth.Load(int3(p0.x, p1.y, mipLevel)));
	occluderDepth = max(occluderDepth, g_HzbDepth.Load(int3(p1.x, p1.y, mipLevel)));

	return ndcMin.z > occluderDepth;
}

// 法線コーンによる背面カリング。meshlet 内の全三角形が確実に裏を向いている時だけ true を返す。
// 呼び出し側は「PSO が D3D12_CULL_MODE_BACK の時だけ」使うこと（両面描画 / 影 / Velocity では使ってはいけない）。
//
// 判定の考え方:
//   coneCutoff = cos(θ)  θ = コーン軸と各三角形法線の最大ずれ角（Mesh.cpp の FinalizeBounds で計算）
//   β = asin(r / d)        カメラから見た境界球の見かけの半角
//   α = コーン軸と「カメラ -> 球中心」のなす角
// どの法線とどの頂点方向の組み合わせでも角度は α + θ + β 以下になるので、
// α + θ + β < 90° なら全三角形が裏向き（＝ラスタライザが必ず捨てる）と言える。
// この条件を cos α > sin(θ + β) かつ cos(θ + β) > 0 として評価する。
bool IsMeshletBackFacing(MeshletInfo meshlet, ObjectData obj, float3 worldCenter, float worldRadius)
{
	// 正射影ではカメラ位置からの視線で裏表が決まらないので判定しない（LH 透視投影は _44 == 0）。
	if (mProj._44 > 0.5f)
		return false;

	// 法線のばらつきが大きい meshlet（θ が約 84° 超）は落とせる見込みが無いので早期に抜ける。
	const float cosSpread = meshlet.coneCutoff;
	if (cosSpread <= 0.1f)
		return false;

	// 非一様スケールでは法線を world 行列でそのまま変換できず、鏡像 (det < 0) では表裏が反転する。
	// どちらも誤判定で物が消える方向に働くので、保守的に判定をやめる。
	const float3x3 world3 = (float3x3)obj.world;
	const float sx = length(world3[0]);
	const float sy = length(world3[1]);
	const float sz = length(world3[2]);
	const float scaleMax = max(max(sx, sy), sz);
	const float scaleMin = min(min(sx, sy), sz);
	if (scaleMin <= 1.0e-6f || scaleMax > scaleMin * 1.02f)
		return false;
	if (determinant(world3) <= 0.0f)
		return false;

	const float3 toCenter = worldCenter - CamPos;
	const float dist = length(toCenter);
	// カメラが境界球に入っている時は見かけの角度が定まらないので判定しない。
	if (dist <= worldRadius * 1.01f)
		return false;

	const float3 axisWorld = normalize(mul(meshlet.coneAxis, world3));

	const float sinSpread = sqrt(saturate(1.0f - cosSpread * cosSpread));
	const float sinApparent = worldRadius / dist;
	const float cosApparent = sqrt(saturate(1.0f - sinApparent * sinApparent));

	// θ + β >= 90° なら、どこから見ても表向きの三角形が混ざり得る。
	const float cosSum = cosSpread * cosApparent - sinSpread * sinApparent;
	if (cosSum <= 0.0f)
		return false;

	const float sinSum = sinSpread * cosApparent + cosSpread * sinApparent;
	return dot(axisWorld, toCenter) > sinSum * dist;
}

bool IsMeshletVisible(MeshletInfo meshlet, ObjectData obj, bool enableConeCulling)
{
	if (obj.isSkinned != 0u)
		return true;

	// 球体モーフ中は各Meshletが元の局所Boundsから共通球中心へ大きく移動する。
	// 元Boundsで個別カリングするとパーツが欠けるため、短い演出中だけMeshletカリングを無効化する。
	if (obj.meshDeform0.x > 0.5f && (uint)(obj.meshDeform0.y + 0.5f) == 4u)
		return true;

	// CPU 側で作った現在 pass 用の world-space frustum 6 平面を使い、GPU 側は plane-sphere test に限定する。
	// clip 空間で毎回判定するより見通しがよく、今後 Cone / LOD / HZB を足しやすい。
	const float worldScale = EstimateMeshletWorldScale(obj.world);
	const float deformMargin = (obj.meshDeform0.x > 0.5f) ? abs(obj.meshDeform0.z) * 2.0f : 0.0f;
	const float worldRadius = meshlet.radius * worldScale + deformMargin;
	const float3 worldCenter = mul(float4(meshlet.center, 1.0f), obj.world).xyz;

	if (!IsSphereInsideActiveFrustum(worldCenter, worldRadius))
		return false;

	// メッシュ変形中は法線も動くので、コーンでの裏判定はしない。
	// g_FrustumCullParams.x を GPU カリング全体のスイッチとして扱い、無効時はコーンも止める。
	const bool meshDeformActive = (obj.meshDeform0.x > 0.5f);
	if (enableConeCulling && g_FrustumCullParams.x > 0.5f && !meshDeformActive)
	{
		if (IsMeshletBackFacing(meshlet, obj, worldCenter, worldRadius))
			return false;
	}

	// 視錐台に入っていても、前フレームの深度で完全に隠れているものは落とす。
	if (IsSphereOccludedByHzb(worldCenter, worldRadius))
		return false;

	return true;
}

#endif // STANDARD_SHADER_MESH_SHADER_CULLING_HLSLI
