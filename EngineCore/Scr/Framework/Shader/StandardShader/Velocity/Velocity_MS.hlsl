#include "../MeshShader/MeshletCommon.hlsli"

struct MSOutput
{
	float4 pos : SV_POSITION;
	float4 currClip : TEXCOORD0;
	float4 prevClip : TEXCOORD1;

	float2 uv : TEXCOORD2;
	float useTex : TEXCOORD3;
	float alpha : TEXCOORD4;
};

MSOutput BuildOutput(MeshShaderStaticVertex input, ObjectData obj, uint globalVertexIndex)
{
	MSOutput o;

	uint4 skinIndex;
	float4 skinWeight;
	FetchMeshletSkinIfNeeded(obj, globalVertexIndex, skinIndex, skinWeight);

	float4 localCurr = ApplySkinPositionCurrent(obj.isSkinned, input.pos, skinIndex, skinWeight);
	float4 localPrev = ApplySkinPositionPrevious(obj.isSkinned, input.pos, skinIndex, skinWeight);

	localCurr.xyz = ApplyMeshDeformPosition(localCurr.xyz, obj, false);
	localPrev.xyz = ApplyMeshDeformPosition(localPrev.xyz, obj, true);

	float4 wposCurr = mul(localCurr, obj.world);
	float4 wposPrev = mul(localPrev, obj.prevWorld);
	wposCurr.xyz = ApplySphereMorphWorldPosition(wposCurr.xyz, obj);
	wposPrev.xyz = ApplySphereMorphWorldPosition(wposPrev.xyz, obj);

	const float4 clipCurr = mul(mul(wposCurr, mView), mProj);
	const float4 clipPrev = mul(wposPrev, mPrevViewProj);

	o.pos = clipCurr;
	o.currClip = clipCurr;
	o.prevClip = clipPrev;
	o.uv = ApplyTextureUvTransform(input.uv, obj.textureUvTransform, obj.textureUvFlags);
	o.useTex = (float)obj.useTexture;
	o.alpha = obj.color.a;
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
		const uint globalVertexIndex = GetMeshletGlobalVertexIndex(meshlet, groupThreadId.x);
		MeshShaderStaticVertex v = FetchMeshletVertex(globalVertexIndex);
		outVerts[groupThreadId.x] = BuildOutput(v, obj, globalVertexIndex);
	}

	if (groupThreadId.x < outputTriangleCount)
	{
		outTris[groupThreadId.x] = FetchMeshletTriangle(meshlet, groupThreadId.x);
	}
}
