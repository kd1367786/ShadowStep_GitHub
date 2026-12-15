#include "Pch.h"
#include "Scr/Common/Render/Terrain/cmp_TerrainRenderer.h"

#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Scr/Common/Physics/cmp_Collider.h"
#include "Scr/Common/Render/Terrain/TerrainCommon.h"
#include "Scr/Common/Render/Terrain/TerrainInspector.h"
#include "Scr/Common/Render/Terrain/TerrainSerializer.h"

#include "Framework/Asset/AssetMeta.h"
#include "Framework/Core/StringUtil.h"
#include "Framework/Platform/Win32FileDialog.h"
#include "Framework/Platform/Win32PathUtils.h"

#include <new>

using namespace TerrainCommon;

namespace
{

	DirectX::XMFLOAT3 Normalize3(const DirectX::XMFLOAT3& value)
	{
		const float lenSq = value.x * value.x + value.y * value.y + value.z * value.z;
		if (!std::isfinite(lenSq) || lenSq <= 1.0e-10f) return { 0.0f, 1.0f, 0.0f };
		const float inv = 1.0f / std::sqrt(lenSq);
		return { value.x * inv, value.y * inv, value.z * inv };
	}

}

namespace ECS
{
	cmp_TerrainRenderer::cmp_TerrainRenderer()
	{
		enabled = true;
		drawPhase = DrawPhase3D::Lit;
		color = { 1.0f, 1.0f, 1.0f, 1.0f };
		InitializeDefaultLayers();
		ResetFlat(0.0f);
		editorAreaWidth = sizeX;
		editorAreaDepth = sizeZ;
		editorAreaInitialized = true;
		editorResolutionX = resolutionX;
		editorResolutionZ = resolutionZ;
		editorResolutionInitialized = true;
		editorMinHeight = minHeight;
		editorMaxHeight = maxHeight;
		editorHeightRangeInitialized = true;
	}

	void cmp_TerrainRenderer::OnBeforeDestroy(World& world, Entity entity)
	{
		(void)world;
		(void)entity;

		// Editorの削除操作中にModelData/Texture/大容量CPU画像を直接破棄すると、
		// Debug DX12のCOM解放、SRV返却、ヒープ解放が同じUIフレームへ集中して
		// 数秒停止することがある。重い所有権だけをEngineCoreのFence対応キューへ移す。
		runtimeEditorStrokeActive = false;
		surface.CancelPendingWork();
		runtimeMeshDirty = false;
		runtimeColliderRebuildRequested = false;
		runtimeColliderRebuildReady = false;
		runtimeColliderIdleCountdown = 0.0f;
		runtimeSurfaceResumeCountdown = 0.0f;
		runtimePendingBorderSmoothIterations = 0;
		runtimeSmoothScratch.clear();
		CancelEditorStrokeUndoBaseline();

		auto& device = Dx12Device::Instance();
		// Scene終了後などDX12 Deviceが既に破棄済みなら遅延キューを使えない。
		// その場合だけ通常のComponent破棄へ任せる。
		if (!device.GetDevice())
		{
			runtimeStatus = "Terrain resources will be released immediately because DX12 is not initialized.";
			return;
		}

		std::unordered_set<const void*> queuedObjects;
		queuedObjects.reserve(16);

		const auto deferShared = [&](auto& resource)
		{
			if (!resource) return;
			const void* key = resource.get();
			if (queuedObjects.insert(key).second)
			{
				std::shared_ptr<void> erased = resource;
				device.DeferSharedRelease(std::move(erased), Dx12Device::GetFrameCount());
			}
			resource.reset();
		};

		const auto deferModelHandle = [&](ModelHandle& handle)
		{
			if (auto* work = std::get_if<std::shared_ptr<ModelWork>>(&handle))
				deferShared(*work);
			else if (auto* data = std::get_if<std::shared_ptr<ModelData>>(&handle))
				deferShared(*data);
			handle = std::monostate{};
		};

		// ModelDataを先にキューへ入れる。Materialが持つTerrain Texture参照は
		// 後続Texture項目が解放されるまで残るため、段階解放でも参照切れにならない。
		deferModelHandle(model);
		deferModelHandle(lod1Model);
		deferModelHandle(lod2Model);
		surface.ReleaseResources([&](std::shared_ptr<Texture>& texture) { deferShared(texture); });
		runtimePartLayers.clear();
		runtimeAllocatedVertexCounts.clear();
		runtimeAllocatedIndexCounts.clear();
		runtimeChunks.clear();
		runtimeMeshVertices.clear();
		runtimeMeshIndices.clear();
		runtimeBuiltChunkCellSize = 0;
		runtimeBuiltChunkCountX = 0;
		runtimeBuiltChunkCountZ = 0;
		runtimeStatus = "Terrain resources queued for non-blocking entity deletion.";
	}

	void cmp_TerrainRenderer::InitializeDefaultLayers()
	{
		static constexpr const char* names[kTextureLayerCount] =
		{
			"White / Default", "Texture 1", "Texture 2", "Texture 3",
			"Texture 4", "Texture 5", "Texture 6", "Texture 7"
		};
		for (int i = 0; i < kTextureLayerCount; ++i)
		{
			if (textureLayers[i].name.empty()) textureLayers[i].name = names[i];
			textureLayers[i].tint = { 1.0f, 1.0f, 1.0f, 1.0f };
			textureLayers[i].tileWorldSize = 8.0f;
		}
	}

	void cmp_TerrainRenderer::SanitizeSettings()
	{
		sizeX = std::clamp(SafeFinite(sizeX, 128.0f), 1.0f, 8192.0f);
		sizeZ = std::clamp(SafeFinite(sizeZ, 128.0f), 1.0f, 8192.0f);
		resolutionX = std::clamp(resolutionX, kMinResolution, kMaxResolution);
		resolutionZ = std::clamp(resolutionZ, kMinResolution, kMaxResolution);
		minHeight = std::clamp(SafeFinite(minHeight, -50.0f), -10000.0f, 10000.0f);
		maxHeight = std::clamp(SafeFinite(maxHeight, 100.0f), minHeight + 0.001f, 10000.0f);
		brushRadius = std::clamp(SafeFinite(brushRadius, 8.0f), 0.05f, 2048.0f);
		raiseStrength = std::clamp(SafeFinite(raiseStrength, 8.0f), 0.01f, 1000.0f);
		lowerStrength = std::clamp(SafeFinite(lowerStrength, 8.0f), 0.01f, 1000.0f);
		brushStrength = std::clamp(SafeFinite(brushStrength, 8.0f), 0.01f, 1000.0f);
		brushFalloff = std::clamp(SafeFinite(brushFalloff, 1.5f), 0.05f, 16.0f);
		flattenHeight = std::clamp(SafeFinite(flattenHeight, 0.0f), minHeight, maxHeight);
		paintLayer = std::clamp(paintLayer, 0, kTextureLayerCount - 1);
		paintStrength = std::clamp(SafeFinite(paintStrength, 6.0f), 0.05f, 100.0f);
		textureBlendSoftness = std::clamp(SafeFinite(textureBlendSoftness, 1.35f), 0.25f, 4.0f);
		blendedTextureResolution = std::clamp(
			blendedTextureResolution, kMinBlendTextureResolution, kMaxBlendTextureResolution);
		blendedTexturePixelBudget = std::clamp(
			blendedTexturePixelBudget,
			kMinBlendTextureResolution * kMinBlendTextureResolution,
			kMaxBlendTextureResolution * kMaxBlendTextureResolution);
		textureTilingOffsetX = std::clamp(
			SafeFinite(textureTilingOffsetX, sizeX * 0.5f), -8192.0f, 8192.0f);
		textureTilingOffsetZ = std::clamp(
			SafeFinite(textureTilingOffsetZ, sizeZ * 0.5f), -8192.0f, 8192.0f);
		texturePreviewInterval = std::clamp(
			SafeFinite(texturePreviewInterval, 1.0f / 60.0f), 1.0f / 120.0f, 0.5f);
		geometryPreviewInterval = std::clamp(
			SafeFinite(geometryPreviewInterval, 1.0f / 60.0f), 1.0f / 120.0f, 0.5f);
		editorGeometryTimeBudgetMs = std::clamp(
			SafeFinite(editorGeometryTimeBudgetMs, 0.65f), 0.10f, 4.0f);
		editorGeometryMaxChunksPerFrame = std::clamp(
			editorGeometryMaxChunksPerFrame, 1, 16);
		colliderRebuildIdleDelay = std::clamp(
			SafeFinite(colliderRebuildIdleDelay, 0.45f), 0.0f, 3.0f);
		strokeDiscontinuityDistanceMultiplier = std::clamp(
			SafeFinite(strokeDiscontinuityDistanceMultiplier, 6.0f), 2.0f, 32.0f);
		surfaceBuildPixelBudget = std::clamp(surfaceBuildPixelBudget, 4096, 262144);
		directTileAtlasResolution = std::clamp(directTileAtlasResolution, 128, 1024);
		directTileNormalStrength = std::clamp(
			SafeFinite(directTileNormalStrength, 0.65f), 0.0f, 2.0f);
		surfaceBuildTimeBudgetMs = std::clamp(
			SafeFinite(surfaceBuildTimeBudgetMs, 1.5f), 0.1f, 8.0f);
		renderChunkCellSize = std::clamp(renderChunkCellSize, 8, 128);
		colliderSampleLimit = std::clamp(colliderSampleLimit, 3, kMaxResolution);
		pomHeightScale = std::clamp(SafeFinite(pomHeightScale, 0.015f), 0.0f, 0.03f);
		pomMinLayers = std::clamp(SafeFinite(pomMinLayers, 8.0f), 1.0f, 64.0f);
		pomMaxLayers = std::clamp(SafeFinite(pomMaxLayers, 24.0f), pomMinLayers, 64.0f);
		pomMaxTexCoordOffset = std::clamp(
			SafeFinite(pomMaxTexCoordOffset, 0.01f), 0.0f, 0.02f);
		terrainPresetPath = NormalizeTerrainDataPath(terrainPresetPath, "terrain_preset.json");
		heightPngPath = NormalizeTerrainAssetPath(heightPngPath, "height.png");
		layerPngPath = NormalizeTerrainAssetPath(layerPngPath, "layers.png");
		inspectorHeightStep = std::clamp(SafeFinite(inspectorHeightStep, 1.0f), 0.001f, 10000.0f);
		inspectorSetHeight = std::clamp(SafeFinite(inspectorSetHeight, 0.0f), minHeight, maxHeight);
		areaResizeMode = static_cast<AreaResizeMode>(std::clamp(
			static_cast<int>(areaResizeMode),
			static_cast<int>(AreaResizeMode::StretchExistingContent),
			static_cast<int>(AreaResizeMode::PreserveWorldLayout)));
		areaResizeNewAreaHeight = std::clamp(
			SafeFinite(areaResizeNewAreaHeight, 0.0f), minHeight, maxHeight);
		areaResizeNewAreaLayer = std::clamp(
			areaResizeNewAreaLayer, 0, kTextureLayerCount - 1);

		static constexpr const char* fallbackNames[kTextureLayerCount] =
		{
			"White / Default", "Texture 1", "Texture 2", "Texture 3",
			"Texture 4", "Texture 5", "Texture 6", "Texture 7"
		};
		for (int i = 0; i < kTextureLayerCount; ++i)
		{
			auto& layer = textureLayers[i];
			if (layer.name.empty()) layer.name = fallbackNames[i];
			layer.baseTexturePath = StringUtil::NormalizeSlashesCopy(layer.baseTexturePath);
			layer.normalTexturePath = StringUtil::NormalizeSlashesCopy(layer.normalTexturePath);
			layer.heightTexturePath = StringUtil::NormalizeSlashesCopy(layer.heightTexturePath);
			layer.tint.x = std::clamp(SafeFinite(layer.tint.x, 1.0f), 0.0f, 8.0f);
			layer.tint.y = std::clamp(SafeFinite(layer.tint.y, 1.0f), 0.0f, 8.0f);
			layer.tint.z = std::clamp(SafeFinite(layer.tint.z, 1.0f), 0.0f, 8.0f);
			// Terrain composition is always opaque. Source image alpha and tint alpha
			// are intentionally ignored so a road PNG cannot punch holes into the ground.
			layer.tint.w = 1.0f;
			layer.tileWorldSize = std::clamp(SafeFinite(layer.tileWorldSize, 8.0f), 0.05f, 4096.0f);
		}
	}

	void cmp_TerrainRenderer::EnsureDataSize(bool preserve)
	{
		SanitizeSettings();
		// 重み配列そのものが作り直されるため、合成Layer集合のキャッシュは必ず捨てる。
		surface.InvalidateUsedLayerMask();
		const size_t heightCount = static_cast<size_t>(resolutionX) * static_cast<size_t>(resolutionZ);
		const size_t layerCount = static_cast<size_t>(resolutionX - 1) * static_cast<size_t>(resolutionZ - 1);

		if (heights.size() != heightCount)
		{
			std::vector<float> resized(heightCount, 0.0f);
			if (preserve && !heights.empty())
			{
				const size_t copyCount = std::min(resized.size(), heights.size());
				std::copy_n(heights.begin(), copyCount, resized.begin());
			}
			heights.swap(resized);
		}
		if (cellLayers.size() != layerCount)
		{
			std::vector<std::uint8_t> resized(layerCount, 0u);
			if (preserve && !cellLayers.empty())
			{
				const size_t copyCount = std::min(resized.size(), cellLayers.size());
				std::copy_n(cellLayers.begin(), copyCount, resized.begin());
			}
			cellLayers.swap(resized);
		}

		const bool weightSizeChanged = cellLayerWeights.size() != layerCount;
		if (weightSizeChanged)
		{
			std::vector<std::array<std::uint8_t, kTextureLayerCount>> resized(layerCount);
			for (size_t i = 0; i < layerCount; ++i)
			{
				resized[i].fill(0u);
				const int dominant = (i < cellLayers.size())
					? std::clamp(static_cast<int>(cellLayers[i]), 0, kTextureLayerCount - 1)
					: 0;
				resized[i][static_cast<size_t>(dominant)] = 255u;
			}
			if (preserve && !cellLayerWeights.empty())
			{
				const size_t copyCount = std::min(resized.size(), cellLayerWeights.size());
				std::copy_n(cellLayerWeights.begin(), copyCount, resized.begin());
			}
			cellLayerWeights.swap(resized);
		}

		for (float& h : heights)
			h = std::clamp(SafeFinite(h, 0.0f), minHeight, maxHeight);

		for (size_t i = 0; i < cellLayerWeights.size(); ++i)
		{
			auto& weights = cellLayerWeights[i];
			int sum = 0;
			for (std::uint8_t value : weights) sum += static_cast<int>(value);
			if (sum <= 0)
			{
				weights.fill(0u);
				const int dominant = (i < cellLayers.size())
					? std::clamp(static_cast<int>(cellLayers[i]), 0, kTextureLayerCount - 1)
					: 0;
				weights[static_cast<size_t>(dominant)] = 255u;
			}
			else if (sum != 255)
			{
				int quantizedSum = 0;
				int largestLayer = 0;
				int largestValue = -1;
				for (int layer = 0; layer < kTextureLayerCount; ++layer)
				{
					const int q = static_cast<int>(std::lround(
						static_cast<float>(weights[static_cast<size_t>(layer)]) * 255.0f /
						static_cast<float>(sum)));
					weights[static_cast<size_t>(layer)] =
						static_cast<std::uint8_t>(std::clamp(q, 0, 255));
					quantizedSum += static_cast<int>(weights[static_cast<size_t>(layer)]);
					if (static_cast<int>(weights[static_cast<size_t>(layer)]) > largestValue)
					{
						largestValue = static_cast<int>(weights[static_cast<size_t>(layer)]);
						largestLayer = layer;
					}
				}
				const int corrected = std::clamp(
					static_cast<int>(weights[static_cast<size_t>(largestLayer)]) + (255 - quantizedSum),
					0, 255);
				weights[static_cast<size_t>(largestLayer)] = static_cast<std::uint8_t>(corrected);
			}
			SyncDominantLayer(i);
		}
	}

	void cmp_TerrainRenderer::ResetGeometryDirtyBounds()
	{
		runtimeDirtyVertexMinX = std::numeric_limits<int>::max();
		runtimeDirtyVertexMinZ = std::numeric_limits<int>::max();
		runtimeDirtyVertexMaxX = -1;
		runtimeDirtyVertexMaxZ = -1;
	}

	float cmp_TerrainRenderer::GetEffectiveGeometryPreviewInterval() const
	{
		float interval = std::clamp(geometryPreviewInterval, 1.0f / 240.0f, 0.5f);
		if (!runtimeEditorStrokeActive) return interval;

		// V4は総頂点数だけで15～20fpsへ落としていたため、処理自体が軽くても
		// 地形の見た目が意図的にカクついていた。Realtimeでは変更Chunkだけを
		// 60fpsで反映し、負荷制御はChunk数/時間予算へ任せる。
		if (realtimeGeometryPreview)
			return std::min(interval, 1.0f / 60.0f);

		const size_t sampleCount =
			static_cast<size_t>(std::max(resolutionX, 2)) *
			static_cast<size_t>(std::max(resolutionZ, 2));
		if (sampleCount >= 50000u)
			interval = std::max(interval, 1.0f / 15.0f);
		else if (sampleCount >= 20000u)
			interval = std::max(interval, 1.0f / 20.0f);
		else if (sampleCount >= 8000u)
			interval = std::max(interval, 1.0f / 30.0f);
		return interval;
	}

	void cmp_TerrainRenderer::MarkSurfaceDirty()
	{
		surface.MarkDirty(*this);
	}

	void cmp_TerrainRenderer::MarkSurfaceDirtyCells(int minX, int minZ, int maxX, int maxZ)
	{
		surface.MarkDirtyCells(*this, minX, minZ, maxX, maxZ);
	}

	float cmp_TerrainRenderer::GetEffectiveSurfacePreviewInterval() const
	{
		float interval = std::clamp(texturePreviewInterval, 1.0f / 240.0f, 0.5f);
		if (!runtimeEditorStrokeActive) return interval;

		size_t pixelCount = 0u;
		if (surface.IsDirectTiledModeActive(*this))
		{
			pixelCount =
				static_cast<size_t>(std::max(resolutionX - 1, 1)) *
				static_cast<size_t>(std::max(resolutionZ - 1, 1));
		}
		else
		{
			const auto dimensions = surface.CalculateBlendedTextureDimensions(*this);
			pixelCount =
				static_cast<size_t>(std::max(dimensions.first, 1)) *
				static_cast<size_t>(std::max(dimensions.second, 1));
		}
		if (pixelCount >= 2000000u)
			interval = std::max(interval, 1.0f / 20.0f);
		else if (pixelCount >= 750000u)
			interval = std::max(interval, 1.0f / 30.0f);
		else if (pixelCount >= 250000u)
			interval = std::max(interval, 1.0f / 45.0f);
		return interval;
	}

	void cmp_TerrainRenderer::MarkGeometryDirty()
	{
		runtimeMeshDirty = true;
		runtimeGeometryFullDirty = true;
		ResetGeometryDirtyBounds();
		for (auto& chunk : runtimeChunks)
			chunk.ClearDirtyVertices();
		// ExportToEditorで編集された内容を、次のBeginFrame前のEditorPreviewで必ず反映する。
		// 以前のpreview interval待ちは入力と表示の間に数フレームの遅れを作っていた。
		runtimeGeometryFlushCountdown = 0.0f;
		++geometryRevision;
		if (geometryRevision == 0) geometryRevision = 1;
	}

	void cmp_TerrainRenderer::MarkGeometryDirtyRegion(int minX, int minZ, int maxX, int maxZ)
	{
		minX = std::clamp(minX, 0, std::max(0, resolutionX - 1));
		minZ = std::clamp(minZ, 0, std::max(0, resolutionZ - 1));
		maxX = std::clamp(maxX, 0, std::max(0, resolutionX - 1));
		maxZ = std::clamp(maxZ, 0, std::max(0, resolutionZ - 1));
		if (minX > maxX || minZ > maxZ) return;

		runtimeMeshDirty = true;
		if (!runtimeGeometryFullDirty)
		{
			runtimeDirtyVertexMinX = std::min(runtimeDirtyVertexMinX, minX);
			runtimeDirtyVertexMinZ = std::min(runtimeDirtyVertexMinZ, minZ);
			runtimeDirtyVertexMaxX = std::max(runtimeDirtyVertexMaxX, maxX);
			runtimeDirtyVertexMaxZ = std::max(runtimeDirtyVertexMaxZ, maxZ);
		}

		// 現在のChunk構成が有効なら、変更範囲を該当Chunkへ直接記録する。
		// 斜めに長くドラッグしても、通過していない矩形内Chunkを更新しない。
		if (!runtimeGeometryFullDirty && runtimeBuiltChunkCellSize > 0 &&
			runtimeBuiltChunkCountX > 0 && runtimeBuiltChunkCountZ > 0 &&
			runtimeChunks.size() == static_cast<size_t>(runtimeBuiltChunkCountX) *
				static_cast<size_t>(runtimeBuiltChunkCountZ))
		{
			const int chunkCells = runtimeBuiltChunkCellSize;
			const int chunkMinX = std::clamp((std::max(minX - 1, 0)) / chunkCells,
				0, runtimeBuiltChunkCountX - 1);
			const int chunkMaxX = std::clamp(maxX / chunkCells,
				0, runtimeBuiltChunkCountX - 1);
			const int chunkMinZ = std::clamp((std::max(minZ - 1, 0)) / chunkCells,
				0, runtimeBuiltChunkCountZ - 1);
			const int chunkMaxZ = std::clamp(maxZ / chunkCells,
				0, runtimeBuiltChunkCountZ - 1);
			for (int chunkZ = chunkMinZ; chunkZ <= chunkMaxZ; ++chunkZ)
			{
				for (int chunkX = chunkMinX; chunkX <= chunkMaxX; ++chunkX)
				{
					auto& chunk = runtimeChunks[
						static_cast<size_t>(chunkZ) * static_cast<size_t>(runtimeBuiltChunkCountX) +
						static_cast<size_t>(chunkX)];
					const int chunkVertexMinX = chunk.startCellX;
					const int chunkVertexMaxX = chunk.startCellX + chunk.cellCountX;
					const int chunkVertexMinZ = chunk.startCellZ;
					const int chunkVertexMaxZ = chunk.startCellZ + chunk.cellCountZ;
					const int clippedMinX = std::max(minX, chunkVertexMinX);
					const int clippedMaxX = std::min(maxX, chunkVertexMaxX);
					const int clippedMinZ = std::max(minZ, chunkVertexMinZ);
					const int clippedMaxZ = std::min(maxZ, chunkVertexMaxZ);
					if (clippedMinX > clippedMaxX || clippedMinZ > clippedMaxZ) continue;
					chunk.dirtyVertexMinX = std::min(chunk.dirtyVertexMinX, clippedMinX);
					chunk.dirtyVertexMinZ = std::min(chunk.dirtyVertexMinZ, clippedMinZ);
					chunk.dirtyVertexMaxX = std::max(chunk.dirtyVertexMaxX, clippedMaxX);
					chunk.dirtyVertexMaxZ = std::max(chunk.dirtyVertexMaxZ, clippedMaxZ);
				}
			}
		}
		// A continuous brush stroke accumulates CPU edits until the adaptive preview timer expires.
		// BeginEditorStroke starts with a non-zero timer, so click and GPU upload do not collide.
		if (!runtimeEditorStrokeActive)
			runtimeGeometryFlushCountdown = 0.0f;
		++geometryRevision;
		if (geometryRevision == 0) geometryRevision = 1;
	}

	void cmp_TerrainRenderer::InitializeWeightsFromDominantLayers()
	{
		const size_t count = static_cast<size_t>(resolutionX - 1) *
			static_cast<size_t>(resolutionZ - 1);
		cellLayerWeights.resize(count);
		for (size_t i = 0; i < count; ++i)
		{
			auto& weights = cellLayerWeights[i];
			weights.fill(0u);
			const int layer = (i < cellLayers.size())
				? std::clamp(static_cast<int>(cellLayers[i]), 0, kTextureLayerCount - 1)
				: 0;
			weights[static_cast<size_t>(layer)] = 255u;
		}
	}

	void cmp_TerrainRenderer::SyncDominantLayer(size_t cellIndex)
	{
		if (cellIndex >= cellLayerWeights.size() || cellIndex >= cellLayers.size()) return;
		const auto& weights = cellLayerWeights[cellIndex];
		int dominant = 0;
		int best = -1;
		for (int layer = 0; layer < kTextureLayerCount; ++layer)
		{
			const int value = static_cast<int>(weights[static_cast<size_t>(layer)]);
			if (value > best)
			{
				best = value;
				dominant = layer;
			}
		}
		cellLayers[cellIndex] = static_cast<std::uint8_t>(dominant);
	}

	void cmp_TerrainRenderer::NotifyColliderGeometryChanged()
	{
		// BulletのTriMesh再生成は描画Mesh更新よりはるかに重い。
		// ブラシ中やマウスを離した直後には実行せず、操作が止まってから1回だけ反映する。
		runtimeColliderRebuildRequested = true;
		runtimeColliderRebuildReady = false;
		float effectiveDelay = std::max(colliderRebuildIdleDelay, 0.0f);
		// Viewport編集では短い停止のたびにBullet BVHを作り直すと、次のストロークと
		// 再生成が重なって周期的なカクつきになる。編集モード中だけ十分な待機時間を置く。
		if (editEnabled) effectiveDelay = std::max(effectiveDelay, 1.5f);
		runtimeColliderIdleCountdown = std::max(runtimeColliderIdleCountdown, effectiveDelay);
	}

	bool cmp_TerrainRenderer::ConsumeColliderRebuildRequest()
	{
		if (runtimeEditorStrokeActive || runtimeMeshDirty ||
			runtimeColliderIdleCountdown > 0.0f || !runtimeColliderRebuildReady)
		{
			return false;
		}
		runtimeColliderRebuildReady = false;
		runtimeColliderRebuildRequested = false;
		return true;
	}

	void cmp_TerrainRenderer::ResetFlat(float height)
	{
		SanitizeSettings();
		height = std::clamp(SafeFinite(height, 0.0f), minHeight, maxHeight);
		heights.assign(static_cast<size_t>(resolutionX) * static_cast<size_t>(resolutionZ), height);
		cellLayers.assign(static_cast<size_t>(resolutionX - 1) * static_cast<size_t>(resolutionZ - 1), 0u);
		InitializeWeightsFromDominantLayers();
		MarkGeometryDirty();
		MarkSurfaceDirty();
		NotifyColliderGeometryChanged();
	}

	namespace
	{
		// 頂点格子の高さを正規化座標 (0..1) で双線形補間する。
		float SampleHeightGridNormalized(const std::vector<float>& heights, int resolutionX, int resolutionZ, float u, float v)
		{
			const float fx = std::clamp(u, 0.0f, 1.0f) * static_cast<float>(resolutionX - 1);
			const float fz = std::clamp(v, 0.0f, 1.0f) * static_cast<float>(resolutionZ - 1);
			const int x0 = std::clamp(static_cast<int>(std::floor(fx)), 0, resolutionX - 1);
			const int z0 = std::clamp(static_cast<int>(std::floor(fz)), 0, resolutionZ - 1);
			const int x1 = std::min(x0 + 1, resolutionX - 1);
			const int z1 = std::min(z0 + 1, resolutionZ - 1);
			const float tx = fx - static_cast<float>(x0);
			const float tz = fz - static_cast<float>(z0);
			const auto at = [&](int x, int z) { return heights[static_cast<size_t>(z) * resolutionX + x]; };
			const float top = at(x0, z0) * (1.0f - tx) + at(x1, z0) * tx;
			const float bottom = at(x0, z1) * (1.0f - tx) + at(x1, z1) * tx;
			return top * (1.0f - tz) + bottom * tz;
		}

		// セル中心基準でレイヤー重み (0..255) を双線形補間し、全レイヤー分を 0..1 で返す。
		// 補間位置は全レイヤー共通なので1回だけ求める。
		template <size_t N>
		void SampleCellWeightsNormalized(const std::vector<std::array<std::uint8_t, N>>& weights, int cellsX, int cellsZ,
			float u, float v, int emptyLayer, std::array<float, N>& out)
		{
			if (cellsX <= 0 || cellsZ <= 0 || weights.empty())
			{
				for (size_t layer = 0; layer < N; ++layer) out[layer] = static_cast<int>(layer) == emptyLayer ? 1.0f : 0.0f;
				return;
			}
			const float fx = std::clamp(u, 0.0f, 1.0f) * static_cast<float>(cellsX) - 0.5f;
			const float fz = std::clamp(v, 0.0f, 1.0f) * static_cast<float>(cellsZ) - 0.5f;
			const int x0 = static_cast<int>(std::floor(fx));
			const int z0 = static_cast<int>(std::floor(fz));
			const float tx = fx - std::floor(fx);
			const float tz = fz - std::floor(fz);
			const auto cell = [&](int x, int z) -> const std::array<std::uint8_t, N>&
			{
				x = std::clamp(x, 0, cellsX - 1);
				z = std::clamp(z, 0, cellsZ - 1);
				return weights[static_cast<size_t>(z) * cellsX + x];
			};
			const auto& c00 = cell(x0, z0);
			const auto& c10 = cell(x0 + 1, z0);
			const auto& c01 = cell(x0, z0 + 1);
			const auto& c11 = cell(x0 + 1, z0 + 1);
			for (size_t layer = 0; layer < N; ++layer)
			{
				const float top = static_cast<float>(c00[layer]) / 255.0f * (1.0f - tx) + static_cast<float>(c10[layer]) / 255.0f * tx;
				const float bottom = static_cast<float>(c01[layer]) / 255.0f * (1.0f - tx) + static_cast<float>(c11[layer]) / 255.0f * tx;
				out[layer] = top * (1.0f - tz) + bottom * tz;
			}
		}

		// 0..1 の重みを合計 255 のバイトへ量子化する。端数は最大レイヤーへ寄せ、そのレイヤーを返す。
		template <size_t N>
		int QuantizeLayerWeights(std::array<float, N> sampled, int fillLayer, std::array<std::uint8_t, N>& bytes)
		{
			float total = 0.0f;
			for (float& w : sampled)
			{
				w = std::max(0.0f, w);
				total += w;
			}
			if (total <= 1.0e-6f)
			{
				sampled.fill(0.0f);
				sampled[static_cast<size_t>(fillLayer)] = 1.0f;
				total = 1.0f;
			}
			int quantizedSum = 0;
			int largestLayer = fillLayer;
			int largestValue = -1;
			for (size_t layer = 0; layer < N; ++layer)
			{
				const int value = std::clamp(static_cast<int>(std::lround(sampled[layer] / total * 255.0f)), 0, 255);
				bytes[layer] = static_cast<std::uint8_t>(value);
				quantizedSum += value;
				if (value > largestValue)
				{
					largestValue = value;
					largestLayer = static_cast<int>(layer);
				}
			}
			bytes[static_cast<size_t>(largestLayer)] = static_cast<std::uint8_t>(std::clamp(
				static_cast<int>(bytes[static_cast<size_t>(largestLayer)]) + (255 - quantizedSum), 0, 255));
			return largestLayer;
		}
	}

	bool cmp_TerrainRenderer::SetTerrainAreaSize(float width, float depth)
	{
		width = std::clamp(SafeFinite(width, sizeX), 1.0f, 8192.0f);
		depth = std::clamp(SafeFinite(depth, sizeZ), 1.0f, 8192.0f);
		if (std::fabs(width - sizeX) <= 1.0e-5f && std::fabs(depth - sizeZ) <= 1.0e-5f)
		{
			editorAreaWidth = sizeX;
			editorAreaDepth = sizeZ;
			editorAreaInitialized = true;
			return false;
		}

		SanitizeSettings();
		EnsureDataSize(true);

		const bool stretch = areaResizeMode == AreaResizeMode::StretchExistingContent;
		bool preserveDensityClamped = false;
		if (stretch)
		{
			// 従来動作。正規化座標を維持するため、地形の高さ・ペイントを全面へ引き延ばす。
			sizeX = width;
			sizeZ = depth;
		}
		else
		{
			preserveDensityClamped = ResizeAreaKeepingWorldLayout(width, depth);
		}

		editorAreaWidth = sizeX;
		editorAreaDepth = sizeZ;
		editorAreaInitialized = true;

		// Width/Depth適用ボタンのUIフレームでは、Chunk buffer生成や全頂点Uploadを行わない。
		// 古いTerrainを表示したまま次の安全なUpdate phaseへ回すことで、広い地形へ変更した瞬間の停止を避ける。
		MarkGeometryDirty();
		MarkSurfaceDirty();
		surface.ApplyMaterialSettings(*this);
		NotifyColliderGeometryChanged();

		if (stretch)
			runtimeStatus = "Terrain area stretched. Chunk mesh and surface texture updates are queued asynchronously.";
		else if (preserveDensityClamped)
			runtimeStatus = "Terrain area kept its world layout. Mesh density reached the 257 sample limit; chunk rebuild is queued.";
		else
			runtimeStatus = "Terrain area kept its world layout. Added ground uses the selected height and texture; chunk rebuild is queued.";
		return true;
	}

	// ワールド座標を維持したまま範囲だけ変える。旧データを新しい格子へ再サンプリングし、
	// 広がった部分は指定の高さ・レイヤーで埋める。格子密度を保とうとして上限に当たったら true。
	bool cmp_TerrainRenderer::ResizeAreaKeepingWorldLayout(float width, float depth)
	{
		const float oldSizeX = sizeX;
		const float oldSizeZ = sizeZ;
		const int oldResolutionX = resolutionX;
		const int oldResolutionZ = resolutionZ;
		const int oldCellsX = oldResolutionX - 1;
		const int oldCellsZ = oldResolutionZ - 1;
		// 旧データは新しい格子へ置き換えるので、コピーせず移して使う。
		const std::vector<float> oldHeights = std::move(heights);
		const auto oldWeights = std::move(cellLayerWeights);

		bool densityClamped = false;
		if (areaResizePreserveMeshDensity)
		{
			const float oldStepX = oldSizeX / static_cast<float>(std::max(1, oldResolutionX - 1));
			const float oldStepZ = oldSizeZ / static_cast<float>(std::max(1, oldResolutionZ - 1));
			const int requestedX = static_cast<int>(std::lround(width / std::max(oldStepX, 1.0e-5f))) + 1;
			const int requestedZ = static_cast<int>(std::lround(depth / std::max(oldStepZ, 1.0e-5f))) + 1;
			resolutionX = std::clamp(requestedX, kMinResolution, kMaxResolution);
			resolutionZ = std::clamp(requestedZ, kMinResolution, kMaxResolution);
			densityClamped = resolutionX != requestedX || resolutionZ != requestedZ;
		}

		const float oldHalfX = oldSizeX * 0.5f;
		const float oldHalfZ = oldSizeZ * 0.5f;
		const float newHalfX = width * 0.5f;
		const float newHalfZ = depth * 0.5f;
		const float fillHeight = std::clamp(areaResizeNewAreaHeight, minHeight, maxHeight);
		const int fillLayer = std::clamp(areaResizeNewAreaLayer, 0, kTextureLayerCount - 1);
		sizeX = width;
		sizeZ = depth;
		const auto insideOld = [&](float localX, float localZ)
		{
			return localZ >= -oldHalfZ && localZ <= oldHalfZ && localX >= -oldHalfX && localX <= oldHalfX;
		};

		std::vector<float> resizedHeights(static_cast<size_t>(resolutionX) * static_cast<size_t>(resolutionZ), fillHeight);
		for (int z = 0; z < resolutionZ; ++z)
		{
			const float localZ = (static_cast<float>(z) / static_cast<float>(resolutionZ - 1)) * sizeZ - newHalfZ;
			for (int x = 0; x < resolutionX; ++x)
			{
				const float localX = (static_cast<float>(x) / static_cast<float>(resolutionX - 1)) * sizeX - newHalfX;
				if (!insideOld(localX, localZ)) continue;
				const float oldU = (localX + oldHalfX) / oldSizeX;
				const float oldV = (localZ + oldHalfZ) / oldSizeZ;
				resizedHeights[static_cast<size_t>(z) * resolutionX + x] = std::clamp(
					SampleHeightGridNormalized(oldHeights, oldResolutionX, oldResolutionZ, oldU, oldV), minHeight, maxHeight);
			}
		}

		const int newCellsX = resolutionX - 1;
		const int newCellsZ = resolutionZ - 1;
		const size_t newCellCount = static_cast<size_t>(newCellsX) * static_cast<size_t>(newCellsZ);
		std::vector<std::uint8_t> resizedLayers(newCellCount, static_cast<std::uint8_t>(fillLayer));
		std::array<std::uint8_t, kTextureLayerCount> fillWeights{};
		fillWeights[static_cast<size_t>(fillLayer)] = 255u;
		std::vector<std::array<std::uint8_t, kTextureLayerCount>> resizedWeights(newCellCount, fillWeights);

		std::array<float, kTextureLayerCount> sampled{};
		for (int z = 0; z < newCellsZ; ++z)
		{
			const float localZ = ((static_cast<float>(z) + 0.5f) / static_cast<float>(newCellsZ)) * sizeZ - newHalfZ;
			for (int x = 0; x < newCellsX; ++x)
			{
				const float localX = ((static_cast<float>(x) + 0.5f) / static_cast<float>(newCellsX)) * sizeX - newHalfX;
				if (!insideOld(localX, localZ)) continue;
				const float oldU = (localX + oldHalfX) / oldSizeX;
				const float oldV = (localZ + oldHalfZ) / oldSizeZ;
				SampleCellWeightsNormalized(oldWeights, oldCellsX, oldCellsZ, oldU, oldV, areaResizeNewAreaLayer, sampled);
				const size_t index = static_cast<size_t>(z) * newCellsX + x;
				resizedLayers[index] = static_cast<std::uint8_t>(QuantizeLayerWeights(sampled, fillLayer, resizedWeights[index]));
			}
		}

		heights = std::move(resizedHeights);
		cellLayers = std::move(resizedLayers);
		cellLayerWeights = std::move(resizedWeights);
		editorResolutionX = resolutionX;
		editorResolutionZ = resolutionZ;
		editorResolutionInitialized = true;
		runtimeBuiltResolutionX = 0;
		runtimeBuiltResolutionZ = 0;
		return densityClamped;
	}

	bool cmp_TerrainRenderer::SetTerrainResolution(int newResolutionX, int newResolutionZ)
	{
		newResolutionX = std::clamp(newResolutionX, kMinResolution, kMaxResolution);
		newResolutionZ = std::clamp(newResolutionZ, kMinResolution, kMaxResolution);
		if (newResolutionX == resolutionX && newResolutionZ == resolutionZ)
		{
			editorResolutionX = resolutionX;
			editorResolutionZ = resolutionZ;
			editorResolutionInitialized = true;
			return false;
		}

		SanitizeSettings();
		EnsureDataSize(true);
		const int oldResolutionX = resolutionX;
		const int oldResolutionZ = resolutionZ;
		const int oldCellsX = oldResolutionX - 1;
		const int oldCellsZ = oldResolutionZ - 1;
		const std::vector<float> oldHeights = heights;
		const auto oldWeights = cellLayerWeights;

		auto sampleOldHeight = [&](float u, float v) -> float
		{
			const float fx = std::clamp(u, 0.0f, 1.0f) * static_cast<float>(oldResolutionX - 1);
			const float fz = std::clamp(v, 0.0f, 1.0f) * static_cast<float>(oldResolutionZ - 1);
			const int x0 = std::clamp(static_cast<int>(std::floor(fx)), 0, oldResolutionX - 1);
			const int z0 = std::clamp(static_cast<int>(std::floor(fz)), 0, oldResolutionZ - 1);
			const int x1 = std::min(x0 + 1, oldResolutionX - 1);
			const int z1 = std::min(z0 + 1, oldResolutionZ - 1);
			const float tx = fx - static_cast<float>(x0);
			const float tz = fz - static_cast<float>(z0);
			const auto at = [&](int x, int z)
			{
				return oldHeights[static_cast<size_t>(z) * oldResolutionX + x];
			};
			const float top = at(x0, z0) * (1.0f - tx) + at(x1, z0) * tx;
			const float bottom = at(x0, z1) * (1.0f - tx) + at(x1, z1) * tx;
			return top * (1.0f - tz) + bottom * tz;
		};

		auto sampleOldWeight = [&](float u, float v, int layer) -> float
		{
			if (oldCellsX <= 0 || oldCellsZ <= 0 || oldWeights.empty())
				return layer == 0 ? 1.0f : 0.0f;
			const float fx = std::clamp(u, 0.0f, 1.0f) * static_cast<float>(oldCellsX) - 0.5f;
			const float fz = std::clamp(v, 0.0f, 1.0f) * static_cast<float>(oldCellsZ) - 0.5f;
			const int x0 = static_cast<int>(std::floor(fx));
			const int z0 = static_cast<int>(std::floor(fz));
			const int x1 = x0 + 1;
			const int z1 = z0 + 1;
			const float tx = fx - std::floor(fx);
			const float tz = fz - std::floor(fz);
			const auto at = [&](int x, int z) -> float
			{
				x = std::clamp(x, 0, oldCellsX - 1);
				z = std::clamp(z, 0, oldCellsZ - 1);
				const size_t index = static_cast<size_t>(z) * oldCellsX + x;
				return static_cast<float>(oldWeights[index][static_cast<size_t>(layer)]) / 255.0f;
			};
			const float top = at(x0, z0) * (1.0f - tx) + at(x1, z0) * tx;
			const float bottom = at(x0, z1) * (1.0f - tx) + at(x1, z1) * tx;
			return top * (1.0f - tz) + bottom * tz;
		};

		resolutionX = newResolutionX;
		resolutionZ = newResolutionZ;
		heights.resize(static_cast<size_t>(resolutionX) * resolutionZ);
		for (int z = 0; z < resolutionZ; ++z)
		{
			const float v = static_cast<float>(z) / static_cast<float>(resolutionZ - 1);
			for (int x = 0; x < resolutionX; ++x)
			{
				const float u = static_cast<float>(x) / static_cast<float>(resolutionX - 1);
				heights[static_cast<size_t>(z) * resolutionX + x] =
					std::clamp(sampleOldHeight(u, v), minHeight, maxHeight);
			}
		}

		const int newCellsX = resolutionX - 1;
		const int newCellsZ = resolutionZ - 1;
		cellLayers.assign(static_cast<size_t>(newCellsX) * newCellsZ, 0u);
		cellLayerWeights.resize(static_cast<size_t>(newCellsX) * newCellsZ);
		for (int z = 0; z < newCellsZ; ++z)
		{
			const float v = (static_cast<float>(z) + 0.5f) / static_cast<float>(newCellsZ);
			for (int x = 0; x < newCellsX; ++x)
			{
				const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(newCellsX);
				auto& bytes = cellLayerWeights[static_cast<size_t>(z) * newCellsX + x];
				std::array<float, kTextureLayerCount> sampled{};
				float total = 0.0f;
				for (int layer = 0; layer < kTextureLayerCount; ++layer)
				{
					sampled[static_cast<size_t>(layer)] = std::max(0.0f, sampleOldWeight(u, v, layer));
					total += sampled[static_cast<size_t>(layer)];
				}
				if (total <= 1.0e-6f)
				{
					sampled.fill(0.0f);
					sampled[0] = 1.0f;
					total = 1.0f;
				}
				int sum = 0;
				int largest = 0;
				int largestValue = -1;
				for (int layer = 0; layer < kTextureLayerCount; ++layer)
				{
					const int value = std::clamp(static_cast<int>(std::lround(
						sampled[static_cast<size_t>(layer)] / total * 255.0f)), 0, 255);
					bytes[static_cast<size_t>(layer)] = static_cast<std::uint8_t>(value);
					sum += value;
					if (value > largestValue) { largestValue = value; largest = layer; }
				}
				bytes[static_cast<size_t>(largest)] = static_cast<std::uint8_t>(std::clamp(
					static_cast<int>(bytes[static_cast<size_t>(largest)]) + (255 - sum), 0, 255));
				SyncDominantLayer(static_cast<size_t>(z) * newCellsX + x);
			}
		}

		editorResolutionX = resolutionX;
		editorResolutionZ = resolutionZ;
		editorResolutionInitialized = true;
		runtimeBuiltResolutionX = 0;
		runtimeBuiltResolutionZ = 0;
		MarkGeometryDirty();
		const bool meshUpdatedImmediately = RebuildTerrainMesh();
		MarkSurfaceDirty();
		NotifyColliderGeometryChanged();
		runtimeStatus = meshUpdatedImmediately
			? "Terrain mesh detail applied. Heights and painted weights were resampled."
			: "Terrain mesh detail was resampled. GPU update will retry before the next frame.";
		return true;
	}

	bool cmp_TerrainRenderer::SetTerrainHeightRange(float newMinHeight, float newMaxHeight)
	{
		newMinHeight = std::clamp(SafeFinite(newMinHeight, minHeight), -10000.0f, 9999.999f);
		newMaxHeight = std::clamp(SafeFinite(newMaxHeight, maxHeight), newMinHeight + 0.001f, 10000.0f);
		if (std::fabs(newMinHeight - minHeight) <= 1.0e-6f &&
			std::fabs(newMaxHeight - maxHeight) <= 1.0e-6f)
		{
			editorMinHeight = minHeight;
			editorMaxHeight = maxHeight;
			editorHeightRangeInitialized = true;
			return false;
		}

		minHeight = newMinHeight;
		maxHeight = newMaxHeight;
		bool geometryChanged = false;
		for (float& height : heights)
		{
			const float clamped = std::clamp(SafeFinite(height, 0.0f), minHeight, maxHeight);
			geometryChanged |= std::fabs(clamped - height) > 1.0e-7f;
			height = clamped;
		}
		flattenHeight = std::clamp(flattenHeight, minHeight, maxHeight);
		inspectorSetHeight = std::clamp(inspectorSetHeight, minHeight, maxHeight);
		editorMinHeight = minHeight;
		editorMaxHeight = maxHeight;
		editorHeightRangeInitialized = true;
		if (geometryChanged)
		{
			MarkGeometryDirty();
			NotifyColliderGeometryChanged();
		}
		runtimeStatus = geometryChanged
			? "Height range applied. Out-of-range terrain samples were clamped and queued for rebuild."
			: "Height range applied without rebuilding the terrain mesh.";
		return true;
	}

	void cmp_TerrainRenderer::FillLayer(int layer)
	{
		SanitizeSettings();
		layer = std::clamp(layer, 0, kTextureLayerCount - 1);
		EnsureDataSize(true);
		std::fill(cellLayers.begin(), cellLayers.end(), static_cast<std::uint8_t>(layer));
		for (auto& weights : cellLayerWeights)
		{
			weights.fill(0u);
			weights[static_cast<size_t>(layer)] = 255u;
		}
		MarkSurfaceDirty();
	}

	void cmp_TerrainRenderer::SmoothTextureBorders(int iterations)
	{
		EnsureDataSize(true);
		iterations = std::clamp(iterations, 1, 16);
		const int cellsX = resolutionX - 1;
		const int cellsZ = resolutionZ - 1;
		if (cellsX <= 0 || cellsZ <= 0 || cellLayerWeights.empty()) return;

		std::vector<std::array<std::uint8_t, kTextureLayerCount>> source = cellLayerWeights;
		std::vector<std::array<std::uint8_t, kTextureLayerCount>> destination = source;
		for (int iteration = 0; iteration < iterations; ++iteration)
		{
			for (int z = 0; z < cellsZ; ++z)
			{
				for (int x = 0; x < cellsX; ++x)
				{
					std::array<float, kTextureLayerCount> accum{};
					float total = 0.0f;
					for (int oz = -1; oz <= 1; ++oz)
					{
						for (int ox = -1; ox <= 1; ++ox)
						{
							const int sx = std::clamp(x + ox, 0, cellsX - 1);
							const int sz = std::clamp(z + oz, 0, cellsZ - 1);
							const float sampleWeight = (ox == 0 && oz == 0) ? 2.0f : 1.0f;
							const auto& sample = source[static_cast<size_t>(CellIndex(sx, sz))];
							for (int layer = 0; layer < kTextureLayerCount; ++layer)
								accum[static_cast<size_t>(layer)] +=
									static_cast<float>(sample[static_cast<size_t>(layer)]) * sampleWeight;
							total += sampleWeight;
						}
					}

					auto& out = destination[static_cast<size_t>(CellIndex(x, z))];
					int sum = 0;
					int largest = 0;
					int largestValue = -1;
					for (int layer = 0; layer < kTextureLayerCount; ++layer)
					{
						const int q = static_cast<int>(std::lround(
							accum[static_cast<size_t>(layer)] / std::max(total, 0.0001f)));
						out[static_cast<size_t>(layer)] =
							static_cast<std::uint8_t>(std::clamp(q, 0, 255));
						sum += static_cast<int>(out[static_cast<size_t>(layer)]);
						if (static_cast<int>(out[static_cast<size_t>(layer)]) > largestValue)
						{
							largestValue = static_cast<int>(out[static_cast<size_t>(layer)]);
							largest = layer;
						}
					}
					out[static_cast<size_t>(largest)] = static_cast<std::uint8_t>(std::clamp(
						static_cast<int>(out[static_cast<size_t>(largest)]) + (255 - sum), 0, 255));
				}
			}
			source.swap(destination);
		}

		cellLayerWeights.swap(source);
		for (size_t i = 0; i < cellLayerWeights.size(); ++i) SyncDominantLayer(i);
		MarkSurfaceDirty();
	}

	void cmp_TerrainRenderer::OffsetAllHeights(float amount)
	{
		EnsureDataSize(true);
		amount = SafeFinite(amount, 0.0f);
		if (std::fabs(amount) <= 1.0e-8f) return;
		for (float& h : heights) h = std::clamp(h + amount, minHeight, maxHeight);
		MarkGeometryDirty();
		NotifyColliderGeometryChanged();
	}

	void cmp_TerrainRenderer::SetAllHeights(float height)
	{
		EnsureDataSize(true);
		height = std::clamp(SafeFinite(height, 0.0f), minHeight, maxHeight);
		std::fill(heights.begin(), heights.end(), height);
		MarkGeometryDirty();
		NotifyColliderGeometryChanged();
	}

	DirectX::XMFLOAT3 cmp_TerrainRenderer::ComputeGridNormal(int x, int z) const
	{
		if (heights.empty()) return { 0.0f, 1.0f, 0.0f };
		x = std::clamp(x, 0, resolutionX - 1);
		z = std::clamp(z, 0, resolutionZ - 1);
		const int xl = std::max(0, x - 1);
		const int xr = std::min(resolutionX - 1, x + 1);
		const int zd = std::max(0, z - 1);
		const int zu = std::min(resolutionZ - 1, z + 1);
		const float dx = sizeX / static_cast<float>(std::max(1, resolutionX - 1));
		const float dz = sizeZ / static_cast<float>(std::max(1, resolutionZ - 1));
		const float spanX = std::max(dx * static_cast<float>(xr - xl), 0.0001f);
		const float spanZ = std::max(dz * static_cast<float>(zu - zd), 0.0001f);
		const float slopeX = (heights[HeightIndex(xr, z)] - heights[HeightIndex(xl, z)]) / spanX;
		const float slopeZ = (heights[HeightIndex(x, zu)] - heights[HeightIndex(x, zd)]) / spanZ;
		return Normalize3({ -slopeX, 1.0f, -slopeZ });
	}

	bool cmp_TerrainRenderer::TickDeferredUpdates(float deltaTime, bool force)
	{
		// EditorではPostUpdateとEditorPreviewの両方を通る構成がある。
		// 同じImGui frame内でTerrain mesh/textureを二重更新しない。
		if (!force)
		{
			const std::uint64_t frameToken = ImGui::GetCurrentContext()
				? (0x8000000000000000ull | static_cast<std::uint64_t>(ImGui::GetFrameCount()))
				: Dx12Device::GetFrameCount();
			if (runtimeLastDeferredUpdateFrame == frameToken)
				return true;
			runtimeLastDeferredUpdateFrame = frameToken;
		}

		deltaTime = std::clamp(SafeFinite(deltaTime, 1.0f / 60.0f), 0.0f, 0.25f);
		runtimeGeometryFlushCountdown = std::max(0.0f, runtimeGeometryFlushCountdown - deltaTime);
		surface.AdvanceTimers(deltaTime);
		if (!runtimeEditorStrokeActive)
		{
			runtimeColliderIdleCountdown = std::max(0.0f, runtimeColliderIdleCountdown - deltaTime);
			runtimeSurfaceResumeCountdown = std::max(0.0f, runtimeSurfaceResumeCountdown - deltaTime);
		}

		bool ok = true;

		surface.EnsureInitialPreview(*this);

		if (!runtimeEditorStrokeActive && runtimePendingBorderSmoothIterations > 0)
		{
			SmoothTextureBorders(1);
			--runtimePendingBorderSmoothIterations;
		}

		if (runtimeMeshDirty &&
			(force || !runtimeEditorStrokeActive || runtimeGeometryFlushCountdown <= 0.0f))
		{
			// 通常のブラシ編集はChunk単位で時間分散する。
			// 初回生成・明示force・Topology変更だけは関数内部で完全更新へ切り替わる。
			const bool rebuilt = RebuildTerrainMesh(force);
			ok = rebuilt && ok;
			if (!runtimeMeshDirty && runtimeColliderRebuildRequested &&
				runtimeColliderIdleCountdown <= 0.0f)
			{
				runtimeColliderRebuildReady = true;
			}
			// まだdirty Chunkが残っている場合は次のEditor frameで1Chunkずつ続行する。
			// ここで通常の15～20fps間隔へ戻すと、入力中にdirtyが蓄積し続けて
			// マウスを離した瞬間にまとめて処理されるため、キュー消化中だけ60fpsで回す。
			runtimeGeometryFlushCountdown = runtimeMeshDirty
				? std::min(GetEffectiveGeometryPreviewInterval(), 1.0f / 60.0f)
				: GetEffectiveGeometryPreviewInterval();
		}
		else if (!runtimeMeshDirty && runtimeColliderRebuildRequested &&
				 !runtimeEditorStrokeActive && runtimeColliderIdleCountdown <= 0.0f)
		{
			runtimeColliderRebuildReady = true;
		}

		ok = surface.TickFlush(*this, force) && ok;
		return ok;
	}

	void cmp_TerrainRenderer::BeginEditorStroke()
	{
		SanitizeSettings();

		// Entity全体のJSON Snapshotは作らない。Scene load/直前のafter Snapshotで
		// Base64キャッシュが有効なら文字列だけを保持し、無効時だけ生配列をコピーする。
		CancelEditorStrokeUndoBaseline();
		runtimeStrokeUndoBaselineValid = true;
		runtimeStrokeUndoHeightCount = heights.size();
		runtimeStrokeUndoWeightCount = cellLayerWeights.size();
		if (runtimeSerializedGeometryRevision == geometryRevision &&
			runtimeSerializedHeightCount == heights.size() &&
			!runtimeHeightDataBase64Cache.empty())
		{
			runtimeStrokeUndoHeightBase64 = runtimeHeightDataBase64Cache;
		}
		else
		{
			runtimeStrokeUndoHeights = heights;
		}
		if (runtimeSerializedSurfaceRevision == surfaceRevision &&
			runtimeSerializedWeightCount == cellLayerWeights.size() &&
			!runtimeWeightDataBase64Cache.empty())
		{
			runtimeStrokeUndoWeightBase64 = runtimeWeightDataBase64Cache;
		}
		else
		{
			runtimeStrokeUndoWeights = cellLayerWeights;
		}

		runtimeEditorStrokeActive = true;
		runtimeColliderRebuildReady = false;
		runtimeGeometryFlushCountdown = GetEffectiveGeometryPreviewInterval();
		surface.DelayNextFlush(GetEffectiveSurfacePreviewInterval());
		runtimeSurfaceResumeCountdown = 0.20f;
	}

	void cmp_TerrainRenderer::EndEditorStroke()
	{
		runtimeEditorStrokeActive = false;
		runtimeGeometryFlushCountdown = 0.0f;
		surface.DelayNextFlush(0.0f);
		runtimeSurfaceResumeCountdown = 0.20f;
		if (runtimeMeshDirty || runtimeColliderRebuildRequested)
			NotifyColliderGeometryChanged();
	}

	void cmp_TerrainRenderer::CancelEditorStrokeUndoBaseline()
	{
		runtimeStrokeUndoBaselineValid = false;
		runtimeStrokeUndoHeightCount = 0;
		runtimeStrokeUndoWeightCount = 0;
		runtimeStrokeUndoHeightBase64.clear();
		runtimeStrokeUndoWeightBase64.clear();
		runtimeStrokeUndoHeights.clear();
		runtimeStrokeUndoWeights.clear();
	}

	bool cmp_TerrainRenderer::BuildEditorStrokeUndoSnapshot(
		const Json& afterSnapshot,
		Json& outBeforeSnapshot)
	{
		if (!runtimeStrokeUndoBaselineValid || !afterSnapshot.is_object())
			return false;

		std::string beforeHeightBase64 = runtimeStrokeUndoHeightBase64;
		std::string beforeWeightBase64 = runtimeStrokeUndoWeightBase64;
		if (beforeHeightBase64.empty() &&
			runtimeStrokeUndoHeights.size() == runtimeStrokeUndoHeightCount)
		{
			beforeHeightBase64 = TerrainSerializer::EncodeBase64(
				reinterpret_cast<const std::uint8_t*>(runtimeStrokeUndoHeights.data()),
				runtimeStrokeUndoHeights.size() * sizeof(float));
		}
		if (beforeWeightBase64.empty() &&
			runtimeStrokeUndoWeights.size() == runtimeStrokeUndoWeightCount)
		{
			beforeWeightBase64 = TerrainSerializer::EncodeBase64(
				reinterpret_cast<const std::uint8_t*>(runtimeStrokeUndoWeights.data()),
				runtimeStrokeUndoWeights.size() * sizeof(runtimeStrokeUndoWeights[0]));
		}
		if (beforeHeightBase64.empty() || beforeWeightBase64.empty())
		{
			CancelEditorStrokeUndoBaseline();
			return false;
		}

		outBeforeSnapshot = afterSnapshot;
		bool replaced = false;
		try
		{
			Json& object = outBeforeSnapshot["object"];
			Json& components = object["components"];
			if (components.is_array())
			{
				for (Json& component : components)
				{
					if (!component.is_object()) continue;
					const std::string type = component.value("type", std::string{});
					if (type.find("cmp_TerrainRenderer") == std::string::npos &&
						type.find("TerrainRendererComponent") == std::string::npos)
					{
						continue;
					}
					Json& data = component["data"];
					if (!data.is_object()) data = Json::object();
					data["terrainDataEncoding"] = "base64-binary-v1";
					data["heightSampleCount"] = runtimeStrokeUndoHeightCount;
					data["heightDataBase64"] = beforeHeightBase64;
					data["weightCellCount"] = runtimeStrokeUndoWeightCount;
					data["weightDataBase64"] = beforeWeightBase64;
					replaced = true;
					break;
				}
			}
		}
		catch (...)
		{
			replaced = false;
		}

		CancelEditorStrokeUndoBaseline();
		return replaced;
	}

	cmp_TerrainRenderer::ChunkLayout::Chunk cmp_TerrainRenderer::ChunkLayout::GetChunk(int chunkX, int chunkZ) const
	{
		Chunk chunk{};
		chunk.startCellX = chunkX * chunkCells;
		chunk.startCellZ = chunkZ * chunkCells;
		chunk.cellCountX = std::min(chunkCells, cellsX - chunk.startCellX);
		chunk.cellCountZ = std::min(chunkCells, cellsZ - chunk.startCellZ);
		chunk.partIndex = static_cast<size_t>(chunkZ) * static_cast<size_t>(chunkCountX) + static_cast<size_t>(chunkX);
		return chunk;
	}

	cmp_TerrainRenderer::ChunkLayout cmp_TerrainRenderer::ComputeChunkLayout() const
	{
		// 呼び出し側で cellsX / cellsZ > 0 を確認済みであること (Chunk数の割り算のため)。
		ChunkLayout layout{};
		layout.cellsX = resolutionX - 1;
		layout.cellsZ = resolutionZ - 1;
		layout.chunkCells = enableChunkCulling
			? std::clamp(renderChunkCellSize, 8, 128)
			: std::max(layout.cellsX, layout.cellsZ);
		layout.chunkCountX = std::max(1, (layout.cellsX + layout.chunkCells - 1) / layout.chunkCells);
		layout.chunkCountZ = std::max(1, (layout.cellsZ + layout.chunkCells - 1) / layout.chunkCells);
		return layout;
	}

	bool cmp_TerrainRenderer::MatchesBuiltChunkLayout(const ChunkLayout& layout) const
	{
		return runtimeBuiltChunkCellSize == layout.chunkCells &&
			runtimeBuiltChunkCountX == layout.chunkCountX &&
			runtimeBuiltChunkCountZ == layout.chunkCountZ &&
			runtimeChunks.size() == layout.ChunkCount();
	}

	bool cmp_TerrainRenderer::CanReuseChunkBuffers(const ModelData& data, const ChunkLayout& layout) const
	{
		if (runtimeBuiltResolutionX != resolutionX || runtimeBuiltResolutionZ != resolutionZ) return false;
		if (!MatchesBuiltChunkLayout(layout)) return false;
		const auto& parts = data.GetMeshParts();
		if (parts.size() != layout.ChunkCount()) return false;

		// 既存の Dynamic バッファが、今の Chunk の頂点/インデックス数を収められるか。
		for (int chunkZ = 0; chunkZ < layout.chunkCountZ; ++chunkZ)
		{
			for (int chunkX = 0; chunkX < layout.chunkCountX; ++chunkX)
			{
				const auto chunk = layout.GetChunk(chunkX, chunkZ);
				const auto& mesh = parts[chunk.partIndex].mesh;
				if (!mesh.IsDynamic() ||
					mesh.GetVertexResource() == nullptr ||
					mesh.GetIndexResource() == nullptr ||
					mesh.GetDynamicVertexCapacity() < chunk.VertexCount() ||
					mesh.GetDynamicIndexCapacity() < chunk.IndexCount())
				{
					return false;
				}
			}
		}
		return true;
	}

	std::shared_ptr<ModelData> cmp_TerrainRenderer::ReplaceChunkModel(std::shared_ptr<ModelData> oldData, size_t chunkCount)
	{
		// 既存の小容量/旧1枚 Terrain Mesh をその場で Term すると GPU 待ちが発生する。
		// Chunk 構成が変わる場合は新しい ModelData へ切り替え、古い GPU 資源は Fence 対応キューへ渡す。
		auto replacement = std::make_shared<ModelData>();
		replacement->GetMeshPartsMutable().resize(chunkCount);
		SetModel(replacement);
		if (oldData)
		{
			std::shared_ptr<void> retired = std::move(oldData);
			Dx12Device::Instance().DeferSharedRelease(std::move(retired), Dx12Device::GetFrameCount());
		}

		runtimeChunks.clear();
		runtimeChunks.resize(chunkCount);
		runtimePartLayers.assign(chunkCount, 0);
		runtimeAllocatedVertexCounts.assign(chunkCount, 0u);
		runtimeAllocatedIndexCounts.assign(chunkCount, 0u);
		return replacement;
	}

	cmp_TerrainRenderer::GeometryUpdateBudget cmp_TerrainRenderer::MakeGeometryUpdateBudget(bool limited) const
	{
		GeometryUpdateBudget budget{};
		budget.limited = limited;
		budget.start = std::chrono::steady_clock::now();
		float budgetMs = std::clamp(editorGeometryTimeBudgetMs, 0.10f, 4.0f);
		int maxChunks = std::clamp(editorGeometryMaxChunksPerFrame, 1, 16);
		if (runtimeEditorStrokeActive && realtimeGeometryPreview)
		{
			// 旧 Scene に保存済みの 0.65ms / 1Chunk 設定でも、1本のブラシが跨いだ
			// 2～4 Chunk を同じフレームで反映できる最低予算を確保する。
			budgetMs = std::max(budgetMs, 1.25f);
			maxChunks = std::max(maxChunks, 4);
		}
		budget.budgetMs = static_cast<double>(budgetMs);
		budget.maxChunks = static_cast<size_t>(maxChunks);
		return budget;
	}

	bool cmp_TerrainRenderer::GeometryUpdateBudget::IsExhausted(size_t updatedChunkCount) const
	{
		// 最初の1 Chunk は必ず更新し、それ以降だけ個数と時間で打ち切る。
		if (!limited || updatedChunkCount == 0u) return false;
		const double elapsedMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
		return updatedChunkCount >= maxChunks || elapsedMs >= budgetMs;
	}

	bool cmp_TerrainRenderer::FindDirtyRowsInChunk(const RuntimeChunkCache& cache, const ChunkLayout::Chunk& chunk,
		bool usePerChunkDirty, int& outMinLocalZ, int& outMaxLocalZ) const
	{
		int dirtyMinZ = runtimeDirtyVertexMinZ;
		int dirtyMaxZ = runtimeDirtyVertexMaxZ;
		if (cache.HasDirtyVertices())
		{
			dirtyMinZ = cache.dirtyVertexMinZ;
			dirtyMaxZ = cache.dirtyVertexMaxZ;
		}
		else if (usePerChunkDirty)
		{
			return false;
		}
		else
		{
			const bool intersects =
				runtimeDirtyVertexMaxX >= chunk.startCellX &&
				runtimeDirtyVertexMinX <= chunk.startCellX + chunk.cellCountX &&
				runtimeDirtyVertexMaxZ >= chunk.startCellZ &&
				runtimeDirtyVertexMinZ <= chunk.startCellZ + chunk.cellCountZ;
			if (!intersects) return false;
		}

		// Dynamic Mesh の部分更新 API は連続範囲を受け取るため、Chunk 内で実際に触れた Z 行だけを更新する。
		outMinLocalZ = std::clamp(dirtyMinZ - chunk.startCellZ, 0, chunk.cellCountZ);
		outMaxLocalZ = std::clamp(dirtyMaxZ - chunk.startCellZ, 0, chunk.cellCountZ);
		return outMinLocalZ <= outMaxLocalZ;
	}

	void cmp_TerrainRenderer::FillChunkVertices(RuntimeChunkCache& cache, const ChunkLayout& layout,
		const ChunkLayout::Chunk& chunk, int minLocalZ, int maxLocalZ) const
	{
		const float stepX = sizeX / static_cast<float>(layout.cellsX);
		const float stepZ = sizeZ / static_cast<float>(layout.cellsZ);
		const float halfX = sizeX * 0.5f;
		const float halfZ = sizeZ * 0.5f;
		const DirectX::XMFLOAT4 white{ 1.0f, 1.0f, 1.0f, 1.0f };
		// Terrain UV.v は local +Z へ増える。平面では cross(N, T) が -Z を向くため、
		// handedness を -1 にして Normal/Height テクスチャの Y を +V/+Z へ合わせる。
		const DirectX::XMFLOAT4 tangent{ 1.0f, 0.0f, 0.0f, -1.0f };
		const DirectX::XMUINT4 boneIndex{ 0, 0, 0, 0 };
		const DirectX::XMFLOAT4 boneWeight{ 0.0f, 0.0f, 0.0f, 0.0f };
		const int vertexWidth = chunk.VertexWidth();

		for (int localZ = minLocalZ; localZ <= maxLocalZ; ++localZ)
		{
			const int globalZ = chunk.startCellZ + localZ;
			for (int localX = 0; localX <= chunk.cellCountX; ++localX)
			{
				const int globalX = chunk.startCellX + localX;
				const size_t localIndex =
					static_cast<size_t>(localZ) * static_cast<size_t>(vertexWidth) + static_cast<size_t>(localX);
				cache.vertices[localIndex] = {
					{ static_cast<float>(globalX) * stepX - halfX, heights[HeightIndex(globalX, globalZ)], static_cast<float>(globalZ) * stepZ - halfZ },
					ComputeGridNormal(globalX, globalZ),
					white,
					{ static_cast<float>(globalX) / static_cast<float>(layout.cellsX), static_cast<float>(globalZ) / static_cast<float>(layout.cellsZ) },
					tangent,
					boneIndex,
					boneWeight
				};
			}
		}
	}

	void cmp_TerrainRenderer::BuildChunkIndices(RuntimeChunkCache& cache, const ChunkLayout::Chunk& chunk)
	{
		const int vertexWidth = chunk.VertexWidth();
		cache.indices.clear();
		cache.indices.reserve(chunk.IndexCount());
		for (int localZ = 0; localZ < chunk.cellCountZ; ++localZ)
		{
			for (int localX = 0; localX < chunk.cellCountX; ++localX)
			{
				const std::uint32_t i0 = static_cast<std::uint32_t>(localZ * vertexWidth + localX);
				const std::uint32_t i1 = static_cast<std::uint32_t>((localZ + 1) * vertexWidth + localX);
				const std::uint32_t i2 = static_cast<std::uint32_t>((localZ + 1) * vertexWidth + localX + 1);
				const std::uint32_t i3 = static_cast<std::uint32_t>(localZ * vertexWidth + localX + 1);
				cache.indices.insert(cache.indices.end(), { i0, i1, i2, i0, i2, i3 });
			}
		}
	}

	bool cmp_TerrainRenderer::UploadChunk(Mesh& mesh, const RuntimeChunkCache& cache, const ChunkLayout::Chunk& chunk,
		bool topologyChanged, bool allVertices, int minLocalZ, int maxLocalZ)
	{
		if (topologyChanged)
			return mesh.UpdateDynamic(cache.vertices, cache.indices);
		if (allVertices)
			return mesh.UpdateDynamicVertices(cache.vertices);
		const size_t vertexWidth = static_cast<size_t>(chunk.VertexWidth());
		return mesh.UpdateDynamicVertexRange(
			cache.vertices,
			static_cast<size_t>(minLocalZ) * vertexWidth,
			static_cast<size_t>(maxLocalZ - minLocalZ + 1) * vertexWidth,
			false);
	}

	bool cmp_TerrainRenderer::HasPendingChunkDirty() const
	{
		return std::any_of(runtimeChunks.begin(), runtimeChunks.end(),
			[](const RuntimeChunkCache& chunk) { return chunk.HasDirtyVertices(); });
	}

	bool cmp_TerrainRenderer::RebuildTerrainMesh(bool forceComplete)
	{
		// Partial brush preview は BeginEditorStroke 時に検証済み。ここで毎 Chunk 更新ごとに
		// Texture path の正規化まで含む SanitizeSettings を繰り返さない。
		if (forceComplete || runtimeGeometryFullDirty || !HasExpectedDataSize())
			SanitizeSettings();
		if (!HasExpectedDataSize()) EnsureDataSize(true);
		ID3D12Device* device = Dx12Device::Instance().GetDevice();
		if (!device)
		{
			runtimeStatus = "DX12 device is not ready.";
			return false;
		}
		if (resolutionX - 1 <= 0 || resolutionZ - 1 <= 0)
		{
			runtimeStatus = "Terrain resolution is invalid.";
			return false;
		}

		const ChunkLayout layout = ComputeChunkLayout();
		const size_t chunkCount = layout.ChunkCount();
		auto data = GetModelDataShared();
		const bool needFreshModel = !data || !CanReuseChunkBuffers(*data, layout);
		if (needFreshModel)
		{
			data = ReplaceChunkModel(std::move(data), chunkCount);
		}
		else
		{
			runtimeChunks.resize(chunkCount);
			runtimePartLayers.resize(chunkCount, 0);
			runtimeAllocatedVertexCounts.resize(chunkCount, 0u);
			runtimeAllocatedIndexCounts.resize(chunkCount, 0u);
		}

		const bool hasPartialBounds =
			runtimeDirtyVertexMaxX >= runtimeDirtyVertexMinX &&
			runtimeDirtyVertexMaxZ >= runtimeDirtyVertexMinZ;
		const bool globalFullUpdate = needFreshModel || runtimeGeometryFullDirty || !hasPartialBounds;
		// 新規 Buffer / Topology 変更と全域更新は一度で完成させる。
		// 通常のブラシ部分更新だけを Chunk 単位で時間分散する。
		forceComplete = forceComplete || globalFullUpdate;
		const bool usePerChunkDirty = !globalFullUpdate && MatchesBuiltChunkLayout(layout);
		const GeometryUpdateBudget budget = MakeGeometryUpdateBudget(!forceComplete && usePerChunkDirty);
		size_t updatedChunkCount = 0u;
		bool budgetExhausted = false;

		auto& parts = data->GetMeshPartsMutable();
		for (int chunkZ = 0; chunkZ < layout.chunkCountZ; ++chunkZ)
		{
			for (int chunkX = 0; chunkX < layout.chunkCountX; ++chunkX)
			{
				const auto chunk = layout.GetChunk(chunkX, chunkZ);
				auto& part = parts[chunk.partIndex];
				auto& cache = runtimeChunks[chunk.partIndex];
				const bool cacheTopologyChanged = cache.AssignCells(chunk.startCellX, chunk.startCellZ, chunk.cellCountX, chunk.cellCountZ);

				part.nodeIndex = -1;
				part.skinned = false;
				if (!part.mesh.IsDynamic() || part.mesh.GetVertexResource() == nullptr || part.mesh.GetIndexResource() == nullptr)
				{
					if (!part.mesh.CreateDynamic(device, chunk.VertexCount(), chunk.IndexCount()))
					{
						runtimeStatus = "Dynamic terrain chunk buffer creation failed.";
						return false;
					}
				}
				runtimeAllocatedVertexCounts[chunk.partIndex] = part.mesh.GetDynamicVertexCapacity();
				runtimeAllocatedIndexCounts[chunk.partIndex] = part.mesh.GetDynamicIndexCapacity();

				const bool topologyChanged =
					needFreshModel || cacheTopologyChanged ||
					cache.indices.size() != chunk.IndexCount() ||
					part.mesh.GetIndexCount() != static_cast<UINT>(chunk.IndexCount());
				const bool vertexArrayChanged = cache.vertices.size() != chunk.VertexCount();
				cache.vertices.resize(chunk.VertexCount());

				// 全体を作り直す Chunk は全行、それ以外は汚れた行だけを更新する。
				const bool rebuildWholeChunk = globalFullUpdate || topologyChanged || vertexArrayChanged;
				int minLocalZ = 0;
				int maxLocalZ = chunk.cellCountZ;
				if (!rebuildWholeChunk && !FindDirtyRowsInChunk(cache, chunk, usePerChunkDirty, minLocalZ, maxLocalZ))
					continue;
				if (budget.IsExhausted(updatedChunkCount))
				{
					// dirty 範囲は cache に残したまま次フレームへ回す。
					budgetExhausted = true;
					continue;
				}

				FillChunkVertices(cache, layout, chunk, minLocalZ, maxLocalZ);
				if (topologyChanged)
					BuildChunkIndices(cache, chunk);
				if (!UploadChunk(part.mesh, cache, chunk, topologyChanged, globalFullUpdate || vertexArrayChanged, minLocalZ, maxLocalZ))
				{
					runtimeMeshDirty = true;
					runtimeStatus = "Dynamic terrain chunk update failed safely.";
					return false;
				}
				cache.ClearDirtyVertices();
				++updatedChunkCount;
			}
		}

		// 旧単一 Mesh の CPU コピーを保持し続けない。
		runtimeMeshVertices.clear();
		runtimeMeshIndices.clear();
		runtimeBuiltResolutionX = resolutionX;
		runtimeBuiltResolutionZ = resolutionZ;
		runtimeBuiltChunkCellSize = layout.chunkCells;
		runtimeBuiltChunkCountX = layout.chunkCountX;
		runtimeBuiltChunkCountZ = layout.chunkCountZ;

		runtimeMeshDirty = budget.limited && HasPendingChunkDirty();
		if (!runtimeMeshDirty)
		{
			runtimeGeometryFullDirty = false;
			ResetGeometryDirtyBounds();
			if (runtimeColliderRebuildRequested && !runtimeEditorStrokeActive && runtimeColliderIdleCountdown <= 0.0f)
				runtimeColliderRebuildReady = true;
		}

		// 高さだけの部分更新では全 Chunk の Material を再設定しない。
		if (needFreshModel)
			surface.ApplyMaterialSettings(*this);

		if (runtimeMeshDirty || budgetExhausted)
		{
			runtimeStatus =
				"Terrain edit preview updated " + std::to_string(updatedChunkCount) +
				" chunk(s). Remaining chunks are queued to avoid an editor stall.";
		}
		else
		{
			runtimeStatus =
				"Terrain mesh updated as " + std::to_string(layout.chunkCountX) + " x " +
				std::to_string(layout.chunkCountZ) + " chunks (" +
				std::to_string(updatedChunkCount) +
				" changed). Off-screen chunks are culled per render pass.";
		}
		return true;
	}

	bool cmp_TerrainRenderer::EnsureTerrainBuilt()
	{
		// Viewport brushは毎フレームこの関数を通る。正常な既存Terrainに対して
		// asset pathの正規化を含む全設定検証を繰り返さず、データ不整合時だけ修復する。
		if (!HasExpectedDataSize())
		{
			SanitizeSettings();
			EnsureDataSize(true);
		}
		// ここは地形1つにつき描画パスごとに毎フレーム通る。
		// 有無を見るだけなのでshared_ptrをコピーしない。
		const bool missingModel = GetModelDataRaw() == nullptr;
		if (missingModel)
		{
			runtimeMeshDirty = true;
			// 初回だけは描画可能なMeshが存在しないため同期生成する。
			// 2回目以降のサイズ・解像度・ブラシ編集はTickDeferredUpdatesへ任せ、
			// Draw/Inspector内では古いMeshを表示し続けてフリーズを防ぐ。
			if (!RebuildTerrainMesh()) return false;
		}
		if (!surface.EnsureReady(*this)) return false;
		return HasModel();
	}

	float cmp_TerrainRenderer::BrushWeight(float distance) const
	{
		if (distance >= brushRadius) return 0.0f;
		const float t = std::clamp(1.0f - distance / std::max(brushRadius, 0.0001f), 0.0f, 1.0f);
		const float smooth = t * t * (3.0f - 2.0f * t);
		// ブラシ範囲内の頂点1つごとに呼ばれる。よく使う指数はpowを通さない。
		if (brushFalloff == 1.0f) return smooth;
		if (brushFalloff == 2.0f) return smooth * smooth;
		return std::pow(smooth, brushFalloff);
	}

	float cmp_TerrainRenderer::BrushStroke::DistanceSquaredTo(float pointLocalX, float pointLocalZ) const
	{
		// 点からストローク線分までのワールド距離の2乗 (Transform の拡縮を考慮)。
		const float pointWorldX = (pointLocalX - startLocalX) * scaleX;
		const float pointWorldZ = (pointLocalZ - startLocalZ) * scaleZ;
		float t = 0.0f;
		if (segmentLengthSquared > 1.0e-8f)
			t = std::clamp((pointWorldX * segmentWorldX + pointWorldZ * segmentWorldZ) / segmentLengthSquared, 0.0f, 1.0f);
		const float dx = pointWorldX - segmentWorldX * t;
		const float dz = pointWorldZ - segmentWorldZ * t;
		return dx * dx + dz * dz;
	}

	cmp_TerrainRenderer::BrushStroke cmp_TerrainRenderer::MakeBrushStroke(
		float startLocalX, float startLocalZ, float endLocalX, float endLocalZ, float deltaTime, bool invert,
		float localToWorldScaleX, float localToWorldScaleY, float localToWorldScaleZ) const
	{
		BrushStroke stroke{};
		stroke.deltaTime = std::clamp(SafeFinite(deltaTime, 1.0f / 60.0f), 1.0f / 240.0f, 0.1f);
		stroke.invert = invert;
		stroke.startLocalX = SafeFinite(startLocalX, endLocalX);
		stroke.startLocalZ = SafeFinite(startLocalZ, endLocalZ);
		const float endX = SafeFinite(endLocalX, stroke.startLocalX);
		const float endZ = SafeFinite(endLocalZ, stroke.startLocalZ);
		stroke.scaleX = SafeAbsScale(localToWorldScaleX);
		stroke.scaleY = SafeAbsScale(localToWorldScaleY);
		stroke.scaleZ = SafeAbsScale(localToWorldScaleZ);

		const float localRadiusX = brushRadius / stroke.scaleX;
		const float localRadiusZ = brushRadius / stroke.scaleZ;
		stroke.boundsMinX = std::min(stroke.startLocalX, endX) - localRadiusX;
		stroke.boundsMaxX = std::max(stroke.startLocalX, endX) + localRadiusX;
		stroke.boundsMinZ = std::min(stroke.startLocalZ, endZ) - localRadiusZ;
		stroke.boundsMaxZ = std::max(stroke.startLocalZ, endZ) + localRadiusZ;

		stroke.segmentWorldX = (endX - stroke.startLocalX) * stroke.scaleX;
		stroke.segmentWorldZ = (endZ - stroke.startLocalZ) * stroke.scaleZ;
		stroke.segmentLengthSquared = stroke.segmentWorldX * stroke.segmentWorldX + stroke.segmentWorldZ * stroke.segmentWorldZ;
		stroke.radiusSquared = brushRadius * brushRadius;
		return stroke;
	}

	bool cmp_TerrainRenderer::ApplyBrush(
		float localX,
		float localZ,
		float deltaTime,
		bool invert,
		float localToWorldScaleX,
		float localToWorldScaleY,
		float localToWorldScaleZ)
	{
		return ApplyBrushSegment(
			localX, localZ, localX, localZ, deltaTime, invert,
			localToWorldScaleX, localToWorldScaleY, localToWorldScaleZ);
	}

	bool cmp_TerrainRenderer::ApplyBrushSegment(
		float startLocalX,
		float startLocalZ,
		float endLocalX,
		float endLocalZ,
		float deltaTime,
		bool invert,
		float localToWorldScaleX,
		float localToWorldScaleY,
		float localToWorldScaleZ)
	{
		// BeginEditorStroke で設定値は検証済み。ドラッグ中に毎フレーム全設定を Sanitize すると、
		// 広い Terrain ではデータサイズ確認や補助状態の更新がブラシ処理と重なって入力が引っ掛かる。
		// 壊れたデータを検出した場合だけ完全な検証と再確保を行う。
		if (!HasExpectedDataSize())
		{
			SanitizeSettings();
			EnsureDataSize(true);
		}
		const BrushStroke stroke = MakeBrushStroke(
			startLocalX, startLocalZ, endLocalX, endLocalZ, deltaTime, invert,
			localToWorldScaleX, localToWorldScaleY, localToWorldScaleZ);
		return brushTool == BrushTool::PaintTexture ? PaintTextureStroke(stroke) : SculptHeightStroke(stroke);
	}

	bool cmp_TerrainRenderer::BlendCellWeights(std::array<std::uint8_t, kTextureLayerCount>& bytes, int layer, float alpha)
	{
		std::array<float, kTextureLayerCount> current{};
		for (int i = 0; i < kTextureLayerCount; ++i)
			current[static_cast<size_t>(i)] = static_cast<float>(bytes[static_cast<size_t>(i)]) / 255.0f;

		// 選んだレイヤーを alpha だけ 1 へ近づけ、他のレイヤーは比率を保ったまま残りを分け合う。
		const float oldSelected = current[static_cast<size_t>(layer)];
		const float newSelected = oldSelected + (1.0f - oldSelected) * alpha;
		const float oldOtherTotal = std::max(1.0f - oldSelected, 0.0f);
		const float newOtherTotal = std::max(1.0f - newSelected, 0.0f);
		const float otherScale = oldOtherTotal > 1.0e-6f ? newOtherTotal / oldOtherTotal : 0.0f;
		for (int i = 0; i < kTextureLayerCount; ++i)
		{
			if (i == layer) current[static_cast<size_t>(i)] = newSelected;
			else current[static_cast<size_t>(i)] *= otherScale;
		}

		// 8bit へ量子化し、丸め誤差は一番大きいレイヤーへ寄せて合計を 255 に保つ。
		std::array<std::uint8_t, kTextureLayerCount> quantized{};
		int sum = 0;
		int largest = layer;
		int largestValue = -1;
		for (int i = 0; i < kTextureLayerCount; ++i)
		{
			const int q = std::clamp(static_cast<int>(std::lround(current[static_cast<size_t>(i)] * 255.0f)), 0, 255);
			quantized[static_cast<size_t>(i)] = static_cast<std::uint8_t>(q);
			sum += q;
			if (q > largestValue) { largestValue = q; largest = i; }
		}
		quantized[static_cast<size_t>(largest)] = static_cast<std::uint8_t>(std::clamp(
			static_cast<int>(quantized[static_cast<size_t>(largest)]) + (255 - sum), 0, 255));

		if (quantized == bytes) return false;
		bytes = quantized;
		return true;
	}

	bool cmp_TerrainRenderer::PaintTextureStroke(const BrushStroke& stroke)
	{
		const int cellsX = resolutionX - 1;
		const int cellsZ = resolutionZ - 1;
		const float stepX = sizeX / static_cast<float>(cellsX);
		const float stepZ = sizeZ / static_cast<float>(cellsZ);
		const float halfX = sizeX * 0.5f;
		const float halfZ = sizeZ * 0.5f;
		// Shift (invert) で塗ると Layer 0 へ戻す。
		const int layer = stroke.invert ? 0 : std::clamp(paintLayer, 0, kTextureLayerCount - 1);
		// セルの中心がストロークに入るセルだけを対象にする。
		const int minX = std::clamp(static_cast<int>(std::floor((stroke.boundsMinX + halfX) / stepX - 0.5f)), 0, cellsX - 1);
		const int maxX = std::clamp(static_cast<int>(std::ceil((stroke.boundsMaxX + halfX) / stepX - 0.5f)), 0, cellsX - 1);
		const int minZ = std::clamp(static_cast<int>(std::floor((stroke.boundsMinZ + halfZ) / stepZ - 0.5f)), 0, cellsZ - 1);
		const int maxZ = std::clamp(static_cast<int>(std::ceil((stroke.boundsMaxZ + halfZ) / stepZ - 0.5f)), 0, cellsZ - 1);

		ChangedRegion changed{};
		for (int z = minZ; z <= maxZ; ++z)
		{
			const float pz = (static_cast<float>(z) + 0.5f) * stepZ - halfZ;
			for (int x = minX; x <= maxX; ++x)
			{
				const float px = (static_cast<float>(x) + 0.5f) * stepX - halfX;
				const float distanceSquared = stroke.DistanceSquaredTo(px, pz);
				if (distanceSquared >= stroke.radiusSquared) continue;
				const float weight = BrushWeight(std::sqrt(distanceSquared));
				if (weight <= 0.0f) continue;

				const size_t cellIndex = static_cast<size_t>(CellIndex(x, z));
				const float alpha = std::clamp(1.0f - std::exp(-paintStrength * stroke.deltaTime * weight), 0.0f, 1.0f);
				if (BlendCellWeights(cellLayerWeights[cellIndex], layer, alpha))
				{
					SyncDominantLayer(cellIndex);
					changed.Add(x, z);
				}
			}
		}
		if (!changed.Any()) return false;
		MarkSurfaceDirtyCells(changed.minX, changed.minZ, changed.maxX, changed.maxZ);
		return true;
	}

	float cmp_TerrainRenderer::ApplySculptTool(float height, float weight, const BrushStroke& stroke, float smoothAverage) const
	{
		switch (brushTool)
		{
		case BrushTool::Raise:
		case BrushTool::Lower:
		{
			float sign = (brushTool == BrushTool::Raise) ? 1.0f : -1.0f;
			if (stroke.invert) sign = -sign;
			const float strength = (sign >= 0.0f) ? raiseStrength : lowerStrength;
			// 縦に拡縮された Transform でも、ワールドでの上げ下げ速度が変わらないようにする。
			return height + sign * strength * stroke.deltaTime * weight / stroke.scaleY;
		}
		case BrushTool::Flatten:
		{
			const float alpha = std::clamp(brushStrength * stroke.deltaTime * 0.15f * weight, 0.0f, 1.0f);
			return height + (flattenHeight - height) * alpha;
		}
		case BrushTool::Smooth:
		{
			const float alpha = std::clamp(brushStrength * stroke.deltaTime * 0.25f * weight, 0.0f, 1.0f);
			return height + (smoothAverage - height) * alpha;
		}
		default:
			return height;
		}
	}

	bool cmp_TerrainRenderer::SculptHeightStroke(const BrushStroke& stroke)
	{
		const float stepX = sizeX / static_cast<float>(resolutionX - 1);
		const float stepZ = sizeZ / static_cast<float>(resolutionZ - 1);
		const float halfX = sizeX * 0.5f;
		const float halfZ = sizeZ * 0.5f;
		const int minX = std::clamp(static_cast<int>(std::floor((stroke.boundsMinX + halfX) / stepX)), 0, resolutionX - 1);
		const int maxX = std::clamp(static_cast<int>(std::ceil((stroke.boundsMaxX + halfX) / stepX)), 0, resolutionX - 1);
		const int minZ = std::clamp(static_cast<int>(std::floor((stroke.boundsMinZ + halfZ) / stepZ)), 0, resolutionZ - 1);
		const int maxZ = std::clamp(static_cast<int>(std::ceil((stroke.boundsMaxZ + halfZ) / stepZ)), 0, resolutionZ - 1);

		// Smooth は編集前の高さの平均を使う。書き換えた値を平均へ混ぜないよう、範囲+1 周を先に写しておく。
		const bool smoothing = brushTool == BrushTool::Smooth;
		HeightWindow source{};
		if (smoothing)
			source = CaptureHeightWindow(std::max(0, minX - 1), std::max(0, minZ - 1),
				std::min(resolutionX - 1, maxX + 1), std::min(resolutionZ - 1, maxZ + 1));

		ChangedRegion changed{};
		for (int z = minZ; z <= maxZ; ++z)
		{
			const float pz = static_cast<float>(z) * stepZ - halfZ;
			for (int x = minX; x <= maxX; ++x)
			{
				const float px = static_cast<float>(x) * stepX - halfX;
				const float distanceSquared = stroke.DistanceSquaredTo(px, pz);
				if (distanceSquared >= stroke.radiusSquared) continue;
				const float weight = BrushWeight(std::sqrt(distanceSquared));
				if (weight <= 0.0f) continue;

				float& h = heights[HeightIndex(x, z)];
				const float old = h;
				const float smoothAverage = smoothing ? AverageAround(source, x, z) : h;
				h = std::clamp(ApplySculptTool(h, weight, stroke, smoothAverage), minHeight, maxHeight);
				if (std::fabs(h - old) > 1.0e-7f)
					changed.Add(x, z);
			}
		}

		if (!changed.Any()) return false;
		MarkGeometryDirtyRegion(changed.minX - 1, changed.minZ - 1, changed.maxX + 1, changed.maxZ + 1);
		NotifyColliderGeometryChanged();
		return true;
	}

	cmp_TerrainRenderer::HeightWindow cmp_TerrainRenderer::CaptureHeightWindow(int minX, int minZ, int maxX, int maxZ)
	{
		HeightWindow window{};
		window.minX = minX;
		window.minZ = minZ;
		window.maxX = maxX;
		window.maxZ = maxZ;
		window.width = maxX - minX + 1;
		// ドラッグ中の vector 確保をなくすため、Smooth 用の一時領域を使い回す。
		auto& source = runtimeSmoothScratch;
		source.resize(static_cast<size_t>(window.width) * static_cast<size_t>(maxZ - minZ + 1));
		for (int z = minZ; z <= maxZ; ++z)
		{
			std::copy_n(
				heights.begin() + static_cast<std::ptrdiff_t>(HeightIndex(minX, z)),
				window.width,
				source.begin() + static_cast<std::ptrdiff_t>(static_cast<size_t>(z - minZ) * static_cast<size_t>(window.width)));
		}
		window.values = source.data();
		return window;
	}

	float cmp_TerrainRenderer::AverageAround(const HeightWindow& window, int x, int z) const
	{
		// 3x3 の平均。地形の端では端の値を繰り返す。
		float sum = 0.0f;
		for (int oz = -1; oz <= 1; ++oz)
		{
			for (int ox = -1; ox <= 1; ++ox)
			{
				const int sx = std::clamp(std::clamp(x + ox, 0, resolutionX - 1), window.minX, window.maxX);
				const int sz = std::clamp(std::clamp(z + oz, 0, resolutionZ - 1), window.minZ, window.maxZ);
				sum += window.values[static_cast<size_t>(sz - window.minZ) * static_cast<size_t>(window.width) + static_cast<size_t>(sx - window.minX)];
			}
		}
		return sum / 9.0f;
	}

	float cmp_TerrainRenderer::SampleHeight(float localX, float localZ) const
	{
		if (heights.size() != static_cast<size_t>(resolutionX) * static_cast<size_t>(resolutionZ)) return 0.0f;
		const float fx = std::clamp((localX / sizeX + 0.5f) * static_cast<float>(resolutionX - 1), 0.0f, static_cast<float>(resolutionX - 1));
		const float fz = std::clamp((localZ / sizeZ + 0.5f) * static_cast<float>(resolutionZ - 1), 0.0f, static_cast<float>(resolutionZ - 1));
		const int x0 = static_cast<int>(std::floor(fx));
		const int z0 = static_cast<int>(std::floor(fz));
		const int x1 = std::min(x0 + 1, resolutionX - 1);
		const int z1 = std::min(z0 + 1, resolutionZ - 1);
		const float tx = fx - static_cast<float>(x0);
		const float tz = fz - static_cast<float>(z0);
		const float a = heights[HeightIndex(x0, z0)] * (1.0f - tx) + heights[HeightIndex(x1, z0)] * tx;
		const float b = heights[HeightIndex(x0, z1)] * (1.0f - tx) + heights[HeightIndex(x1, z1)] * tx;
		return a * (1.0f - tz) + b * tz;
	}

	DirectX::XMFLOAT3 cmp_TerrainRenderer::SampleNormal(float localX, float localZ) const
	{
		const float fx = std::clamp((localX / sizeX + 0.5f) * static_cast<float>(resolutionX - 1), 0.0f, static_cast<float>(resolutionX - 1));
		const float fz = std::clamp((localZ / sizeZ + 0.5f) * static_cast<float>(resolutionZ - 1), 0.0f, static_cast<float>(resolutionZ - 1));
		return ComputeGridNormal(static_cast<int>(std::round(fx)), static_cast<int>(std::round(fz)));
	}







	void cmp_TerrainRenderer::SaveData(Json& json) const
	{
		TerrainSerializer::Save(*this, json);
	}

	void cmp_TerrainRenderer::LoadData(const Json& json)
	{
		TerrainSerializer::Load(*this, json);
	}

	void cmp_TerrainRenderer::ExposeToEditor()
	{
		TerrainInspector::Draw(*this);
	}

	void cmp_TerrainRenderer::ConvertTransformScaleToTerrainSize(TransformComponent& transform)
	{
		const Math::Vector3 localScale = transform.transform.scale;
		const float scaleX = SafeAbsScale(localScale.x);
		const float scaleY = SafeAbsScale(localScale.y);
		const float scaleZ = SafeAbsScale(localScale.z);

		// 縦の拡縮は、高さの値と高さに比例するブラシ設定へ焼き込む。
		if (std::fabs(scaleY - 1.0f) > 1.0e-5f)
		{
			minHeight *= scaleY;
			maxHeight *= scaleY;
			if (minHeight > maxHeight) std::swap(minHeight, maxHeight);
			for (float& height : heights)
				height *= scaleY;
			flattenHeight *= scaleY;
			inspectorSetHeight *= scaleY;
			inspectorHeightStep *= scaleY;
			raiseStrength *= scaleY;
			lowerStrength *= scaleY;
			editorMinHeight = minHeight;
			editorMaxHeight = maxHeight;
			editorHeightRangeInitialized = true;
			MarkGeometryDirty();
			NotifyColliderGeometryChanged();
		}

		// 横の拡縮は、今の高さ・ペイントを新しい広さへ引き延ばして見た目を保つ。
		const AreaResizeMode previousResizeMode = areaResizeMode;
		areaResizeMode = AreaResizeMode::StretchExistingContent;
		SetTerrainAreaSize(sizeX * scaleX, sizeZ * scaleZ);
		areaResizeMode = previousResizeMode;

		transform.transform.scale = Math::Vector3::One;
		transform.transform.matrixMode = false;
		transform.transform.MarkDirty();
		transform.dirty = true;
		transform.hasPrevWorld = false;
		runtimeStatus =
			"Transform Scale was converted into Terrain Width / Depth. "
			"Brush Radius now stays in world units.";
	}

	cmp_Collider* cmp_TerrainRenderer::ConfigureExactTerrainCollider(World& world, Entity entity)
	{
		if (!entity.IsValid() || !world.IsAlive(entity))
			return nullptr;

		auto* collider = world.Get<cmp_Collider>(entity);
		if (!collider)
			collider = world.Emplace<cmp_Collider>(entity);
		if (!collider) return nullptr;

		// 形状は空の TriMesh にしておき、実際の三角形は編集中の高さ格子から生成する。
		Physics::ShapeDesc terrainShape{};
		terrainShape.type = Physics::ShapeType::TriMesh;
		terrainShape.mesh.positions = nullptr;
		terrainShape.mesh.positionCount = 0;
		terrainShape.mesh.indices = nullptr;
		terrainShape.mesh.indexCount = 0;
		terrainShape.mesh.useGImpact = false;

		collider->enabled = true;
		collider->bodyMode = ColliderBodyMode::Static;
		collider->isTrigger = false;
		collider->group = Physics::CollisionGroup::Static;
		collider->mask = Physics::CollisionGroup::All;
		collider->typeMask =
			static_cast<std::uint32_t>(Physics::CollisionType::Ground) |
			static_cast<std::uint32_t>(Physics::CollisionType::Bump) |
			static_cast<std::uint32_t>(Physics::CollisionType::Sight);
		collider->shape = terrainShape;
		collider->uiShapeDraft = terrainShape;
		collider->uiShapeDraftValid = true;
		collider->allowDynamicMeshCollider = false;
		collider->createContactSensor = false;
		collider->friction = 0.9f;
		collider->restitution = 0.0f;
		++collider->version;
		if (collider->version == 0) collider->version = 1;

		// Exact: 編集できる高さの頂点をすべて Collider に使う。
		colliderSampleLimit = std::clamp(std::max(resolutionX, resolutionZ), kMinResolution, kMaxResolution);
		NotifyColliderGeometryChanged();
		runtimeStatus = "Exact Terrain Collider configured from the current editable height grid.";
		return collider;
	}
}

namespace HRGen_cmp_TerrainRenderer
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_TerrainRenderer);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 314;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Render;

	static bool Has(ECS::World& w, ECS::Entity e) { return w.Has<ECS::cmp_TerrainRenderer>(e); }
	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e)) w.Emplace<ECS::TransformComponent>(e);
		if (!w.Has<ECS::cmp_TerrainRenderer>(e)) w.Emplace<ECS::cmp_TerrainRenderer>(e);
	}
	static void Remove(ECS::World& w, ECS::Entity e) { w.Remove<ECS::cmp_TerrainRenderer>(e); }
	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_TerrainRenderer>(e))
		{
			c->m_editorWorld = &w;
			c->m_editorEntity = e;
			c->ExposeToEditor();
			c->m_editorWorld = nullptr;
			c->m_editorEntity = {};
		}
	}
	static bool Save(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_TerrainRenderer>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}
	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_TerrainRenderer>(e);
		if (!c) c = w.Emplace<ECS::cmp_TerrainRenderer>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_TerrainRenderer(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_TerrainRenderer,
		HRGen_cmp_TerrainRenderer::kCategory,
		HRGen_cmp_TerrainRenderer::kOrder,
		&HRGen_cmp_TerrainRenderer::Has,
		&HRGen_cmp_TerrainRenderer::Add,
		&HRGen_cmp_TerrainRenderer::Remove,
		&HRGen_cmp_TerrainRenderer::Draw);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_TerrainRenderer::kTypeKey,
		HRGen_cmp_TerrainRenderer::kOrder,
		ownerId,
		&HRGen_cmp_TerrainRenderer::Has,
		&HRGen_cmp_TerrainRenderer::Add,
		&HRGen_cmp_TerrainRenderer::Save,
		&HRGen_cmp_TerrainRenderer::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_TerrainRenderer::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_TerrainRenderer::kTypeKey);
		host.Log(message.c_str());
	}
	(void)scene;
}
