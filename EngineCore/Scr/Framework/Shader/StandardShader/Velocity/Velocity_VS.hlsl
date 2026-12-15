
#include "../../inc_ShaderHeader.hlsli"

struct VSInput
{
	float4 pos : POSITION;
	float3 normal : NORMAL;
	float2 uv : TEXCOORD0;

	uint4 boneIndices : SKININDEX;
	float4 boneWeights : SKINWEIGHT;

	uint instanceId : SV_InstanceID;
};

struct VSOutput
{
	float4 pos : SV_POSITION;
	float4 currClip : TEXCOORD0;
	float4 prevClip : TEXCOORD1;

	float2 uv : TEXCOORD2;
	float useTex : TEXCOORD3;
	float alpha : TEXCOORD4;
};

VSOutput main(VSInput input)
{
	VSOutput o;

	ObjectData obj = g_ObjectData[g_ObjectBaseIndex + input.instanceId];

	float4 localCurr = input.pos;
	if (obj.isSkinned != 0u)
	{
		float4 skinned = 0.0f;
		[unroll]
		for (int i = 0; i < 4; ++i)
		{
			uint b = input.boneIndices[i] + g_SkinJointOffset;
			float w = input.boneWeights[i];
			skinned += mul(input.pos, g_mBones[b]) * w;
		}
		localCurr = skinned;
	}

	float4 localPrev = input.pos;
	if (obj.isSkinned != 0u)
	{
		float4 skinnedPrev = 0.0f;
		[unroll]
		for (int i = 0; i < 4; ++i)
		{
			uint b = input.boneIndices[i] + (uint)(MaxBones) + g_SkinJointOffset;
			float w = input.boneWeights[i];
			skinnedPrev += mul(input.pos, g_mBones[b]) * w;
		}
		localPrev = skinnedPrev;
	}

	// 草は boneWeights に株ごとの情報（ランク・根元）、boneIndices に CPU で曲げた分の前フレームとの差が入っている。
	if (IsGrassClumpMesh(obj))
	{
		localPrev.xyz += GrassPrevFrameOffset(input.boneIndices);
	}
	localCurr.xyz = ApplyMeshDeformPositionWithClump(localCurr.xyz, input.boneWeights, obj, false, true);
	localPrev.xyz = ApplyMeshDeformPositionWithClump(localPrev.xyz, input.boneWeights, obj, true, true);

	float4 wposCurr = mul(localCurr, obj.world);
	float4 wposPrev = mul(localPrev, obj.prevWorld);
	wposCurr.xyz = ApplySphereMorphWorldPosition(wposCurr.xyz, obj);
	wposPrev.xyz = ApplySphereMorphWorldPosition(wposPrev.xyz, obj);

	float4 vpos = mul(wposCurr, mView);
	float4 clipCurr = mul(vpos, mProj);
	float4 clipPrev = mul(wposPrev, mPrevViewProj);

	o.pos = clipCurr;
	// Velocity は本描画が書いた深度に LESS_EQUAL で重ねて描く。
	// 同じ式でもシェーダーが違うと最適化の差で深度が数 ULP ずれることがあり、
	// 草のような細い物では速度がまだらに抜けて（＝カメラ由来の値のまま）FSR3 の残像になる。
	// ごくわずか（約16 ULP）だけ手前へ寄せて、自分の深度に確実に通るようにする。
	o.pos.z -= 1.0e-6f * o.pos.w;
	o.currClip = clipCurr;
	o.prevClip = clipPrev;

	o.uv = ApplyTextureUvTransform(input.uv, obj.textureUvTransform, obj.textureUvFlags);
	o.useTex = (float)obj.useTexture;
	o.alpha = obj.color.a;

	return o;
}
// Rebuild marker: LocalEnvironmentZone haze layout v2.
