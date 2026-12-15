#include "../MeshShader/MeshletCommon.hlsli"

struct MSOutput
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

MSOutput BuildOutput(MeshShaderStaticVertex input, ObjectData obj, uint globalVertexIndex)
{
	MSOutput o;
	float4 pos = float4(input.pos, 1.0f);
	float3 nrm = input.normal;
	float3 tan = input.tangent.xyz;

	uint4 skinIndex;
	float4 skinWeight;
	FetchMeshletSkinIfNeeded(obj, globalVertexIndex, skinIndex, skinWeight);

	ApplySkinningCurrent(obj.isSkinned, skinIndex, skinWeight, pos, nrm, tan);

	float3 localBeforeDeform = pos.xyz;
	nrm = ApplyMeshDeformNormal(nrm, localBeforeDeform, obj, false);
	pos.xyz = ApplyMeshDeformPosition(localBeforeDeform, obj, false);

	float4 wpos = mul(pos, obj.world);
	wpos.xyz = ApplySphereMorphWorldPosition(wpos.xyz, obj);
	o.pos = mul(mul(wpos, mView), mProj);
	o.worldPos = wpos.xyz;
	o.axisFadeParam = BuildAxisFadeParam(obj.axisFade, obj.axisFadeExtra, pos.xyz, wpos.xyz, CamPos);
	BuildDissolveVaryings(obj, pos.xyz, o.dissolveCoord, o.dissolveParam, o.dissolveColor);

	float3 wN = mul(nrm, (float3x3)obj.world);
	wN = ApplySphereMorphWorldNormal(wN, wpos.xyz, obj);
	o.normal = normalize(wN);

	o.col = obj.color * input.col;
	o.uv = ApplyTextureUvTransform(input.uv, obj.textureUvTransform, obj.textureUvFlags);
	o.useTex = (float)obj.useTexture;
	o.emissive = obj.emissive;
	o.metallic = obj.metallic;
	o.roughness = obj.roughness;
	o.shadowReceiveStrength = obj.shadowReceiveStrength;
	o.shadowSoftness = obj.shadowSoftness;
	return o;
}

[outputtopology("triangle")]
[numthreads(128, 1, 1)]
void main(
	uint3 groupThreadId : SV_GroupThreadID,
	uint3 groupId : SV_GroupID,
	in payload MeshletPayload payload,
	out vertices MSOutput outVerts[MESHLET_MAX_VERTICES],
	out indices uint3 outTris[MESHLET_MAX_TRIANGLES])
{
	MeshletInfo meshlet;
	ObjectData obj;
	uint outputVertexCount = 0u;
	uint outputTriangleCount = 0u;
	PrepareMeshletForOutput(payload.meshletIndices[groupId.x], payload.instanceIndex, meshlet, obj, outputVertexCount, outputTriangleCount);
	SetMeshOutputCounts(outputVertexCount, outputTriangleCount);

	if (outputVertexCount == 0u || outputTriangleCount == 0u)
		return;

	if (groupThreadId.x < outputVertexCount)
	{
		uint globalVertexIndex = GetMeshletGlobalVertexIndex(meshlet, groupThreadId.x);
		MeshShaderStaticVertex v = FetchMeshletVertex(globalVertexIndex);
		outVerts[groupThreadId.x] = BuildOutput(v, obj, globalVertexIndex);
	}

	if (groupThreadId.x < outputTriangleCount)
	{
		outTris[groupThreadId.x] = FetchMeshletTriangle(meshlet, groupThreadId.x);
	}
}
