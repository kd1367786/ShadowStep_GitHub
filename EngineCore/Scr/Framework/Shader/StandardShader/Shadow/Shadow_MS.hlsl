#include "../MeshShader/MeshletCommon.hlsli"

struct MSOutput
{
	float4 pos : SV_POSITION;
	float2 uv : TEXCOORD0;
	float useTex : TEXCOORD1;
	float4 dissolveCoord : TEXCOORD2;
	nointerpolation float4 dissolveParam : TEXCOORD3;
	nointerpolation float4 dissolveColor : TEXCOORD4;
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
	o.uv = ApplyTextureUvTransform(input.uv, obj.textureUvTransform, obj.textureUvFlags);
	o.useTex = (float)obj.useTexture;
	BuildDissolveVaryings(obj, pos.xyz, o.dissolveCoord, o.dissolveParam, o.dissolveColor);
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
