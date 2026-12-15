#include "Pch.h"
#include "Scr/Common/Render/Terrain/TerrainSurface.h"

#include "Scr/Common/Render/Terrain/cmp_TerrainRenderer.h"
#include "Framework/Asset/AssetMeta.h"
#include "Framework/Core/StringUtil.h"
#include "Framework/Platform/Win32FileDialog.h"
#include "Framework/Platform/Win32PathUtils.h"

#include <new>

using namespace TerrainCommon;

namespace
{
	constexpr std::uint32_t kTerrainCpuTextureCacheVersion = 1u;

	struct TerrainCpuTextureCacheHeader
	{
		char magic[8] = { 'T','R','N','T','E','X','8','1' };
		std::uint32_t version = kTerrainCpuTextureCacheVersion;
		std::uint32_t width = 0;
		std::uint32_t height = 0;
		std::uint64_t rgbaBytes = 0;
	};

	bool TryLoadTerrainCpuTextureCache(
		const AssetMeta::CacheLookup& lookup,
		std::uint32_t& outWidth,
		std::uint32_t& outHeight,
		std::vector<std::uint8_t>& outRgba)
	{
		if (!lookup.valid || lookup.cachePath.empty()) return false;
		std::ifstream in(lookup.cachePath, std::ios::binary);
		if (!in) return false;

		TerrainCpuTextureCacheHeader header{};
		in.read(reinterpret_cast<char*>(&header), sizeof(header));
		const char expected[8] = { 'T','R','N','T','E','X','8','1' };
		if (!in || std::memcmp(header.magic, expected, sizeof(expected)) != 0 ||
			header.version != kTerrainCpuTextureCacheVersion ||
			header.width == 0 || header.height == 0 ||
			header.width > 16384u || header.height > 16384u)
		{
			return false;
		}

		const std::uint64_t expectedBytes =
			static_cast<std::uint64_t>(header.width) *
			static_cast<std::uint64_t>(header.height) * 4ull;
		if (header.rgbaBytes != expectedBytes || expectedBytes > 1024ull * 1024ull * 1024ull)
			return false;

		outRgba.resize(static_cast<std::size_t>(expectedBytes));
		if (!outRgba.empty())
			in.read(reinterpret_cast<char*>(outRgba.data()), static_cast<std::streamsize>(outRgba.size()));
		if (!in) { outRgba.clear(); return false; }
		outWidth = header.width;
		outHeight = header.height;
		return true;
	}

	void StoreTerrainCpuTextureCache(
		const std::filesystem::path& sourcePath,
		const AssetMeta::CacheLookup& lookup,
		std::uint32_t width,
		std::uint32_t height,
		const std::vector<std::uint8_t>& rgba)
	{
		if (sourcePath.empty() || lookup.cachePath.empty() || width == 0 || height == 0) return;
		const std::uint64_t expectedBytes =
			static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) * 4ull;
		if (expectedBytes != rgba.size()) return;

		std::error_code ec;
		std::filesystem::create_directories(lookup.cachePath.parent_path(), ec);
		if (ec) return;
		auto temp = lookup.cachePath;
		temp += ".tmp";

		TerrainCpuTextureCacheHeader header{};
		header.width = width;
		header.height = height;
		header.rgbaBytes = expectedBytes;
		{
			std::ofstream out(temp, std::ios::binary | std::ios::trunc);
			if (!out) return;
			out.write(reinterpret_cast<const char*>(&header), sizeof(header));
			if (!rgba.empty()) out.write(reinterpret_cast<const char*>(rgba.data()), static_cast<std::streamsize>(rgba.size()));
			out.flush();
			if (!out.good()) { out.close(); std::filesystem::remove(temp, ec); return; }
		}

		std::filesystem::remove(lookup.cachePath, ec);
		ec.clear();
		std::filesystem::rename(temp, lookup.cachePath, ec);
		if (ec) { std::filesystem::remove(temp, ec); return; }
		AssetMeta::CommitCache(sourcePath, AssetMeta::AssetType::Texture,
			"terrain-rgba8", kTerrainCpuTextureCacheVersion, lookup.cachePath);
	}

	bool UpdateTextureRgba8RegionInPlace(
		Texture& texture,
		const std::uint8_t* rgba,
		std::uint32_t width,
		std::uint32_t height,
		int minX,
		int minY,
		int maxX,
		int maxY)
	{
		if (!rgba || width == 0 || height == 0) return false;
		minX = std::clamp(minX, 0, static_cast<int>(width) - 1);
		minY = std::clamp(minY, 0, static_cast<int>(height) - 1);
		maxX = std::clamp(maxX, 0, static_cast<int>(width) - 1);
		maxY = std::clamp(maxY, 0, static_cast<int>(height) - 1);
		if (minX > maxX || minY > maxY) return false;

		auto& deviceManager = Dx12Device::Instance();
		// Terrain texture uploads are executed from PostUpdate/EditorPreview before BeginFrame.
		// Never interrupt the main graphics command list from the ImGui Export phase.
		if (deviceManager.IsFrameCommandListOpen()) return false;
		ID3D12Device* device = deviceManager.GetDevice();
		ID3D12Resource* destination = texture.GetResource();
		if (!device || !destination) return false;

		const D3D12_RESOURCE_DESC textureDesc = destination->GetDesc();
		if (textureDesc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
			textureDesc.Width != width || textureDesc.Height != height ||
			textureDesc.DepthOrArraySize != 1 || textureDesc.MipLevels != 1)
		{
			return false;
		}
		if (textureDesc.Format != DXGI_FORMAT_R8G8B8A8_UNORM &&
			textureDesc.Format != DXGI_FORMAT_R8G8B8A8_UNORM_SRGB)
		{
			return false;
		}

		const UINT regionWidth = static_cast<UINT>(maxX - minX + 1);
		const UINT regionHeight = static_cast<UINT>(maxY - minY + 1);
		constexpr UINT kPitchAlignment = D3D12_TEXTURE_DATA_PITCH_ALIGNMENT;
		constexpr UINT64 kPlacementAlignment = D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT;
		const UINT sourceRowBytes = regionWidth * 4u;
		const UINT rowPitch = (sourceRowBytes + kPitchAlignment - 1u) & ~(kPitchAlignment - 1u);
		const UINT64 rawUploadSize = static_cast<UINT64>(rowPitch) * regionHeight;
		const UINT64 uploadSize = (rawUploadSize + kPlacementAlignment - 1u) & ~(kPlacementAlignment - 1u);
		if (uploadSize == 0) return false;

		D3D12_HEAP_PROPERTIES heap{};
		heap.Type = D3D12_HEAP_TYPE_UPLOAD;
		heap.CreationNodeMask = 1;
		heap.VisibleNodeMask = 1;
		D3D12_RESOURCE_DESC buffer{};
		buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		buffer.Width = uploadSize;
		buffer.Height = 1;
		buffer.DepthOrArraySize = 1;
		buffer.MipLevels = 1;
		buffer.Format = DXGI_FORMAT_UNKNOWN;
		buffer.SampleDesc.Count = 1;
		buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

		Microsoft::WRL::ComPtr<ID3D12Resource> upload;
		if (FAILED(device->CreateCommittedResource(
			&heap, D3D12_HEAP_FLAG_NONE, &buffer,
			D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
			IID_PPV_ARGS(upload.ReleaseAndGetAddressOf()))))
		{
			return false;
		}

		std::uint8_t* mapped = nullptr;
		D3D12_RANGE noRead{ 0, 0 };
		if (FAILED(upload->Map(0, &noRead, reinterpret_cast<void**>(&mapped))) || !mapped)
			return false;
		const size_t sourcePitch = static_cast<size_t>(width) * 4u;
		const size_t sourceXOffset = static_cast<size_t>(minX) * 4u;
		for (UINT row = 0; row < regionHeight; ++row)
		{
			std::memcpy(
				mapped + static_cast<size_t>(row) * rowPitch,
				rgba + (static_cast<size_t>(minY) + row) * sourcePitch + sourceXOffset,
				sourceRowBytes);
		}
		upload->Unmap(0, nullptr);

		ID3D12GraphicsCommandList* commandList = nullptr;
		bool closeUpload = false;
		if (deviceManager.IsUploadBatchActive())
		{
			commandList = deviceManager.GetUploadCmdListIfOpen();
			if (!commandList) commandList = deviceManager.BeginUploadCommands();
		}
		else
		{
			commandList = deviceManager.BeginUploadCommands();
			closeUpload = true;
		}
		if (!commandList) return false;

		deviceManager.TrackUploadResource(upload);
		texture.Transition(commandList, D3D12_RESOURCE_STATE_COPY_DEST);

		D3D12_TEXTURE_COPY_LOCATION dst{};
		dst.pResource = destination;
		dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
		dst.SubresourceIndex = 0;
		D3D12_TEXTURE_COPY_LOCATION src{};
		src.pResource = upload.Get();
		src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
		src.PlacedFootprint.Offset = 0;
		src.PlacedFootprint.Footprint.Format = textureDesc.Format;
		src.PlacedFootprint.Footprint.Width = regionWidth;
		src.PlacedFootprint.Footprint.Height = regionHeight;
		src.PlacedFootprint.Footprint.Depth = 1;
		src.PlacedFootprint.Footprint.RowPitch = rowPitch;
		commandList->CopyTextureRegion(
			&dst,
			static_cast<UINT>(minX),
			static_cast<UINT>(minY),
			0,
			&src,
			nullptr);
		texture.Transition(commandList, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

		if (closeUpload) deviceManager.EndUploadCommands();
		return true;
	}
}

namespace ECS
{
	void TerrainSurface::ResetDirtyBounds()
{
		m_dirtyCellMinX = std::numeric_limits<int>::max();
		m_dirtyCellMinZ = std::numeric_limits<int>::max();
		m_dirtyCellMaxX = -1;
		m_dirtyCellMaxZ = -1;
	}

	void TerrainSurface::MarkDirty(cmp_TerrainRenderer& terrain)
{
		m_surfaceDirty = true;
		m_directWeightsDirty = true;
		m_directWeightPixelsReady = false;
		m_surfaceFullDirty = true;
		ResetDirtyBounds();
		m_surfaceFlushCountdown = 0.0f;
		++terrain.surfaceRevision;
		if (terrain.surfaceRevision == 0) terrain.surfaceRevision = 1;
	}

	void TerrainSurface::MarkDirtyCells(cmp_TerrainRenderer& terrain, int minX, int minZ, int maxX, int maxZ)
{
		m_directWeightsDirty = true;
		m_directWeightPixelsReady = false;
		const int cellsX = std::max(1, terrain.resolutionX - 1);
		const int cellsZ = std::max(1, terrain.resolutionZ - 1);
		minX = std::clamp(minX, 0, cellsX - 1);
		minZ = std::clamp(minZ, 0, cellsZ - 1);
		maxX = std::clamp(maxX, 0, cellsX - 1);
		maxZ = std::clamp(maxZ, 0, cellsZ - 1);
		if (minX > maxX || minZ > maxZ) return;
		m_surfaceDirty = true;
		if (!m_surfaceFullDirty)
		{
			m_dirtyCellMinX = std::min(m_dirtyCellMinX, minX);
			m_dirtyCellMinZ = std::min(m_dirtyCellMinZ, minZ);
			m_dirtyCellMaxX = std::max(m_dirtyCellMaxX, maxX);
			m_dirtyCellMaxZ = std::max(m_dirtyCellMaxZ, maxZ);
		}
		// Accumulate paint stamps until the adaptive preview timer expires. Restarting an
		// incremental texture build for every stamp made large terrains progressively heavier.
		if (!terrain.runtimeEditorStrokeActive)
			m_surfaceFlushCountdown = 0.0f;
		++terrain.surfaceRevision;
		if (terrain.surfaceRevision == 0) terrain.surfaceRevision = 1;
	}

	bool TerrainSurface::HasAnyNormalTextureConfigured(const cmp_TerrainRenderer& terrain) const
{
		for (const auto& layer : terrain.textureLayers)
		{
			if (!layer.normalTexturePath.empty()) return true;
		}
		return false;
	}

	bool TerrainSurface::HasAnyHeightTextureConfigured(const cmp_TerrainRenderer& terrain) const
{
		for (const auto& layer : terrain.textureLayers)
		{
			if (!layer.heightTexturePath.empty()) return true;
		}
		return false;
	}

	bool TerrainSurface::LoadCpuLayerImage(const cmp_TerrainRenderer& terrain, int layerIndex,
		LayerImageKind kind,
		CpuLayerImage& outImage) const
{
		outImage = {};
		outImage.width = 1;
		outImage.height = 1;
		switch (kind)
		{
		case LayerImageKind::Normal:
			outImage.rgba = { 128u, 128u, 255u, 255u };
			break;
		case LayerImageKind::Height:
			outImage.rgba = { 0u, 0u, 0u, 255u };
			break;
		default:
			outImage.rgba = { 255u, 255u, 255u, 255u };
			break;
		}
		outImage.valid = true;

		if (layerIndex < 0 || layerIndex >= cmp_TerrainRenderer::kTextureLayerCount) return false;
		const auto& layer = terrain.textureLayers[static_cast<size_t>(layerIndex)];
		const std::string* configuredPath = &layer.baseTexturePath;
		if (kind == LayerImageKind::Normal) configuredPath = &layer.normalTexturePath;
		else if (kind == LayerImageKind::Height) configuredPath = &layer.heightTexturePath;
		if (configuredPath->empty())
		{
			// Base defaults to white, Normal to a flat tangent-space normal, Height to black.
			return true;
		}

		const std::filesystem::path path =
			Win32PathUtils::Utf8ToFsPath(*configuredPath);

		const auto cpuCache = AssetMeta::ResolveCache(
			path, AssetMeta::AssetType::Texture, "terrain-rgba8",
			kTerrainCpuTextureCacheVersion,
			std::filesystem::path("AssetCache") / "TerrainTextureCpuCache",
			".tcpu", "rgba8");
		if (TryLoadTerrainCpuTextureCache(cpuCache, outImage.width, outImage.height, outImage.rgba))
		{
			outImage.valid = true;
			return true;
		}

		DirectX::TexMetadata metadata{};
		DirectX::ScratchImage source;
		HRESULT hr = DirectX::LoadFromWICFile(
			path.c_str(), DirectX::WIC_FLAGS_IGNORE_SRGB, &metadata, source);
		if (FAILED(hr))
		{
			// TGA is not handled by WIC.
			hr = DirectX::LoadFromTGAFile(path.c_str(), &metadata, source);
		}
		if (FAILED(hr)) return false;

		const DirectX::Image* image = source.GetImage(0, 0, 0);
		if (!image || !image->pixels || image->width == 0 || image->height == 0)
			return false;

		DirectX::ScratchImage converted;
		if (image->format != DXGI_FORMAT_R8G8B8A8_UNORM)
		{
			if (FAILED(DirectX::Convert(
				*image,
				DXGI_FORMAT_R8G8B8A8_UNORM,
				DirectX::TEX_FILTER_DEFAULT,
				DirectX::TEX_THRESHOLD_DEFAULT,
				converted)))
			{
				return false;
			}
			image = converted.GetImage(0, 0, 0);
			if (!image || !image->pixels) return false;
		}

		outImage.width = static_cast<std::uint32_t>(image->width);
		outImage.height = static_cast<std::uint32_t>(image->height);
		outImage.rgba.resize(
			static_cast<size_t>(outImage.width) *
			static_cast<size_t>(outImage.height) * 4u);

		const size_t destinationPitch =
			static_cast<size_t>(outImage.width) * 4u;
		for (std::uint32_t y = 0; y < outImage.height; ++y)
		{
			std::memcpy(
				outImage.rgba.data() + static_cast<size_t>(y) * destinationPitch,
				image->pixels + static_cast<size_t>(y) * image->rowPitch,
				destinationPitch);
		}

		// Terrain composition is always opaque. Height uses RGB/luminance only.
		for (size_t i = 3; i < outImage.rgba.size(); i += 4u)
			outImage.rgba[i] = 255u;
		outImage.valid = true;
		StoreTerrainCpuTextureCache(path, cpuCache, outImage.width, outImage.height, outImage.rgba);
		return true;
	}

	void TerrainSurface::ReloadLayerTextures(cmp_TerrainRenderer& terrain)
{
		bool hadFailure = false;
		bool hasLoadedNormal = false;
		bool hasLoadedHeight = false;
		for (int i = 0; i < cmp_TerrainRenderer::kTextureLayerCount; ++i)
		{
			const auto& settings = terrain.textureLayers[static_cast<size_t>(i)];

			CpuLayerImage baseCandidate;
			if (LoadCpuLayerImage(terrain, i, LayerImageKind::Base, baseCandidate))
			{
				m_cpuLayerImages[static_cast<size_t>(i)] =
					std::move(baseCandidate);
			}
			else
			{
				hadFailure = true;
				auto& existing = m_cpuLayerImages[static_cast<size_t>(i)];
				if (!existing.valid || existing.rgba.empty())
				{
					existing.width = 1;
					existing.height = 1;
					existing.rgba = { 255u, 255u, 255u, 255u };
					existing.valid = true;
				}
			}

			CpuLayerImage normalCandidate;
			const bool normalConfigured = !settings.normalTexturePath.empty();
			if (LoadCpuLayerImage(terrain, i, LayerImageKind::Normal, normalCandidate))
			{
				m_cpuLayerNormalImages[static_cast<size_t>(i)] =
					std::move(normalCandidate);
				hasLoadedNormal = hasLoadedNormal || normalConfigured;
			}
			else
			{
				hadFailure = true;
				auto& existing = m_cpuLayerNormalImages[static_cast<size_t>(i)];
				if (!existing.valid || existing.rgba.empty())
				{
					existing.width = 1;
					existing.height = 1;
					existing.rgba = { 128u, 128u, 255u, 255u };
					existing.valid = true;
				}
				// Keep the previously loaded image when a new invalid path was entered.
				hasLoadedNormal = hasLoadedNormal || normalConfigured;
			}

			CpuLayerImage heightCandidate;
			const bool heightConfigured = !settings.heightTexturePath.empty();
			if (LoadCpuLayerImage(terrain, i, LayerImageKind::Height, heightCandidate))
			{
				m_cpuLayerHeightImages[static_cast<size_t>(i)] =
					std::move(heightCandidate);
				hasLoadedHeight = hasLoadedHeight || heightConfigured;
			}
			else
			{
				hadFailure = true;
				auto& existing = m_cpuLayerHeightImages[static_cast<size_t>(i)];
				if (!existing.valid || existing.rgba.empty())
				{
					existing.width = 1;
					existing.height = 1;
					existing.rgba = { 0u, 0u, 0u, 255u };
					existing.valid = true;
				}
				// Keep the previously loaded image when a new invalid path was entered.
				hasLoadedHeight = hasLoadedHeight || heightConfigured;
			}
		}

		m_hasNormalTexture = hasLoadedNormal;
		m_hasHeightTexture = hasLoadedHeight;
		m_directAtlasDirty = true;
		m_directAtlasPixelsReady = false;
		m_textureDirty = false;
		MarkDirty(terrain);
		terrain.runtimeStatus = hadFailure
			? "One or more terrain images could not be decoded. Previous valid images were kept."
			: (m_hasNormalTexture && m_hasHeightTexture
				? "Ground, normal, and POM height images loaded. Blended textures will update before drawing."
				: (m_hasNormalTexture
					? "Ground and normal images loaded. The blended normal map will update before drawing."
					: (m_hasHeightTexture
						? "Ground and POM height images loaded. Blended textures will update before drawing."
						: "Ground images loaded. Normal and Height textures are optional.")));
	}

	bool TerrainSurface::IsDirectTiledModeActive(const cmp_TerrainRenderer& terrain) const
{
		// Height Atlasを使った複数レイヤーPOMは旧合成経路を維持する。
		// Base/Normalだけの通常地形ではDirect Tileを優先する。
		return terrain.useDirectTiledLayers && !(terrain.enablePOM && m_hasHeightTexture);
	}

	namespace
	{
		// 実際に使われる Layer (画像が設定されているか、どこかのセルで重みがある)。1つも無ければ Layer 0。
		std::uint32_t ResolveActiveLayerMask(const cmp_TerrainRenderer& terrain)
		{
			constexpr int kLayerCount = cmp_TerrainRenderer::kTextureLayerCount;
			constexpr std::uint32_t kAllLayers = (1u << kLayerCount) - 1u;
			std::uint32_t mask = 0u;
			for (int layerIndex = 0; layerIndex < kLayerCount; ++layerIndex)
			{
				const auto& layer = terrain.textureLayers[static_cast<size_t>(layerIndex)];
				if (!layer.baseTexturePath.empty() || !layer.normalTexturePath.empty()) mask |= (1u << static_cast<unsigned int>(layerIndex));
			}
			for (const auto& weights : terrain.cellLayerWeights)
			{
				if (mask == kAllLayers) break;
				for (int layerIndex = 0; layerIndex < kLayerCount; ++layerIndex)
				{
					if (weights[static_cast<size_t>(layerIndex)] != 0u) mask |= (1u << static_cast<unsigned int>(layerIndex));
				}
			}
			return mask == 0u ? 1u : mask;
		}

		// RGBA8 画像を繰り返しの UV で双線形補間し、RGB を返す。画像が無ければ fallback。
		// 補間位置は3成分で共通なので1回だけ求める。
		template <class Image>
		void SampleRepeatRgb(const Image& image, float u, float v, const float (&fallback)[3], float (&out)[3])
		{
			if (!image.valid || image.rgba.size() < 4u || image.width == 0 || image.height == 0)
			{
				out[0] = fallback[0];
				out[1] = fallback[1];
				out[2] = fallback[2];
				return;
			}
			const auto repeat01 = [](float value)
			{
				value -= std::floor(value);
				return value < 0.0f ? value + 1.0f : value;
			};
			const auto wrap = [](int value, int count)
			{
				value %= count;
				return value < 0 ? value + count : value;
			};
			u = repeat01(u);
			v = repeat01(v);
			const float fx = u * static_cast<float>(image.width) - 0.5f;
			const float fy = v * static_cast<float>(image.height) - 0.5f;
			const int baseX = static_cast<int>(std::floor(fx));
			const int baseY = static_cast<int>(std::floor(fy));
			const float tx = fx - std::floor(fx);
			const float ty = fy - std::floor(fy);
			const int width = static_cast<int>(image.width);
			const int height = static_cast<int>(image.height);
			const int x0 = wrap(baseX, width);
			const int x1 = wrap(baseX + 1, width);
			const int y0 = wrap(baseY, height);
			const int y1 = wrap(baseY + 1, height);
			const auto pixel = [&](int x, int y) { return image.rgba.data() + (static_cast<size_t>(y) * image.width + static_cast<size_t>(x)) * 4u; };
			const auto* p00 = pixel(x0, y0);
			const auto* p10 = pixel(x1, y0);
			const auto* p01 = pixel(x0, y1);
			const auto* p11 = pixel(x1, y1);
			for (int c = 0; c < 3; ++c)
			{
				const float top = static_cast<float>(p00[c]) * (1.0f - tx) + static_cast<float>(p10[c]) * tx;
				const float bottom = static_cast<float>(p01[c]) * (1.0f - tx) + static_cast<float>(p11[c]) * tx;
				out[c] = top * (1.0f - ty) + bottom * ty;
			}
		}

		std::uint8_t ToByte(float value)
		{
			return static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(value)), 0, 255));
		}
	}

	bool TerrainSurface::BuildDirectTiledAtlasPixels(cmp_TerrainRenderer& terrain)
	{
		// 実際に使われるLayerだけをAtlasへ入れる。
		// 単一Layerの小地形を常に4x2へ展開すると、Base/NormalとMipの生成量が約8倍になり、
		// GPU Upload失敗時に白化と再試行負荷が発生するため、1枚なら1x1 Atlasを使う。
		const std::uint32_t activeLayerMask = ResolveActiveLayerMask(terrain);
		int activeLayerCount = 0;
		int singleLayerIndex = 0;
		for (int layerIndex = 0; layerIndex < cmp_TerrainRenderer::kTextureLayerCount; ++layerIndex)
		{
			if ((activeLayerMask & (1u << static_cast<unsigned int>(layerIndex))) == 0u) continue;
			singleLayerIndex = layerIndex;
			++activeLayerCount;
		}

		const bool singleLayerAtlas = activeLayerCount == 1;
		const int requestedContentSize = std::clamp(terrain.directTileAtlasResolution, 128, 1024);
		// 複数Layerで1024を選ぶと4x2 Atlasが4352x2176になり、Base/Normal/Mipで重くなる。
		// 単一Layerだけ1024を許可し、複数Layerは自動的に512へ制限する。
		const int contentSize = singleLayerAtlas ? requestedContentSize : std::min(requestedContentSize, 512);
		const int cellSize = contentSize + kDirectAtlasPadding * 2;
		const int atlasWidth = cellSize * (singleLayerAtlas ? 1 : 4);
		const int atlasHeight = cellSize * (singleLayerAtlas ? 1 : 2);
		if (atlasWidth <= 0 || atlasHeight <= 0) return false;

		const size_t pixelCount = static_cast<size_t>(atlasWidth) * static_cast<size_t>(atlasHeight);
		// 1x1/1024と4x2/512を十分収めつつ、誤設定による巨大確保を拒否する。
		constexpr size_t kMaximumAtlasPixelCount = 4u * 1024u * 1024u;
		if (pixelCount > kMaximumAtlasPixelCount)
		{
			terrain.runtimeStatus = "Direct tile atlas exceeded the safe memory limit.";
			return false;
		}

		const size_t byteCount = pixelCount * 4u;
		try
		{
			m_directBaseAtlasPixels.assign(byteCount, 255u);
			m_directNormalAtlasPixels.resize(byteCount);
		}
		catch (const std::bad_alloc&)
		{
			m_directBaseAtlasPixels.clear();
			m_directNormalAtlasPixels.clear();
			m_directAtlasPixelsReady = false;
			terrain.runtimeStatus = "Direct tile atlas allocation failed. A smaller resolution is required.";
			return false;
		}
		// 使わないセルは平らな法線 (128,128,255)。
		for (size_t i = 0; i < byteCount; i += 4u)
		{
			m_directNormalAtlasPixels[i + 0u] = 128u;
			m_directNormalAtlasPixels[i + 1u] = 128u;
			m_directNormalAtlasPixels[i + 2u] = 255u;
			m_directNormalAtlasPixels[i + 3u] = 255u;
		}

		if (singleLayerAtlas)
		{
			WriteDirectAtlasLayer(terrain, singleLayerIndex, 0, 0, contentSize, atlasWidth);
		}
		else
		{
			for (int layerIndex = 0; layerIndex < cmp_TerrainRenderer::kTextureLayerCount; ++layerIndex)
			{
				if ((activeLayerMask & (1u << static_cast<unsigned int>(layerIndex))) == 0u) continue;
				WriteDirectAtlasLayer(terrain, layerIndex, layerIndex % 4, layerIndex / 4, contentSize, atlasWidth);
			}
		}

		m_directAtlasWidth = atlasWidth;
		m_directAtlasHeight = atlasHeight;
		m_directAtlasPixelsReady = true;
		terrain.runtimeStatus = singleLayerAtlas
			? "Direct tile single-layer atlas built with the low-memory path."
			: "Direct tile multi-layer atlas built with the safe 512-per-layer limit.";
		return true;
	}

	// Atlas の1セルへ Layer の Base (Tint を掛ける) と Normal を書く。
	// セルの周囲 kDirectAtlasPadding px も繰り返しで埋め、Mip やフィルタで隣のセルが滲まないようにする。
	void TerrainSurface::WriteDirectAtlasLayer(const cmp_TerrainRenderer& terrain, int layerIndex, int atlasCellX, int atlasCellY,
		int contentSize, int atlasWidth)
	{
		const int cellSize = contentSize + kDirectAtlasPadding * 2;
		const int destinationStartX = atlasCellX * cellSize;
		const int destinationStartY = atlasCellY * cellSize;
		const auto& layer = terrain.textureLayers[static_cast<size_t>(layerIndex)];
		const auto& baseImage = m_cpuLayerImages[static_cast<size_t>(layerIndex)];
		const auto& normalImage = m_cpuLayerNormalImages[static_cast<size_t>(layerIndex)];
		const float tint[3] = { layer.tint.x, layer.tint.y, layer.tint.z };
		static const float kWhite[3] = { 255.0f, 255.0f, 255.0f };
		static const float kFlatNormal[3] = { 128.0f, 128.0f, 255.0f };

		for (int y = -kDirectAtlasPadding; y < contentSize + kDirectAtlasPadding; ++y)
		{
			const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(contentSize);
			const int destinationY = destinationStartY + y + kDirectAtlasPadding;
			for (int x = -kDirectAtlasPadding; x < contentSize + kDirectAtlasPadding; ++x)
			{
				const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(contentSize);
				const int destinationX = destinationStartX + x + kDirectAtlasPadding;
				const size_t destination = (static_cast<size_t>(destinationY) * static_cast<size_t>(atlasWidth) + static_cast<size_t>(destinationX)) * 4u;
				float base[3];
				float normal[3];
				SampleRepeatRgb(baseImage, u, v, kWhite, base);
				SampleRepeatRgb(normalImage, u, v, kFlatNormal, normal);
				for (int channel = 0; channel < 3; ++channel)
				{
					m_directBaseAtlasPixels[destination + static_cast<size_t>(channel)] = ToByte(base[channel] * tint[channel]);
					m_directNormalAtlasPixels[destination + static_cast<size_t>(channel)] = ToByte(normal[channel]);
				}
				m_directBaseAtlasPixels[destination + 3u] = 255u;
				m_directNormalAtlasPixels[destination + 3u] = 255u;
			}
		}
	}

	bool TerrainSurface::BuildDirectTiledWeightPixels(cmp_TerrainRenderer& terrain)
{
		const int cellsX = std::max(1, terrain.resolutionX - 1);
		const int cellsZ = std::max(1, terrain.resolutionZ - 1);
		const size_t pixelCount = static_cast<size_t>(cellsX) * static_cast<size_t>(cellsZ);
		if (terrain.cellLayerWeights.size() < pixelCount) return false;

		m_directWeightPixels0.resize(pixelCount * 4u);
		m_directWeightPixels1.resize(pixelCount * 4u);
		for (size_t index = 0; index < pixelCount; ++index)
		{
			const auto& weights = terrain.cellLayerWeights[index];
			const size_t destination = index * 4u;
			for (int channel = 0; channel < 4; ++channel)
			{
				m_directWeightPixels0[destination + static_cast<size_t>(channel)] =
					weights[static_cast<size_t>(channel)];
				m_directWeightPixels1[destination + static_cast<size_t>(channel)] =
					weights[static_cast<size_t>(channel + 4)];
			}
		}
		m_directWeightWidth = cellsX;
		m_directWeightHeight = cellsZ;
		m_directWeightPixelsReady = true;
		return true;
	}

	bool TerrainSurface::UploadDirectTiledResources(cmp_TerrainRenderer& terrain)
{
		auto& deviceManager = Dx12Device::Instance();
		if (deviceManager.IsFrameCommandListOpen()) return false;

		const auto uploadOrReplace = [&](std::shared_ptr<Texture>& target,
										 std::vector<std::shared_ptr<Texture>>& retired,
										 const std::vector<std::uint8_t>& pixels,
										 int width,
										 int height,
										 Texture::ColorSpace colorSpace) -> bool
		{
			if (pixels.empty() || width <= 0 || height <= 0) return false;
			std::uint32_t oldWidth = 0;
			std::uint32_t oldHeight = 0;
			if (target) target->GetSize(oldWidth, oldHeight);
			if (target && oldWidth == static_cast<std::uint32_t>(width) &&
				oldHeight == static_cast<std::uint32_t>(height))
			{
				return UpdateTextureRgba8RegionInPlace(
					*target,
					pixels.data(),
					static_cast<std::uint32_t>(width),
					static_cast<std::uint32_t>(height),
					0,
					0,
					width - 1,
					height - 1);
			}

			auto candidate = std::make_shared<Texture>();
			if (!candidate->CreateFromRGBA8(
				pixels.data(),
				static_cast<std::uint32_t>(width),
				static_cast<std::uint32_t>(height),
				colorSpace))
			{
				return false;
			}
			if (target) retired.push_back(target);
			target = std::move(candidate);
			return true;
		};

		if (m_directAtlasDirty)
		{
			if (!m_directAtlasPixelsReady && !BuildDirectTiledAtlasPixels(terrain))
				return false;

			// Baseだけ差し替わった後にNormal生成が失敗すると、次のFrameでもBaseを再生成して重くなる。
			// 両方の候補Textureを先に完成させ、成功した場合だけまとめて入れ替える。
			constexpr std::uint32_t kTerrainAtlasMipLevels = 6u;
			auto baseCandidate = std::make_shared<Texture>();
			if (!baseCandidate->CreateFromRGBA8Mipmapped(
				m_directBaseAtlasPixels.data(),
				static_cast<std::uint32_t>(m_directAtlasWidth),
				static_cast<std::uint32_t>(m_directAtlasHeight),
				Texture::ColorSpace::SRGB,
				kTerrainAtlasMipLevels,
				false))
			{
				terrain.runtimeStatus = "Direct tile Base atlas upload failed. The previous terrain texture was kept.";
				return false;
			}

			std::shared_ptr<Texture> normalCandidate;
			if (m_hasNormalTexture)
			{
				normalCandidate = std::make_shared<Texture>();
				if (!normalCandidate->CreateFromRGBA8Mipmapped(
					m_directNormalAtlasPixels.data(),
					static_cast<std::uint32_t>(m_directAtlasWidth),
					static_cast<std::uint32_t>(m_directAtlasHeight),
					Texture::ColorSpace::Linear,
					kTerrainAtlasMipLevels,
					true))
				{
					terrain.runtimeStatus = "Direct tile Normal atlas upload failed. The previous terrain texture was kept.";
					return false;
				}
			}

			if (m_directBaseAtlas)
				m_retiredBlendTextures.push_back(m_directBaseAtlas);
			m_directBaseAtlas = std::move(baseCandidate);

			if (m_directNormalAtlas)
				m_retiredNormalTextures.push_back(m_directNormalAtlas);
			m_directNormalAtlas = std::move(normalCandidate);

			m_directAtlasDirty = false;
			m_directAtlasPixelsReady = false;
			// GPU転送後に大きなCPU Atlasを保持し続けない。
			std::vector<std::uint8_t>().swap(m_directBaseAtlasPixels);
			std::vector<std::uint8_t>().swap(m_directNormalAtlasPixels);
		}

		if (m_directWeightsDirty)
		{
			if (!m_directWeightPixelsReady && !BuildDirectTiledWeightPixels(terrain))
				return false;
			if (!uploadOrReplace(
				m_directWeightMap0,
				m_retiredControlTextures,
				m_directWeightPixels0,
				m_directWeightWidth,
				m_directWeightHeight,
				Texture::ColorSpace::Linear))
			{
				return false;
			}
			if (!uploadOrReplace(
				m_directWeightMap1,
				m_retiredControlTextures,
				m_directWeightPixels1,
				m_directWeightWidth,
				m_directWeightHeight,
				Texture::ColorSpace::Linear))
			{
				return false;
			}
			m_directWeightsDirty = false;
		}
		return true;
	}

	bool TerrainSurface::FlushDirectTiledSurface(cmp_TerrainRenderer& terrain, bool force)
{
		(void)force;
		if (!terrain.HasExpectedDataSize()) terrain.EnsureDataSize(true);
		if (m_textureDirty) ReloadLayerTextures(terrain);

		if (!m_directBaseAtlas || !m_directWeightMap0 || !m_directWeightMap1)
		{
			m_directAtlasDirty = true;
			m_directWeightsDirty = true;
		}
		if (m_hasNormalTexture && !m_directNormalAtlas)
			m_directAtlasDirty = true;

		if ((m_directAtlasDirty && !m_directAtlasPixelsReady) &&
			!BuildDirectTiledAtlasPixels(terrain))
		{
			terrain.runtimeStatus = "Could not build the direct tiled terrain atlas.";
			return false;
		}
		if ((m_directWeightsDirty && !m_directWeightPixelsReady) &&
			!BuildDirectTiledWeightPixels(terrain))
		{
			terrain.runtimeStatus = "Could not build the direct tiled terrain weight maps.";
			return false;
		}

		if (!UploadDirectTiledResources(terrain))
		{
			terrain.runtimeStatus =
				"Direct tiled terrain resources are ready. GPU upload will retry before the next frame.";
			return true;
		}

		m_surfaceBuildActive = false;
		m_surfaceBuildCursor = 0u;
		m_surfaceBuildTotal = 0u;
		m_surfaceDirty = false;
		m_surfaceFullDirty = false;
		m_surfaceFlushCountdown = terrain.GetEffectiveSurfacePreviewInterval();
		ResetDirtyBounds();
		ApplyMaterialSettings(terrain);
		terrain.runtimeStatus =
			"Direct tiled terrain active. Source Base/Normal textures are sampled without baking them across the whole terrain.";
		return true;
	}

	std::pair<int, int> TerrainSurface::CalculateBlendedTextureDimensions(const cmp_TerrainRenderer& terrain) const
{
		const int referenceResolution = std::clamp(
			terrain.blendedTextureResolution,
			kMinBlendTextureResolution,
			kMaxBlendTextureResolution);
		if (!terrain.preserveBlendTexelDensity)
			return { referenceResolution, referenceResolution };

		// blendedTextureResolution is the pixel count for a 128x128 world-unit terrain.
		// Scale X/Z independently so a wide or enlarged terrain does not stretch one square
		// blend texture and lose color/detail density. Aligning to 8 pixels avoids frequent
		// resource recreation from tiny decimal area-size differences.
		constexpr float referenceWorldSize = 128.0f;
		const float safeSizeX = std::clamp(SafeFinite(terrain.sizeX, referenceWorldSize), 1.0f, 8192.0f);
		const float safeSizeZ = std::clamp(SafeFinite(terrain.sizeZ, referenceWorldSize), 1.0f, 8192.0f);
		const float pixelsPerWorldUnit =
			static_cast<float>(referenceResolution) / referenceWorldSize;

		const auto calculateAxis = [&](float worldSize)
		{
			const int requested = static_cast<int>(std::ceil(
				worldSize * pixelsPerWorldUnit));
			constexpr int alignment = 8;
			const int aligned = ((std::max(requested, 1) + alignment - 1) / alignment) * alignment;
			return std::clamp(
				aligned,
				kMinBlendTextureResolution,
				kMaxBlendTextureResolution);
		};

		int width = calculateAxis(safeSizeX);
		int height = calculateAxis(safeSizeZ);

		// 総画素数の上限。X/Zを個別にクランプするだけでは 2048x2048 まで伸びてしまい、
		// 広い地形ほどCPU合成とメモリが際限なく増える。
		// 比率を保ったまま縮めるので、細長い地形でも縦横の密度バランスは崩れない。
		const size_t budget = static_cast<size_t>(std::max(
			terrain.blendedTexturePixelBudget,
			kMinBlendTextureResolution * kMinBlendTextureResolution));
		const size_t requestedPixels =
			static_cast<size_t>(width) * static_cast<size_t>(height);
		if (requestedPixels > budget)
		{
			const double scale = std::sqrt(
				static_cast<double>(budget) / static_cast<double>(requestedPixels));
			const auto shrinkAxis = [&](int value)
			{
				const int scaled = static_cast<int>(
					std::floor(static_cast<double>(value) * scale));
				constexpr int alignment = 8;
				const int aligned = (std::max(scaled, 1) / alignment) * alignment;
				return std::clamp(
					aligned, kMinBlendTextureResolution, kMaxBlendTextureResolution);
			};
			width = shrinkAxis(width);
			height = shrinkAxis(height);
		}

		return { width, height };
	}

	std::pair<int, int> TerrainSurface::GetActiveBlendedTextureDimensions(const cmp_TerrainRenderer& terrain) const
{
		if (m_surfaceDimensionOverrideWidth > 0 &&
			m_surfaceDimensionOverrideHeight > 0)
		{
			return {
				std::clamp(m_surfaceDimensionOverrideWidth,
					kMinBlendTextureResolution, kMaxBlendTextureResolution),
				std::clamp(m_surfaceDimensionOverrideHeight,
					kMinBlendTextureResolution, kMaxBlendTextureResolution)
			};
		}
		return CalculateBlendedTextureDimensions(terrain);
	}

	bool TerrainSurface::BuildInitialBlendedTexturePreview(cmp_TerrainRenderer& terrain)
{
		if (m_blendedTexture)
		{
			m_initialSurfacePreviewAttempted = true;
			return true;
		}
		if (m_initialSurfacePreviewAttempted) return false;

		// This path runs only once for a newly loaded Terrain. The previous performance change
		// correctly split a large 2048 texture over many frames, but a newly created chunk model
		// had no old texture to display during that interval and therefore remained white.
		m_initialSurfacePreviewAttempted = true;
		if (m_textureDirty) ReloadLayerTextures(terrain);

		const auto [finalWidth, finalHeight] = CalculateBlendedTextureDimensions(terrain);
		constexpr int kInitialPreviewMaxDimension = 256;
		// 256以下でも通常の増分Buildへ任せると、最初のMeshだけ先に描画されて
		// BaseColorTextureがnullの白Terrainが数Frame見える。小さいTerrainは要求解像度を
		// そのまま初期Previewとして同期生成し、大きいTerrainだけ256へ縮小する。
		const float previewScale = std::min(1.0f, std::min(
			static_cast<float>(kInitialPreviewMaxDimension) /
				static_cast<float>(std::max(finalWidth, 1)),
			static_cast<float>(kInitialPreviewMaxDimension) /
				static_cast<float>(std::max(finalHeight, 1))));
		const auto alignPreviewAxis = [&](int finalAxis)
		{
			constexpr int alignment = 8;
			const int scaled = static_cast<int>(std::lround(
				static_cast<float>(finalAxis) * previewScale));
			const int aligned = ((std::max(scaled, 1) + alignment - 1) / alignment) * alignment;
			return std::clamp(
				aligned, kMinBlendTextureResolution, kInitialPreviewMaxDimension);
		};

		m_surfaceDimensionOverrideWidth = alignPreviewAxis(finalWidth);
		m_surfaceDimensionOverrideHeight = alignPreviewAxis(finalHeight);

		// A Base-only preview is enough to avoid the white terrain. Normal/POM are deliberately
		// left for the high-resolution background build so scene loading remains responsive.
		const bool savedHasNormalTexture = m_hasNormalTexture;
		const bool savedHasHeightTexture = m_hasHeightTexture;
		m_hasNormalTexture = false;
		m_hasHeightTexture = false;

		m_surfaceBuildActive = false;
		m_surfaceBuildRevision = 0;
		m_surfaceBuildOutputWidth = 0;
		m_surfaceBuildOutputHeight = 0;
		m_surfaceBuildCursor = 0u;
		m_surfaceBuildTotal = 0u;
		m_surfaceBuildNormal = false;
		m_surfaceBuildPOMHeight = false;
		m_surfaceDirty = true;
		m_surfaceFullDirty = true;
		ResetDirtyBounds();

		const bool built = BuildBlendedTexturePixels(terrain);
		const bool safeToUpload = !Dx12Device::Instance().IsFrameCommandListOpen();
		const bool uploaded = built && safeToUpload && UploadBlendedTexturePixels(terrain);

		m_hasNormalTexture = savedHasNormalTexture;
		m_hasHeightTexture = savedHasHeightTexture;
		m_surfaceDimensionOverrideWidth = 0;
		m_surfaceDimensionOverrideHeight = 0;
		m_surfaceBuildActive = false;
		m_surfaceBuildRevision = 0;
		m_surfaceBuildOutputWidth = 0;
		m_surfaceBuildOutputHeight = 0;
		m_surfaceBuildCursor = 0u;
		m_surfaceBuildTotal = 0u;
		m_surfaceBuildNormal = false;
		m_surfaceBuildPOMHeight = false;

		if (!uploaded)
		{
			// The safe update phase may not have started yet. Retry on the next phase.
			m_initialSurfacePreviewAttempted = false;
			m_surfaceDirty = true;
			m_surfaceFullDirty = true;
			ResetDirtyBounds();
			m_surfaceFlushCountdown = 0.0f;
			terrain.runtimeStatus =
				"Terrain source images loaded. Initial texture preview will retry next frame.";
			return false;
		}

		// Keep the preview bound to every chunk while the requested high-resolution Base/Normal/
		// Height textures are rebuilt with the normal per-frame CPU budget.
		ApplyMaterialSettings(terrain);
		m_surfaceDirty = true;
		m_surfaceFullDirty = true;
		ResetDirtyBounds();
		m_surfaceFlushCountdown = 0.0f;
		terrain.runtimeStatus =
			"Terrain texture preview applied. High-resolution texture is refining asynchronously.";
		return true;
	}

	bool TerrainSurface::BeginBlendedTextureBuild(cmp_TerrainRenderer& terrain)
	{
		terrain.SanitizeSettings();
		if (!terrain.HasExpectedDataSize()) terrain.EnsureDataSize(true);
		const int cellsX = terrain.resolutionX - 1;
		const int cellsZ = terrain.resolutionZ - 1;
		if (cellsX <= 0 || cellsZ <= 0) return false;

		const auto [outputWidth, outputHeight] = GetActiveBlendedTextureDimensions(terrain);
		const bool buildNormal = m_hasNormalTexture;
		const bool buildPOMHeight = terrain.enablePOM && m_hasHeightTexture;
		EnsureBlendedPixelBuffers(outputWidth, outputHeight, buildNormal, buildPOMHeight);

		int pixelMinX = 0;
		int pixelMinY = 0;
		int pixelMaxX = outputWidth - 1;
		int pixelMaxY = outputHeight - 1;
		if (!m_surfaceFullDirty && m_dirtyCellMaxX >= m_dirtyCellMinX && m_dirtyCellMaxZ >= m_dirtyCellMinZ)
		{
			// 塗ったセルの範囲だけ (補間の滲みぶん少し広げて) 作り直す。
			constexpr int borderPixels = 3;
			pixelMinX = static_cast<int>(std::floor(static_cast<float>(m_dirtyCellMinX) / static_cast<float>(cellsX) * outputWidth)) - borderPixels;
			pixelMaxX = static_cast<int>(std::ceil(static_cast<float>(m_dirtyCellMaxX + 1) / static_cast<float>(cellsX) * outputWidth)) + borderPixels;
			pixelMinY = static_cast<int>(std::floor(static_cast<float>(m_dirtyCellMinZ) / static_cast<float>(cellsZ) * outputHeight)) - borderPixels;
			pixelMaxY = static_cast<int>(std::ceil(static_cast<float>(m_dirtyCellMaxZ + 1) / static_cast<float>(cellsZ) * outputHeight)) + borderPixels;
			pixelMinX = std::clamp(pixelMinX, 0, outputWidth - 1);
			pixelMaxX = std::clamp(pixelMaxX, 0, outputWidth - 1);
			pixelMinY = std::clamp(pixelMinY, 0, outputHeight - 1);
			pixelMaxY = std::clamp(pixelMaxY, 0, outputHeight - 1);
		}

		RefreshSurfaceActiveLayers(terrain);
		RefreshBlendCurve(terrain);

		m_surfaceBuildActive = true;
		m_surfaceBuildRevision = terrain.surfaceRevision;
		m_surfaceBuildOutputWidth = outputWidth;
		m_surfaceBuildOutputHeight = outputHeight;
		m_surfaceBuildPixelMinX = pixelMinX;
		m_surfaceBuildPixelMinY = pixelMinY;
		m_surfaceBuildPixelMaxX = pixelMaxX;
		m_surfaceBuildPixelMaxY = pixelMaxY;
		m_surfaceBuildCursor = 0u;
		m_surfaceBuildTotal = static_cast<size_t>(pixelMaxX - pixelMinX + 1) * static_cast<size_t>(pixelMaxY - pixelMinY + 1);
		m_surfaceBuildNormal = buildNormal;
		m_surfaceBuildPOMHeight = buildPOMHeight;
		if (m_surfaceBuildTotal == 0u) m_surfaceBuildActive = false;
		return true;
	}

	// 出力サイズが変わった合成先を作り直す (Base=白、Normal=平ら、Height=0)。作り直したら全面を再合成する。
	void TerrainSurface::EnsureBlendedPixelBuffers(int outputWidth, int outputHeight, bool buildNormal, bool buildPOMHeight)
	{
		const size_t byteCount = static_cast<size_t>(outputWidth) * static_cast<size_t>(outputHeight) * 4u;
		if (m_blendedPixels.size() != byteCount || m_uploadedBlendWidth != outputWidth || m_uploadedBlendHeight != outputHeight)
		{
			m_blendedPixels.assign(byteCount, 255u);
			m_surfaceFullDirty = true;
		}
		if (buildNormal &&
			(m_blendedNormalPixels.size() != byteCount || m_uploadedNormalWidth != outputWidth || m_uploadedNormalHeight != outputHeight))
		{
			m_blendedNormalPixels.resize(byteCount);
			for (size_t i = 0; i < byteCount; i += 4u)
			{
				m_blendedNormalPixels[i + 0u] = 128u;
				m_blendedNormalPixels[i + 1u] = 128u;
				m_blendedNormalPixels[i + 2u] = 255u;
				m_blendedNormalPixels[i + 3u] = 255u;
			}
			m_surfaceFullDirty = true;
		}
		if (buildPOMHeight &&
			(m_blendedHeightPixels.size() != byteCount || m_uploadedHeightWidth != outputWidth || m_uploadedHeightHeight != outputHeight))
		{
			m_blendedHeightPixels.assign(byteCount, 0u);
			for (size_t i = 3u; i < byteCount; i += 4u) m_blendedHeightPixels[i] = 255u;
			m_surfaceFullDirty = true;
		}
	}

	// 合成へ寄与するLayerを1回だけ調べる。画素ごとの8Layer固定ループは、
	// 未使用Layerに対しても pow と4点バイリニア補間を実行してしまうため、
	// 広い地形（最大2048x2048=約419万画素）ではこれが合成時間の大半になる。
	void TerrainSurface::RefreshSurfaceActiveLayers(const cmp_TerrainRenderer& terrain)
	{
		constexpr int kLayerCount = cmp_TerrainRenderer::kTextureLayerCount;
		if (m_surfaceFullDirty || !m_surfaceUsedLayerMaskValid)
		{
			// 全面再合成のときだけ全セルを走査する。
			std::array<std::uint8_t, kLayerCount> usedBytes{};
			for (const auto& weights : terrain.cellLayerWeights)
			{
				for (int layer = 0; layer < kLayerCount; ++layer) usedBytes[static_cast<size_t>(layer)] |= weights[static_cast<size_t>(layer)];
			}
			m_surfaceUsedLayerMask = 0u;
			for (int layer = 0; layer < kLayerCount; ++layer)
			{
				if (usedBytes[static_cast<size_t>(layer)] != 0u) m_surfaceUsedLayerMask |= (1u << static_cast<unsigned int>(layer));
			}
			m_surfaceUsedLayerMaskValid = true;
		}
		else
		{
			// 部分更新では走査を省く。塗り先Layerだけ安全側で足しておく。
			m_surfaceUsedLayerMask |= (1u << static_cast<unsigned int>(std::clamp(terrain.paintLayer, 0, kLayerCount - 1)));
		}

		// 全重みが0の画素はLayer0へフォールバックするため、Layer0は常に必要。
		const std::uint32_t activeMask = m_surfaceUsedLayerMask | 1u;
		m_surfaceBuildActiveLayerCount = 0;
		for (int layer = 0; layer < kLayerCount; ++layer)
		{
			if ((activeMask & (1u << static_cast<unsigned int>(layer))) == 0u) continue;
			m_surfaceBuildActiveLayers[static_cast<size_t>(m_surfaceBuildActiveLayerCount)] = layer;
			++m_surfaceBuildActiveLayerCount;
		}
	}

	// pow用LUT。textureBlendSoftnessが変わったときだけ作り直す。
	void TerrainSurface::RefreshBlendCurve(const cmp_TerrainRenderer& terrain)
	{
		const float blendExponent = 1.0f / std::max(terrain.textureBlendSoftness, 0.05f);
		const size_t curveSize = static_cast<size_t>(kBlendCurveResolution) + 1u;
		if (m_surfaceBlendCurve.size() == curveSize && m_surfaceBlendCurveExponent == blendExponent) return;
		m_surfaceBlendCurve.resize(curveSize);
		for (int i = 0; i <= kBlendCurveResolution; ++i)
		{
			const float t = static_cast<float>(i) / static_cast<float>(kBlendCurveResolution);
			m_surfaceBlendCurve[static_cast<size_t>(i)] = std::pow(t, blendExponent);
		}
		m_surfaceBlendCurveExponent = blendExponent;
	}

	namespace
	{
		float Repeat01(float value)
		{
			value -= std::floor(value);
			return value < 0.0f ? value + 1.0f : value;
		}

		// 画像を繰り返しタイルとして双線形サンプリングする (0〜255 の RGB)。画像が無ければ白。
		void SampleTiledRgb(const TerrainSurface::CpuLayerImage& image, float u, float v,
			float& outR, float& outG, float& outB)
		{
			if (!image.valid || image.rgba.size() < 4u || image.width == 0 || image.height == 0)
			{
				outR = outG = outB = 255.0f;
				return;
			}

			u = Repeat01(u);
			v = Repeat01(v);
			const float fx = u * static_cast<float>(image.width);
			const float fy = v * static_cast<float>(image.height);
			const int x0 = static_cast<int>(std::floor(fx)) % static_cast<int>(image.width);
			const int y0 = static_cast<int>(std::floor(fy)) % static_cast<int>(image.height);
			const int x1 = (x0 + 1) % static_cast<int>(image.width);
			const int y1 = (y0 + 1) % static_cast<int>(image.height);
			const float tx = fx - std::floor(fx);
			const float ty = fy - std::floor(fy);

			auto component = [&](int x, int y, int channel) -> float
				{
					const size_t index = (static_cast<size_t>(y) * image.width + static_cast<size_t>(x)) * 4u + static_cast<size_t>(channel);
					return static_cast<float>(image.rgba[index]);
				};
			const float r0 = component(x0, y0, 0) * (1.0f - tx) + component(x1, y0, 0) * tx;
			const float r1 = component(x0, y1, 0) * (1.0f - tx) + component(x1, y1, 0) * tx;
			const float g0 = component(x0, y0, 1) * (1.0f - tx) + component(x1, y0, 1) * tx;
			const float g1 = component(x0, y1, 1) * (1.0f - tx) + component(x1, y1, 1) * tx;
			const float b0 = component(x0, y0, 2) * (1.0f - tx) + component(x1, y0, 2) * tx;
			const float b1 = component(x0, y1, 2) * (1.0f - tx) + component(x1, y1, 2) * tx;
			outR = r0 * (1.0f - ty) + r1 * ty;
			outG = g0 * (1.0f - ty) + g1 * ty;
			outB = b0 * (1.0f - ty) + b1 * ty;
		}

		// 正規化する。長さが無い (または壊れた) 法線は真上 (0,0,1) にする。
		void NormalizeOrUp(float& x, float& y, float& z)
		{
			const float lengthSq = x * x + y * y + z * z;
			if (!std::isfinite(lengthSq) || lengthSq <= 1.0e-8f)
			{
				x = 0.0f;
				y = 0.0f;
				z = 1.0f;
				return;
			}
			const float invLength = 1.0f / std::sqrt(lengthSq);
			x *= invLength;
			y *= invLength;
			z *= invLength;
		}

		std::uint8_t RoundToByte(float value)
		{
			return static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::lround(value)), 0, 255));
		}

		// [-1,1] を [0,255] へ詰める (法線マップの符号化)。
		std::uint8_t EncodeSignedUnit(float value)
		{
			return RoundToByte((std::clamp(value, -1.0f, 1.0f) * 0.5f + 0.5f) * 255.0f);
		}
	}

	// 1回の ContinueBlendedTextureBuild の間、全画素で共通の値。
	struct TerrainSurface::BlendBuildContext
	{
		const cmp_TerrainRenderer& terrain;
		int cellsX = 0;
		int cellsZ = 0;
		int outputWidth = 0;
		int outputHeight = 0;
		float halfX = 0.0f;
		float halfZ = 0.0f;
		// BeginBlendedTextureBuild で用意した寄与 Layer 一覧と pow 代替 LUT。
		int activeLayerCount = 1;
		const int* activeLayers = nullptr;
		const float* blendCurve = nullptr;
		float blendExponent = 1.0f;
	};

	bool TerrainSurface::ContinueBlendedTextureBuild(cmp_TerrainRenderer& terrain, size_t pixelBudget)
	{
		if (!m_surfaceBuildActive) return true;
		// 合成中に地形の塗りや解像度が変わったら、最初から作り直す。
		const auto [requiredWidth, requiredHeight] = GetActiveBlendedTextureDimensions(terrain);
		if (m_surfaceBuildRevision != terrain.surfaceRevision ||
			m_surfaceBuildOutputWidth != requiredWidth ||
			m_surfaceBuildOutputHeight != requiredHeight)
		{
			m_surfaceBuildActive = false;
			if (!BeginBlendedTextureBuild(terrain)) return false;
			if (!m_surfaceBuildActive) return true;
		}

		BlendBuildContext ctx{ terrain };
		ctx.cellsX = terrain.resolutionX - 1;
		ctx.cellsZ = terrain.resolutionZ - 1;
		ctx.outputWidth = m_surfaceBuildOutputWidth;
		ctx.outputHeight = m_surfaceBuildOutputHeight;
		if (!HasValidBlendOutputBuffers(ctx)) return false;
		ctx.halfX = terrain.sizeX * 0.5f;
		ctx.halfZ = terrain.sizeZ * 0.5f;
		ctx.activeLayerCount = std::clamp(m_surfaceBuildActiveLayerCount, 1, cmp_TerrainRenderer::kTextureLayerCount);
		ctx.activeLayers = m_surfaceBuildActiveLayers.data();
		const bool blendCurveReady = m_surfaceBlendCurve.size() == static_cast<size_t>(kBlendCurveResolution) + 1u;
		ctx.blendCurve = blendCurveReady ? m_surfaceBlendCurve.data() : nullptr;
		ctx.blendExponent = 1.0f / std::max(terrain.textureBlendSoftness, 0.05f);

		const size_t regionWidth = static_cast<size_t>(m_surfaceBuildPixelMaxX - m_surfaceBuildPixelMinX + 1);
		pixelBudget = std::max<size_t>(pixelBudget, 1u);
		const size_t endCursor = std::min(m_surfaceBuildCursor + pixelBudget, m_surfaceBuildTotal);
		const size_t startCursor = m_surfaceBuildCursor;
		const bool useTimeBudget =
			pixelBudget < ((std::numeric_limits<size_t>::max)() / 8u) &&
			!(terrain.runtimeEditorStrokeActive && m_surfaceBuildTotal <= 65536u);
		const auto buildStartTime = std::chrono::steady_clock::now();
		const double maxBuildSeconds = static_cast<double>(terrain.surfaceBuildTimeBudgetMs) * 0.001;

		for (; m_surfaceBuildCursor < endCursor; ++m_surfaceBuildCursor)
		{
			// 画素数だけではNormal/POM有無や元画像サイズによる処理差を吸収できない。
			// 256画素ごとに実時間も確認し、大きい地形の合成が1フレームを占有しないようにする。
			if (useTimeBudget &&
				m_surfaceBuildCursor > startCursor &&
				((m_surfaceBuildCursor - startCursor) & 255u) == 0u)
			{
				const double elapsedSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - buildStartTime).count();
				if (elapsedSeconds >= maxBuildSeconds)
					break;
			}

			const int px = m_surfaceBuildPixelMinX + static_cast<int>(m_surfaceBuildCursor % regionWidth);
			const int py = m_surfaceBuildPixelMinY + static_cast<int>(m_surfaceBuildCursor / regionWidth);
			BlendPixel(ctx, px, py);
		}

		if (m_surfaceBuildCursor >= m_surfaceBuildTotal)
			m_surfaceBuildActive = false;
		return true;
	}

	bool TerrainSurface::HasValidBlendOutputBuffers(const BlendBuildContext& ctx) const
	{
		if (ctx.cellsX <= 0 || ctx.cellsZ <= 0 || ctx.outputWidth <= 0 || ctx.outputHeight <= 0)
			return false;
		const size_t expectedPixelBytes = static_cast<size_t>(ctx.outputWidth) * static_cast<size_t>(ctx.outputHeight) * 4u;
		if (m_blendedPixels.size() != expectedPixelBytes) return false;
		if (m_surfaceBuildNormal && m_blendedNormalPixels.size() != expectedPixelBytes) return false;
		if (m_surfaceBuildPOMHeight && m_blendedHeightPixels.size() != expectedPixelBytes) return false;
		return true;
	}

	// 画素位置のセル格子座標 (gridX, gridZ) で、各 Layer の重みを求める。重みの合計を返す。
	float TerrainSurface::ComputePixelLayerWeights(const BlendBuildContext& ctx, float gridX, float gridZ,
		std::array<float, TerrainCommon::kTextureLayerCount>& weights) const
	{
		// 寄与Layerが1つなら normalizedWeight は必ず1.0になるので、重み計算を丸ごと飛ばす。
		if (ctx.activeLayerCount == 1)
		{
			weights[static_cast<size_t>(ctx.activeLayers[0])] = 1.0f;
			return 1.0f;
		}

		// 4隅のセル番号は画素ごとに1回だけ求める。
		// Layerごとにclamp/CellIndex/範囲判定を繰り返すと、1画素で32回同じ計算をすることになる。
		const cmp_TerrainRenderer& terrain = ctx.terrain;
		const size_t cellWeightCount = terrain.cellLayerWeights.size();
		auto cellWeights = [&](int cellX, int cellZ) -> const std::array<std::uint8_t, cmp_TerrainRenderer::kTextureLayerCount>*
			{
				cellX = std::clamp(cellX, 0, ctx.cellsX - 1);
				cellZ = std::clamp(cellZ, 0, ctx.cellsZ - 1);
				const size_t index = static_cast<size_t>(terrain.CellIndex(cellX, cellZ));
				if (index >= cellWeightCount) return nullptr;
				return &terrain.cellLayerWeights[index];
			};
		const int x0 = static_cast<int>(std::floor(gridX));
		const int z0 = static_cast<int>(std::floor(gridZ));
		const float wx1 = gridX - std::floor(gridX);
		const float wz1 = gridZ - std::floor(gridZ);
		const float wx0 = 1.0f - wx1;
		const float wz0 = 1.0f - wz1;
		const auto* const c00 = cellWeights(x0, z0);
		const auto* const c10 = cellWeights(x0 + 1, z0);
		const auto* const c01 = cellWeights(x0, z0 + 1);
		const auto* const c11 = cellWeights(x0 + 1, z0 + 1);
		constexpr float kInv255 = 1.0f / 255.0f;

		float totalWeight = 0.0f;
		for (int slot = 0; slot < ctx.activeLayerCount; ++slot)
		{
			const size_t layerIndex = static_cast<size_t>(ctx.activeLayers[slot]);
			// セルが範囲外のときの既定は、旧sampleWeightと同じくLayer0だけ1.0。
			const float fallback = layerIndex == 0 ? 1.0f : 0.0f;
			const float w00 = c00 ? static_cast<float>((*c00)[layerIndex]) * kInv255 : fallback;
			const float w10 = c10 ? static_cast<float>((*c10)[layerIndex]) * kInv255 : fallback;
			const float w01 = c01 ? static_cast<float>((*c01)[layerIndex]) * kInv255 : fallback;
			const float w11 = c11 ? static_cast<float>((*c11)[layerIndex]) * kInv255 : fallback;
			const float top = w00 * wx0 + w10 * wx1;
			const float bottom = w01 * wx0 + w11 * wx1;
			const float blended = top * wz0 + bottom * wz1;
			// 重み0のLayerはpow(0)=0で結果へ寄与しない。LUT参照ごと省く。
			if (blended <= 0.0f) continue;
			const float weight = ApplyBlendCurve(ctx, blended);
			weights[layerIndex] = weight;
			totalWeight += weight;
		}

		if (totalWeight <= 1.0e-6f)
		{
			weights.fill(0.0f);
			weights[0] = 1.0f;
			return 1.0f;
		}
		return totalWeight;
	}

	// 境目の柔らかさ。weight^(1/softness) を LUT の線形補間で求める (std::pow を毎画素呼ばない)。
	float TerrainSurface::ApplyBlendCurve(const BlendBuildContext& ctx, float weight)
	{
		weight = std::clamp(weight, 0.0f, 1.0f);
		if (!ctx.blendCurve) return std::pow(weight, ctx.blendExponent);
		const float scaled = weight * static_cast<float>(kBlendCurveResolution);
		const int index = std::clamp(static_cast<int>(scaled), 0, kBlendCurveResolution - 1);
		const float frac = scaled - static_cast<float>(index);
		const float lower = ctx.blendCurve[index];
		return lower + (ctx.blendCurve[index + 1] - lower) * frac;
	}

	// 1画素分、寄与する Layer の Base / Normal / Height を重みで混ぜて書き込む。
	void TerrainSurface::BlendPixel(const BlendBuildContext& ctx, int px, int py)
	{
		const cmp_TerrainRenderer& terrain = ctx.terrain;
		const float normalizedZ = (static_cast<float>(py) + 0.5f) / static_cast<float>(ctx.outputHeight);
		const float normalizedX = (static_cast<float>(px) + 0.5f) / static_cast<float>(ctx.outputWidth);
		const float localZ = normalizedZ * terrain.sizeZ - ctx.halfZ;
		const float localX = normalizedX * terrain.sizeX - ctx.halfX;
		const float gridZ = normalizedZ * static_cast<float>(ctx.cellsZ) - 0.5f;
		const float gridX = normalizedX * static_cast<float>(ctx.cellsX) - 0.5f;

		std::array<float, cmp_TerrainRenderer::kTextureLayerCount> weights{};
		const float invTotalWeight = 1.0f / ComputePixelLayerWeights(ctx, gridX, gridZ, weights);

		float resultR = 0.0f;
		float resultG = 0.0f;
		float resultB = 0.0f;
		float resultNormalX = 0.0f;
		float resultNormalY = 0.0f;
		float resultNormalZ = 0.0f;
		float resultHeight = 0.0f;
		for (int slot = 0; slot < ctx.activeLayerCount; ++slot)
		{
			const size_t layer = static_cast<size_t>(ctx.activeLayers[slot]);
			const float normalizedWeight = weights[layer] * invTotalWeight;
			if (normalizedWeight <= 1.0e-5f) continue;

			const auto& layerSettings = terrain.textureLayers[layer];
			const float tileSize = std::max(layerSettings.tileWorldSize, 0.05f);
			// Keep the legacy visual phase, but store its origin independently from sizeX/Z.
			// Enlarging or shrinking the terrain no longer moves the texture at existing positions.
			const float sampleU = (localX + terrain.textureTilingOffsetX) / tileSize;
			const float sampleV = (localZ + terrain.textureTilingOffsetZ) / tileSize;

			float sampleR = 255.0f;
			float sampleG = 255.0f;
			float sampleB = 255.0f;
			SampleTiledRgb(m_cpuLayerImages[layer], sampleU, sampleV, sampleR, sampleG, sampleB);
			resultR += sampleR * layerSettings.tint.x * normalizedWeight;
			resultG += sampleG * layerSettings.tint.y * normalizedWeight;
			resultB += sampleB * layerSettings.tint.z * normalizedWeight;

			if (m_surfaceBuildNormal)
			{
				float normalR = 128.0f;
				float normalG = 128.0f;
				float normalB = 255.0f;
				SampleTiledRgb(m_cpuLayerNormalImages[layer], sampleU, sampleV, normalR, normalG, normalB);
				float nx = normalR / 127.5f - 1.0f;
				float ny = normalG / 127.5f - 1.0f;
				float nz = normalB / 127.5f - 1.0f;
				NormalizeOrUp(nx, ny, nz);
				resultNormalX += nx * normalizedWeight;
				resultNormalY += ny * normalizedWeight;
				resultNormalZ += nz * normalizedWeight;
			}

			if (m_surfaceBuildPOMHeight)
			{
				float heightR = 0.0f;
				float heightG = 0.0f;
				float heightB = 0.0f;
				SampleTiledRgb(m_cpuLayerHeightImages[layer], sampleU, sampleV, heightR, heightG, heightB);
				resultHeight += ((heightR + heightG + heightB) / 3.0f) * normalizedWeight;
			}
		}

		const size_t destination = (static_cast<size_t>(py) * ctx.outputWidth + static_cast<size_t>(px)) * 4u;
		m_blendedPixels[destination + 0u] = RoundToByte(resultR);
		m_blendedPixels[destination + 1u] = RoundToByte(resultG);
		m_blendedPixels[destination + 2u] = RoundToByte(resultB);
		m_blendedPixels[destination + 3u] = 255u;

		if (m_surfaceBuildNormal)
		{
			NormalizeOrUp(resultNormalX, resultNormalY, resultNormalZ);
			m_blendedNormalPixels[destination + 0u] = EncodeSignedUnit(resultNormalX);
			m_blendedNormalPixels[destination + 1u] = EncodeSignedUnit(resultNormalY);
			m_blendedNormalPixels[destination + 2u] = EncodeSignedUnit(resultNormalZ);
			m_blendedNormalPixels[destination + 3u] = 255u;
		}

		if (m_surfaceBuildPOMHeight)
		{
			const std::uint8_t heightByte = RoundToByte(resultHeight);
			m_blendedHeightPixels[destination + 0u] = heightByte;
			m_blendedHeightPixels[destination + 1u] = heightByte;
			m_blendedHeightPixels[destination + 2u] = heightByte;
			m_blendedHeightPixels[destination + 3u] = 255u;
		}
	}

	bool TerrainSurface::BuildBlendedTexturePixels(cmp_TerrainRenderer& terrain)
{
		if (!BeginBlendedTextureBuild(terrain)) return false;
		while (m_surfaceBuildActive)
		{
			if (!ContinueBlendedTextureBuild(terrain, (std::numeric_limits<size_t>::max)() / 4u))
				return false;
		}
		return true;
	}

	void TerrainSurface::ApplyMaterialSettings(cmp_TerrainRenderer& terrain)
{
		auto data = terrain.GetModelDataShared();
		if (!data) return;
		auto& parts = data->GetMeshPartsMutable();
		if (parts.empty()) return;

		const bool directTiled =
			IsDirectTiledModeActive(terrain) &&
			m_directBaseAtlas &&
			m_directWeightMap0 &&
			m_directWeightMap1;
		const bool usePOM =
			!directTiled &&
			terrain.enablePOM &&
			m_hasHeightTexture &&
			m_blendedHeightTexture != nullptr;
		const DirectX::XMFLOAT2 legacyDetailScale{
			1.0f / std::max(terrain.sizeX, 0.001f),
			1.0f / std::max(terrain.sizeZ, 0.001f) };

		std::array<float, cmp_TerrainRenderer::kTextureLayerCount> inverseTileSize{};
		for (int layer = 0; layer < cmp_TerrainRenderer::kTextureLayerCount; ++layer)
		{
			inverseTileSize[static_cast<size_t>(layer)] =
				1.0f / std::max(terrain.textureLayers[static_cast<size_t>(layer)].tileWorldSize, 0.05f);
		}

		for (auto& part : parts)
		{
			auto& material = part.material;
			material.SetBaseColorFactor({ 1.0f, 1.0f, 1.0f, 1.0f });
			material.SetMetallic(0.0f);
			material.SetRoughness(0.92f);
			material.SetNormalMapStrength(directTiled ? terrain.directTileNormalStrength : 1.0f);
			material.SetTextureUvRegion({ 0.0f, 0.0f }, { 1.0f, 1.0f });
			material.SetTextureUvRepeat(false, 1u, 1u);

			if (directTiled)
			{
				material.SetBaseColorTexture(m_directBaseAtlas.get());
				material.SetNormalTexture(
					m_hasNormalTexture && m_directNormalAtlas
						? m_directNormalAtlas.get()
						: nullptr);
				material.SetHeightTexture(nullptr);
				// 既存のPBR用2スロットをTerrain Weight Mapとして使う。
				// Lit_PSはdetailUvMode=7のときだけWeightとして解釈するため、他モデルへ影響しない。
				material.SetMetallicRoughnessTexture(m_directWeightMap0.get());
				material.SetOcclusionTexture(m_directWeightMap1.get());
				material.SetEmissiveTexture(nullptr);
				material.EnableParallaxOcclusion(false);

				// StandardShaderの既存ObjectData枠へ8レイヤー分の逆Tile Sizeと位相を格納する。
				// Shader構造体のstrideやRoot Signatureを増やさないため、既存モデルの互換性を保つ。
				material.SetDetailUvMapMode(7u);
				material.SetDetailUvClampToEdge(false);
				material.SetDetailUvTransform(
					{ inverseTileSize[0], inverseTileSize[1] },
					{ inverseTileSize[2], inverseTileSize[3] },
					{ inverseTileSize[4], inverseTileSize[5] });
				material.SetParallaxHeightScale(inverseTileSize[6]);
				material.SetParallaxLayerRange(inverseTileSize[7], terrain.textureTilingOffsetX);
				material.SetParallaxMaxTexCoordOffset(terrain.textureTilingOffsetZ);
				// Direct Terrainではclearcoatを使わず、Shader側でBorder Softnessとして読む。
				material.SetClearcoat(terrain.textureBlendSoftness);
			}
			else
			{
				material.SetBaseColorTexture(m_blendedTexture.get());
				material.SetNormalTexture(
					m_hasNormalTexture && m_blendedNormalTexture
						? m_blendedNormalTexture.get()
						: nullptr);
				material.SetHeightTexture(
					usePOM ? m_blendedHeightTexture.get() : nullptr);
				material.SetMetallicRoughnessTexture(nullptr);
				material.SetOcclusionTexture(nullptr);
				material.SetEmissiveTexture(nullptr);
				material.SetParallaxHeightScale(terrain.pomHeightScale);
				material.SetParallaxLayerRange(terrain.pomMinLayers, terrain.pomMaxLayers);
				material.SetParallaxMaxTexCoordOffset(terrain.pomMaxTexCoordOffset);
				material.EnableParallaxOcclusion(usePOM);
				material.SetDetailUvMapMode(6u);
				material.SetDetailUvClampToEdge(true);
				material.SetDetailUvTransform(
					legacyDetailScale,
					{ 0.5f, 0.5f },
					{ 0.0f, 0.0f });
				material.SetClearcoat(0.0f);
			}
		}
	}

	namespace
	{
		// 合成結果1種類 (Base / Normal / Height) の GPU テクスチャと、差し替えで外した古いもの。
		struct BlendedTextureSlot
		{
			std::shared_ptr<Texture>& texture;
			std::vector<std::shared_ptr<Texture>>& retired;
			int& uploadedWidth;
			int& uploadedHeight;
		};

		// 描画中のフレームが参照しているかもしれないので、外したテクスチャは少しの間だけ持っておく。
		void RetireBlendedTexture(BlendedTextureSlot& slot)
		{
			slot.retired.push_back(slot.texture);
			constexpr size_t kRetiredTextureKeepCount = 3;
			while (slot.retired.size() > kRetiredTextureKeepCount) slot.retired.erase(slot.retired.begin());
		}

		// 同じ大きさのテクスチャがあれば変わった範囲だけ書き換え、無ければ作り直す。
		bool UploadBlendedTexture(BlendedTextureSlot slot, const std::vector<std::uint8_t>& pixels, int width, int height,
			int minX, int minY, int maxX, int maxY, Texture::ColorSpace colorSpace)
		{
			if (slot.texture && slot.uploadedWidth == width && slot.uploadedHeight == height &&
				UpdateTextureRgba8RegionInPlace(*slot.texture, pixels.data(),
					static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), minX, minY, maxX, maxY))
			{
				return true;
			}
			auto candidate = std::make_shared<Texture>();
			if (!candidate->CreateFromRGBA8(pixels.data(), static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), colorSpace)) return false;
			if (slot.texture) RetireBlendedTexture(slot);
			slot.texture = std::move(candidate);
			slot.uploadedWidth = width;
			slot.uploadedHeight = height;
			return true;
		}

		// 使わなくなった合成結果 (Normal / Height を外した時など) を片付ける。
		void ReleaseBlendedTexture(BlendedTextureSlot slot)
		{
			if (!slot.texture) return;
			RetireBlendedTexture(slot);
			slot.texture.reset();
			slot.uploadedWidth = 0;
			slot.uploadedHeight = 0;
		}
	}

	bool TerrainSurface::UploadBlendedTexturePixels(cmp_TerrainRenderer& terrain)
	{
		const auto [outputWidth, outputHeight] = GetActiveBlendedTextureDimensions(terrain);
		const size_t expected = static_cast<size_t>(outputWidth) * static_cast<size_t>(outputHeight) * 4u;
		if (m_blendedPixels.size() != expected) return false;
		if (m_surfaceBuildOutputWidth != outputWidth || m_surfaceBuildOutputHeight != outputHeight) return false;

		const int minX = std::clamp(m_surfaceBuildPixelMinX, 0, outputWidth - 1);
		const int minY = std::clamp(m_surfaceBuildPixelMinY, 0, outputHeight - 1);
		const int maxX = std::clamp(m_surfaceBuildPixelMaxX, 0, outputWidth - 1);
		const int maxY = std::clamp(m_surfaceBuildPixelMaxY, 0, outputHeight - 1);

		const BlendedTextureSlot base{ m_blendedTexture, m_retiredBlendTextures, m_uploadedBlendWidth, m_uploadedBlendHeight };
		const BlendedTextureSlot normal{ m_blendedNormalTexture, m_retiredNormalTextures, m_uploadedNormalWidth, m_uploadedNormalHeight };
		const BlendedTextureSlot height{ m_blendedHeightTexture, m_retiredHeightTextures, m_uploadedHeightWidth, m_uploadedHeightHeight };

		if (!UploadBlendedTexture(base, m_blendedPixels, outputWidth, outputHeight, minX, minY, maxX, maxY, Texture::ColorSpace::SRGB)) return false;

		if (m_hasNormalTexture)
		{
			if (m_blendedNormalPixels.size() != expected) return false;
			if (!UploadBlendedTexture(normal, m_blendedNormalPixels, outputWidth, outputHeight, minX, minY, maxX, maxY, Texture::ColorSpace::Linear)) return false;
		}
		else
		{
			ReleaseBlendedTexture(normal);
		}

		if (terrain.enablePOM && m_hasHeightTexture)
		{
			if (m_blendedHeightPixels.size() != expected) return false;
			if (!UploadBlendedTexture(height, m_blendedHeightPixels, outputWidth, outputHeight, minX, minY, maxX, maxY, Texture::ColorSpace::Linear)) return false;
		}
		else
		{
			ReleaseBlendedTexture(height);
		}

		ApplyMaterialSettings(terrain);
		return true;
	}

	bool TerrainSurface::Flush(cmp_TerrainRenderer& terrain, bool force)
{
		terrain.SanitizeSettings();
		if (!terrain.HasExpectedDataSize()) terrain.EnsureDataSize(true);
		if (m_textureDirty) ReloadLayerTextures(terrain);
		if (IsDirectTiledModeActive(terrain))
			return FlushDirectTiledSurface(terrain, force);
		const bool normalReady =
			!m_hasNormalTexture || m_blendedNormalTexture != nullptr;
		const bool heightReady =
			!terrain.enablePOM || !m_hasHeightTexture || m_blendedHeightTexture != nullptr;
		if (!m_surfaceDirty && !m_surfaceBuildActive &&
			m_surfaceBuildTotal == 0u && m_blendedTexture && normalReady && heightReady)
		{
			ApplyMaterialSettings(terrain);
			return true;
		}

		const bool completedBuild =
			!m_surfaceBuildActive &&
			m_surfaceBuildTotal > 0u &&
			m_surfaceBuildCursor >= m_surfaceBuildTotal &&
			m_surfaceBuildRevision == terrain.surfaceRevision;
		if (!completedBuild)
		{
			if (!m_surfaceBuildActive || m_surfaceBuildRevision != terrain.surfaceRevision)
			{
				if (!BeginBlendedTextureBuild(terrain))
				{
					terrain.runtimeStatus = "Could not begin the incremental terrain texture composition.";
					return false;
				}
			}

			size_t budget = force
				? ((std::numeric_limits<size_t>::max)() / 4u)
				: static_cast<size_t>(std::max(terrain.surfaceBuildPixelBudget, 4096));
			// A brush edit normally dirties only a small rectangle. Finish that rectangle in the
			// next safe update so a new stroke sample cannot invalidate an unfinished preview.
			// Full-terrain rebuilds remain incremental to avoid a long editor stall.
			if (!force && terrain.runtimeEditorStrokeActive &&
				m_surfaceBuildTotal <= 262144u)
			{
				// At the normal 256/512 preview sizes, complete the pending region in one frame.
				// This also prevents a just-started full refresh from being invalidated repeatedly
				// by every new paint sample, which previously made the visible paint trail lag behind.
				budget = std::max(budget, m_surfaceBuildTotal);
			}
			do
			{
				if (!ContinueBlendedTextureBuild(terrain, budget))
				{
					terrain.runtimeStatus = "Could not compose the blended terrain texture.";
					return false;
				}
			} while (force && m_surfaceBuildActive);

			if (m_surfaceBuildActive)
			{
				const float progress = m_surfaceBuildTotal > 0u
					? static_cast<float>(m_surfaceBuildCursor) /
					  static_cast<float>(m_surfaceBuildTotal)
					: 1.0f;
				terrain.runtimeStatus = "Terrain texture is updating over multiple frames (" +
					std::to_string(static_cast<int>(progress * 100.0f)) + "%).";
				return true;
			}
		}

		// 新しい編集が合成途中に入った場合、古い結果はアップロードせず次フレームから再開する。
		if (m_surfaceBuildRevision != terrain.surfaceRevision)
			return true;

		auto& deviceManager = Dx12Device::Instance();
		if (deviceManager.IsFrameCommandListOpen())
		{
			terrain.runtimeStatus = "Terrain texture composition finished. GPU upload is deferred to the next safe frame.";
			return true;
		}

		if (!UploadBlendedTexturePixels(terrain))
		{
			terrain.runtimeStatus = "Blended terrain texture upload was deferred. It will retry next frame.";
			return m_blendedTexture != nullptr;
		}

		m_surfaceDirty = false;
		m_surfaceFullDirty = false;
		m_surfaceFlushCountdown = terrain.GetEffectiveSurfacePreviewInterval();
		ResetDirtyBounds();
		m_surfaceBuildCursor = 0u;
		m_surfaceBuildTotal = 0u;
		terrain.runtimeStatus =
			"Terrain texture updated incrementally without blocking the editor.";
		return true;
	}

	// ---- 描画前の準備・毎フレームの更新 ----

	bool TerrainSurface::EnsureReady(cmp_TerrainRenderer& terrain)
	{
		if (m_textureDirty) ReloadLayerTextures(terrain);

		// Scene 切替直後の Texture 未設定の地形を描くと、そのフレームだけ白いマテリアルが見える。
		// 安全な初期プレビューが間に合わない (GPU 転送前の) フレームは、地形を1フレームだけ描かない。
		if (IsDirectTiledModeActive(terrain))
		{
			return m_directBaseAtlas && m_directWeightMap0 && m_directWeightMap1 &&
				(!m_hasNormalTexture || m_directNormalAtlas);
		}
		if (!m_blendedTexture)
			BuildInitialBlendedTexturePreview(terrain);
		return m_blendedTexture != nullptr;
	}

	void TerrainSurface::EnsureInitialPreview(cmp_TerrainRenderer& terrain)
	{
		if (!terrain.useDirectTiledLayers && !m_blendedTexture && !m_initialSurfacePreviewAttempted)
			BuildInitialBlendedTexturePreview(terrain);
	}

	void TerrainSurface::AdvanceTimers(float deltaTime)
	{
		m_surfaceFlushCountdown = std::max(0.0f, m_surfaceFlushCountdown - deltaTime);
	}

	bool TerrainSurface::TickFlush(cmp_TerrainRenderer& terrain, bool force)
	{
		if (!HasPendingWork()) return true;

		// 大きな地表をブラシ中に合成し続けると操作が重くなるので、ストローク中は止める。
		// ストローク直後も少し待ち、連続した操作の合間に合成が割り込まないようにする。
		const auto dimensions = CalculateBlendedTextureDimensions(terrain);
		const size_t pixelCount =
			static_cast<size_t>(std::max(dimensions.first, 1)) *
			static_cast<size_t>(std::max(dimensions.second, 1));
		const bool strokeActive = terrain.runtimeEditorStrokeActive;
		const bool pauseLargeSurfaceBuildDuringStroke = !force && strokeActive && pixelCount >= 250000u;
		const bool waitForSurfaceIdle = !force && !strokeActive && terrain.runtimeSurfaceResumeCountdown > 0.0f;
		if (pauseLargeSurfaceBuildDuringStroke || waitForSurfaceIdle) return true;
		if (!force && !m_surfaceBuildActive && strokeActive && m_surfaceFlushCountdown > 0.0f) return true;

		const bool ok = Flush(terrain, force);
		if (!m_surfaceBuildActive)
			m_surfaceFlushCountdown = terrain.GetEffectiveSurfacePreviewInterval();
		return ok;
	}

	void TerrainSurface::OnTerrainDataReloaded(const cmp_TerrainRenderer& terrain, bool reloadSourceImages)
	{
		m_surfaceFullDirty = true;
		ResetDirtyBounds();
		m_surfaceFlushCountdown = 0.0f;
		m_surfaceBuildActive = false;
		m_surfaceBuildRevision = 0;
		m_surfaceBuildOutputWidth = 0;
		m_surfaceBuildOutputHeight = 0;
		m_surfaceBuildCursor = 0u;
		m_surfaceBuildTotal = 0u;
		m_surfaceBuildNormal = false;
		m_surfaceBuildPOMHeight = false;
		m_surfaceDimensionOverrideWidth = 0;
		m_surfaceDimensionOverrideHeight = 0;
		m_initialSurfacePreviewAttempted = m_blendedTexture != nullptr;
		m_hasNormalTexture = HasAnyNormalTextureConfigured(terrain);
		m_hasHeightTexture = HasAnyHeightTextureConfigured(terrain);
		m_textureDirty = reloadSourceImages;
		m_directAtlasDirty = true;
		m_directWeightsDirty = true;
		m_directAtlasPixelsReady = false;
		m_directWeightPixelsReady = false;
		m_surfaceDirty = true;
	}

	bool TerrainSurface::GetBuildProgress(float& outProgress) const
	{
		if (!m_surfaceBuildActive || m_surfaceBuildTotal == 0u) return false;
		outProgress = std::clamp(static_cast<float>(m_surfaceBuildCursor) / static_cast<float>(m_surfaceBuildTotal), 0.0f, 1.0f);
		return true;
	}

	bool TerrainSurface::AreSourceImagesCached() const
	{
		auto ready = [](const CpuLayerImage& image) { return image.valid && !image.rgba.empty(); };
		return std::all_of(m_cpuLayerImages.begin(), m_cpuLayerImages.end(), ready) &&
			std::all_of(m_cpuLayerNormalImages.begin(), m_cpuLayerNormalImages.end(), ready) &&
			std::all_of(m_cpuLayerHeightImages.begin(), m_cpuLayerHeightImages.end(), ready);
	}

	// ---- 破棄 ----

	void TerrainSurface::CancelPendingWork()
	{
		m_surfaceBuildActive = false;
		m_surfaceBuildCursor = 0u;
		m_surfaceBuildTotal = 0u;
		m_surfaceBuildNormal = false;
		m_surfaceBuildPOMHeight = false;
		m_surfaceDimensionOverrideWidth = 0;
		m_surfaceDimensionOverrideHeight = 0;
		m_initialSurfacePreviewAttempted = false;
		m_surfaceDirty = false;
		m_textureDirty = false;
	}

	void TerrainSurface::ReleaseCpuBuffers()
	{
		// 元画像を CPU へ展開した RGBA は Base/Normal/Height で最大24枚になり得る。
		// 削除フレームでまとめて解放せず、後続フレームへ分散させる。
		auto& device = Dx12Device::Instance();
		for (auto* images : { &m_cpuLayerImages, &m_cpuLayerNormalImages, &m_cpuLayerHeightImages })
		{
			for (auto& image : *images)
			{
				device.DeferCpuByteBuffer(std::move(image.rgba), 1);
				image.width = 1;
				image.height = 1;
				image.valid = false;
			}
		}
		device.DeferCpuByteBuffer(std::move(m_blendedPixels), 1);
		device.DeferCpuByteBuffer(std::move(m_blendedNormalPixels), 1);
		device.DeferCpuByteBuffer(std::move(m_blendedHeightPixels), 1);
		device.DeferCpuByteBuffer(std::move(m_directBaseAtlasPixels), 1);
		device.DeferCpuByteBuffer(std::move(m_directNormalAtlasPixels), 1);
		device.DeferCpuByteBuffer(std::move(m_directWeightPixels0), 1);
		device.DeferCpuByteBuffer(std::move(m_directWeightPixels1), 1);

		m_uploadedBlendWidth = 0;
		m_uploadedBlendHeight = 0;
		m_uploadedNormalWidth = 0;
		m_uploadedNormalHeight = 0;
		m_uploadedHeightWidth = 0;
		m_uploadedHeightHeight = 0;
		m_hasNormalTexture = false;
		m_hasHeightTexture = false;
		m_directAtlasWidth = 0;
		m_directAtlasHeight = 0;
		m_directWeightWidth = 0;
		m_directWeightHeight = 0;
		m_directAtlasDirty = true;
		m_directWeightsDirty = true;
		m_directAtlasPixelsReady = false;
		m_directWeightPixelsReady = false;
	}
}
