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
	float3 worldPos : POSITION;
	float3 normal : NORMAL;
	float4 col : COLOR;
	float2 uv : TEXCOORD0;
	float useTex : TEXCOORD1;

	float3 emissive : TEXCOORD2;
	float metallic : TEXCOORD3;
	float roughness : TEXCOORD4;

	float shadowReceiveStrength : TEXCOORD5;
	float shadowSoftness : TEXCOORD6;
	float4 axisFadeParam : TEXCOORD7;
	float4 dissolveCoord : TEXCOORD8;
	nointerpolation float4 dissolveParam : TEXCOORD9;
	nointerpolation float4 dissolveColor : TEXCOORD10;
};

VSOutput main(VSInput input, uint instanceId : SV_InstanceID)
{
	VSOutput o;

	// DrawCB + InstanceID で ObjectData を引く（あなたの既存方式）
	ObjectData obj = g_ObjectData[g_ObjectBaseIndex + instanceId];

	float4 pos = float4(input.pos, 1.0f);
	float3 nrm = input.normal;

	if (obj.isSkinned != 0)
	{
		// BoneCB をスキンパレットとして使う（joint offset 対応）
		row_major float4x4 skin = 0;
		[unroll]
		for (int i = 0; i < 4; ++i)
		{
			uint j = input.skinIndex[i] + g_SkinJointOffset;
			skin += g_mBones[j] * input.skinWeight[i];
		}

		pos = mul(pos, skin);
		nrm = mul(nrm, (float3x3) skin);
	}

	float3 localBeforeDeform = pos.xyz;
	nrm = ApplyMeshDeformNormal(nrm, localBeforeDeform, obj, false);
	pos.xyz = ApplyMeshDeformPositionWithClump(localBeforeDeform, input.skinWeight, obj, false, true);

	// world（たぶんCPU側でTranspose済み前提。StandardShader/BasicVSと同じ流儀）
	float4 wpos = mul(pos, obj.world);
	wpos.xyz = ApplySphereMorphWorldPosition(wpos.xyz, obj);
	o.pos = mul(mul(wpos, mView), mProj);
	o.worldPos = wpos.xyz;
	o.axisFadeParam = BuildAxisFadeParam(obj.axisFade, obj.axisFadeExtra, pos.xyz, wpos.xyz, CamPos);
	BuildDissolveVaryings(obj, pos.xyz, o.dissolveCoord, o.dissolveParam, o.dissolveColor);

	float3 wN = mul(nrm, (float3x3) obj.world);
	wN = ApplySphereMorphWorldNormal(wN, wpos.xyz, obj);
	o.normal = normalize(wN);

	// 色・材質
	o.col = obj.color * input.col;
	o.uv = ApplyTextureUvTransform(input.uv, obj.textureUvTransform, obj.textureUvFlags);
	o.useTex = (float) obj.useTexture;
	o.emissive = obj.emissive;
	o.metallic = obj.metallic;
	o.roughness = obj.roughness;
	o.shadowReceiveStrength = obj.shadowReceiveStrength;
	o.shadowSoftness = obj.shadowSoftness;

	return o;
}
// Rebuild marker: LocalEnvironmentZone haze layout v2.
