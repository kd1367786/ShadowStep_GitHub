#pragma once

#include "Scr/Common/Render/cmp_DeformableModelRenderer.h"
#include "Scr/Common/Render/cmp_ModelBatchPlacement.h"

#include <algorithm>
#include <cstdint>

namespace ECS
{
	// メッシュ分割・風・波を使う大量描画コンポーネント。
	// 通常描画だけの大量配置は cmp_ModelBatchRenderer を使う。
	// こちらは必要なEntityだけに付けることで、通常バッチに変形処理のコストを混ぜない。
	struct cmp_DeformableModelBatchRenderer : public cmp_DeformableModelRenderer
	{
		ModelBatchPlacement batch;

		// 大量の草・葉・水面で60fpsを優先するための軽量設定。
		// 変形そのものはシェーダーで行い、CPU更新頻度とShadowパスを必要に応じて抑える。
		bool batchOptimizeForManyInstances = true;
		uint32_t batchHeavyInstanceThreshold = 800;
		float batchDeformUpdateRate = 20.0f;
		bool batchSkipShadowPassWhenHeavy = true;
		float m_batchUpdateAccumulator = 0.0f; // Runtime only
		bool m_batchUpdatePhaseInitialized = false; // Runtime only

		uint32_t GetInstanceCount() const { return batch.GetInstanceCount(); }
		DirectX::XMFLOAT3 GetLocalBatchCenter() const { return batch.GetLocalBatchCenter(); }
		const std::vector<DirectX::XMFLOAT4X4>& EnsureLocalWorlds() { return batch.EnsureLocalWorlds(); }
		void MarkBatchDirty() { batch.MarkBatchDirty(); }

		void ApplyGrassRandomFieldPreset()
		{
			batch.mode = ModelBatchPlacement::Mode::RandomArea;
			batch.randomUseDensity = true;
			batch.randomDensity = 0.18f;
			batch.randomSizeX = 90.0f;
			batch.randomSizeZ = 90.0f;
			batch.randomizeScale = true;
			batch.randomMinScale = 0.75f;
			batch.randomMaxScale = 1.35f;
			batch.randomizeRotation = true;
			batch.randomYawMinDeg = 0.0f;
			batch.randomYawMaxDeg = 360.0f;
			batch.offsetY = 0.0f;
			batch.chunkSize = 128;
			batch.largeBatchMinChunkSize = 256;
			batch.runtimeFreezeGuard = true;
			batch.runtimeMaxInstancesPerFrame = 0;
			batch.runtimeMaxInstancesPerDraw = 256;
			batch.MarkBatchDirty();

			batchOptimizeForManyInstances = true;
			batchHeavyInstanceThreshold = 600;
			batchDeformUpdateRate = 20.0f;
			batchSkipShadowPassWhenHeavy = true;
		}

		void ApplyGrassCirclePreset()
		{
			batch.mode = ModelBatchPlacement::Mode::Circle;
			batch.circleUseDensity = true;
			batch.circleDensity = 0.20f;
			batch.circleRadius = 45.0f;
			batch.circleInnerRadius = 0.0f;
			batch.circleRandomFill = false;
			batch.circleScatter = 0.45f;
			batch.circleHeightJitter = 0.05f;
			batch.circleMinScale = 0.75f;
			batch.circleMaxScale = 1.35f;
			batch.circleYawMinDeg = 0.0f;
			batch.circleYawMaxDeg = 360.0f;
			batch.chunkSize = 128;
			batch.largeBatchMinChunkSize = 256;
			batch.runtimeFreezeGuard = true;
			batch.runtimeMaxInstancesPerFrame = 0;
			batch.runtimeMaxInstancesPerDraw = 256;
			batch.MarkBatchDirty();

			batchOptimizeForManyInstances = true;
			batchHeavyInstanceThreshold = 600;
			batchDeformUpdateRate = 20.0f;
			batchSkipShadowPassWhenHeavy = true;
		}

		void ApplyGrassRingPreset()
		{
			batch.mode = ModelBatchPlacement::Mode::Circle;
			batch.circleUseDensity = true;
			batch.circleDensity = 0.18f;
			batch.circleRadius = 55.0f;
			batch.circleInnerRadius = 25.0f;
			batch.circleRandomFill = false;
			batch.circleScatter = 0.55f;
			batch.circleHeightJitter = 0.05f;
			batch.circleMinScale = 0.70f;
			batch.circleMaxScale = 1.30f;
			batch.circleYawMinDeg = 0.0f;
			batch.circleYawMaxDeg = 360.0f;
			batch.chunkSize = 128;
			batch.largeBatchMinChunkSize = 256;
			batch.runtimeFreezeGuard = true;
			batch.runtimeMaxInstancesPerFrame = 0;
			batch.runtimeMaxInstancesPerDraw = 256;
			batch.MarkBatchDirty();

			batchOptimizeForManyInstances = true;
			batchHeavyInstanceThreshold = 600;
			batchDeformUpdateRate = 20.0f;
			batchSkipShadowPassWhenHeavy = true;
		}

		void ApplyWaterSurfaceGridPreset()
		{
			batch.mode = ModelBatchPlacement::Mode::Grid;
			batch.countX = 32;
			batch.countZ = 32;
			batch.spacingX = 2.0f;
			batch.spacingZ = 2.0f;
			batch.centerPlacement = true;
			batch.gridScatter = 0.0f;
			batch.gridHeightJitter = 0.0f;
			batch.gridScaleJitter = 0.0f;
			batch.gridYawJitterDeg = 0.0f;
			batch.chunkSize = 128;
			batch.largeBatchMinChunkSize = 256;
			batch.runtimeFreezeGuard = true;
			batch.runtimeMaxInstancesPerFrame = 0;
			batch.runtimeMaxInstancesPerDraw = 512;
			batch.MarkBatchDirty();

			batchOptimizeForManyInstances = true;
			batchHeavyInstanceThreshold = 400;
			batchDeformUpdateRate = 30.0f;
			batchSkipShadowPassWhenHeavy = true;
		}

		void SaveData(Json& json) const override;

		void LoadData(const Json& json) override;

		void ExposeToEditor() override;
	};
}
