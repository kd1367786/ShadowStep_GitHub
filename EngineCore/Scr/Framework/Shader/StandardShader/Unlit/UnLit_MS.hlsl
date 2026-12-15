#include "../MeshShader/MeshletCommon.hlsli"

struct MSOutput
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

MSOutput BuildOutput(MeshShaderStaticVertex input, ObjectData obj, uint globalVertexIndex)
{
	MSOutput o;
	uint4 skinIndex;
	float4 skinWeight;
	FetchMeshletSkinIfNeeded(obj, globalVertexIndex, skinIndex, skinWeight);

	float4 pos = ApplySkinPositionCurrent(obj.isSkinned, input.pos, skinIndex, skinWeight);
	pos.xyz = ApplyMeshDeformPosition(pos.xyz, obj, false);

	float4 wpos = mul(pos, obj.world);
	wpos.xyz = ApplySphereMorphWorldPosition(wpos.xyz, obj);
	o.pos = mul(mul(wpos, mView), mProj);
	o.axisFadeParam = BuildAxisFadeParam(obj.axisFade, obj.axisFadeExtra, pos.xyz, wpos.xyz, CamPos);
	BuildDissolveVaryings(obj, pos.xyz, o.dissolveCoord, o.dissolveParam, o.dissolveColor);
	o.col = obj.color * input.col;
	o.uv = ApplyTextureUvTransform(input.uv, obj.textureUvTransform, obj.textureUvFlags);
	o.useTex = (float)obj.useTexture;
	o.emissive = obj.emissive;
	o.vfxEffectParams = obj.pbrExtra0;
	o.vfxEffectColor = obj.pbrExtra1;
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
