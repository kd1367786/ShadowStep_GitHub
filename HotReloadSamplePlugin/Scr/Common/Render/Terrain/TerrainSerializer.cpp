#include "Pch.h"
#include "Scr/Common/Render/Terrain/TerrainSerializer.h"

#include "Scr/Common/Render/Terrain/cmp_TerrainRenderer.h"
#include "Scr/Common/Render/Terrain/TerrainCommon.h"
#include "Framework/Core/StringUtil.h"
#include "Framework/Asset/AssetMeta.h"
#include "Framework/Platform/Win32PathUtils.h"

using namespace TerrainCommon;

namespace
{
	bool EnsureParentDirectory(const std::filesystem::path& path)
	{
		std::error_code ec;
		const auto parent = path.parent_path();
		if (parent.empty()) return true;
		std::filesystem::create_directories(parent, ec);
		return !ec;
	}

	DirectX::XMFLOAT4 ReadColor4(const Json& value, const DirectX::XMFLOAT4& fallback)
	{
		if (!value.is_array() || value.size() < 4) return fallback;
		try
		{
			return {
				value[0].get<float>(), value[1].get<float>(),
				value[2].get<float>(), value[3].get<float>()
			};
		}
		catch (...)
		{
			return fallback;
		}
	}


	std::string EncodeBase64Impl(const std::uint8_t* data, size_t size)
	{
		static constexpr char table[] =
			"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
		if (!data || size == 0) return {};
		std::string out;
		out.reserve(((size + 2u) / 3u) * 4u);
		for (size_t i = 0; i < size; i += 3u)
		{
			const std::uint32_t a = data[i];
			const std::uint32_t b = (i + 1u < size) ? data[i + 1u] : 0u;
			const std::uint32_t c = (i + 2u < size) ? data[i + 2u] : 0u;
			const std::uint32_t triple = (a << 16u) | (b << 8u) | c;
			out.push_back(table[(triple >> 18u) & 63u]);
			out.push_back(table[(triple >> 12u) & 63u]);
			out.push_back(i + 1u < size ? table[(triple >> 6u) & 63u] : '=');
			out.push_back(i + 2u < size ? table[triple & 63u] : '=');
		}
		return out;
	}

	bool DecodeBase64(const std::string& text, std::vector<std::uint8_t>& out)
	{
		static std::array<int, 256> reverse = []
		{
			std::array<int, 256> values{};
			values.fill(-1);
			const char* table = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
			for (int i = 0; i < 64; ++i)
				values[static_cast<unsigned char>(table[i])] = i;
			return values;
		}();

		out.clear();
		if (text.empty()) return true;
		if ((text.size() & 3u) != 0u) return false;
		out.reserve((text.size() / 4u) * 3u);
		for (size_t i = 0; i < text.size(); i += 4u)
		{
			const unsigned char c0 = static_cast<unsigned char>(text[i]);
			const unsigned char c1 = static_cast<unsigned char>(text[i + 1u]);
			const unsigned char c2 = static_cast<unsigned char>(text[i + 2u]);
			const unsigned char c3 = static_cast<unsigned char>(text[i + 3u]);
			if (reverse[c0] < 0 || reverse[c1] < 0) return false;
			const int v2 = c2 == '=' ? 0 : reverse[c2];
			const int v3 = c3 == '=' ? 0 : reverse[c3];
			if (v2 < 0 || v3 < 0) return false;
			const std::uint32_t triple =
				(static_cast<std::uint32_t>(reverse[c0]) << 18u) |
				(static_cast<std::uint32_t>(reverse[c1]) << 12u) |
				(static_cast<std::uint32_t>(v2) << 6u) |
				static_cast<std::uint32_t>(v3);
			out.push_back(static_cast<std::uint8_t>((triple >> 16u) & 0xffu));
			if (c2 != '=') out.push_back(static_cast<std::uint8_t>((triple >> 8u) & 0xffu));
			if (c3 != '=') out.push_back(static_cast<std::uint8_t>(triple & 0xffu));
		}
		return true;
	}

	// Compact terrain data is one of the largest fields in StageSelect2/World2.  Parsed JSON can
	// be process-cached, but decoding the same ~MB Base64 strings on every scene transition still
	// burns CPU and allocates large temporary buffers. Cache the decoded byte payload instead.
	struct TerrainDecodedPayload
	{
		size_t heightCount = 0;
		size_t weightCount = 0;
		std::vector<std::uint8_t> heightBytes;
		std::vector<std::uint8_t> weightBytes;
	};

	std::mutex g_terrainDecodedCacheMutex;
	std::unordered_map<std::uint64_t, std::shared_ptr<const TerrainDecodedPayload>> g_terrainDecodedCache;

	std::uint64_t HashTerrainText(std::uint64_t hash, const std::string& text)
	{
		constexpr std::uint64_t kPrime = 1099511628211ull;
		for (const unsigned char c : text)
		{
			hash ^= static_cast<std::uint64_t>(c);
			hash *= kPrime;
		}
		hash ^= static_cast<std::uint64_t>(text.size());
		hash *= kPrime;
		return hash;
	}

	std::uint64_t MakeTerrainDecodedCacheKey(
		const std::string& heightBase64,
		const std::string& weightBase64,
		size_t heightCount,
		size_t weightCount)
	{
		constexpr std::uint64_t kOffset = 1469598103934665603ull;
		constexpr std::uint64_t kPrime = 1099511628211ull;
		std::uint64_t hash = HashTerrainText(kOffset, heightBase64);
		hash ^= static_cast<std::uint64_t>(heightCount);
		hash *= kPrime;
		hash = HashTerrainText(hash, weightBase64);
		hash ^= static_cast<std::uint64_t>(weightCount);
		hash *= kPrime;
		return hash;
	}

	std::filesystem::path TerrainDecodedDiskCachePath(std::uint64_t key)
	{
		char name[40]{};
		std::snprintf(name, sizeof(name), "%016llx.terrainbin", static_cast<unsigned long long>(key));
		return std::filesystem::path("AssetCache") / "TerrainDecodedCache" / name;
	}

	std::shared_ptr<const TerrainDecodedPayload> TryLoadTerrainDecodedDiskCache(
		std::uint64_t key,
		size_t expectedHeightCount,
		size_t expectedWeightCount,
		size_t weightStride)
	{
		constexpr std::uint32_t kMagic = 0x4E525254u; // "TRRN"
		constexpr std::uint32_t kVersion = 1u;
		const auto path = TerrainDecodedDiskCachePath(key);
		std::ifstream f(path, std::ios::binary);
		if (!f.is_open()) return {};

		std::uint32_t magic = 0, version = 0;
		std::uint64_t heightCount = 0, weightCount = 0, storedStride = 0;
		std::uint64_t heightBytes = 0, weightBytes = 0;
		f.read(reinterpret_cast<char*>(&magic), sizeof(magic));
		f.read(reinterpret_cast<char*>(&version), sizeof(version));
		f.read(reinterpret_cast<char*>(&heightCount), sizeof(heightCount));
		f.read(reinterpret_cast<char*>(&weightCount), sizeof(weightCount));
		f.read(reinterpret_cast<char*>(&storedStride), sizeof(storedStride));
		f.read(reinterpret_cast<char*>(&heightBytes), sizeof(heightBytes));
		f.read(reinterpret_cast<char*>(&weightBytes), sizeof(weightBytes));
		if (!f.good() || magic != kMagic || version != kVersion ||
			heightCount != expectedHeightCount || weightCount != expectedWeightCount || storedStride != weightStride ||
			heightBytes != expectedHeightCount * sizeof(float) || weightBytes != expectedWeightCount * weightStride ||
			heightBytes > 256ull * 1024ull * 1024ull || weightBytes > 256ull * 1024ull * 1024ull)
		{
			return {};
		}

		auto decoded = std::make_shared<TerrainDecodedPayload>();
		decoded->heightCount = expectedHeightCount;
		decoded->weightCount = expectedWeightCount;
		decoded->heightBytes.resize(static_cast<size_t>(heightBytes));
		decoded->weightBytes.resize(static_cast<size_t>(weightBytes));
		if (!decoded->heightBytes.empty())
			f.read(reinterpret_cast<char*>(decoded->heightBytes.data()), static_cast<std::streamsize>(decoded->heightBytes.size()));
		if (!decoded->weightBytes.empty())
			f.read(reinterpret_cast<char*>(decoded->weightBytes.data()), static_cast<std::streamsize>(decoded->weightBytes.size()));
		if (!f) return {};
		return decoded;
	}


	std::filesystem::path MakeTerrainUtf8Path(const std::string& text)
	{
		std::u8string utf8;
		utf8.reserve(text.size());
		for (const unsigned char c : text) utf8.push_back(static_cast<char8_t>(c));
		return std::filesystem::path(utf8);
	}

	std::shared_ptr<const TerrainDecodedPayload> TryLoadCompiledTerrainRawSidecar(
		const std::string& pathText,
		size_t expectedHeightCount,
		size_t expectedWeightCount,
		size_t weightStride)
	{
		constexpr std::uint32_t kMagic = 0x32524354u; // "TCR2"
		constexpr std::uint32_t kVersion = 1u;
		if (pathText.empty()) return {};
		std::ifstream f(MakeTerrainUtf8Path(pathText), std::ios::binary);
		if (!f.is_open()) return {};
		std::uint32_t magic = 0, version = 0;
		std::uint64_t heightCount = 0, weightCount = 0, heightBytes = 0, weightBytes = 0;
		f.read(reinterpret_cast<char*>(&magic), sizeof(magic));
		f.read(reinterpret_cast<char*>(&version), sizeof(version));
		f.read(reinterpret_cast<char*>(&heightCount), sizeof(heightCount));
		f.read(reinterpret_cast<char*>(&weightCount), sizeof(weightCount));
		f.read(reinterpret_cast<char*>(&heightBytes), sizeof(heightBytes));
		f.read(reinterpret_cast<char*>(&weightBytes), sizeof(weightBytes));
		if (!f.good() || magic != kMagic || version != kVersion ||
			heightCount != expectedHeightCount || weightCount != expectedWeightCount ||
			heightBytes != expectedHeightCount * sizeof(float) ||
			weightBytes != expectedWeightCount * weightStride ||
			heightBytes > 256ull * 1024ull * 1024ull || weightBytes > 256ull * 1024ull * 1024ull)
		{
			return {};
		}
		auto decoded = std::make_shared<TerrainDecodedPayload>();
		decoded->heightCount = expectedHeightCount;
		decoded->weightCount = expectedWeightCount;
		decoded->heightBytes.resize(static_cast<size_t>(heightBytes));
		decoded->weightBytes.resize(static_cast<size_t>(weightBytes));
		if (!decoded->heightBytes.empty())
			f.read(reinterpret_cast<char*>(decoded->heightBytes.data()), static_cast<std::streamsize>(decoded->heightBytes.size()));
		if (!decoded->weightBytes.empty())
			f.read(reinterpret_cast<char*>(decoded->weightBytes.data()), static_cast<std::streamsize>(decoded->weightBytes.size()));
		if (!f) return {};
		return decoded;
	}

	void StoreTerrainDecodedDiskCache(
		std::uint64_t key,
		const TerrainDecodedPayload& decoded,
		size_t weightStride)
	{
		constexpr std::uint32_t kMagic = 0x4E525254u;
		constexpr std::uint32_t kVersion = 1u;
		const auto path = TerrainDecodedDiskCachePath(key);
		std::error_code ec;
		std::filesystem::create_directories(path.parent_path(), ec);
		if (ec) return;
		auto tmp = path;
		tmp += ".tmp";
		std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
		if (!f.is_open()) return;

		const std::uint64_t heightCount = static_cast<std::uint64_t>(decoded.heightCount);
		const std::uint64_t weightCount = static_cast<std::uint64_t>(decoded.weightCount);
		const std::uint64_t stride = static_cast<std::uint64_t>(weightStride);
		const std::uint64_t heightBytes = static_cast<std::uint64_t>(decoded.heightBytes.size());
		const std::uint64_t weightBytes = static_cast<std::uint64_t>(decoded.weightBytes.size());
		f.write(reinterpret_cast<const char*>(&kMagic), sizeof(kMagic));
		f.write(reinterpret_cast<const char*>(&kVersion), sizeof(kVersion));
		f.write(reinterpret_cast<const char*>(&heightCount), sizeof(heightCount));
		f.write(reinterpret_cast<const char*>(&weightCount), sizeof(weightCount));
		f.write(reinterpret_cast<const char*>(&stride), sizeof(stride));
		f.write(reinterpret_cast<const char*>(&heightBytes), sizeof(heightBytes));
		f.write(reinterpret_cast<const char*>(&weightBytes), sizeof(weightBytes));
		if (!decoded.heightBytes.empty())
			f.write(reinterpret_cast<const char*>(decoded.heightBytes.data()), static_cast<std::streamsize>(decoded.heightBytes.size()));
		if (!decoded.weightBytes.empty())
			f.write(reinterpret_cast<const char*>(decoded.weightBytes.data()), static_cast<std::streamsize>(decoded.weightBytes.size()));
		f.flush();
		if (!f.good())
		{
			f.close();
			std::filesystem::remove(tmp, ec);
			return;
		}
		f.close();
		std::filesystem::remove(path, ec);
		ec.clear();
		std::filesystem::rename(tmp, path, ec);
		if (ec) std::filesystem::remove(tmp, ec);
	}

	std::shared_ptr<const TerrainDecodedPayload> GetOrDecodeTerrainPayload(
		const std::string& heightBase64,
		const std::string& weightBase64,
		size_t expectedHeightCount,
		size_t expectedWeightCount,
		size_t weightStride)
	{
		const std::uint64_t key = MakeTerrainDecodedCacheKey(
			heightBase64, weightBase64, expectedHeightCount, expectedWeightCount);
		{
			std::lock_guard<std::mutex> lock(g_terrainDecodedCacheMutex);
			auto it = g_terrainDecodedCache.find(key);
			if (it != g_terrainDecodedCache.end())
			{
				const auto& cached = it->second;
				if (cached && cached->heightCount == expectedHeightCount &&
					cached->weightCount == expectedWeightCount &&
					cached->heightBytes.size() == expectedHeightCount * sizeof(float) &&
					cached->weightBytes.size() == expectedWeightCount * weightStride)
				{
					return cached;
				}
				g_terrainDecodedCache.erase(it);
			}
		}

		if (auto diskCached = TryLoadTerrainDecodedDiskCache(
			key, expectedHeightCount, expectedWeightCount, weightStride))
		{
			std::lock_guard<std::mutex> lock(g_terrainDecodedCacheMutex);
			g_terrainDecodedCache[key] = diskCached;
			return diskCached;
		}

		auto decoded = std::make_shared<TerrainDecodedPayload>();
		decoded->heightCount = expectedHeightCount;
		decoded->weightCount = expectedWeightCount;
		if (!DecodeBase64(heightBase64, decoded->heightBytes) ||
			decoded->heightBytes.size() != expectedHeightCount * sizeof(float))
		{
			return {};
		}
		if (!DecodeBase64(weightBase64, decoded->weightBytes) ||
			decoded->weightBytes.size() != expectedWeightCount * weightStride)
		{
			return {};
		}

		StoreTerrainDecodedDiskCache(key, *decoded, weightStride);
		{
			std::lock_guard<std::mutex> lock(g_terrainDecodedCacheMutex);
			// Keep a strong reference: terrain payloads are only a few MB and this makes returning
			// to an already visited world deterministic even after its Scene object was destroyed.
			g_terrainDecodedCache[key] = decoded;
		}
		return decoded;
	}

}

namespace ECS
{
	std::string TerrainSerializer::EncodeBase64(const std::uint8_t* data, size_t size)
	{
		return EncodeBase64Impl(data, size);
	}

	bool TerrainSerializer::SaveHeightPng(const cmp_TerrainRenderer& terrain, const std::string& pathValue)
{
		if (terrain.heights.empty() || pathValue.empty()) return false;
		const std::filesystem::path path = Win32PathUtils::Utf8ToFsPath(pathValue);
		if (!EnsureParentDirectory(path)) return false;

		DirectX::ScratchImage image;
		if (FAILED(image.Initialize2D(DXGI_FORMAT_R16_UNORM,
			static_cast<size_t>(terrain.resolutionX), static_cast<size_t>(terrain.resolutionZ), 1, 1))) return false;
		const DirectX::Image* dst = image.GetImage(0, 0, 0);
		if (!dst || !dst->pixels) return false;

		const float range = std::max(0.0001f, terrain.maxHeight - terrain.minHeight);
		for (int z = 0; z < terrain.resolutionZ; ++z)
		{
			auto* row = reinterpret_cast<std::uint16_t*>(dst->pixels + static_cast<size_t>(z) * dst->rowPitch);
			for (int x = 0; x < terrain.resolutionX; ++x)
			{
				const float normalized = std::clamp((terrain.heights[terrain.HeightIndex(x, z)] - terrain.minHeight) / range, 0.0f, 1.0f);
				row[x] = static_cast<std::uint16_t>(std::lround(normalized * 65535.0f));
			}
		}
		// Let DirectXTex select the matching WIC pixel format from DXGI_FORMAT_R16_UNORM.
		// This avoids depending on WIC GUID declarations that are unavailable in some project setups.
		const bool saved = SUCCEEDED(DirectX::SaveToWICFile(*dst, DirectX::WIC_FLAGS_NONE,
			DirectX::GetWICCodec(DirectX::WIC_CODEC_PNG), path.c_str(), nullptr));
		if (saved) AssetMeta::EnsureMeta(path, AssetMeta::AssetType::Texture);
		return saved;
	}

	bool TerrainSerializer::LoadHeightPng(cmp_TerrainRenderer& terrain, const std::string& pathValue)
{
		if (pathValue.empty()) return false;
		const std::filesystem::path path = Win32PathUtils::Utf8ToFsPath(pathValue);
		AssetMeta::EnsureMeta(path, AssetMeta::AssetType::Texture);
		DirectX::TexMetadata metadata{};
		DirectX::ScratchImage source;
		if (FAILED(DirectX::LoadFromWICFile(path.c_str(), DirectX::WIC_FLAGS_IGNORE_SRGB, &metadata, source)))
		{
			terrain.runtimeStatus = "Height PNG could not be opened.";
			return false;
		}
		if (metadata.width != static_cast<size_t>(terrain.resolutionX) || metadata.height != static_cast<size_t>(terrain.resolutionZ))
		{
			terrain.runtimeStatus = "Height PNG size must match Resolution X x Resolution Z.";
			return false;
		}

		DirectX::ScratchImage converted;
		const DirectX::Image* image = source.GetImage(0, 0, 0);
		if (!image) return false;
		if (metadata.format != DXGI_FORMAT_R16_UNORM)
		{
			if (FAILED(DirectX::Convert(*image, DXGI_FORMAT_R16_UNORM,
				DirectX::TEX_FILTER_DEFAULT, DirectX::TEX_THRESHOLD_DEFAULT, converted)))
			{
				terrain.runtimeStatus = "Height PNG could not be converted to 16-bit grayscale.";
				return false;
			}
			image = converted.GetImage(0, 0, 0);
		}

		terrain.EnsureDataSize(false);
		const float range = terrain.maxHeight - terrain.minHeight;
		for (int z = 0; z < terrain.resolutionZ; ++z)
		{
			const auto* row = reinterpret_cast<const std::uint16_t*>(image->pixels + static_cast<size_t>(z) * image->rowPitch);
			for (int x = 0; x < terrain.resolutionX; ++x)
				terrain.heights[terrain.HeightIndex(x, z)] = terrain.minHeight + (static_cast<float>(row[x]) / 65535.0f) * range;
		}
		terrain.MarkGeometryDirty();
		terrain.NotifyColliderGeometryChanged();
		terrain.runtimeStatus = "Height PNG loaded. Terrain mesh rebuild was queued.";
		return true;
	}

	bool TerrainSerializer::SaveLayerPng(const cmp_TerrainRenderer& terrain, const std::string& pathValue)
{
		if (terrain.cellLayers.empty() || pathValue.empty()) return false;
		const std::filesystem::path path =
			Win32PathUtils::Utf8ToFsPath(pathValue);
		if (!EnsureParentDirectory(path)) return false;
		const int width = terrain.resolutionX - 1;
		const int height = terrain.resolutionZ - 1;

		DirectX::ScratchImage image;
		if (FAILED(image.Initialize2D(
			DXGI_FORMAT_R8G8B8A8_UNORM,
			static_cast<size_t>(width),
			static_cast<size_t>(height),
			1,
			1)))
		{
			return false;
		}
		const DirectX::Image* dst = image.GetImage(0, 0, 0);
		if (!dst || !dst->pixels) return false;

		for (int z = 0; z < height; ++z)
		{
			auto* row =
				dst->pixels + static_cast<size_t>(z) * dst->rowPitch;
			for (int x = 0; x < width; ++x)
			{
				const int layer = std::clamp(
					static_cast<int>(terrain.cellLayers[terrain.CellIndex(x, z)]),
					0,
					cmp_TerrainRenderer::kTextureLayerCount - 1);
				const std::uint8_t gray =
					static_cast<std::uint8_t>(std::lround(
						static_cast<float>(layer) * 255.0f /
						static_cast<float>(cmp_TerrainRenderer::kTextureLayerCount - 1)));
				row[x * 4 + 0] = gray;
				row[x * 4 + 1] = gray;
				row[x * 4 + 2] = gray;
				row[x * 4 + 3] = 255u;
			}
		}
		const bool saved = SUCCEEDED(DirectX::SaveToWICFile(
			*dst,
			DirectX::WIC_FLAGS_NONE,
			DirectX::GetWICCodec(DirectX::WIC_CODEC_PNG),
			path.c_str(),
			nullptr));
		if (saved) AssetMeta::EnsureMeta(path, AssetMeta::AssetType::Texture);
		return saved;
	}

	bool TerrainSerializer::LoadLayerPng(cmp_TerrainRenderer& terrain, const std::string& pathValue)
{
		if (pathValue.empty()) return false;
		const std::filesystem::path path =
			Win32PathUtils::Utf8ToFsPath(pathValue);
		AssetMeta::EnsureMeta(path, AssetMeta::AssetType::Texture);
		DirectX::TexMetadata metadata{};
		DirectX::ScratchImage source;
		if (FAILED(DirectX::LoadFromWICFile(
			path.c_str(),
			DirectX::WIC_FLAGS_IGNORE_SRGB,
			&metadata,
			source)))
		{
			terrain.runtimeStatus = "Layer PNG could not be opened.";
			return false;
		}
		const int width = terrain.resolutionX - 1;
		const int height = terrain.resolutionZ - 1;
		if (metadata.width != static_cast<size_t>(width) ||
			metadata.height != static_cast<size_t>(height))
		{
			terrain.runtimeStatus =
				"Layer PNG size must match (Resolution X - 1) x (Resolution Z - 1).";
			return false;
		}

		DirectX::ScratchImage converted;
		const DirectX::Image* image = source.GetImage(0, 0, 0);
		if (!image) return false;
		if (metadata.format != DXGI_FORMAT_R8G8B8A8_UNORM)
		{
			if (FAILED(DirectX::Convert(
				*image,
				DXGI_FORMAT_R8G8B8A8_UNORM,
				DirectX::TEX_FILTER_DEFAULT,
				DirectX::TEX_THRESHOLD_DEFAULT,
				converted)))
			{
				terrain.runtimeStatus = "Layer PNG could not be converted to RGBA8.";
				return false;
			}
			image = converted.GetImage(0, 0, 0);
		}

		terrain.EnsureDataSize(true);
		for (int z = 0; z < height; ++z)
		{
			const auto* row =
				image->pixels + static_cast<size_t>(z) * image->rowPitch;
			for (int x = 0; x < width; ++x)
			{
				const int layer = static_cast<int>(std::lround(
					static_cast<float>(row[x * 4 + 0]) *
					static_cast<float>(cmp_TerrainRenderer::kTextureLayerCount - 1) /
					255.0f));
				const size_t index =
					static_cast<size_t>(terrain.CellIndex(x, z));
				terrain.cellLayers[index] =
					static_cast<std::uint8_t>(
						std::clamp(layer, 0, cmp_TerrainRenderer::kTextureLayerCount - 1));
				auto& weights = terrain.cellLayerWeights[index];
				weights.fill(0u);
				weights[static_cast<size_t>(terrain.cellLayers[index])] = 255u;
			}
		}
		terrain.MarkSurfaceDirty();
		terrain.runtimeStatus =
			"Layer PNG loaded. Legacy layer numbers were converted to blend weights.";
		return true;
	}

	namespace
	{
		// textureLayers 配列。プリセットの短い別名 (base / normal / height) も受け付ける。
		void ReadTextureLayers(cmp_TerrainRenderer& terrain, const Json& json)
		{
			auto it = json.find("textureLayers");
			if (it == json.end() || !it->is_array()) return;
			const size_t count = std::min(it->size(), static_cast<size_t>(cmp_TerrainRenderer::kTextureLayerCount));
			for (size_t i = 0; i < count; ++i)
			{
				const Json& src = (*it)[i];
				if (!src.is_object()) continue;
				auto& dst = terrain.textureLayers[i];
				dst.name = src.value("name", dst.name);
				dst.baseTexturePath = src.value("baseTexturePath", src.value("base", dst.baseTexturePath));
				dst.normalTexturePath = src.value("normalTexturePath", src.value("normal", dst.normalTexturePath));
				dst.heightTexturePath = src.value("heightTexturePath", src.value("height", dst.heightTexturePath));
				dst.tileWorldSize = src.value("tileWorldSize", dst.tileWorldSize);
				if (src.contains("tint")) dst.tint = ReadColor4(src["tint"], dst.tint);
			}
		}

		// プリセット JSON の地形設定 (範囲・解像度・高さ・テクスチャ・編集予算・POM など)。
		void ReadTerrainPresetSettings(cmp_TerrainRenderer& terrain, const Json& preset)
		{
			terrain.sizeX = preset.value("sizeX", terrain.sizeX);
			terrain.sizeZ = preset.value("sizeZ", terrain.sizeZ);
			if (auto unitySize = preset.find("unitySize"); unitySize != preset.end() && unitySize->is_object())
			{
				terrain.sizeX = unitySize->value("x", terrain.sizeX);
				terrain.sizeZ = unitySize->value("z", terrain.sizeZ);
			}
			terrain.resolutionX = preset.value("resolutionX", terrain.resolutionX);
			terrain.resolutionZ = preset.value("resolutionZ", terrain.resolutionZ);
			terrain.minHeight = preset.value("minHeight", terrain.minHeight);
			terrain.maxHeight = preset.value("maxHeight", terrain.maxHeight);
			terrain.paintStrength = preset.value("paintStrength", terrain.paintStrength);
			terrain.textureBlendSoftness = preset.value("textureBlendSoftness", terrain.textureBlendSoftness);
			terrain.blendedTextureResolution = preset.value("blendedTextureResolution", terrain.blendedTextureResolution);
			terrain.blendedTexturePixelBudget = preset.value("blendedTexturePixelBudget", terrain.blendedTexturePixelBudget);
			terrain.preserveBlendTexelDensity = preset.value("preserveBlendTexelDensity", terrain.preserveBlendTexelDensity);
			terrain.useDirectTiledLayers = preset.value("useDirectTiledLayers", terrain.useDirectTiledLayers);
			terrain.directTileAtlasResolution = preset.value("directTileAtlasResolution", terrain.directTileAtlasResolution);
			terrain.directTileNormalStrength = preset.value("directTileNormalStrength", terrain.directTileNormalStrength);
			terrain.textureTilingOffsetX = preset.value("textureTilingOffsetX", terrain.sizeX * 0.5f);
			terrain.textureTilingOffsetZ = preset.value("textureTilingOffsetZ", terrain.sizeZ * 0.5f);
			terrain.texturePreviewInterval = preset.value("texturePreviewInterval", terrain.texturePreviewInterval);
			terrain.geometryPreviewInterval = preset.value("geometryPreviewInterval", terrain.geometryPreviewInterval);
			terrain.editorGeometryTimeBudgetMs = preset.value("editorGeometryTimeBudgetMs", terrain.editorGeometryTimeBudgetMs);
			terrain.editorGeometryMaxChunksPerFrame = preset.value("editorGeometryMaxChunksPerFrame", terrain.editorGeometryMaxChunksPerFrame);
			terrain.colliderRebuildIdleDelay = preset.value("colliderRebuildIdleDelay", terrain.colliderRebuildIdleDelay);
			terrain.strokeDiscontinuityDistanceMultiplier = preset.value(
				"strokeDiscontinuityDistanceMultiplier", terrain.strokeDiscontinuityDistanceMultiplier);
			terrain.surfaceBuildPixelBudget = preset.value("surfaceBuildPixelBudget", terrain.surfaceBuildPixelBudget);
			terrain.surfaceBuildTimeBudgetMs = preset.value("surfaceBuildTimeBudgetMs", terrain.surfaceBuildTimeBudgetMs);
			terrain.enableChunkCulling = preset.value("enableChunkCulling", terrain.enableChunkCulling);
			terrain.renderChunkCellSize = preset.value("renderChunkCellSize", terrain.renderChunkCellSize);
			terrain.colliderSampleLimit = preset.value("colliderSampleLimit", terrain.colliderSampleLimit);
			terrain.areaResizeMode = static_cast<cmp_TerrainRenderer::AreaResizeMode>(std::clamp(
				preset.value("areaResizeMode", static_cast<int>(terrain.areaResizeMode)),
				static_cast<int>(cmp_TerrainRenderer::AreaResizeMode::StretchExistingContent),
				static_cast<int>(cmp_TerrainRenderer::AreaResizeMode::PreserveWorldLayout)));
			terrain.areaResizePreserveMeshDensity = preset.value("areaResizePreserveMeshDensity", terrain.areaResizePreserveMeshDensity);
			terrain.areaResizeNewAreaHeight = preset.value("areaResizeNewAreaHeight", terrain.areaResizeNewAreaHeight);
			terrain.areaResizeNewAreaLayer = preset.value("areaResizeNewAreaLayer", terrain.areaResizeNewAreaLayer);
			terrain.enablePOM = preset.value("enablePOM", terrain.enablePOM);
			terrain.pomHeightScale = preset.value("pomHeightScale", terrain.pomHeightScale);
			terrain.pomMinLayers = preset.value("pomMinLayers", terrain.pomMinLayers);
			terrain.pomMaxLayers = preset.value("pomMaxLayers", terrain.pomMaxLayers);
			terrain.pomMaxTexCoordOffset = preset.value("pomMaxTexCoordOffset", terrain.pomMaxTexCoordOffset);
			ReadTextureLayers(terrain, preset);
		}

		// プリセットが参照する PNG の場所。絶対/作業フォルダ基準で見つからなければ、プリセットのフォルダ基準で探す。
		std::filesystem::path ResolvePresetDataPath(const std::filesystem::path& presetPath, const std::string& configured, const char* fallbackName)
		{
			std::filesystem::path candidate = configured.empty() ? std::filesystem::path(fallbackName) : Win32PathUtils::Utf8ToFsPath(configured);
			std::error_code ec;
			if (candidate.is_absolute() || std::filesystem::exists(candidate, ec)) return candidate;
			candidate = presetPath.parent_path() / candidate;
			ec.clear();
			if (std::filesystem::exists(candidate, ec)) return candidate;
			return presetPath.parent_path() / fallbackName;
		}
	}

	bool TerrainSerializer::LoadTerrainPreset(cmp_TerrainRenderer& terrain, const std::string& pathValue)
	{
		if (pathValue.empty()) return false;
		const std::filesystem::path presetPath = Win32PathUtils::Utf8ToFsPath(pathValue);
		std::ifstream in(presetPath);
		if (!in)
		{
			terrain.runtimeStatus = "Terrain preset JSON could not be opened.";
			return false;
		}
		Json preset;
		try { in >> preset; }
		catch (...)
		{
			terrain.runtimeStatus = "Terrain preset JSON is invalid.";
			return false;
		}

		ReadTerrainPresetSettings(terrain, preset);
		terrain.terrainPresetPath = NormalizeTerrainDataPath(pathValue, "terrain_preset.json");
		// 新しい設定で高さ/ペイント配列を作り直し、Editor の入力欄と Runtime の構築状態を合わせる。
		terrain.SanitizeSettings();
		terrain.editorAreaWidth = terrain.sizeX;
		terrain.editorAreaDepth = terrain.sizeZ;
		terrain.editorAreaInitialized = true;
		terrain.editorResolutionX = terrain.resolutionX;
		terrain.editorResolutionZ = terrain.resolutionZ;
		terrain.editorResolutionInitialized = true;
		terrain.editorMinHeight = terrain.minHeight;
		terrain.editorMaxHeight = terrain.maxHeight;
		terrain.editorHeightRangeInitialized = true;
		terrain.runtimeBuiltResolutionX = 0;
		terrain.runtimeBuiltResolutionZ = 0;
		terrain.runtimeBuiltChunkCellSize = 0;
		terrain.runtimeBuiltChunkCountX = 0;
		terrain.runtimeBuiltChunkCountZ = 0;
		terrain.runtimeChunks.clear();
		terrain.heights.clear();
		terrain.cellLayers.clear();
		terrain.cellLayerWeights.clear();
		terrain.EnsureDataSize(false);
		terrain.surface.RequestSourceReload();
		terrain.MarkSurfaceDirty();

		const std::filesystem::path heightPath = ResolvePresetDataPath(presetPath,
			preset.value("heightPngPath", preset.value("heightPng", std::string{})), "height.png");
		const std::filesystem::path layerPath = ResolvePresetDataPath(presetPath,
			preset.value("layerPngPath", preset.value("layerPng", std::string{})), "layers.png");
		const std::string heightPathUtf8 = Win32PathUtils::FsPathToUtf8Generic(heightPath);
		const std::string layerPathUtf8 = Win32PathUtils::FsPathToUtf8Generic(layerPath);
		terrain.heightPngPath = NormalizeTerrainAssetPath(heightPathUtf8, "height.png");
		terrain.layerPngPath = NormalizeTerrainAssetPath(layerPathUtf8, "layers.png");

		// 高さ PNG が無ければ平らな地形として扱う。
		std::error_code ec;
		bool heightLoaded = true;
		if (std::filesystem::exists(heightPath, ec)) heightLoaded = LoadHeightPng(terrain, heightPathUtf8);
		else terrain.ResetFlat(0.0f);
		ec.clear();
		const bool layersLoaded = std::filesystem::exists(layerPath, ec) && LoadLayerPng(terrain, layerPathUtf8);

		terrain.surface.RequestSourceReload();
		terrain.runtimeMeshDirty = true;
		terrain.MarkSurfaceDirty();
		terrain.runtimeStatus = !heightLoaded
			? "Terrain preset loaded, but its height PNG could not be loaded."
			: layersLoaded
				? "Terrain preset, PNG heightmap, and PNG layer map loaded. Blend texture is pending."
				: "Terrain preset loaded. Layer PNG was not loaded.";
		terrain.NotifyColliderGeometryChanged();
		return heightLoaded;
	}

	bool TerrainSerializer::SaveTerrainPreset(const cmp_TerrainRenderer& terrain, const std::string& pathValue)
{
		const std::string safePath = NormalizeTerrainDataPath(pathValue, "terrain_preset.json");
		const std::filesystem::path path = Win32PathUtils::Utf8ToFsPath(safePath);
		if (!EnsureParentDirectory(path)) return false;

		Json preset;
		preset["format"] = "cmp_TerrainRenderer preset v7";
		preset["sizeX"] = terrain.sizeX;
		preset["sizeZ"] = terrain.sizeZ;
		preset["resolutionX"] = terrain.resolutionX;
		preset["resolutionZ"] = terrain.resolutionZ;
		preset["minHeight"] = terrain.minHeight;
		preset["maxHeight"] = terrain.maxHeight;
		preset["paintStrength"] = terrain.paintStrength;
		preset["textureBlendSoftness"] = terrain.textureBlendSoftness;
		preset["blendedTextureResolution"] = terrain.blendedTextureResolution;
		preset["blendedTexturePixelBudget"] = terrain.blendedTexturePixelBudget;
		preset["preserveBlendTexelDensity"] = terrain.preserveBlendTexelDensity;
		preset["useDirectTiledLayers"] = terrain.useDirectTiledLayers;
		preset["directTileAtlasResolution"] = terrain.directTileAtlasResolution;
		preset["directTileNormalStrength"] = terrain.directTileNormalStrength;
		preset["textureTilingOffsetX"] = terrain.textureTilingOffsetX;
		preset["textureTilingOffsetZ"] = terrain.textureTilingOffsetZ;
		preset["texturePreviewInterval"] = terrain.texturePreviewInterval;
		preset["geometryPreviewInterval"] = terrain.geometryPreviewInterval;
		preset["editorGeometryTimeBudgetMs"] = terrain.editorGeometryTimeBudgetMs;
		preset["editorGeometryMaxChunksPerFrame"] = terrain.editorGeometryMaxChunksPerFrame;
		preset["colliderRebuildIdleDelay"] = terrain.colliderRebuildIdleDelay;
		preset["strokeDiscontinuityDistanceMultiplier"] =
			terrain.strokeDiscontinuityDistanceMultiplier;
		preset["surfaceBuildPixelBudget"] = terrain.surfaceBuildPixelBudget;
		preset["surfaceBuildTimeBudgetMs"] = terrain.surfaceBuildTimeBudgetMs;
		preset["enableChunkCulling"] = terrain.enableChunkCulling;
		preset["renderChunkCellSize"] = terrain.renderChunkCellSize;
		preset["colliderSampleLimit"] = terrain.colliderSampleLimit;
		preset["areaResizeMode"] = static_cast<int>(terrain.areaResizeMode);
		preset["areaResizePreserveMeshDensity"] = terrain.areaResizePreserveMeshDensity;
		preset["areaResizeNewAreaHeight"] = terrain.areaResizeNewAreaHeight;
		preset["areaResizeNewAreaLayer"] = terrain.areaResizeNewAreaLayer;
		preset["enablePOM"] = terrain.enablePOM;
		preset["pomHeightScale"] = terrain.pomHeightScale;
		preset["pomMinLayers"] = terrain.pomMinLayers;
		preset["pomMaxLayers"] = terrain.pomMaxLayers;
		preset["pomMaxTexCoordOffset"] = terrain.pomMaxTexCoordOffset;
		preset["heightPngPath"] = NormalizeTerrainAssetPath(terrain.heightPngPath, "height.png");
		preset["layerPngPath"] = NormalizeTerrainAssetPath(terrain.layerPngPath, "layers.png");
		preset["textureLayers"] = Json::array();
		for (const auto& layer : terrain.textureLayers)
		{
			Json item;
			item["name"] = layer.name;
			item["baseTexturePath"] = layer.baseTexturePath;
			item["normalTexturePath"] = layer.normalTexturePath;
			item["heightTexturePath"] = layer.heightTexturePath;
			item["tint"] = Json::array({ layer.tint.x, layer.tint.y, layer.tint.z, 1.0f });
			item["tileWorldSize"] = layer.tileWorldSize;
			preset["textureLayers"].push_back(std::move(item));
		}

		std::ofstream out(path, std::ios::binary | std::ios::trunc);
		if (!out) return false;
		out << preset.dump(2);
		return static_cast<bool>(out);
	}

	void TerrainSerializer::Save(const cmp_TerrainRenderer& terrain, Json& json)
{
		json["enabled"] = terrain.enabled;
		json["drawPhase"] = static_cast<std::uint32_t>(terrain.drawPhase);
		json["color"] = Json::array({ terrain.color.x, terrain.color.y, terrain.color.z, terrain.color.w });
		json["sizeX"] = terrain.sizeX;
		json["sizeZ"] = terrain.sizeZ;
		json["resolutionX"] = terrain.resolutionX;
		json["resolutionZ"] = terrain.resolutionZ;
		json["minHeight"] = terrain.minHeight;
		json["maxHeight"] = terrain.maxHeight;
		json["editEnabled"] = terrain.editEnabled;
		json["brushTool"] = static_cast<int>(terrain.brushTool);
		json["brushRadius"] = terrain.brushRadius;
		json["raiseStrength"] = terrain.raiseStrength;
		json["lowerStrength"] = terrain.lowerStrength;
		json["brushStrength"] = terrain.brushStrength;
		json["brushFalloff"] = terrain.brushFalloff;
		json["flattenHeight"] = terrain.flattenHeight;
		json["paintLayer"] = terrain.paintLayer;
		json["paintStrength"] = terrain.paintStrength;
		json["textureBlendSoftness"] = terrain.textureBlendSoftness;
		json["blendedTextureResolution"] = terrain.blendedTextureResolution;
		json["blendedTexturePixelBudget"] = terrain.blendedTexturePixelBudget;
		json["preserveBlendTexelDensity"] = terrain.preserveBlendTexelDensity;
		json["useDirectTiledLayers"] = terrain.useDirectTiledLayers;
		json["directTileAtlasResolution"] = terrain.directTileAtlasResolution;
		json["directTileNormalStrength"] = terrain.directTileNormalStrength;
		json["textureTilingOffsetX"] = terrain.textureTilingOffsetX;
		json["textureTilingOffsetZ"] = terrain.textureTilingOffsetZ;
		json["texturePreviewInterval"] = terrain.texturePreviewInterval;
		json["geometryPreviewInterval"] = terrain.geometryPreviewInterval;
		json["realtimeGeometryPreview"] = terrain.realtimeGeometryPreview;
		json["editorGeometryTimeBudgetMs"] = terrain.editorGeometryTimeBudgetMs;
		json["editorGeometryMaxChunksPerFrame"] = terrain.editorGeometryMaxChunksPerFrame;
		json["colliderRebuildIdleDelay"] = terrain.colliderRebuildIdleDelay;
		json["strokeDiscontinuityDistanceMultiplier"] =
			terrain.strokeDiscontinuityDistanceMultiplier;
		json["surfaceBuildPixelBudget"] = terrain.surfaceBuildPixelBudget;
		json["surfaceBuildTimeBudgetMs"] = terrain.surfaceBuildTimeBudgetMs;
		json["enableChunkCulling"] = terrain.enableChunkCulling;
		json["renderChunkCellSize"] = terrain.renderChunkCellSize;
		json["colliderSampleLimit"] = terrain.colliderSampleLimit;
		json["areaResizeMode"] = static_cast<int>(terrain.areaResizeMode);
		json["areaResizePreserveMeshDensity"] = terrain.areaResizePreserveMeshDensity;
		json["areaResizeNewAreaHeight"] = terrain.areaResizeNewAreaHeight;
		json["areaResizeNewAreaLayer"] = terrain.areaResizeNewAreaLayer;
		json["enablePOM"] = terrain.enablePOM;
		json["pomHeightScale"] = terrain.pomHeightScale;
		json["pomMinLayers"] = terrain.pomMinLayers;
		json["pomMaxLayers"] = terrain.pomMaxLayers;
		json["pomMaxTexCoordOffset"] = terrain.pomMaxTexCoordOffset;
		json["terrainPresetPath"] = terrain.terrainPresetPath;
		json["heightPngPath"] = terrain.heightPngPath;
		json["layerPngPath"] = terrain.layerPngPath;
		json["inspectorHeightStep"] = terrain.inspectorHeightStep;
		json["inspectorSetHeight"] = terrain.inspectorSetHeight;

		json["textureLayers"] = Json::array();
		for (const auto& layer : terrain.textureLayers)
		{
			Json item;
			item["name"] = layer.name;
			item["baseTexturePath"] = layer.baseTexturePath;
			item["normalTexturePath"] = layer.normalTexturePath;
			item["heightTexturePath"] = layer.heightTexturePath;
			item["tint"] = Json::array({
				layer.tint.x, layer.tint.y, layer.tint.z, 1.0f });
			item["tileWorldSize"] = layer.tileWorldSize;
			json["textureLayers"].push_back(std::move(item));
		}

		// Scene / ECSObject JSON remains in this engine's normal save location.
		// Terrain samples are packed into Base64 strings to avoid enormous nested JSON arrays
		// during save and Undo/Redo snapshots. No extra terrain JSON is generated automatically.
		json["terrainDataEncoding"] = "base64-binary-v1";
		json["heightSampleCount"] = terrain.heights.size();
		if (terrain.runtimeSerializedGeometryRevision != terrain.geometryRevision ||
			terrain.runtimeSerializedHeightCount != terrain.heights.size())
		{
			terrain.runtimeHeightDataBase64Cache = EncodeBase64(
				reinterpret_cast<const std::uint8_t*>(terrain.heights.data()),
				terrain.heights.size() * sizeof(float));
			terrain.runtimeSerializedGeometryRevision = terrain.geometryRevision;
			terrain.runtimeSerializedHeightCount = terrain.heights.size();
		}
		json["heightDataBase64"] = terrain.runtimeHeightDataBase64Cache;

		json["weightCellCount"] = terrain.cellLayerWeights.size();
		if (terrain.runtimeSerializedSurfaceRevision != terrain.surfaceRevision ||
			terrain.runtimeSerializedWeightCount != terrain.cellLayerWeights.size())
		{
			terrain.runtimeWeightDataBase64Cache = EncodeBase64(
				reinterpret_cast<const std::uint8_t*>(terrain.cellLayerWeights.data()),
				terrain.cellLayerWeights.size() * sizeof(terrain.cellLayerWeights[0]));
			terrain.runtimeSerializedSurfaceRevision = terrain.surfaceRevision;
			terrain.runtimeSerializedWeightCount = terrain.cellLayerWeights.size();
		}
		json["weightDataBase64"] = terrain.runtimeWeightDataBase64Cache;
	}

	namespace
	{
		// 保存できるセル数の上限 (解像度の上限から決まる)。
		constexpr size_t kMaxSerializedCells =
			static_cast<size_t>(kMaxResolution - 1) *
			static_cast<size_t>(kMaxResolution - 1);

		void ReadTerrainSettings(cmp_TerrainRenderer& terrain, const Json& json)
		{
			terrain.enabled = json.value("enabled", terrain.enabled);
			terrain.drawPhase = static_cast<DrawPhase3D>(json.value("drawPhase", static_cast<std::uint32_t>(terrain.drawPhase)));
			terrain.sizeX = json.value("sizeX", terrain.sizeX);
			terrain.sizeZ = json.value("sizeZ", terrain.sizeZ);
			terrain.resolutionX = json.value("resolutionX", terrain.resolutionX);
			terrain.resolutionZ = json.value("resolutionZ", terrain.resolutionZ);
			terrain.minHeight = json.value("minHeight", terrain.minHeight);
			terrain.maxHeight = json.value("maxHeight", terrain.maxHeight);

			// ブラシ
			terrain.editEnabled = json.value("editEnabled", terrain.editEnabled);
			terrain.brushTool = static_cast<cmp_TerrainRenderer::BrushTool>(std::clamp(json.value("brushTool", static_cast<int>(terrain.brushTool)), 0, 4));
			terrain.brushRadius = json.value("brushRadius", terrain.brushRadius);
			terrain.brushStrength = json.value("brushStrength", terrain.brushStrength);
			terrain.raiseStrength = json.value("raiseStrength", terrain.raiseStrength);
			terrain.lowerStrength = json.value("lowerStrength", terrain.lowerStrength);
			terrain.brushFalloff = json.value("brushFalloff", terrain.brushFalloff);
			terrain.flattenHeight = json.value("flattenHeight", terrain.flattenHeight);
			terrain.paintLayer = json.value("paintLayer", terrain.paintLayer);
			terrain.paintStrength = json.value("paintStrength", terrain.paintStrength);

			// 地表テクスチャ
			terrain.textureBlendSoftness = json.value("textureBlendSoftness", terrain.textureBlendSoftness);
			terrain.blendedTextureResolution = json.value("blendedTextureResolution", terrain.blendedTextureResolution);
			terrain.blendedTexturePixelBudget = json.value("blendedTexturePixelBudget", terrain.blendedTexturePixelBudget);
			terrain.preserveBlendTexelDensity = json.value("preserveBlendTexelDensity", terrain.preserveBlendTexelDensity);
			terrain.useDirectTiledLayers = json.value("useDirectTiledLayers", terrain.useDirectTiledLayers);
			terrain.directTileAtlasResolution = json.value("directTileAtlasResolution", terrain.directTileAtlasResolution);
			terrain.directTileNormalStrength = json.value("directTileNormalStrength", terrain.directTileNormalStrength);
			// 保存されていない古いデータは、従来の見た目 (地形の中心を原点にしたタイリング) に合わせる。
			terrain.textureTilingOffsetX = json.value("textureTilingOffsetX", terrain.sizeX * 0.5f);
			terrain.textureTilingOffsetZ = json.value("textureTilingOffsetZ", terrain.sizeZ * 0.5f);

			// エディタのプレビューと更新予算
			terrain.texturePreviewInterval = json.value("texturePreviewInterval", terrain.texturePreviewInterval);
			terrain.geometryPreviewInterval = json.value("geometryPreviewInterval", terrain.geometryPreviewInterval);
			terrain.realtimeGeometryPreview = json.value("realtimeGeometryPreview", terrain.realtimeGeometryPreview);
			terrain.editorGeometryTimeBudgetMs = json.value("editorGeometryTimeBudgetMs", terrain.editorGeometryTimeBudgetMs);
			terrain.editorGeometryMaxChunksPerFrame = json.value("editorGeometryMaxChunksPerFrame", terrain.editorGeometryMaxChunksPerFrame);
			terrain.colliderRebuildIdleDelay = json.value("colliderRebuildIdleDelay", terrain.colliderRebuildIdleDelay);
			terrain.strokeDiscontinuityDistanceMultiplier = json.value("strokeDiscontinuityDistanceMultiplier", terrain.strokeDiscontinuityDistanceMultiplier);
			terrain.surfaceBuildPixelBudget = json.value("surfaceBuildPixelBudget", terrain.surfaceBuildPixelBudget);
			terrain.surfaceBuildTimeBudgetMs = json.value("surfaceBuildTimeBudgetMs", terrain.surfaceBuildTimeBudgetMs);
			terrain.enableChunkCulling = json.value("enableChunkCulling", terrain.enableChunkCulling);
			terrain.renderChunkCellSize = json.value("renderChunkCellSize", terrain.renderChunkCellSize);
			terrain.colliderSampleLimit = json.value("colliderSampleLimit", terrain.colliderSampleLimit);

			// エリアサイズ変更
			terrain.areaResizeMode = static_cast<cmp_TerrainRenderer::AreaResizeMode>(std::clamp(
				json.value("areaResizeMode", static_cast<int>(terrain.areaResizeMode)),
				static_cast<int>(cmp_TerrainRenderer::AreaResizeMode::StretchExistingContent),
				static_cast<int>(cmp_TerrainRenderer::AreaResizeMode::PreserveWorldLayout)));
			terrain.areaResizePreserveMeshDensity = json.value("areaResizePreserveMeshDensity", terrain.areaResizePreserveMeshDensity);
			terrain.areaResizeNewAreaHeight = json.value("areaResizeNewAreaHeight", terrain.areaResizeNewAreaHeight);
			terrain.areaResizeNewAreaLayer = json.value("areaResizeNewAreaLayer", terrain.areaResizeNewAreaLayer);

			// POM
			terrain.enablePOM = json.value("enablePOM", terrain.enablePOM);
			terrain.pomHeightScale = json.value("pomHeightScale", terrain.pomHeightScale);
			terrain.pomMinLayers = json.value("pomMinLayers", terrain.pomMinLayers);
			terrain.pomMaxLayers = json.value("pomMaxLayers", terrain.pomMaxLayers);
			terrain.pomMaxTexCoordOffset = json.value("pomMaxTexCoordOffset", terrain.pomMaxTexCoordOffset);

			// ファイルと Inspector
			terrain.terrainPresetPath = json.value("terrainPresetPath", terrain.terrainPresetPath);
			terrain.heightPngPath = json.value("heightPngPath", terrain.heightPngPath);
			terrain.layerPngPath = json.value("layerPngPath", terrain.layerPngPath);
			terrain.inspectorHeightStep = json.value("inspectorHeightStep", terrain.inspectorHeightStep);
			terrain.inspectorSetHeight = json.value("inspectorSetHeight", terrain.inspectorSetHeight);
			if (json.contains("color")) terrain.color = ReadColor4(json["color"], terrain.color);
		}

		bool HaveLayerImagePathsChanged(
			const std::array<cmp_TerrainRenderer::TextureLayer, cmp_TerrainRenderer::kTextureLayerCount>& before,
			const std::array<cmp_TerrainRenderer::TextureLayer, cmp_TerrainRenderer::kTextureLayerCount>& after)
		{
			for (size_t i = 0; i < before.size(); ++i)
			{
				if (before[i].baseTexturePath != after[i].baseTexturePath ||
					before[i].normalTexturePath != after[i].normalTexturePath ||
					before[i].heightTexturePath != after[i].heightTexturePath)
					return true;
			}
			return false;
		}

		void AssignHeights(cmp_TerrainRenderer& terrain, const std::vector<std::uint8_t>& bytes, size_t count)
		{
			terrain.heights.resize(count);
			if (!bytes.empty()) std::memcpy(terrain.heights.data(), bytes.data(), bytes.size());
		}

		void AssignCellWeights(cmp_TerrainRenderer& terrain, const std::vector<std::uint8_t>& bytes, size_t count)
		{
			terrain.cellLayerWeights.resize(count);
			if (!bytes.empty()) std::memcpy(terrain.cellLayerWeights.data(), bytes.data(), bytes.size());
		}

		// base64-binary-v1 形式の高さとペイント重みを読む。読めた方の loaded* を true にする。
		void ReadCompactTerrainData(cmp_TerrainRenderer& terrain, const Json& json, bool& loadedHeights, bool& loadedWeights)
		{
			if (json.value("terrainDataEncoding", std::string{}) != "base64-binary-v1") return;

			const size_t expectedHeightCount = std::min(json.value("heightSampleCount", static_cast<size_t>(0)), static_cast<size_t>(kMaxSerializedSamples));
			const size_t expectedWeightCount = std::min(json.value("weightCellCount", static_cast<size_t>(0)), kMaxSerializedCells);
			const size_t weightStride = sizeof(terrain.cellLayerWeights[0]);
			const bool hasHeightBase64 = json.contains("heightDataBase64") && json["heightDataBase64"].is_string();
			const bool hasWeightBase64 = json.contains("weightDataBase64") && json["weightDataBase64"].is_string();

			auto assignPayload = [&](const std::shared_ptr<const TerrainDecodedPayload>& payload)
				{
					if (!payload) return;
					AssignHeights(terrain, payload->heightBytes, expectedHeightCount);
					AssignCellWeights(terrain, payload->weightBytes, expectedWeightCount);
					loadedHeights = true;
					loadedWeights = true;
				};

			// Compiled Scene sidecar path. Visual Studio process restartでもBase64文字列を
			// MessagePack -> std::stringへ戻す必要がなく、raw terrain bytesをそのまま読む。
			if (auto compiledIt = json.find("__compiledTerrainRawPath"); compiledIt != json.end() && compiledIt->is_string())
			{
				assignPayload(TryLoadCompiledTerrainRawSidecar(
					compiledIt->get_ref<const std::string&>(), expectedHeightCount, expectedWeightCount, weightStride));
			}
			if (!loadedHeights && !loadedWeights && hasHeightBase64 && hasWeightBase64)
			{
				// get<string>() used to make two large temporary string copies before decoding.
				// Keep references into the immutable parsed Scene JSON and reuse decoded payloads.
				assignPayload(GetOrDecodeTerrainPayload(
					json["heightDataBase64"].get_ref<const std::string&>(),
					json["weightDataBase64"].get_ref<const std::string&>(),
					expectedHeightCount, expectedWeightCount, weightStride));
			}

			// Old/partial compact data may contain only one payload. Preserve the old independent
			// decoder as a compatibility fallback while still avoiding temporary std::string copies.
			std::vector<std::uint8_t> decoded;
			if (!loadedHeights && hasHeightBase64 &&
				DecodeBase64(json["heightDataBase64"].get_ref<const std::string&>(), decoded) &&
				decoded.size() == expectedHeightCount * sizeof(float))
			{
				AssignHeights(terrain, decoded, expectedHeightCount);
				loadedHeights = true;
			}
			decoded.clear();
			if (!loadedWeights && hasWeightBase64 &&
				DecodeBase64(json["weightDataBase64"].get_ref<const std::string&>(), decoded) &&
				decoded.size() == expectedWeightCount * weightStride)
			{
				AssignCellWeights(terrain, decoded, expectedWeightCount);
				loadedWeights = true;
			}
		}

		// Backward compatibility with the previous array-based terrain JSON.
		void ReadLegacyTerrainArrays(cmp_TerrainRenderer& terrain, const Json& json, bool loadedHeights, bool loadedWeights)
		{
			if (!loadedHeights && json.contains("heights") && json["heights"].is_array())
			{
				const Json& heights = json["heights"];
				const size_t count = std::min(heights.size(), static_cast<size_t>(kMaxSerializedSamples));
				terrain.heights.reserve(count);
				for (size_t i = 0; i < count; ++i) terrain.heights.push_back(heights[i].get<float>());
			}
			if (json.contains("cellLayers") && json["cellLayers"].is_array())
			{
				const Json& cellLayers = json["cellLayers"];
				const size_t count = std::min(cellLayers.size(), kMaxSerializedCells);
				terrain.cellLayers.reserve(count);
				for (size_t i = 0; i < count; ++i)
				{
					terrain.cellLayers.push_back(static_cast<std::uint8_t>(std::clamp(
						cellLayers[i].get<int>(), 0, cmp_TerrainRenderer::kTextureLayerCount - 1)));
				}
			}
			if (!loadedWeights && json.contains("cellLayerWeights") && json["cellLayerWeights"].is_array())
			{
				const Json& rows = json["cellLayerWeights"];
				const size_t count = std::min(rows.size(), kMaxSerializedCells);
				terrain.cellLayerWeights.reserve(count);
				for (size_t i = 0; i < count; ++i)
				{
					std::array<std::uint8_t, cmp_TerrainRenderer::kTextureLayerCount> weights{};
					const Json& row = rows[i];
					if (row.is_array())
					{
						const size_t layerCount = std::min(row.size(), static_cast<size_t>(cmp_TerrainRenderer::kTextureLayerCount));
						for (size_t layer = 0; layer < layerCount; ++layer)
							weights[layer] = static_cast<std::uint8_t>(std::clamp(row[layer].get<int>(), 0, 255));
					}
					terrain.cellLayerWeights.push_back(weights);
				}
			}
		}

		// 読み込んだデータに合わせて、実行時の状態とエディタの入力欄を作り直す。
		void ResetRuntimeAfterLoad(cmp_TerrainRenderer& terrain, bool renderTopologyChanged)
		{
			// Undo/Redo also reaches this LoadData path. Do not discard the live dynamic mesh,
			// SRVs, or blended textures here: releasing them from the Ctrl+Z UI frame can wait for
			// the GPU and make the editor appear frozen. Existing terrain chunk buffers and
			// textures are reused when topology is unchanged, then refreshed by TickDeferredUpdates.
			terrain.runtimeGeometryFlushCountdown = 0.0f;
			terrain.runtimeEditorStrokeActive = false;
			terrain.runtimeGeometryFullDirty = true;
			// Height/paintだけのUndoでは既存Chunk bufferをそのまま再利用する。
			// ResolutionまたはChunk設定が変わったSnapshotだけ、新しいChunk構成へ切り替える。
			if (renderTopologyChanged)
			{
				terrain.runtimeBuiltChunkCellSize = 0;
				terrain.runtimeBuiltChunkCountX = 0;
				terrain.runtimeBuiltChunkCountZ = 0;
				terrain.runtimeChunks.clear();
			}
			terrain.runtimeColliderRebuildRequested = true;
			terrain.runtimeColliderRebuildReady = false;
			terrain.runtimeColliderIdleCountdown = std::max(terrain.colliderRebuildIdleDelay, 0.0f);
			terrain.runtimeSurfaceResumeCountdown = 0.15f;
			terrain.runtimePendingBorderSmoothIterations = 0;
			terrain.runtimeSmoothScratch.clear();
			terrain.CancelEditorStrokeUndoBaseline();
			terrain.editorResolutionX = terrain.resolutionX;
			terrain.editorResolutionZ = terrain.resolutionZ;
			terrain.editorResolutionInitialized = true;
			terrain.editorMinHeight = terrain.minHeight;
			terrain.editorMaxHeight = terrain.maxHeight;
			terrain.editorHeightRangeInitialized = true;
			terrain.runtimeMeshDirty = true;
		}

		// Reuse the compact strings already present in the restored snapshot. This avoids
		// immediately Base64-encoding the whole terrain again when the Undo system captures the next state.
		void CacheSerializedPayloads(cmp_TerrainRenderer& terrain, const Json& json, bool loadedHeights, bool loadedWeights)
		{
			terrain.runtimeHeightDataBase64Cache.clear();
			terrain.runtimeWeightDataBase64Cache.clear();
			terrain.runtimeSerializedGeometryRevision = 0;
			terrain.runtimeSerializedSurfaceRevision = 0;
			terrain.runtimeSerializedHeightCount = 0;
			terrain.runtimeSerializedWeightCount = 0;
			if (loadedHeights &&
				json.value("heightSampleCount", static_cast<size_t>(0)) == terrain.heights.size() &&
				json.contains("heightDataBase64") && json["heightDataBase64"].is_string())
			{
				terrain.runtimeHeightDataBase64Cache = json["heightDataBase64"].get<std::string>();
				terrain.runtimeSerializedGeometryRevision = terrain.geometryRevision;
				terrain.runtimeSerializedHeightCount = terrain.heights.size();
			}
			if (loadedWeights &&
				json.value("weightCellCount", static_cast<size_t>(0)) == terrain.cellLayerWeights.size() &&
				json.contains("weightDataBase64") && json["weightDataBase64"].is_string())
			{
				terrain.runtimeWeightDataBase64Cache = json["weightDataBase64"].get<std::string>();
				terrain.runtimeSerializedSurfaceRevision = terrain.surfaceRevision;
				terrain.runtimeSerializedWeightCount = terrain.cellLayerWeights.size();
			}
		}
	}

	void TerrainSerializer::Load(cmp_TerrainRenderer& terrain, const Json& json)
	{
		// 読み込み前の状態。描画 Chunk の作り直しと元画像の読み直しが要るかを、後で比べて決める。
		const auto previousTextureLayers = terrain.textureLayers;
		const int previousResolutionX = terrain.resolutionX;
		const int previousResolutionZ = terrain.resolutionZ;
		const bool previousChunkCulling = terrain.enableChunkCulling;
		const int previousChunkCellSize = terrain.renderChunkCellSize;
		const bool sourceImageCacheReady = terrain.surface.AreSourceImagesCached();

		ReadTerrainSettings(terrain, json);
		ReadTextureLayers(terrain, json);
		terrain.SanitizeSettings();
		const bool renderTopologyChanged =
			previousResolutionX != terrain.resolutionX ||
			previousResolutionZ != terrain.resolutionZ ||
			previousChunkCulling != terrain.enableChunkCulling ||
			previousChunkCellSize != terrain.renderChunkCellSize;
		const bool layerImagePathsChanged = HaveLayerImagePathsChanged(previousTextureLayers, terrain.textureLayers);
		terrain.editorAreaWidth = terrain.sizeX;
		terrain.editorAreaDepth = terrain.sizeZ;
		terrain.editorAreaInitialized = true;

		terrain.heights.clear();
		terrain.cellLayers.clear();
		terrain.cellLayerWeights.clear();
		bool loadedCompactHeights = false;
		bool loadedCompactWeights = false;
		ReadCompactTerrainData(terrain, json, loadedCompactHeights, loadedCompactWeights);
		ReadLegacyTerrainArrays(terrain, json, loadedCompactHeights, loadedCompactWeights);
		terrain.EnsureDataSize(true);

		terrain.ResetGeometryDirtyBounds();
		ResetRuntimeAfterLoad(terrain, renderTopologyChanged);
		// A terrain brush Undo changes heights/weights but not source image paths. Re-decoding
		// every Base/Normal/Height image in that case is unnecessary and causes a visible pause.
		terrain.surface.OnTerrainDataReloaded(terrain, !sourceImageCacheReady || layerImagePathsChanged);
		++terrain.geometryRevision;
		++terrain.surfaceRevision;
		CacheSerializedPayloads(terrain, json, loadedCompactHeights, loadedCompactWeights);

		terrain.runtimeStatus = "Terrain restored. Existing GPU resources are being reused and refreshed asynchronously.";
	}
}
