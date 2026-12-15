#include "../../inc_ShaderHeader.hlsli"

struct VSInput
{
	float3 pos : POSITION;
	float3 normal : NORMAL;
	float4 col : COLOR;
	float2 uv : TEXCOORD0;
	uint4 skinIndex : SKININDEX;
	float4 skinWeight : SKINWEIGHT;
};

struct VSOutput
{
	float4 pos : SV_POSITION;
	float2 uv : TEXCOORD0;
	float useTex : TEXCOORD1;
	float4 dissolveCoord : TEXCOORD2;
	nointerpolation float4 dissolveParam : TEXCOORD3;
	nointerpolation float4 dissolveColor : TEXCOORD4;
};

VSOutput main(VSInput input, uint instanceId : SV_InstanceID)
{
	VSOutput o;

	ObjectData obj = g_ObjectData[g_ObjectBaseIndex + instanceId];

	float4 pos = float4(input.pos, 1.0f);

	if (obj.isSkinned != 0)
	{
		row_major float4x4 skin = 0;
		[unroll]
		for (int i = 0; i < 4; ++i)
		{
			uint j = input.skinIndex[i] + g_SkinJointOffset;
			skin += g_mBones[j] * input.skinWeight[i];
		}
		pos = mul(pos, skin);
	}

	// 影のパスの CamPos はメインカメラとは限らないので、草の間引き（LOD）はしない。
	pos.xyz = ApplyMeshDeformPositionWithClump(pos.xyz, input.skinWeight, obj, false, false);

	float4 wpos = mul(pos, obj.world);
	wpos.xyz = ApplySphereMorphWorldPosition(wpos.xyz, obj);
	o.pos = mul(mul(wpos, mView), mProj);

	o.uv = ApplyTextureUvTransform(input.uv, obj.textureUvTransform, obj.textureUvFlags);
	o.useTex = (float) obj.useTexture;
	BuildDissolveVaryings(obj, pos.xyz, o.dissolveCoord, o.dissolveParam, o.dissolveColor);

	return o;
}
// Rebuild marker: LocalEnvironmentZone haze layout v2.
