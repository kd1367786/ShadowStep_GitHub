#ifndef STANDARD_SHADER_MESHLET_COMMON_HLSLI
#define STANDARD_SHADER_MESHLET_COMMON_HLSLI

#include "MeshShaderTypes.hlsli"
#include "MeshShaderCulling.hlsli"
#include "MeshShaderVertexFetch.hlsli"

// Mesh Shader は増幅シェーダー (MeshletCulling_AS.hlsl) からのみ起動される。
// カリングは増幅シェーダー側で済んでいるので、ここに来た meshlet は必ず描画対象。
//
// 各 MS の main で payload から直接読み、uint だけをここへ渡すこと:
//   PrepareMeshletForOutput(payload.meshletIndices[groupId.x], payload.instanceIndex, ...)
// payload 構造体を関数引数で値渡しすると、-Od (Debug) では配列ごとローカルへコピーして動的インデックスするコードになり、
// NVIDIA ドライバで CreatePipelineState が E_OUTOFMEMORY で失敗する（RTX 5060 / -O3 では問題なし、で確認済み）。

ObjectData LoadMeshShaderObject(uint instanceIndex)
{
	return g_ObjectData[g_ObjectBaseIndex + instanceIndex];
}

void PrepareMeshletForOutput(
	uint meshletIndex,
	uint instanceIndex,
	out MeshletInfo meshlet,
	out ObjectData obj,
	out uint outputVertexCount,
	out uint outputTriangleCount)
{
	meshlet = g_Meshlets[meshletIndex];
	obj = LoadMeshShaderObject(instanceIndex);

	// SetMeshOutputCounts は Mesh Shader 内で 1 回だけ呼ぶ必要があるので、出力数はここで確定させる。
	outputVertexCount = min(meshlet.vertexCount, MESHLET_MAX_VERTICES);
	outputTriangleCount = min(meshlet.triangleCount, MESHLET_MAX_TRIANGLES);
}

#endif // STANDARD_SHADER_MESHLET_COMMON_HLSLI
