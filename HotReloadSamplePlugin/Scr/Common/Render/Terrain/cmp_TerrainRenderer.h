#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <DirectXMath.h>
#include <imgui.h>
#include <imgui_stdlib.h>

#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Render/Terrain/TerrainCommon.h"
#include "Scr/Common/Render/Terrain/TerrainSurface.h"

namespace ECS
{
	struct cmp_Collider;
	struct TransformComponent;

	// Unity Terrain に近いハイトフィールド地形。
	// 規則格子の高さを編集し、セル単位で地面テクスチャを塗り分ける。
	struct cmp_TerrainRenderer final : public cmp_ModelRenderer
	{
		static constexpr int kTextureLayerCount = TerrainCommon::kTextureLayerCount;

		enum class BrushTool : int
		{
			Raise = 0,
			Lower,
			Smooth,
			Flatten,
			PaintTexture,
		};

		// 地形の広さを変更するとき、既存の高さ・ペイントをどう扱うか。
		enum class AreaResizeMode : int
		{
			StretchExistingContent = 0,
			PreserveWorldLayout,
		};

		struct TextureLayer
		{
			std::string name;
			std::string baseTexturePath;
			std::string normalTexturePath;
			std::string heightTexturePath;
			DirectX::XMFLOAT4 tint{ 1.0f, 1.0f, 1.0f, 1.0f };
			// 画像を何ワールド単位ごとに1回繰り返すか。
			float tileWorldSize = 8.0f;
		};

		float sizeX = 128.0f;
		float sizeZ = 128.0f;
		int resolutionX = 65;
		int resolutionZ = 65;
		float minHeight = -50.0f;
		float maxHeight = 100.0f;

		// 0番は画像なしの白い地面が既定。
		std::array<TextureLayer, kTextureLayerCount> textureLayers{};

		bool editEnabled = true;
		BrushTool brushTool = BrushTool::Raise;
		float brushRadius = 8.0f;
		float raiseStrength = 8.0f;
		float lowerStrength = 8.0f;
		float brushStrength = 8.0f; // Smooth / Flatten用
		float brushFalloff = 1.5f;
		float flattenHeight = 0.0f;
		int paintLayer = 0;

		// Texture painting. Weights are blended instead of replacing whole cells,
		// so roads can fade naturally into the surrounding ground.
		float paintStrength = 6.0f;
		float textureBlendSoftness = 1.35f;
		// 128ワールド単位の地形に対する基準解像度。
		// 地形サイズ変更時は実際の合成TextureをX/Z別に自動拡縮し、
		// 1ワールド単位あたりの画素密度を維持する。
		int blendedTextureResolution = 256;
		bool preserveBlendTexelDensity = true;
		// 画素密度を保つと、合成Textureの面積が地形の面積にそのまま比例する。
		// 128x128で256x256だったものが1024x1024地形では2048x2048=約419万画素になり、
		// CPU合成時間もCPU/GPUメモリも約64倍になる。
		// 総画素数がこの上限を超えたらX/Z比を保ったまま縮小し、広い地形でも負荷を頭打ちにする。
		// 既定の1024x1024相当なら、512x512ワールド単位までの地形は従来と同じ解像度を維持する。
		int blendedTexturePixelBudget = 1024 * 1024;

		// Base/Normalを地形全体の1枚へ焼き込まず、元画像をGPU側で直接タイル表示する。
		// ペイント結果は小さな2枚のWeight Mapだけへ保持するため、広い地形でも元Textureの解像感を維持する。
		bool useDirectTiledLayers = false;
		// 1レイヤー地形は1x1、複数レイヤー地形は4x2 Atlasで使う1レイヤー当たりの解像度。
		// 複数レイヤーは負荷防止のため実効512まで、単一レイヤーだけ1024を使用できる。
		int directTileAtlasResolution = 512;
		// Direct Tile時のNormal強度。細かな凹凸が遠距離で塊に見えないよう独立調整する。
		float directTileNormalStrength = 0.65f;
		// 旧仕様の「地形左下をUV原点」に相当する永続オフセット。
		// サイズ変更時に値を変えないことで、既存位置の模様がずれない。
		float textureTilingOffsetX = 64.0f;
		float textureTilingOffsetZ = 64.0f;
		// 編集中の高コストなGPU更新をまとめる。0.05秒なら最大20回/秒。
		float texturePreviewInterval = 1.0f / 60.0f;
		float geometryPreviewInterval = 1.0f / 60.0f;

		// 広い地形の編集中は、1フレームで更新するChunk数とCPU時間を制限する。
		// CPU上の高さは毎フレーム更新し、描画Meshだけを予算内で更新する。
		// RealtimeがONなら、総頂点数を理由に15fpsへ落とさず、変更Chunkだけを60fpsで反映する。
		bool realtimeGeometryPreview = true;
		float editorGeometryTimeBudgetMs = 0.65f;
		int editorGeometryMaxChunksPerFrame = 1;
		// マウスを離した直後にBullet TriMeshを同期再構築せず、操作が止まってから反映する。
		float colliderRebuildIdleDelay = 0.45f;
		// レイが山の手前/奥へ飛んだフレームで、地形全体を長い線として編集しない。
		float strokeDiscontinuityDistanceMultiplier = 6.0f;

		// 地形専用POM。各テクスチャレイヤーのHeight画像を同じ重みで合成し、
		// Base画像と完全に一致するUVでStandardShaderへ渡す。
		bool enablePOM = false;
		float pomHeightScale = 0.015f;
		float pomMinLayers = 8.0f;
		float pomMaxLayers = 24.0f;
		float pomMaxTexCoordOffset = 0.01f;

		// 地形プリセットJSONは既存の設定データ領域 Data/Render に保存する。
		// 画像アセットだけは Asset/Terrain に置き、明示的なExport時のみ生成する。
		std::string terrainPresetPath = "Data/Render/terrain_preset.json";
		std::string heightPngPath = "Asset/Terrain/height.png";
		std::string layerPngPath = "Asset/Terrain/layers.png";

		// 詳細ImGuiから地形全体の高さを直接変更する量。
		float inspectorHeightStep = 1.0f;
		float inspectorSetHeight = 0.0f;

		// Transform Scaleとは分離した地形専用の広さ編集値。
		// Applyを押すまでGPUメッシュを再構築しないため、ドラッグ中も重くならない。
		float editorAreaWidth = 128.0f;
		float editorAreaDepth = 128.0f;
		bool editorAreaInitialized = false;
		bool editorLockAspectRatio = false;

		// Stretch: 現在の高さ・ペイントを新しい全面へ引き延ばす。
		// Preserve: ワールド座標を維持し、増えた外側だけ既定値で追加する。
		AreaResizeMode areaResizeMode = AreaResizeMode::PreserveWorldLayout;
		bool areaResizePreserveMeshDensity = true;
		float areaResizeNewAreaHeight = 0.0f;
		int areaResizeNewAreaLayer = 0;

		// 解像度と高さ範囲は、ImGuiのドラッグ中には実データへ反映しない。
		// Apply時だけ再サンプリングすることで、連続したGPU/Collider再生成によるフリーズを防ぐ。
		int editorResolutionX = 65;
		int editorResolutionZ = 65;
		bool editorResolutionInitialized = false;
		bool editorLockResolutionRatio = true;
		float editorMinHeight = -50.0f;
		float editorMaxHeight = 100.0f;
		bool editorHeightRangeInitialized = false;

		// 1フレームで合成する地表テクスチャの最大画素数。
		// 大きい地形/POMでも、数フレームへ分割してUI停止を避ける。
		int surfaceBuildPixelBudget = 32768;

		// 描画メッシュを小さなChunkへ分割し、画面外Chunkを既存のMeshPartカリングで除外する。
		// 地形全体を1Meshで毎Pass描画しないため、広い地形ほど効果が大きい。
		bool enableChunkCulling = true;
		// 1Chunkに含めるセル数。32なら257x257地形を最大8x8=64Chunkへ分割する。
		// 小さすぎるとDraw Callが増えるため、16～64を推奨する。
		int renderChunkCellSize = 32;

		// 1フレームのCPU地表合成に使う最大時間。Pixel数上限と両方を満たした時点で中断し、
		// 大きなBase/Normal/Height合成がフレーム時間を占有し続けないようにする。
		float surfaceBuildTimeBudgetMs = 1.5f;

		// 描画メッシュとは別に、Terrain Colliderだけを最大このサンプル数へ抑える。
		// 257x257描画でもColliderを65x65程度へ簡略化し、Bullet BVH再生成の停止を防ぐ。
		int colliderSampleLimit = 65;

		// 高さは実寸値。cellLayers は互換用の代表レイヤー番号。
		// 実際の描画は 8 レイヤーの重みをセルごとに保持して滑らかに合成する。
		std::vector<float> heights;
		std::vector<std::uint8_t> cellLayers;
		std::vector<std::array<std::uint8_t, kTextureLayerCount>> cellLayerWeights;

		float runtimeGeometryFlushCountdown = 0.0f;
		float runtimeColliderIdleCountdown = 0.0f;
		float runtimeSurfaceResumeCountdown = 0.0f;
		bool runtimeEditorStrokeActive = false;
		// PostUpdateとEditorPreviewが同じ描画フレームで呼ばれても、重い更新は1回だけ行う。
		std::uint64_t runtimeLastDeferredUpdateFrame = (std::numeric_limits<std::uint64_t>::max)();
		std::vector<int> runtimePartLayers;
		std::vector<size_t> runtimeAllocatedVertexCounts;
		std::vector<size_t> runtimeAllocatedIndexCounts;
		bool runtimeMeshDirty = true;

		// CPU/GPU更新のランタイムキャッシュ。
		// TerrainをMeshPart単位へ分割し、StandardShader既存のPart Frustum Cullingを利用する。
		struct RuntimeChunkCache
		{
			int startCellX = 0;
			int startCellZ = 0;
			int cellCountX = 0;
			int cellCountZ = 0;
			// 複数フレーム分のブラシ編集をChunk単位で保持する。
			// 地形全体の1個の矩形へまとめず、通過したChunkだけをGPU更新する。
			int dirtyVertexMinX = std::numeric_limits<int>::max();
			int dirtyVertexMinZ = std::numeric_limits<int>::max();
			int dirtyVertexMaxX = -1;
			int dirtyVertexMaxZ = -1;
			std::vector<SimpleVertex> vertices;
			std::vector<std::uint32_t> indices;

			bool HasDirtyVertices() const { return dirtyVertexMaxX >= dirtyVertexMinX && dirtyVertexMaxZ >= dirtyVertexMinZ; }
			void ClearDirtyVertices()
			{
				dirtyVertexMinX = std::numeric_limits<int>::max();
				dirtyVertexMinZ = std::numeric_limits<int>::max();
				dirtyVertexMaxX = -1;
				dirtyVertexMaxZ = -1;
			}
			// 担当セル範囲を設定し、前回から変わったら true を返す (インデックスの作り直しが必要)。
			bool AssignCells(int startX, int startZ, int countX, int countZ)
			{
				const bool changed = startCellX != startX || startCellZ != startZ || cellCountX != countX || cellCountZ != countZ;
				startCellX = startX;
				startCellZ = startZ;
				cellCountX = countX;
				cellCountZ = countZ;
				return changed;
			}
		};
		std::vector<RuntimeChunkCache> runtimeChunks;
		// Smoothブラシ用の一時領域を再利用し、ドラッグ中のvector確保をなくす。
		std::vector<float> runtimeSmoothScratch;

		// 旧版とのランタイム互換用。Chunk化後は保持しない。
		std::vector<SimpleVertex> runtimeMeshVertices;
		std::vector<std::uint32_t> runtimeMeshIndices;
		int runtimeBuiltResolutionX = 0;
		int runtimeBuiltResolutionZ = 0;
		int runtimeBuiltChunkCellSize = 0;
		int runtimeBuiltChunkCountX = 0;
		int runtimeBuiltChunkCountZ = 0;
		// ブラシ編集では変更された行だけをGPUへ送る。
		// Area/Resolution変更など全頂点が変わる操作だけfull dirtyにする。
		bool runtimeGeometryFullDirty = true;
		int runtimeDirtyVertexMinX = std::numeric_limits<int>::max();
		int runtimeDirtyVertexMinZ = std::numeric_limits<int>::max();
		int runtimeDirtyVertexMaxX = -1;
		int runtimeDirtyVertexMaxZ = -1;

		// Colliderはメッシュ更新完了後に1回だけ再生成する。
		bool runtimeColliderRebuildRequested = false;
		bool runtimeColliderRebuildReady = false;
		int runtimePendingBorderSmoothIterations = 0;

		// 地表テクスチャ (レイヤー画像とペイント重みから描画用テクスチャを作る) の生成物と生成途中の状態。
		TerrainSurface surface;

		std::uint64_t geometryRevision = 1;
		std::uint64_t surfaceRevision = 1;
		std::string runtimeStatus = "Terrain mesh is not built.";

		// Undo/Delete用Snapshotは同じ内容を何度もBase64化しない。
		// ブラシ終了時に作られたafter snapshotを、削除時にも再利用できる。
		mutable std::uint64_t runtimeSerializedGeometryRevision = 0;
		mutable std::uint64_t runtimeSerializedSurfaceRevision = 0;
		mutable size_t runtimeSerializedHeightCount = 0;
		mutable size_t runtimeSerializedWeightCount = 0;
		mutable std::string runtimeHeightDataBase64Cache;
		mutable std::string runtimeWeightDataBase64Cache;

		// Viewportブラシ専用Undoの軽量基準。クリック時にEntity全体をJSON化せず、
		// 既存Base64キャッシュまたは生データのコピーだけを保持する。
		bool runtimeStrokeUndoBaselineValid = false;
		size_t runtimeStrokeUndoHeightCount = 0;
		size_t runtimeStrokeUndoWeightCount = 0;
		std::string runtimeStrokeUndoHeightBase64;
		std::string runtimeStrokeUndoWeightBase64;
		std::vector<float> runtimeStrokeUndoHeights;
		std::vector<std::array<std::uint8_t, kTextureLayerCount>> runtimeStrokeUndoWeights;

		cmp_TerrainRenderer();
		void OnBeforeDestroy(World& world, Entity entity) override;

		bool EnsureTerrainBuilt();
		// forceComplete=falseでは、編集中の変更Chunkを時間/個数予算内だけ更新する。
		bool RebuildTerrainMesh(bool forceComplete = true);
		bool TickDeferredUpdates(float deltaTime, bool force = false);
		void BeginEditorStroke();
		void EndEditorStroke();
		// After snapshotを複製し、Terrainデータだけストローク開始前へ差し替える。
		// これによりブラシ開始時の重いEntity全体Snapshotを不要にする。
		bool BuildEditorStrokeUndoSnapshot(const Json& afterSnapshot, Json& outBeforeSnapshot);
		void CancelEditorStrokeUndoBaseline();
		bool IsEditorStrokeActive() const { return runtimeEditorStrokeActive; }
		bool ApplyBrush(
			float localX,
			float localZ,
			float deltaTime,
			bool invert = false,
			float localToWorldScaleX = 1.0f,
			float localToWorldScaleY = 1.0f,
			float localToWorldScaleZ = 1.0f);
		// 前回位置から現在位置までを1本の連続ブラシとして一度だけ処理する。
		// 高速ドラッグ時も多数の円スタンプへ分解しないため、広い地形でCPU負荷が増えにくい。
		bool ApplyBrushSegment(
			float startLocalX,
			float startLocalZ,
			float endLocalX,
			float endLocalZ,
			float deltaTime,
			bool invert = false,
			float localToWorldScaleX = 1.0f,
			float localToWorldScaleY = 1.0f,
			float localToWorldScaleZ = 1.0f);
		bool SetTerrainAreaSize(float width, float depth);
		// SetTerrainAreaSize (ワールド座標維持モード) の再サンプリング。
		bool ResizeAreaKeepingWorldLayout(float width, float depth);
		bool SetTerrainResolution(int newResolutionX, int newResolutionZ);
		bool SetTerrainHeightRange(float newMinHeight, float newMaxHeight);
		bool ConsumeColliderRebuildRequest();
		float SampleHeight(float localX, float localZ) const;
		DirectX::XMFLOAT3 SampleNormal(float localX, float localZ) const;
		std::uint64_t GetGeometryRevision() const { return geometryRevision; }

		void ResetFlat(float height = 0.0f);
		void FillLayer(int layer);
		void SmoothTextureBorders(int iterations = 1);
		void OffsetAllHeights(float amount);
		void SetAllHeights(float height);

		void SaveData(Json& json) const override;
		void LoadData(const Json& json) override;
		void ExposeToEditor() override;

		// Transform の拡縮を地形の広さ/高さへ焼き込み、Transform の拡縮を 1 に戻す。
		// Transform で拡大するとブラシの大きさや物理まで一緒に拡大されるため、地形自身の広さへ移す。
		void ConvertTransformScaleToTerrainSize(TransformComponent& transform);
		// 編集中の高さ格子をそのまま使う Static TriMesh Collider を付ける (既にあれば設定し直す)。
		cmp_Collider* ConfigureExactTerrainCollider(World& world, Entity entity);

	private:
		// 編集画面は設定値と内部状態を直接読み書きする。
		friend class TerrainInspector;
		// 保存形式 (JSON / PNG / プリセット) の読み書きは内部データを直接扱う。
		friend class TerrainSerializer;
		// 地表テクスチャの生成は、高さ・ペイント値と設定を直接読む。
		friend class TerrainSurface;

		int HeightIndex(int x, int z) const { return z * resolutionX + x; }
		int CellIndex(int x, int z) const { return z * (resolutionX - 1) + x; }
		bool HasExpectedDataSize() const
		{
			const size_t heightCount = static_cast<size_t>(resolutionX) * static_cast<size_t>(resolutionZ);
			const size_t cellCount = static_cast<size_t>(resolutionX - 1) * static_cast<size_t>(resolutionZ - 1);
			return heights.size() == heightCount && cellLayers.size() == cellCount &&
				cellLayerWeights.size() == cellCount;
		}
		void InitializeDefaultLayers();
		void SanitizeSettings();
		void EnsureDataSize(bool preserve);
		DirectX::XMFLOAT3 ComputeGridNormal(int x, int z) const;
		float BrushWeight(float distance) const;
		void MarkGeometryDirty();
		void MarkGeometryDirtyRegion(int minX, int minZ, int maxX, int maxZ);
		void ResetGeometryDirtyBounds();

		// ---- ブラシ編集 ----
		// 1回分のブラシ操作 (前回位置から今回位置までの線分)。位置は地形ローカル座標。
		struct BrushStroke
		{
			float startLocalX = 0.0f;
			float startLocalZ = 0.0f;
			float deltaTime = 0.0f;
			bool invert = false;
			// ローカル→ワールドの拡縮。ブラシ半径と強さはワールド単位で扱う。
			float scaleX = 1.0f;
			float scaleY = 1.0f;
			float scaleZ = 1.0f;
			// 影響を受ける範囲 (ローカル座標)。
			float boundsMinX = 0.0f;
			float boundsMaxX = 0.0f;
			float boundsMinZ = 0.0f;
			float boundsMaxZ = 0.0f;
			float segmentWorldX = 0.0f;
			float segmentWorldZ = 0.0f;
			float segmentLengthSquared = 0.0f;
			float radiusSquared = 0.0f;
			float DistanceSquaredTo(float pointLocalX, float pointLocalZ) const;
		};
		// 変更があった格子の範囲。
		struct ChangedRegion
		{
			int minX = std::numeric_limits<int>::max();
			int minZ = std::numeric_limits<int>::max();
			int maxX = -1;
			int maxZ = -1;
			bool Any() const { return maxX >= 0; }
			void Add(int x, int z)
			{
				minX = std::min(minX, x);
				minZ = std::min(minZ, z);
				maxX = std::max(maxX, x);
				maxZ = std::max(maxZ, z);
			}
		};
		// 高さ格子の一部を写した窓 (Smooth が編集前の値を読むため)。
		struct HeightWindow
		{
			int minX = 0;
			int minZ = 0;
			int maxX = -1;
			int maxZ = -1;
			int width = 0;
			const float* values = nullptr;
		};
		BrushStroke MakeBrushStroke(float startLocalX, float startLocalZ, float endLocalX, float endLocalZ, float deltaTime, bool invert,
			float localToWorldScaleX, float localToWorldScaleY, float localToWorldScaleZ) const;
		bool PaintTextureStroke(const BrushStroke& stroke);
		bool SculptHeightStroke(const BrushStroke& stroke);
		// セルのレイヤー重みを layer へ alpha だけ寄せる。8bit 量子化後に値が変わったら true。
		static bool BlendCellWeights(std::array<std::uint8_t, kTextureLayerCount>& bytes, int layer, float alpha);
		float ApplySculptTool(float height, float weight, const BrushStroke& stroke, float smoothAverage) const;
		HeightWindow CaptureHeightWindow(int minX, int minZ, int maxX, int maxZ);
		float AverageAround(const HeightWindow& window, int x, int z) const;

		// ---- 描画メッシュの Chunk 構築 ----
		// 地形のセルを chunkCells 四方の Chunk に分けた配置。
		struct ChunkLayout
		{
			int cellsX = 0;
			int cellsZ = 0;
			int chunkCells = 1;
			int chunkCountX = 1;
			int chunkCountZ = 1;

			struct Chunk
			{
				int startCellX = 0;
				int startCellZ = 0;
				int cellCountX = 0;
				int cellCountZ = 0;
				size_t partIndex = 0;
				int VertexWidth() const { return cellCountX + 1; }
				size_t VertexCount() const { return static_cast<size_t>(cellCountX + 1) * static_cast<size_t>(cellCountZ + 1); }
				size_t IndexCount() const { return static_cast<size_t>(cellCountX) * static_cast<size_t>(cellCountZ) * 6u; }
			};
			size_t ChunkCount() const { return static_cast<size_t>(chunkCountX) * static_cast<size_t>(chunkCountZ); }
			Chunk GetChunk(int chunkX, int chunkZ) const;
		};
		// 編集中のメッシュ更新を、1フレームの Chunk 数と時間で打ち切るための予算。
		struct GeometryUpdateBudget
		{
			bool limited = false;
			std::chrono::steady_clock::time_point start{};
			double budgetMs = 0.0;
			size_t maxChunks = 0;
			bool IsExhausted(size_t updatedChunkCount) const;
		};
		ChunkLayout ComputeChunkLayout() const;
		bool MatchesBuiltChunkLayout(const ChunkLayout& layout) const;
		bool CanReuseChunkBuffers(const ModelData& data, const ChunkLayout& layout) const;
		std::shared_ptr<ModelData> ReplaceChunkModel(std::shared_ptr<ModelData> oldData, size_t chunkCount);
		GeometryUpdateBudget MakeGeometryUpdateBudget(bool limited) const;
		// 部分更新で、この Chunk の中で更新が必要な Z 行の範囲を求める。更新不要なら false。
		bool FindDirtyRowsInChunk(const RuntimeChunkCache& cache, const ChunkLayout::Chunk& chunk,
			bool usePerChunkDirty, int& outMinLocalZ, int& outMaxLocalZ) const;
		void FillChunkVertices(RuntimeChunkCache& cache, const ChunkLayout& layout, const ChunkLayout::Chunk& chunk,
			int minLocalZ, int maxLocalZ) const;
		static void BuildChunkIndices(RuntimeChunkCache& cache, const ChunkLayout::Chunk& chunk);
		static bool UploadChunk(Mesh& mesh, const RuntimeChunkCache& cache, const ChunkLayout::Chunk& chunk,
			bool topologyChanged, bool allVertices, int minLocalZ, int maxLocalZ);
		bool HasPendingChunkDirty() const;
		void MarkSurfaceDirty();
		void MarkSurfaceDirtyCells(int minX, int minZ, int maxX, int maxZ);
		void InitializeWeightsFromDominantLayers();
		void SyncDominantLayer(size_t cellIndex);
		void NotifyColliderGeometryChanged();
		float GetEffectiveGeometryPreviewInterval() const;
		float GetEffectiveSurfacePreviewInterval() const;
	};
}

namespace ECS { using TerrainRendererComponent = cmp_TerrainRenderer; }

void Register_cmp_TerrainRenderer(HotReload::HostContext& host, HotReload::SceneContext& scene);
