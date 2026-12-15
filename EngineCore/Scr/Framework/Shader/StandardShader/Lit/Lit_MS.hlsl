#include "../MeshShader/MeshletCommon.hlsli"
#include "LitVaryings.hlsli"

// 出力は Lit_VS と共通の LitVaryings（約 32 float / 頂点）。
// オブジェクト単位の定数は Lit_PS が g_ObjectData から読むので、ここでは頂点ごとに変わる値だけを書く。
LitVaryings BuildOutput(MeshShaderStaticVertex input, ObjectData obj, uint objectIndex, uint globalVertexIndex)
{
	float4 pos = float4(input.pos, 1.0f);
	float3 nrm = input.normal;
	float3 tan = input.tangent.xyz;
	float tangentSign = (input.tangent.w < 0.0f) ? -1.0f : 1.0f;

	uint4 skinIndex;
	float4 skinWeight;
	FetchMeshletSkinIfNeeded(obj, globalVertexIndex, skinIndex, skinWeight);

	// 通常 VS 経路と同じ BoneCB / ObjectData を使い、Mesh Shader 内でスキニングする。
	// 静的メッシュでは skin stream を読まず、軽量な t33 のみを読む。
	ApplySkinningCurrent(obj.isSkinned, skinIndex, skinWeight, pos, nrm, tan);

	float3 localBeforeDeform = pos.xyz;
	nrm = ApplyMeshDeformNormal(nrm, localBeforeDeform, obj, false);
	pos.xyz = ApplyMeshDeformPosition(localBeforeDeform, obj, false);

	float4 wpos = mul(pos, obj.world);
	wpos.xyz = ApplySphereMorphWorldPosition(wpos.xyz, obj);

	float3 wN = mul(nrm, (float3x3)obj.world);
	wN = ApplySphereMorphWorldNormal(wN, wpos.xyz, obj);
	float3 wT = mul(tan, (float3x3)obj.world);

	LitVaryings o;
	WriteLitVaryings(obj, objectIndex, pos, wpos, wN, wT, tangentSign, input.col, input.uv, o);
	return o;
}

[outputtopology("triangle")]
[numthreads(128, 1, 1)]
void main(
	uint3 groupThreadId : SV_GroupThreadID,
	uint3 groupId : SV_GroupID,
	in payload MeshletPayload payload,
	out vertices LitVaryings outVerts[MESHLET_MAX_VERTICES],
	out indices uint3 outTris[MESHLET_MAX_TRIANGLES])
{
	MeshletInfo meshlet;
	ObjectData obj;
	uint outputVertexCount = 0u;
	uint outputTriangleCount = 0u;
	const uint instanceIndex = payload.instanceIndex;
	PrepareMeshletForOutput(payload.meshletIndices[groupId.x], instanceIndex, meshlet, obj, outputVertexCount, outputTriangleCount);

	SetMeshOutputCounts(outputVertexCount, outputTriangleCount);

	if (outputVertexCount == 0u || outputTriangleCount == 0u)
		return;

	if (groupThreadId.x < outputVertexCount)
	{
		uint globalVertexIndex = GetMeshletGlobalVertexIndex(meshlet, groupThreadId.x);
		MeshShaderStaticVertex v = FetchMeshletVertex(globalVertexIndex);
		// PrepareMeshletForOutput / LoadMeshShaderObject と同じ絶対インデックス。
		outVerts[groupThreadId.x] = BuildOutput(v, obj, g_ObjectBaseIndex + instanceIndex, globalVertexIndex);
	}

	if (groupThreadId.x < outputTriangleCount)
	{
		outTris[groupThreadId.x] = FetchMeshletTriangle(meshlet, groupThreadId.x);
	}
}
