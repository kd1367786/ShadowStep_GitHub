#ifndef STANDARD_SHADER_MESH_SHADER_TYPES_HLSLI
#define STANDARD_SHADER_MESH_SHADER_TYPES_HLSLI

#include "../../inc_ShaderHeader.hlsli"

#ifndef MESHLET_MAX_VERTICES
#define MESHLET_MAX_VERTICES 64
#endif

#ifndef MESHLET_MAX_TRIANGLES
#define MESHLET_MAX_TRIANGLES 124
#endif

// 増幅シェーダー 1 グループが担当する meshlet 数。C++ 側 (Mesh.cpp) の kMeshletsPerAmplificationGroup と一致させること。
#define MESHLET_AS_GROUP_SIZE 32

// 増幅シェーダー -> Mesh Shader へ渡すデータ。
// 見えると判定された meshlet の番号だけを詰めて渡し、Mesh Shader は payload.meshletIndices[SV_GroupID.x] を描く。
struct MeshletPayload
{
	uint meshletIndices[MESHLET_AS_GROUP_SIZE];
	uint instanceIndex;
};

struct MeshShaderStaticVertex
{
	float3 pos;
	float3 normal;
	float4 col;
	float2 uv;
	float4 tangent;
};

struct MeshShaderSkinVertex
{
	uint4 skinIndex;
	float4 skinWeight;
};

struct MeshletInfo
{
	uint vertexOffset;
	uint vertexCount;
	uint triangleOffset;
	uint triangleCount;
	float3 center;
	float radius;
	float3 coneAxis;
	float coneCutoff;
};

StructuredBuffer<MeshShaderStaticVertex> g_MeshVertices : register(t33);
StructuredBuffer<uint> g_MeshletVertexIndices : register(t34);
StructuredBuffer<uint3> g_MeshletTriangles : register(t35);
StructuredBuffer<MeshletInfo> g_Meshlets : register(t36);
StructuredBuffer<MeshShaderSkinVertex> g_MeshSkinVertices : register(t37);

// 前フレーム深度から作った Hi-Z バッファ（R32_FLOAT / 通常Z / mip ごとに max を保持）。
// Load のみで参照するのでサンプラは不要。
Texture2D<float> g_HzbDepth : register(t38);

#endif // STANDARD_SHADER_MESH_SHADER_TYPES_HLSLI
