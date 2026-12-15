#include "../../inc_ShaderHeader.hlsli"
#include "LitVaryings.hlsli"

struct VSInput
{
	float3 pos : POSITION;
	float3 normal : NORMAL;
	float4 col : COLOR;
	float2 uv : TEXCOORD0;
	float4 tangent : TANGENT;
	uint4 skinIndex : SKININDEX;
	float4 skinWeight : SKINWEIGHT;
};

// 出力は Lit_MS と共通の LitVaryings。オブジェクト単位の定数は Lit_PS が g_ObjectData から読む。
LitVaryings main(VSInput input, uint instanceId : SV_InstanceID)
{
	const uint objectIndex = g_ObjectBaseIndex + instanceId;
	ObjectData obj = g_ObjectData[objectIndex];

	float4 pos = float4(input.pos, 1.0f);
	float3 nrm = input.normal;
	float3 tan = input.tangent.xyz;
	float tangentSign = (input.tangent.w < 0.0f) ? -1.0f : 1.0f;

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
		nrm = mul(nrm, (float3x3)skin);
		tan = mul(tan, (float3x3)skin);
	}

	float3 localBeforeDeform = pos.xyz;
	nrm = ApplyMeshDeformNormal(nrm, localBeforeDeform, obj, false);
	// 草は skinWeight に株ごとの情報（ランク・根元）が入っている（inc_ShaderHeader.hlsli 参照）。
	pos.xyz = ApplyMeshDeformPositionWithClump(localBeforeDeform, input.skinWeight, obj, false, true);

	float4 wpos = mul(pos, obj.world);
	wpos.xyz = ApplySphereMorphWorldPosition(wpos.xyz, obj);

	float3 wN = mul(nrm, (float3x3)obj.world);
	wN = ApplySphereMorphWorldNormal(wN, wpos.xyz, obj);
	float3 wT = mul(tan, (float3x3)obj.world);

	LitVaryings o;
	WriteLitVaryings(obj, objectIndex, pos, wpos, wN, wT, tangentSign, input.col, input.uv, o);
	return o;
}
// Rebuild marker: LocalEnvironmentZone haze layout v2.
