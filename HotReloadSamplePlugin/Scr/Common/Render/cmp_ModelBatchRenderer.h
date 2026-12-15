#pragma once

#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Render/cmp_ModelBatchPlacement.h"

namespace ECS
{
	// 通常モデル用の大量描画コンポーネント。
	// cmp_DeformableModelRenderer を継承しないので、風・波・メッシュ分割の更新/描画設定/保存処理は通らない。
	// 通常の ModelRenderer 設定、LOD、素材上書きだけを使う軽量パス。
	struct cmp_ModelBatchRenderer : public cmp_ModelRenderer
	{
		ModelBatchPlacement batch;

		uint32_t GetInstanceCount() const { return batch.GetInstanceCount(); }
		DirectX::XMFLOAT3 GetLocalBatchCenter() const { return batch.GetLocalBatchCenter(); }
		const std::vector<DirectX::XMFLOAT4X4>& EnsureLocalWorlds() { return batch.EnsureLocalWorlds(); }
		void MarkBatchDirty() { batch.MarkBatchDirty(); }

		void SaveData(Json& json) const override;

		void LoadData(const Json& json) override;

		void ExposeToEditor() override;
	};
}
