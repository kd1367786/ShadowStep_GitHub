// Meshlet カリング用の増幅シェーダー (Amplification Shader)。
//
// 1 グループ = MESHLET_AS_GROUP_SIZE 個の meshlet × 1 instance を担当する。
// 各スレッドが 1 meshlet を判定し、見えるものだけを payload に詰めて DispatchMesh する。
// カリングされた meshlet には Mesh Shader のグループ自体が起動しないので、
// 頂点読み込み・スキニング・出力書き込みのコストをまるごと省ける。
//
// エントリポイントは 2 つ。どちらを使うかは C++ 側 (MeshShaderPipelineUtils.h) が PSO の cullMode で選ぶ。
//   main     : 視錐台 + HZB カリング（両面描画・影・Velocity など、裏面も描く PSO 用）
//   mainCone : 上記 + 法線コーンによる背面カリング（D3D12_CULL_MODE_BACK の PSO 専用）

#include "MeshShaderTypes.hlsli"
#include "MeshShaderCulling.hlsli"

groupshared MeshletPayload s_Payload;
groupshared uint s_VisibleCount;

void CullAndDispatch(uint threadIndex, uint3 groupId, bool enableConeCulling)
{
	if (threadIndex == 0u)
		s_VisibleCount = 0u;
	GroupMemoryBarrierWithGroupSync();

	const uint localMeshlet = groupId.x * MESHLET_AS_GROUP_SIZE + threadIndex;
	const uint meshletIndex = g_MeshletDispatchBase + localMeshlet;
	const uint instanceIndex = g_InstanceDispatchBase + groupId.y;

	// 最後のグループは端数になるので、範囲外スレッドは何もしない。
	if (localMeshlet < g_MeshletDispatchCount)
	{
		const MeshletInfo meshlet = g_Meshlets[meshletIndex];
		const ObjectData obj = g_ObjectData[g_ObjectBaseIndex + instanceIndex];
		if (IsMeshletVisible(meshlet, obj, enableConeCulling))
		{
			// Wave 命令はウェーブ幅 (4〜128) に依存するため、どの GPU でも同じに動く groupshared の atomic で詰める。
			uint slot;
			InterlockedAdd(s_VisibleCount, 1u, slot);
			s_Payload.meshletIndices[slot] = meshletIndex;
		}
	}

	if (threadIndex == 0u)
		s_Payload.instanceIndex = instanceIndex;
	GroupMemoryBarrierWithGroupSync();

	// DispatchMesh はグループ内の全スレッドが同じ引数で 1 回だけ呼ぶ必要がある。
	// 可視数 0 なら Mesh Shader は 1 グループも起動しない。
	DispatchMesh(s_VisibleCount, 1, 1, s_Payload);
}

[numthreads(MESHLET_AS_GROUP_SIZE, 1, 1)]
void main(uint3 groupThreadId : SV_GroupThreadID, uint3 groupId : SV_GroupID)
{
	CullAndDispatch(groupThreadId.x, groupId, false);
}

[numthreads(MESHLET_AS_GROUP_SIZE, 1, 1)]
void mainCone(uint3 groupThreadId : SV_GroupThreadID, uint3 groupId : SV_GroupID)
{
	CullAndDispatch(groupThreadId.x, groupId, true);
}
