#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

#include "Scr/Common/Render/Terrain/TerrainCommon.h"

class Texture;

namespace ECS
{
	struct cmp_TerrainRenderer;

	// 地形の地表テクスチャ。レイヤー画像とセルごとのペイント重みから、描画に使うテクスチャを作る。
	// 方式は2つ:
	//   - 合成方式: 地形全体を覆う1枚の Base / Normal / Height を CPU で合成する (数フレームに分けて進める)。
	//   - Direct Tile 方式: 元画像を Atlas に並べて GPU でタイル表示し、ペイント結果は小さな Weight Map だけ更新する。
	// 地形の形やペイント値は cmp_TerrainRenderer が持ち、ここは生成物と生成途中の状態だけを持つ。
	class TerrainSurface
	{
	public:
		struct CpuLayerImage
		{
			std::uint32_t width = 1;
			std::uint32_t height = 1;
			std::vector<std::uint8_t> rgba;
			bool valid = false;
		};

		enum class LayerImageKind : std::uint8_t
		{
			Base = 0,
			Normal,
			Height,
		};

		// ---- 生成 ----
		// レイヤー画像を読み直す (パス変更・初回)。
		void ReloadLayerTextures(cmp_TerrainRenderer& terrain);
		// 溜まった変更を反映する。force=false では1フレームの時間/画素数の予算内だけ進める。
		bool Flush(cmp_TerrainRenderer& terrain, bool force = false);
		// 生成したテクスチャと POM などの設定を、地形モデルのマテリアルへ反映する。
		void ApplyMaterialSettings(cmp_TerrainRenderer& terrain);
		// 描画できる状態か。足りなければ読込・初回プレビューを行う (Direct Tile は GPU 転送待ちなら false)。
		bool EnsureReady(cmp_TerrainRenderer& terrain);
		// シーン読込直後に、小さな合成プレビューを1回だけ用意する。
		void EnsureInitialPreview(cmp_TerrainRenderer& terrain);

		// ---- 変更の記録 ----
		void MarkDirty(cmp_TerrainRenderer& terrain);
		void MarkDirtyCells(cmp_TerrainRenderer& terrain, int minX, int minZ, int maxX, int maxZ);
		// レイヤー画像を読み直す必要がある (パスや色合いの変更)。
		void RequestSourceReload() { m_textureDirty = true; }
		// Direct Tile の Atlas (元画像の縮小配置) を作り直す必要がある。
		void InvalidateDirectAtlas()
		{
			m_directAtlasDirty = true;
			m_directAtlasPixelsReady = false;
		}
		// どのレイヤーが使われているかの集計を、次の全面合成でやり直す。
		void InvalidateUsedLayerMask() { m_surfaceUsedLayerMaskValid = false; }
		// 高さ・ペイントのデータを丸ごと読み直した (Load / Undo)。reloadSourceImages は元画像も読み直すか。
		void OnTerrainDataReloaded(const cmp_TerrainRenderer& terrain, bool reloadSourceImages);

		// ---- 更新の間隔 ----
		void AdvanceTimers(float deltaTime);
		// 次の反映を seconds 秒後まで待つ (ブラシ中は重い合成を間引く)。
		void DelayNextFlush(float seconds) { m_surfaceFlushCountdown = seconds; }
		// 予算内で反映を進める。ブラシ中や操作直後は、地形の大きさに応じて間引く。
		bool TickFlush(cmp_TerrainRenderer& terrain, bool force);

		// ---- 状態 ----
		bool HasPendingWork() const { return m_surfaceDirty || m_surfaceBuildActive || m_surfaceBuildTotal > 0u; }
		bool IsBuildActive() const { return m_surfaceBuildActive; }
		// 段階的合成の進み具合 (0～1)。合成中でなければ false。
		bool GetBuildProgress(float& outProgress) const;
		bool HasNormalTexture() const { return m_hasNormalTexture; }
		bool HasHeightTexture() const { return m_hasHeightTexture; }
		bool AreSourceImagesCached() const;
		bool HasAnyNormalTextureConfigured(const cmp_TerrainRenderer& terrain) const;
		bool HasAnyHeightTextureConfigured(const cmp_TerrainRenderer& terrain) const;
		bool IsDirectTiledModeActive(const cmp_TerrainRenderer& terrain) const;
		// 合成方式で作るテクスチャの大きさ (画素密度と総画素数の上限から決める)。
		std::pair<int, int> CalculateBlendedTextureDimensions(const cmp_TerrainRenderer& terrain) const;

		// ---- 破棄 ----
		// 進行中の合成と、溜まっている変更を捨てる。
		void CancelPendingWork();
		// GPU テクスチャを deferTexture で遅延解放へ回し、CPU 側の大きなバッファも遅延解放する。
		template <class DeferTexture>
		void ReleaseResources(DeferTexture&& deferTexture);

	private:
		// Direct Tile Atlas の各セル周囲に足す繰り返し余白 (px)。
		static constexpr int kDirectAtlasPadding = 32;

		bool LoadCpuLayerImage(const cmp_TerrainRenderer& terrain, int layerIndex, LayerImageKind kind, CpuLayerImage& outImage) const;
		bool BuildDirectTiledAtlasPixels(cmp_TerrainRenderer& terrain);
		void WriteDirectAtlasLayer(const cmp_TerrainRenderer& terrain, int layerIndex, int atlasCellX, int atlasCellY, int contentSize, int atlasWidth);
		bool BuildDirectTiledWeightPixels(cmp_TerrainRenderer& terrain);
		bool UploadDirectTiledResources(cmp_TerrainRenderer& terrain);
		bool FlushDirectTiledSurface(cmp_TerrainRenderer& terrain, bool force);
		std::pair<int, int> GetActiveBlendedTextureDimensions(const cmp_TerrainRenderer& terrain) const;
		bool BuildInitialBlendedTexturePreview(cmp_TerrainRenderer& terrain);
		bool BeginBlendedTextureBuild(cmp_TerrainRenderer& terrain);
		void EnsureBlendedPixelBuffers(int outputWidth, int outputHeight, bool buildNormal, bool buildPOMHeight);
		void RefreshSurfaceActiveLayers(const cmp_TerrainRenderer& terrain);
		void RefreshBlendCurve(const cmp_TerrainRenderer& terrain);
		bool ContinueBlendedTextureBuild(cmp_TerrainRenderer& terrain, size_t pixelBudget);
		// ContinueBlendedTextureBuild の段階 (1画素ずつ Layer を重みで混ぜる)。
		struct BlendBuildContext;
		bool HasValidBlendOutputBuffers(const BlendBuildContext& ctx) const;
		float ComputePixelLayerWeights(const BlendBuildContext& ctx, float gridX, float gridZ,
			std::array<float, TerrainCommon::kTextureLayerCount>& weights) const;
		static float ApplyBlendCurve(const BlendBuildContext& ctx, float weight);
		void BlendPixel(const BlendBuildContext& ctx, int px, int py);
		bool BuildBlendedTexturePixels(cmp_TerrainRenderer& terrain);
		bool UploadBlendedTexturePixels(cmp_TerrainRenderer& terrain);
		void ResetDirtyBounds();
		void ReleaseCpuBuffers();

		// 各レイヤーの元画像を CPU 側に展開したもの (合成の入力)。保存しない。
		std::array<CpuLayerImage, TerrainCommon::kTextureLayerCount> m_cpuLayerImages{};
		std::array<CpuLayerImage, TerrainCommon::kTextureLayerCount> m_cpuLayerNormalImages{};
		std::array<CpuLayerImage, TerrainCommon::kTextureLayerCount> m_cpuLayerHeightImages{};
		std::shared_ptr<Texture> m_blendedTexture;
		std::shared_ptr<Texture> m_blendedNormalTexture;
		std::shared_ptr<Texture> m_blendedHeightTexture;
		std::vector<std::shared_ptr<Texture>> m_retiredBlendTextures;
		std::vector<std::shared_ptr<Texture>> m_retiredNormalTextures;
		std::vector<std::shared_ptr<Texture>> m_retiredHeightTextures;
		std::vector<std::shared_ptr<Texture>> m_retiredControlTextures;

		// Direct tiled terrain runtime resources.
		// Base/Normal Atlasは元画像を1回だけ縮小配置し、Weight Mapだけをペイント時に更新する。
		std::shared_ptr<Texture> m_directBaseAtlas;
		std::shared_ptr<Texture> m_directNormalAtlas;
		std::shared_ptr<Texture> m_directWeightMap0;
		std::shared_ptr<Texture> m_directWeightMap1;
		std::vector<std::uint8_t> m_directBaseAtlasPixels;
		std::vector<std::uint8_t> m_directNormalAtlasPixels;
		std::vector<std::uint8_t> m_directWeightPixels0;
		std::vector<std::uint8_t> m_directWeightPixels1;
		int m_directAtlasWidth = 0;
		int m_directAtlasHeight = 0;
		int m_directWeightWidth = 0;
		int m_directWeightHeight = 0;
		bool m_directAtlasDirty = true;
		bool m_directWeightsDirty = true;
		bool m_directAtlasPixelsReady = false;
		bool m_directWeightPixelsReady = false;

		std::vector<std::uint8_t> m_blendedPixels;
		std::vector<std::uint8_t> m_blendedNormalPixels;
		std::vector<std::uint8_t> m_blendedHeightPixels;
		int m_uploadedBlendWidth = 0;
		int m_uploadedBlendHeight = 0;
		int m_uploadedNormalWidth = 0;
		int m_uploadedNormalHeight = 0;
		int m_uploadedHeightWidth = 0;
		int m_uploadedHeightHeight = 0;
		bool m_hasNormalTexture = false;
		bool m_hasHeightTexture = false;
		bool m_surfaceFullDirty = true;
		int m_dirtyCellMinX = std::numeric_limits<int>::max();
		int m_dirtyCellMinZ = std::numeric_limits<int>::max();
		int m_dirtyCellMaxX = -1;
		int m_dirtyCellMaxZ = -1;
		float m_surfaceFlushCountdown = 0.0f;

		bool m_textureDirty = true;
		bool m_surfaceDirty = true;

		// 地表テクスチャの段階的合成状態。
		bool m_surfaceBuildActive = false;
		std::uint64_t m_surfaceBuildRevision = 0;
		int m_surfaceBuildOutputWidth = 0;
		int m_surfaceBuildOutputHeight = 0;
		int m_surfaceBuildPixelMinX = 0;
		int m_surfaceBuildPixelMinY = 0;
		int m_surfaceBuildPixelMaxX = -1;
		int m_surfaceBuildPixelMaxY = -1;
		size_t m_surfaceBuildCursor = 0;
		size_t m_surfaceBuildTotal = 0;
		bool m_surfaceBuildNormal = false;
		bool m_surfaceBuildPOMHeight = false;

		// 合成へ実際に寄与するLayerだけを並べる。重みが全セルで0のLayerは結果へ影響しないため、
		// 8Layer固定ループをやめて未使用Layerのpow/バイリニア補間を丸ごと省く。
		// 1Layerだけの地形では重み計算自体が不要になる。
		static constexpr int kBlendCurveResolution = 1024;
		std::array<int, TerrainCommon::kTextureLayerCount> m_surfaceBuildActiveLayers{};
		int m_surfaceBuildActiveLayerCount = 0;
		// 全セル走査は全面再合成のときだけ行う。ブラシ中の部分更新では、
		// 直前まで使われていたLayerに塗り先Layerを足した安全側の集合を使い回す。
		// 実際には重み0になったLayerが残っても、画素側で0重みとして除外されるため結果は変わらない。
		std::uint32_t m_surfaceUsedLayerMask = 0;
		bool m_surfaceUsedLayerMaskValid = false;
		// weight^(1/textureBlendSoftness) の置き換え表。
		// 画素ごとのstd::powが合成時間の大半を占めるため、線形補間付きLUTで代用する。
		// 1024分割なら誤差は8bit量子化(1/255)より十分小さい。
		std::vector<float> m_surfaceBlendCurve;
		float m_surfaceBlendCurveExponent = 0.0f;

		// Scene load immediately shows a small blended Base texture, then replaces it with
		// the requested high-resolution result over multiple frames. The override is runtime-only.
		int m_surfaceDimensionOverrideWidth = 0;
		int m_surfaceDimensionOverrideHeight = 0;
		bool m_initialSurfacePreviewAttempted = false;
	};

	template <class DeferTexture>
	void TerrainSurface::ReleaseResources(DeferTexture&& deferTexture)
	{
		deferTexture(m_blendedTexture);
		deferTexture(m_blendedNormalTexture);
		deferTexture(m_blendedHeightTexture);
		deferTexture(m_directBaseAtlas);
		deferTexture(m_directNormalAtlas);
		deferTexture(m_directWeightMap0);
		deferTexture(m_directWeightMap1);
		for (auto* retired : { &m_retiredBlendTextures, &m_retiredNormalTextures, &m_retiredHeightTextures, &m_retiredControlTextures })
		{
			for (auto& texture : *retired) deferTexture(texture);
			retired->clear();
		}
		ReleaseCpuBuffers();
	}
}
