#include "Texture.h"
#include "Framework/Core/Logger.h"
#include "Framework/Graphics/Pipeline/ResourceStateUtil.h"
#include "Framework/Asset/AssetMeta.h"
#include "Framework/Platform/Win32PathUtils.h"

#include <atomic>
#include <cassert>
#include <chrono>
#include <initializer_list>


using Microsoft::WRL::ComPtr;
using namespace DirectX;

namespace
{
	std::array<std::mutex, 64> g_texturePersistentCacheLocks;

	// GetLoadStats の中身。先読みジョブからも足すので atomic にする。
	std::atomic<std::uint32_t> g_loadedFiles{ 0 };
	std::atomic<std::uint64_t> g_loadedMicroseconds{ 0 };
	std::atomic<std::uint64_t> g_loadedBytes{ 0 };
	std::atomic<std::uint32_t> g_cacheBuilds{ 0 };

	std::mutex& TexturePersistentCacheMutex(const wchar_t* filePath)
	{
		std::wstring normalized = filePath ? filePath : L"";
		if (!normalized.empty())
		{
			const std::string utf8 = Win32PathUtils::WideToUtf8Path(normalized);
			const std::string resolved = Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(utf8.c_str());
			if (!resolved.empty()) normalized = Win32PathUtils::Utf8ToFsPath(resolved).wstring();
		}
		std::uint64_t h = 1469598103934665603ull;
		for (wchar_t c : normalized)
		{
			c = static_cast<wchar_t>(std::towlower(c));
			if (c == L'\\') c = L'/';
			h ^= static_cast<std::uint64_t>(c);
			h *= 1099511628211ull;
		}
		return g_texturePersistentCacheLocks[static_cast<std::size_t>(h % g_texturePersistentCacheLocks.size())];
	}

	std::wstring ToLowerPath(const wchar_t* filePath)
	{
		std::wstring path = filePath ? filePath : L"";
		std::transform(path.begin(), path.end(), path.begin(), [](wchar_t c)
			{
				return static_cast<wchar_t>(std::towlower(c));
			});
		return path;
	}

	bool ContainsAny(const std::wstring& text, std::initializer_list<const wchar_t*> words)
	{
		for (const wchar_t* word : words)
		{
			if (word && text.find(word) != std::wstring::npos)
			{
				return true;
			}
		}
		return false;
	}

	Texture::ColorSpace InferColorSpaceFromPath(const wchar_t* filePath)
	{
		const std::wstring path = ToLowerPath(filePath);

		if (ContainsAny(path,
			{
				L"normal", L"_n.", L"_n_", L"-n.", L"nrm", L"height", L"disp", L"displacement",
				L"parallax", L"pom", L"bump", L"metallic", L"metalness", L"roughness", L"occlusion",
				L"ambientocclusion", L"ambient_occlusion", L"_ao", L"ao_", L"orm", L"rma", L"mask",
				L"specular", L"gloss"
			}))
		{
			return Texture::ColorSpace::Linear;
		}

		if (ContainsAny(path,
			{
				L"basecolor", L"base_color", L"base-colour", L"basecolour", L"albedo",
				L"diffuse", L"emissive", L"emission", L"color", L"colour", L"colormap"
			}))
		{
			return Texture::ColorSpace::SRGB;
		}

		return Texture::ColorSpace::SRGB;
	}

	Texture::ColorSpace ResolveColorSpace(Texture::ColorSpace colorSpace, const wchar_t* filePath)
	{
		return colorSpace == Texture::ColorSpace::Auto
			? InferColorSpaceFromPath(filePath)
			: colorSpace;
	}

	DXGI_FORMAT ToTextureFormat(Texture::ColorSpace colorSpace)
	{
		return colorSpace == Texture::ColorSpace::SRGB
			? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB
			: DXGI_FORMAT_R8G8B8A8_UNORM;
	}

	bool EndsWithInsensitive(const std::wstring& text, const std::wstring& suffix)
	{
		if (suffix.size() > text.size()) return false;
		return std::equal(suffix.rbegin(), suffix.rend(), text.rbegin(), [](wchar_t a, wchar_t b)
			{
				return std::towlower(a) == std::towlower(b);
			});
	}

	uint64_t Fnv1aAppend(uint64_t hash, const void* data, size_t size)
	{
		const uint8_t* bytes = static_cast<const uint8_t*>(data);
		for (size_t i = 0; i < size; ++i)
		{
			hash ^= bytes[i];
			hash *= 1099511628211ull;
		}
		return hash;
	}

	std::wstring ToHex16(uint64_t value)
	{
		std::wstringstream ss;
		ss << std::hex << std::setw(16) << std::setfill(L'0') << value;
		return ss.str();
	}

	bool TryBuildLegacyTextureDdsCachePath(const wchar_t* filePath, Texture::ColorSpace colorSpace, std::filesystem::path& outPath)
	{
		outPath.clear();
		if (!filePath || !*filePath) return false;

		std::error_code ec;
		std::filesystem::path src(filePath);
		if (!std::filesystem::exists(src, ec) || ec) return false;

		const uint64_t size = static_cast<uint64_t>(std::filesystem::file_size(src, ec));
		if (ec) return false;
		const auto time = std::filesystem::last_write_time(src, ec);
		if (ec) return false;
		const int64_t ticks = time.time_since_epoch().count();

		std::wstring normalized = std::filesystem::absolute(src, ec).wstring();
		if (ec) normalized = src.wstring();
		std::transform(normalized.begin(), normalized.end(), normalized.begin(), [](wchar_t c)
			{
				wchar_t r = static_cast<wchar_t>(std::towlower(c));
				return r == L'\\' ? L'/' : r;
			});

		uint64_t hash = 1469598103934665603ull;
		hash = Fnv1aAppend(hash, normalized.data(), normalized.size() * sizeof(wchar_t));
		hash = Fnv1aAppend(hash, &size, sizeof(size));
		hash = Fnv1aAppend(hash, &ticks, sizeof(ticks));
		const uint32_t cs = static_cast<uint32_t>(colorSpace);
		hash = Fnv1aAppend(hash, &cs, sizeof(cs));

		const std::filesystem::path dir = std::filesystem::path(L"AssetCache") / L"TextureCache";
		std::filesystem::create_directories(dir, ec);
		if (ec) return false;

		outPath = dir / (ToHex16(hash) + (colorSpace == Texture::ColorSpace::SRGB ? L"_srgb.dds" : L"_linear.dds"));
		return true;
	}

	constexpr std::uint32_t kTextureDdsCacheVersion = 2u;

	AssetMeta::CacheLookup ResolveTextureMetaCache(const wchar_t* filePath, Texture::ColorSpace colorSpace)
	{
		if (!filePath || !*filePath) return {};
		const std::filesystem::path source(filePath);
		const bool srgb = colorSpace == Texture::ColorSpace::SRGB;
		return AssetMeta::ResolveCache(source, AssetMeta::AssetType::Texture,
			srgb ? "dds-srgb" : "dds-linear", kTextureDdsCacheVersion,
			std::filesystem::path("AssetCache") / "TextureCache", ".dds", srgb ? "srgb" : "linear");
	}

	bool TryLoadDdsScratch(const wchar_t* filePath, TexMetadata& metadata, ScratchImage& scratchImg)
	{
		if (!filePath || !*filePath) return false;
		metadata = TexMetadata{};
		scratchImg.Release();
		HRESULT hrTex = LoadFromDDSFile(filePath, DDS_FLAGS_NONE, &metadata, scratchImg);
		return SUCCEEDED(hrTex) && scratchImg.GetImageCount() > 0;
	}

	void TrySaveTextureDdsCache(const std::filesystem::path& cachePath, const TexMetadata& metadata, const ScratchImage& scratchImg)
	{
		if (cachePath.empty() || scratchImg.GetImageCount() == 0) return;
		std::error_code ec;
		std::filesystem::create_directories(cachePath.parent_path(), ec);
		if (ec) return;
		(void)SaveToDDSFile(scratchImg.GetImages(), scratchImg.GetImageCount(), metadata, DDS_FLAGS_NONE, cachePath.c_str());
	}

	bool DecodeTextureSourceToScratch(const wchar_t* filePath, Texture::ColorSpace resolvedColorSpace,
		TexMetadata& metadata, ScratchImage& scratchImg)
	{
		if (!filePath || !*filePath) return false;
		const std::wstring lowerPath = ToLowerPath(filePath);
		HRESULT hrTex = E_FAIL;
		if (EndsWithInsensitive(lowerPath, L".tga"))
		{
			hrTex = LoadFromTGAFile(filePath, &metadata, scratchImg);
		}
		else
		{
			hrTex = LoadFromWICFile(filePath, DirectX::WIC_FLAGS_NONE, &metadata, scratchImg);
		}
		if (FAILED(hrTex)) return false;

		const DXGI_FORMAT uploadFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
		if (metadata.format != uploadFormat)
		{
			ScratchImage converted;
			const HRESULT hrConv = Convert(
				scratchImg.GetImages(), scratchImg.GetImageCount(), metadata, uploadFormat,
				TEX_FILTER_DEFAULT, TEX_THRESHOLD_DEFAULT, converted);
			if (FAILED(hrConv)) return false;
			scratchImg = std::move(converted);
			metadata = scratchImg.GetMetadata();
		}

		if (metadata.mipLevels == 1)
		{
			ScratchImage mipChain;
			const HRESULT hrMip = GenerateMipMaps(
				scratchImg.GetImages(), scratchImg.GetImageCount(), metadata,
				TEX_FILTER_DEFAULT, 0, mipChain);
			if (SUCCEEDED(hrMip))
			{
				scratchImg = std::move(mipChain);
				metadata = scratchImg.GetMetadata();
			}
		}

		metadata = scratchImg.GetMetadata();
		metadata.format = ToTextureFormat(resolvedColorSpace);
		(void)scratchImg.OverrideFormat(metadata.format);
		return scratchImg.GetImageCount() > 0;
	}

	// CPU から書き込む転送用バッファ。
	ComPtr<ID3D12Resource> CreateUploadBuffer(ID3D12Device* device, UINT64 byteSize)
	{
		D3D12_HEAP_PROPERTIES uploadHeapProps{};
		uploadHeapProps.Type = D3D12_HEAP_TYPE_UPLOAD;
		uploadHeapProps.CreationNodeMask = 1;
		uploadHeapProps.VisibleNodeMask = 1;
		D3D12_RESOURCE_DESC uploadDesc{};
		uploadDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		uploadDesc.Width = byteSize;
		uploadDesc.Height = 1;
		uploadDesc.DepthOrArraySize = 1;
		uploadDesc.MipLevels = 1;
		uploadDesc.Format = DXGI_FORMAT_UNKNOWN;
		uploadDesc.SampleDesc.Count = 1;
		uploadDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		ComPtr<ID3D12Resource> uploadBuffer;
		if (FAILED(device->CreateCommittedResource(&uploadHeapProps, D3D12_HEAP_FLAG_NONE, &uploadDesc,
			D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&uploadBuffer))))
		{
			return nullptr;
		}
		return uploadBuffer;
	}

	// Upload batch 中ならその CommandList を使い、そうでなければ単発で開く (autoClose=true なら使い終わりに閉じる)。
	ID3D12GraphicsCommandList* AcquireUploadCommandList(Dx12Device& devMgr, bool& autoClose)
	{
		autoClose = !devMgr.IsUploadBatchActive();
		ID3D12GraphicsCommandList* list = autoClose ? nullptr : devMgr.GetUploadCmdListIfOpen();
		return list ? list : devMgr.BeginUploadCommands();
	}

	void LogTextureUploadFailure(const char* logTag, const char* what)
	{
		Debug::Logger::Instance().Warn("Texture", "%s: %s failed.", logTag, what);
	}

	// 転送元の1枚分 (subresource)。rowPitch は転送元の1行のバイト数。
	struct SubresourceSource
	{
		const uint8_t* pixels = nullptr;
		size_t rowPitch = 0;
	};

	// texDesc の Texture2D を DEFAULT ヒープへ作り、全 subresource を転送して SRV を作る。
	// sources は subresource 番号順 (配列要素 × Mip)。pixels が無いものは転送しない。
	bool CreateTextureFromSubresources(
		ID3D12Device* device, const D3D12_RESOURCE_DESC& texDesc, const std::vector<SubresourceSource>& sources,
		const char* logTag, ComPtr<ID3D12Resource>& texture, D3D12_RESOURCE_STATES& state, UINT& srvIndex)
	{
		D3D12_HEAP_PROPERTIES texHeapProps{};
		texHeapProps.Type = D3D12_HEAP_TYPE_DEFAULT;
		texHeapProps.CreationNodeMask = 1;
		texHeapProps.VisibleNodeMask = 1;
		if (FAILED(device->CreateCommittedResource(&texHeapProps, D3D12_HEAP_FLAG_NONE, &texDesc,
			D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(texture.ReleaseAndGetAddressOf()))))
		{
			LogTextureUploadFailure(logTag, "CreateCommittedResource");
			return false;
		}
		state = D3D12_RESOURCE_STATE_COPY_DEST;

		const UINT numSubresources = static_cast<UINT>(sources.size());
		std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints(numSubresources);
		std::vector<UINT> numRows(numSubresources);
		std::vector<UINT64> rowSizes(numSubresources);
		UINT64 totalUploadSize = 0;
		device->GetCopyableFootprints(&texDesc, 0, numSubresources, 0,
			footprints.data(), numRows.data(), rowSizes.data(), &totalUploadSize);

		ComPtr<ID3D12Resource> uploadBuffer = CreateUploadBuffer(device, totalUploadSize);
		if (!uploadBuffer)
		{
			LogTextureUploadFailure(logTag, "CreateCommittedResource(upload)");
			return false;
		}
		BYTE* uploadData = nullptr;
		D3D12_RANGE noRead{ 0, 0 };
		if (FAILED(uploadBuffer->Map(0, &noRead, reinterpret_cast<void**>(&uploadData))) || !uploadData) return false;
		for (UINT sub = 0; sub < numSubresources; ++sub)
		{
			const SubresourceSource& source = sources[sub];
			if (!source.pixels) continue;
			const size_t copyBytes = static_cast<size_t>((std::min)(static_cast<UINT64>(source.rowPitch), rowSizes[sub]));
			for (UINT row = 0; row < numRows[sub]; ++row)
			{
				std::memcpy(
					uploadData + footprints[sub].Offset + static_cast<size_t>(row) * footprints[sub].Footprint.RowPitch,
					source.pixels + static_cast<size_t>(row) * source.rowPitch,
					copyBytes);
			}
		}
		uploadBuffer->Unmap(0, nullptr);

		Dx12Device& devMgr = Dx12Device::Instance();
		bool autoClose = false;
		ID3D12GraphicsCommandList* uploadCmdList = AcquireUploadCommandList(devMgr, autoClose);
		if (!uploadCmdList) return false;
		devMgr.TrackUploadResource(uploadBuffer);

		for (UINT sub = 0; sub < numSubresources; ++sub)
		{
			D3D12_TEXTURE_COPY_LOCATION dst{};
			dst.pResource = texture.Get();
			dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
			dst.SubresourceIndex = sub;
			D3D12_TEXTURE_COPY_LOCATION src{};
			src.pResource = uploadBuffer.Get();
			src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
			src.PlacedFootprint = footprints[sub];
			uploadCmdList->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
		}

		D3D12_RESOURCE_BARRIER barrier{};
		barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
		barrier.Transition.pResource = texture.Get();
		barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
		barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
		barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
		uploadCmdList->ResourceBarrier(1, &barrier);
		state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
		if (autoClose) devMgr.EndUploadCommands();

		srvIndex = gSrvAllocator.Allocate();
		if (srvIndex == UINT32_MAX) return false;
		D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
		srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		srvDesc.Format = texDesc.Format;
		srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
		srvDesc.Texture2D.MipLevels = texDesc.MipLevels;
		device->CreateShaderResourceView(texture.Get(), &srvDesc, gSrvAllocator.GetCpuHandle(srvIndex));
		return true;
	}

	D3D12_RESOURCE_DESC MakeTexture2DDesc(UINT64 width, UINT height, UINT16 arraySize, UINT16 mipLevels, DXGI_FORMAT format)
	{
		D3D12_RESOURCE_DESC texDesc{};
		texDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
		texDesc.Width = width;
		texDesc.Height = height;
		texDesc.DepthOrArraySize = arraySize;
		texDesc.MipLevels = mipLevels;
		texDesc.Format = format;
		texDesc.SampleDesc.Count = 1;
		texDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
		texDesc.Flags = D3D12_RESOURCE_FLAG_NONE;
		return texDesc;
	}

	// ScratchImage の全 subresource を DEFAULT ヒープの Texture2D へ転送し、SRV を作る。
	bool UploadScratchImageToTexture(
		ID3D12Device* device, const ScratchImage& image, const char* logTag,
		ComPtr<ID3D12Resource>& texture, D3D12_RESOURCE_STATES& state, UINT& srvIndex)
	{
		const TexMetadata& metadata = image.GetMetadata();
		const UINT16 mipLevels = static_cast<UINT16>(metadata.mipLevels ? metadata.mipLevels : 1);
		const D3D12_RESOURCE_DESC texDesc = MakeTexture2DDesc(static_cast<UINT64>(metadata.width), static_cast<UINT>(metadata.height),
			static_cast<UINT16>(metadata.arraySize), mipLevels, metadata.format);
		std::vector<SubresourceSource> sources(static_cast<size_t>(mipLevels) * metadata.arraySize);
		for (UINT item = 0; item < static_cast<UINT>(metadata.arraySize); ++item)
		{
			for (UINT mip = 0; mip < mipLevels; ++mip)
			{
				const Image* mipImage = image.GetImage(mip, item, 0);
				if (!mipImage || !mipImage->pixels) continue;
				sources[static_cast<size_t>(item) * mipLevels + mip] = SubresourceSource{ mipImage->pixels, mipImage->rowPitch };
			}
		}
		return CreateTextureFromSubresources(device, texDesc, sources, logTag, texture, state, srvIndex);
	}
}


Texture::Texture()
	: m_srvIndex(UINT32_MAX)
	, m_state(D3D12_RESOURCE_STATE_COMMON)
	, m_revision(1)
	, m_colorSpace(ColorSpace::Linear)
{
}

Texture::Texture(const Texture& other)
	: m_texture(other.m_texture)
	, m_srvIndex(UINT32_MAX)
	, m_state(other.m_state)
	, m_revision(other.m_revision)
	, m_colorSpace(other.m_colorSpace)
	, m_editorAlphaMask(other.m_editorAlphaMask)
	, m_editorAlphaMaskWidth(other.m_editorAlphaMaskWidth)
	, m_editorAlphaMaskHeight(other.m_editorAlphaMaskHeight)
{
	if (other.m_srvIndex != UINT32_MAX)
	{
		auto* device = Dx12Device::Instance().GetDevice();
		if (device)
		{
			const UINT newIndex = gSrvAllocator.Allocate();
			if (newIndex != UINT32_MAX)
			{
				const auto srcHandle = gSrvAllocator.GetCpuHandle(other.m_srvIndex);
				const auto dstHandle = gSrvAllocator.GetCpuHandle(newIndex);
				if (srcHandle.ptr != 0 && dstHandle.ptr != 0)
				{
					device->CopyDescriptorsSimple(1, dstHandle, srcHandle, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
					m_srvIndex = newIndex;
				}
				else
				{
					gSrvAllocator.Free(newIndex);
				}
			}
		}
	}
}

Texture& Texture::operator=(const Texture& other)
{
	if (this != &other)
	{
		Term();
		m_texture = other.m_texture;
		m_state = other.m_state;
		m_revision = other.m_revision;
		m_colorSpace = other.m_colorSpace;
		m_editorAlphaMask = other.m_editorAlphaMask;
		m_editorAlphaMaskWidth = other.m_editorAlphaMaskWidth;
		m_editorAlphaMaskHeight = other.m_editorAlphaMaskHeight;

		if (other.m_srvIndex != UINT32_MAX)
		{
			auto* device = Dx12Device::Instance().GetDevice();
			if (device)
			{
				const UINT newIndex = gSrvAllocator.Allocate();
				if (newIndex != UINT32_MAX)
				{
					const auto srcHandle = gSrvAllocator.GetCpuHandle(other.m_srvIndex);
					const auto dstHandle = gSrvAllocator.GetCpuHandle(newIndex);
					if (srcHandle.ptr != 0 && dstHandle.ptr != 0)
					{
						device->CopyDescriptorsSimple(1, dstHandle, srcHandle, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
						m_srvIndex = newIndex;
					}
					else
					{
						gSrvAllocator.Free(newIndex);
					}
				}
			}
		}
	}
	return *this;
}

Texture::Texture(Texture&& other) noexcept
	: m_texture(std::move(other.m_texture))
	, m_srvIndex(other.m_srvIndex)
	, m_state(other.m_state)
	, m_revision(other.m_revision)
	, m_colorSpace(other.m_colorSpace)
	, m_editorAlphaMask(std::move(other.m_editorAlphaMask))
	, m_editorAlphaMaskWidth(other.m_editorAlphaMaskWidth)
	, m_editorAlphaMaskHeight(other.m_editorAlphaMaskHeight)
{
	other.m_srvIndex = UINT32_MAX;
	other.m_editorAlphaMaskWidth = 0;
	other.m_editorAlphaMaskHeight = 0;
	other.m_state = D3D12_RESOURCE_STATE_COMMON;
	other.m_colorSpace = ColorSpace::Linear;
	other.m_revision++;
}

Texture& Texture::operator=(Texture&& other) noexcept
{
	if (this != &other)
	{
		Term();
		m_texture = std::move(other.m_texture);
		m_srvIndex = other.m_srvIndex;
		m_state = other.m_state;
		m_revision = other.m_revision;
		m_colorSpace = other.m_colorSpace;
		m_editorAlphaMask = std::move(other.m_editorAlphaMask);
		m_editorAlphaMaskWidth = other.m_editorAlphaMaskWidth;
		m_editorAlphaMaskHeight = other.m_editorAlphaMaskHeight;
		other.m_srvIndex = UINT32_MAX;
		other.m_editorAlphaMaskWidth = 0;
		other.m_editorAlphaMaskHeight = 0;
		other.m_state = D3D12_RESOURCE_STATE_COMMON;
		other.m_colorSpace = ColorSpace::Linear;
		other.m_revision++;
	}
	return *this;
}

Texture::~Texture()
{
	Term();
}

void Texture::Term()
{
	const bool hadContent = (m_srvIndex != UINT32_MAX) || (m_texture != nullptr);

	if (m_srvIndex != UINT32_MAX)
	{
		gSrvAllocator.Free(m_srvIndex);
		m_srvIndex = UINT32_MAX;
	}

	m_texture.Reset();
	m_editorAlphaMask.clear();
	m_editorAlphaMaskWidth = 0;
	m_editorAlphaMaskHeight = 0;
	m_state = D3D12_RESOURCE_STATE_COMMON;
	m_colorSpace = ColorSpace::Linear;
	if (hadContent)
	{
		++m_revision;
	}
}

void Texture::Transition(ID3D12GraphicsCommandList* cmdList, D3D12_RESOURCE_STATES newState)
{
	TransitionResource(cmdList, m_texture.Get(), m_state, newState);
}

D3D12_GPU_DESCRIPTOR_HANDLE Texture::GetSrvGpuHandle() const
{
	D3D12_GPU_DESCRIPTOR_HANDLE handle{};
	handle.ptr = 0;

	if (m_srvIndex == UINT32_MAX)
	{
		return handle;
	}

	return gSrvAllocator.GetGpuHandle(m_srvIndex);
}

bool Texture::LoadFromMemoryWIC(ID3D12Device* dev, ID3D12CommandQueue* queue, const uint8_t* data, size_t size, ColorSpace colorSpace)
{
	(void)dev;
	(void)queue;
	(void)data;
	(void)size;
	(void)colorSpace;
	return false;
}

bool Texture::CreateFromRenderTarget(ID3D12Device* device, ID3D12Resource* resource, DXGI_FORMAT format)
{
	Term();

	if (!device || !resource)
	{
		return false;
	}

	m_texture = resource;
	m_state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
	m_colorSpace = ColorSpace::Linear;

	m_srvIndex = gSrvAllocator.Allocate();

	D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
	srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
	srvDesc.Format = format;
	srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
	srvDesc.Texture2D.MostDetailedMip = 0;
	srvDesc.Texture2D.MipLevels = 1;
	srvDesc.Texture2D.PlaneSlice = 0;
	srvDesc.Texture2D.ResourceMinLODClamp = 0.0f;

	D3D12_CPU_DESCRIPTOR_HANDLE cpuHandle = gSrvAllocator.GetCpuHandle(m_srvIndex);

	device->CreateShaderResourceView(
		m_texture.Get(),
		&srvDesc,
		cpuHandle);

	++m_revision;
	return true;
}

bool Texture::LoadFromFile(ID3D12Device* dev, ID3D12CommandQueue* queue, const std::string& pathUtf8, ColorSpace colorSpace)
{
	if (!dev || !queue) return false;

	if (pathUtf8.empty()) return false;

	int len = MultiByteToWideChar(CP_UTF8, 0,
		pathUtf8.c_str(),
		static_cast<int>(pathUtf8.size()),
		nullptr, 0);
	if (len <= 0) return false;

	std::wstring wpath(len, L'\0');
	MultiByteToWideChar(CP_UTF8, 0,
		pathUtf8.c_str(),
		static_cast<int>(pathUtf8.size()),
		wpath.data(), len);

	return LoadFromWIC(dev, queue, wpath.c_str(), colorSpace);
}

bool Texture::LoadFromFile(const wchar_t* filePath, ColorSpace colorSpace)
{
	if (!filePath) return false;

	auto& devMgr = Dx12Device::Instance();
	auto* dev = devMgr.GetDevice();
	auto* queue = devMgr.GetCommandQueue();

	if (!dev || !queue) return false;

	return LoadFromWIC(dev, queue, filePath, colorSpace);
}

bool Texture::LoadFromFile(const std::string& pathUtf8, ColorSpace colorSpace)
{
	auto& devMgr = Dx12Device::Instance();
	auto* dev = devMgr.GetDevice();
	auto* queue = devMgr.GetCommandQueue();
	if (!dev || !queue) return false;

	return LoadFromFile(dev, queue, pathUtf8, colorSpace);
}

void Texture::GetSize(uint32_t& width, uint32_t& height) const
{
	width = 0;
	height = 0;

	if (!m_texture)
	{
		return;
	}

	auto desc = m_texture->GetDesc();
	width = static_cast<uint32_t>(desc.Width);
	height = static_cast<uint32_t>(desc.Height);
}


void Texture::BuildEditorAlphaMask(const uint8_t* rgba, uint32_t width, uint32_t height, size_t rowPitch)
{
	m_editorAlphaMask.clear();
	m_editorAlphaMaskWidth = 0;
	m_editorAlphaMaskHeight = 0;
	if (!rgba || width == 0 || height == 0 || rowPitch < static_cast<size_t>(width) * 4u) return;

	constexpr uint32_t kMaxMaskDimension = 256;
	const float scale = (std::min)(1.0f,
		static_cast<float>(kMaxMaskDimension) / static_cast<float>((std::max)(width, height)));
	const uint32_t maskWidth = (std::max)(1u, static_cast<uint32_t>(std::ceil(static_cast<float>(width) * scale)));
	const uint32_t maskHeight = (std::max)(1u, static_cast<uint32_t>(std::ceil(static_cast<float>(height) * scale)));

	std::vector<uint8_t> mask(static_cast<size_t>(maskWidth) * static_cast<size_t>(maskHeight), 0);
	bool hasTransparentPixel = false;
	for (uint32_t y = 0; y < height; ++y)
	{
		const uint8_t* row = rgba + static_cast<size_t>(y) * rowPitch;
		const uint32_t my = (std::min)(maskHeight - 1u,
			static_cast<uint32_t>((static_cast<uint64_t>(y) * maskHeight) / height));
		for (uint32_t x = 0; x < width; ++x)
		{
			const uint8_t alpha = row[static_cast<size_t>(x) * 4u + 3u];
			hasTransparentPixel = hasTransparentPixel || alpha < 255u;
			const uint32_t mx = (std::min)(maskWidth - 1u,
				static_cast<uint32_t>((static_cast<uint64_t>(x) * maskWidth) / width));
			uint8_t& dst = mask[static_cast<size_t>(my) * maskWidth + mx];
			dst = (std::max)(dst, alpha);
		}
	}

	if (!hasTransparentPixel) return;
	m_editorAlphaMask = std::move(mask);
	m_editorAlphaMaskWidth = maskWidth;
	m_editorAlphaMaskHeight = maskHeight;
}

bool Texture::IsAlphaVisible(float u, float v, uint8_t threshold) const
{
	if (m_editorAlphaMask.empty() || m_editorAlphaMaskWidth == 0 || m_editorAlphaMaskHeight == 0)
		return true;
	if (!std::isfinite(u) || !std::isfinite(v)) return false;

	const float cu = std::clamp(u, 0.0f, 1.0f);
	const float cv = std::clamp(v, 0.0f, 1.0f);
	const uint32_t x = (std::min)(m_editorAlphaMaskWidth - 1u,
		static_cast<uint32_t>(cu * static_cast<float>(m_editorAlphaMaskWidth)));
	const uint32_t y = (std::min)(m_editorAlphaMaskHeight - 1u,
		static_cast<uint32_t>(cv * static_cast<float>(m_editorAlphaMaskHeight)));
	return m_editorAlphaMask[static_cast<size_t>(y) * m_editorAlphaMaskWidth + x] >= threshold;
}

bool Texture::CreateFromRGBA8(
	ID3D12Device* device,
	ID3D12CommandQueue* queue,
	const uint8_t* rgba,
	uint32_t width,
	uint32_t height,
	ColorSpace colorSpace)
{
	Dx12Device& devMgr = Dx12Device::Instance();
	if (devMgr.IsFrameCommandListOpen())
	{
		// メイン描画CommandList記録中に別のDirect Uploadを割り込ませない。
		// 呼び出し側はUpdate/EditorPreviewで再試行する。
		Debug::Logger::Instance().Trace("Texture", "CreateFromRGBA8 deferred: frame command list is open.");
		return false;
	}

	Term();
	if (!device || !queue || !rgba || width == 0 || height == 0) return false;

	BuildEditorAlphaMask(rgba, width, height, static_cast<size_t>(width) * 4u);

	const DXGI_FORMAT format = (colorSpace == ColorSpace::SRGB) ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
	const D3D12_RESOURCE_DESC texDesc = MakeTexture2DDesc(width, height, 1, 1, format);
	const std::vector<SubresourceSource> sources{ SubresourceSource{ rgba, static_cast<size_t>(width) * 4u } };
	if (!CreateTextureFromSubresources(device, texDesc, sources, "Texture::CreateFromRGBA8", m_texture, m_state, m_srvIndex))
	{
		Term();
		return false;
	}

	m_colorSpace = colorSpace;
	++m_revision;
	return true;
}

bool Texture::UpdateRGBA8Rows(const uint8_t* rgba, uint32_t width, uint32_t height, uint32_t rowBegin, uint32_t rowEnd)
{
	Dx12Device& devMgr = Dx12Device::Instance();
	if (devMgr.IsFrameCommandListOpen()) return false;
	if (!m_texture || !rgba || width == 0 || height == 0) return false;

	const D3D12_RESOURCE_DESC texDesc = m_texture->GetDesc();
	if (texDesc.Width != width || texDesc.Height != height || texDesc.MipLevels != 1) return false;
	rowEnd = (std::min)(rowEnd, height);
	if (rowBegin >= rowEnd) return true;
	const uint32_t rows = rowEnd - rowBegin;

	auto* device = devMgr.GetDevice();
	if (!device) return false;

	// 書き換える行だけの転送用バッファ（行の幅は 256 バイト境界にそろえる）。
	const UINT srcPitch = width * 4u;
	const UINT rowPitch = (srcPitch + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1u) & ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1u);
	ComPtr<ID3D12Resource> uploadBuffer = CreateUploadBuffer(device, static_cast<UINT64>(rowPitch) * rows);
	if (!uploadBuffer) return false;
	BYTE* uploadData = nullptr;
	D3D12_RANGE readRange{ 0, 0 };
	if (FAILED(uploadBuffer->Map(0, &readRange, reinterpret_cast<void**>(&uploadData))) || !uploadData) return false;
	for (UINT row = 0; row < rows; ++row)
	{
		std::memcpy(uploadData + static_cast<size_t>(row) * rowPitch,
			rgba + static_cast<size_t>(rowBegin + row) * srcPitch, srcPitch);
	}
	uploadBuffer->Unmap(0, nullptr);

	bool autoClose = false;
	ID3D12GraphicsCommandList* cmd = AcquireUploadCommandList(devMgr, autoClose);
	if (!cmd) return false;
	devMgr.TrackUploadResource(uploadBuffer);

	// 同じキューで順に実行されるので、前のフレームの描画が読み終わってから書き換わる。
	D3D12_RESOURCE_BARRIER toCopy{};
	toCopy.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
	toCopy.Transition.pResource = m_texture.Get();
	toCopy.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
	toCopy.Transition.StateBefore = m_state;
	toCopy.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
	if (m_state != D3D12_RESOURCE_STATE_COPY_DEST) cmd->ResourceBarrier(1, &toCopy);

	D3D12_TEXTURE_COPY_LOCATION dst{};
	dst.pResource = m_texture.Get();
	dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
	dst.SubresourceIndex = 0;
	D3D12_TEXTURE_COPY_LOCATION src{};
	src.pResource = uploadBuffer.Get();
	src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
	src.PlacedFootprint.Offset = 0;
	src.PlacedFootprint.Footprint.Format = texDesc.Format;
	src.PlacedFootprint.Footprint.Width = width;
	src.PlacedFootprint.Footprint.Height = rows;
	src.PlacedFootprint.Footprint.Depth = 1;
	src.PlacedFootprint.Footprint.RowPitch = rowPitch;
	cmd->CopyTextureRegion(&dst, 0, rowBegin, 0, &src, nullptr);

	D3D12_RESOURCE_BARRIER toRead = toCopy;
	toRead.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
	toRead.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
	cmd->ResourceBarrier(1, &toRead);
	m_state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

	if (autoClose) devMgr.EndUploadCommands();
	++m_revision;
	return true;
}

bool Texture::CreateFromRGBA8(
	const uint8_t* rgba,
	uint32_t width,
	uint32_t height,
	ColorSpace colorSpace)
{
	auto& devMgr = Dx12Device::Instance();
	auto* dev = devMgr.GetDevice();
	auto* queue = devMgr.GetCommandQueue();
	if (!dev || !queue) return false;
	return CreateFromRGBA8(dev, queue, rgba, width, height, colorSpace);
}


namespace
{
	// 変換済み DDS を AssetCache へ保存し、書けていれば meta へ登録する。
	bool SaveAndCommitTextureDdsCache(
		const std::filesystem::path& source, Texture::ColorSpace colorSpace,
		const std::filesystem::path& cachePath, const TexMetadata& metadata, const ScratchImage& image)
	{
		TrySaveTextureDdsCache(cachePath, metadata, image);
		g_cacheBuilds.fetch_add(1, std::memory_order_relaxed);
		std::error_code ec;
		if (!std::filesystem::exists(cachePath, ec) || ec) return false;
		const bool srgb = colorSpace == Texture::ColorSpace::SRGB;
		AssetMeta::CommitCache(source, AssetMeta::AssetType::Texture,
			srgb ? "dds-srgb" : "dds-linear", kTextureDdsCacheVersion, cachePath);
		return true;
	}

	// 画像ファイルを ScratchImage へ読む。
	// - .dds はそのままGPU向けバイナリとして読む。
	// - .tga は DirectXTex の TGA loader、その他は WIC で初回だけデコードする。
	// - RGBA8化・Mip生成後は AssetCache/TextureCache/*.dds に保存し、次回以降のデコードを省く。
	bool LoadTextureScratch(const wchar_t* filePath, Texture::ColorSpace colorSpace, ScratchImage& scratchImg)
	{
		TexMetadata metadata{};
		if (EndsWithInsensitive(ToLowerPath(filePath), L".dds"))
		{
			// DDS自体が実行用バイナリなので変換cacheは不要。ただしGUID/metaは作る。
			AssetMeta::EnsureMeta(std::filesystem::path(filePath), AssetMeta::AssetType::Texture);
			if (TryLoadDdsScratch(filePath, metadata, scratchImg)) return true;
			Debug::Logger::Instance().Warn("Texture", "LoadFromWIC: LoadFromDDSFile failed.");
			return false;
		}

		const AssetMeta::CacheLookup cache = ResolveTextureMetaCache(filePath, colorSpace);
		if (cache.valid && TryLoadDdsScratch(cache.cachePath.c_str(), metadata, scratchImg)) return true;

		// v7以前のtimestamp-hash DDSを一度だけGUID cacheへ移行する。それも無ければ元画像をデコードする。
		std::filesystem::path legacyPath;
		const bool loadedLegacy =
			TryBuildLegacyTextureDdsCachePath(filePath, colorSpace, legacyPath) &&
			std::filesystem::exists(legacyPath) && TryLoadDdsScratch(legacyPath.c_str(), metadata, scratchImg);
		if (!loadedLegacy && !DecodeTextureSourceToScratch(filePath, colorSpace, metadata, scratchImg))
		{
			Debug::Logger::Instance().Warn("Texture", "LoadFromWIC: texture decode/cache build failed.");
			return false;
		}
		if (!cache.cachePath.empty())
			SaveAndCommitTextureDdsCache(std::filesystem::path(filePath), colorSpace, cache.cachePath, metadata, scratchImg);
		return true;
	}
}

bool Texture::CreateFromRGBA8Mipmapped(
	ID3D12Device* device,
	ID3D12CommandQueue* queue,
	const uint8_t* rgba,
	uint32_t width,
	uint32_t height,
	ColorSpace colorSpace,
	uint32_t maxMipLevels,
	bool normalizeNormalMapMips)
{
	Dx12Device& devMgr = Dx12Device::Instance();
	if (devMgr.IsFrameCommandListOpen())
	{
		// 描画CommandList記録中のDirect Uploadは既存Texture生成と同じく次フレームへ延期する。
		Debug::Logger::Instance().Trace("Texture", "CreateFromRGBA8Mipmapped deferred: frame command list is open.");
		return false;
	}

	Term();
	if (!device || !queue || !rgba || width == 0 || height == 0)
		return false;

	BuildEditorAlphaMask(rgba, width, height, static_cast<size_t>(width) * 4u);

	ScratchImage source;
	if (FAILED(source.Initialize2D(
		DXGI_FORMAT_R8G8B8A8_UNORM,
		static_cast<size_t>(width),
		static_cast<size_t>(height),
		1, 1)))
	{
		return false;
	}

	const Image* sourceImage = source.GetImage(0, 0, 0);
	if (!sourceImage || !sourceImage->pixels) return false;
	for (uint32_t row = 0; row < height; ++row)
	{
		std::memcpy(
			sourceImage->pixels + static_cast<size_t>(row) * sourceImage->rowPitch,
			rgba + static_cast<size_t>(row) * static_cast<size_t>(width) * 4u,
			static_cast<size_t>(width) * 4u);
	}

	ScratchImage mipChain;
	const size_t requestedLevels = static_cast<size_t>(maxMipLevels);
	HRESULT hrMip = GenerateMipMaps(
		source.GetImages(),
		source.GetImageCount(),
		source.GetMetadata(),
		TEX_FILTER_DEFAULT,
		requestedLevels,
		mipChain);
	if (FAILED(hrMip) || mipChain.GetImageCount() == 0)
	{
		Debug::Logger::Instance().Warn("Texture", "CreateFromRGBA8Mipmapped: GenerateMipMaps failed.");
		return false;
	}

	// Normal Mapの縮小Mipでは平均ベクトルの長さを残す。
	// 各Mipを再正規化すると、本来縮小で消える微細な凹凸が大きな塊として復活する。
	(void)normalizeNormalMapMips;

	if (!mipChain.OverrideFormat(ToTextureFormat(colorSpace)))
		return false;

	if (!UploadScratchImageToTexture(device, mipChain, "Texture::CreateFromRGBA8Mipmapped", m_texture, m_state, m_srvIndex))
	{
		Term();
		return false;
	}
	m_colorSpace = colorSpace;
	++m_revision;
	return true;
}

bool Texture::CreateFromRGBA8Mipmapped(
	const uint8_t* rgba,
	uint32_t width,
	uint32_t height,
	ColorSpace colorSpace,
	uint32_t maxMipLevels,
	bool normalizeNormalMapMips)
{
	auto& devMgr = Dx12Device::Instance();
	auto* device = devMgr.GetDevice();
	auto* queue = devMgr.GetCommandQueue();
	if (!device || !queue) return false;
	return CreateFromRGBA8Mipmapped(
		device, queue, rgba, width, height, colorSpace,
		maxMipLevels, normalizeNormalMapMips);
}

Texture::LoadStats Texture::GetLoadStats()
{
	LoadStats stats;
	stats.files = g_loadedFiles.load(std::memory_order_relaxed);
	stats.milliseconds = static_cast<double>(g_loadedMicroseconds.load(std::memory_order_relaxed)) / 1000.0;
	stats.bytes = g_loadedBytes.load(std::memory_order_relaxed);
	stats.cacheBuilds = g_cacheBuilds.load(std::memory_order_relaxed);
	return stats;
}

bool Texture::PrimePersistentCache(const std::string& pathUtf8, ColorSpace colorSpace)
{
	if (pathUtf8.empty()) return false;
	std::string resolvedUtf8 = Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(pathUtf8.c_str());
	if (resolvedUtf8.empty()) resolvedUtf8 = pathUtf8;
	const std::filesystem::path source = Win32PathUtils::Utf8ToFsPath(resolvedUtf8);
	if (source.empty()) return false;
	const std::wstring filePath = source.wstring();
	std::lock_guard<std::mutex> cacheLock(TexturePersistentCacheMutex(filePath.c_str()));
	const ColorSpace resolvedColorSpace = ResolveColorSpace(colorSpace, filePath.c_str());
	const std::wstring lowerPath = ToLowerPath(filePath.c_str());

	if (EndsWithInsensitive(lowerPath, L".dds"))
	{
		AssetMeta::EnsureMeta(source, AssetMeta::AssetType::Texture);
		return true;
	}

	auto lookup = ResolveTextureMetaCache(filePath.c_str(), resolvedColorSpace);
	if (lookup.valid) return true;

	TexMetadata metadata{};
	ScratchImage scratchImg;
	std::filesystem::path legacyPath;
	const bool loadedLegacy =
		TryBuildLegacyTextureDdsCachePath(filePath.c_str(), resolvedColorSpace, legacyPath) &&
		std::filesystem::exists(legacyPath) && TryLoadDdsScratch(legacyPath.c_str(), metadata, scratchImg);
	if (!loadedLegacy && !DecodeTextureSourceToScratch(filePath.c_str(), resolvedColorSpace, metadata, scratchImg))
		return false;
	return SaveAndCommitTextureDdsCache(source, resolvedColorSpace, lookup.cachePath, metadata, scratchImg);
}

bool Texture::LoadFromWIC(
	ID3D12Device* device,
	ID3D12CommandQueue* queue,
	const wchar_t* filePath,
	ColorSpace colorSpace)
{
	Term();
	if (!device || !queue || !filePath) return false;

	const auto loadBegin = std::chrono::steady_clock::now();
	ScratchImage scratchImg;
	ColorSpace resolvedColorSpace;
	{
		std::lock_guard<std::mutex> cacheLock(TexturePersistentCacheMutex(filePath));
		resolvedColorSpace = ResolveColorSpace(colorSpace, filePath);
		if (!LoadTextureScratch(filePath, resolvedColorSpace, scratchImg)) return false;
	}

	const Image* img = scratchImg.GetImage(0, 0, 0);
	if (!img) return false;
	if ((img->format == DXGI_FORMAT_R8G8B8A8_UNORM || img->format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB) && img->pixels)
	{
		BuildEditorAlphaMask(img->pixels, static_cast<uint32_t>(img->width), static_cast<uint32_t>(img->height), img->rowPitch);
	}

	if (!UploadScratchImageToTexture(device, scratchImg, "Texture::LoadFromWIC", m_texture, m_state, m_srvIndex))
		return false;
	g_loadedFiles.fetch_add(1, std::memory_order_relaxed);
	g_loadedBytes.fetch_add(scratchImg.GetPixelsSize(), std::memory_order_relaxed);
	g_loadedMicroseconds.fetch_add(static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
		std::chrono::steady_clock::now() - loadBegin).count()), std::memory_order_relaxed);
	m_colorSpace = resolvedColorSpace;
	++m_revision;
	return true;
}
