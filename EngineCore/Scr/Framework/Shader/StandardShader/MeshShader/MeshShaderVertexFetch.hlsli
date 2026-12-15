#ifndef STANDARD_SHADER_MESH_SHADER_VERTEX_FETCH_HLSLI
#define STANDARD_SHADER_MESH_SHADER_VERTEX_FETCH_HLSLI

#include "MeshShaderTypes.hlsli"

uint GetMeshletGlobalVertexIndex(MeshletInfo meshlet, uint localVertexIndex)
{
	return g_MeshletVertexIndices[meshlet.vertexOffset + localVertexIndex];
}

MeshShaderStaticVertex FetchMeshletVertex(uint globalVertexIndex)
{
	return g_MeshVertices[globalVertexIndex];
}

uint3 FetchMeshletTriangle(MeshletInfo meshlet, uint localTriangleIndex)
{
	return g_MeshletTriangles[meshlet.triangleOffset + localTriangleIndex];
}

void FetchMeshletSkin(uint globalVertexIndex, out uint4 skinIndex, out float4 skinWeight)
{
	skinIndex = uint4(0, 0, 0, 0);
	skinWeight = float4(0.0f, 0.0f, 0.0f, 0.0f);

	MeshShaderSkinVertex skin = g_MeshSkinVertices[globalVertexIndex];
	skinIndex = skin.skinIndex;
	skinWeight = skin.skinWeight;
}

void FetchMeshletSkinIfNeeded(ObjectData obj, uint globalVertexIndex, out uint4 skinIndex, out float4 skinWeight)
{
	skinIndex = uint4(0, 0, 0, 0);
	skinWeight = float4(0.0f, 0.0f, 0.0f, 0.0f);

	if (obj.isSkinned != 0u)
	{
		FetchMeshletSkin(globalVertexIndex, skinIndex, skinWeight);
	}
}

#endif // STANDARD_SHADER_MESH_SHADER_VERTEX_FETCH_HLSLI
