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

	pos.xyz = ApplyMeshDeformPositionWithClump(pos.xyz, input.skinWeight, obj, false, true);

	float4 wpos = mul(pos, obj.world);
	wpos.xyz = ApplySphereMorphWorldPosition(wpos.xyz, obj);
	o.pos = mul(mul(wpos, mView), mProj);
	o.axisFadeParam = BuildAxisFadeParam(obj.axisFade, obj.axisFadeExtra, pos.xyz, wpos.xyz, CamPos);
	BuildDissolveVaryings(obj, pos.xyz, o.dissolveCoord, o.dissolveParam, o.dissolveColor);

	o.col = obj.color * input.col;
	o.uv = ApplyTextureUvTransform(input.uv, obj.textureUvTransform, obj.textureUvFlags);
	o.useTex = (float) obj.useTexture;
	o.emissive = obj.emissive;
	o.vfxEffectParams = obj.pbrExtra0;
	o.vfxEffectColor = obj.pbrExtra1;

	return o;
}
// Rebuild marker: LocalEnvironmentZone haze layout v2.
