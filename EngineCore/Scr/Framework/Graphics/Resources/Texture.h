#pragma once
#include "Framework/Core/EngineCoreAPI.h"

#include <wrl.h>
#include <d3d12.h>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

class ENGINECORE_API Texture
{
public:
	enum class ColorSpace
	{
		Auto,   // ファイル名から推定する。カラー/アルベド/発光はsRGB、データマップはLinear。
		Linear, // サンプル値をそのまま返す。法線/高さ/metallic/roughness/AO/マスク用。
		SRGB    // SRVでハードウェアsRGBデコードする。baseColor/albedo/diffuse/emissive/sprite用。
	};

public:
	Texture();
	~Texture();

	Texture(const Texture& other);
	Texture& operator=(const Texture& other);

	Texture(Texture&& other) noexcept;
	Texture& operator=(Texture&& other) noexcept;

	bool LoadFromWIC(
		ID3D12Device* device,
		ID3D12CommandQueue* queue,
		const wchar_t* filePath,
		ColorSpace colorSpace = ColorSpace::Auto);

	// CPU/disk only. Decode + mip generation + GUID DDS cache creation can run on
	// the scene warmup worker before the main thread creates D3D12 resources.
	// 起動してから画像ファイルを読んだ累計（枚数・かかった時間・GPUへ送った量）。ロード時間の内訳を記録するのに使う。
	struct LoadStats
	{
		uint32_t files = 0;
		double milliseconds = 0.0;
		uint64_t bytes = 0;
		uint32_t cacheBuilds = 0; // キャッシュが無く、元画像から作り直した枚数
	};
	static LoadStats GetLoadStats();

	static bool PrimePersistentCache(
		const std::string& pathUtf8,
		ColorSpace colorSpace = ColorSpace::Auto);

	void Term();

	ID3D12Resource* GetResource() const { return m_texture.Get(); }

	// 必要な場合だけリソースステートを追跡する。
	// 多くのテクスチャは PIXEL_SHADER_RESOURCE のままだが、将来のコピー/RT/UAV用途のために追跡しておく。
	void Transition(ID3D12GraphicsCommandList* cmdList, D3D12_RESOURCE_STATES newState);

	D3D12_RESOURCE_STATES GetState() const { return m_state; }

	// SRVディスクリプタのインデックスを取得する。
	UINT GetSrvIndex() const { return m_srvIndex; }
	uint64_t GetRevision() const { return m_revision; }

	// シェーダーから参照するSRVのGPUハンドルを取得する。
	D3D12_GPU_DESCRIPTOR_HANDLE GetSrvGpuHandle() const;

	bool LoadFromMemoryWIC(ID3D12Device* dev, ID3D12CommandQueue* queue,
		const uint8_t* data, size_t size,
		ColorSpace colorSpace = ColorSpace::Auto);

	// RGBA8メモリから直接テクスチャを作る。
	// StringRenderのフォントアトラスなど、ファイルを経由しない2D描画用。
	bool CreateFromRGBA8(ID3D12Device* device,
		ID3D12CommandQueue* queue,
		const uint8_t* rgba,
		uint32_t width,
		uint32_t height,
		ColorSpace colorSpace = ColorSpace::Linear);
	bool CreateFromRGBA8(const uint8_t* rgba,
		uint32_t width,
		uint32_t height,
		ColorSpace colorSpace = ColorSpace::Linear);

	// CreateFromRGBA8 で作った同じ大きさのテクスチャの、rowBegin〜rowEnd-1 行だけを書き換える。
	// 作り直し（GPU待ち・新しいリソース・全体の転送）をせずに済むので、フォントアトラスへ文字が
	// 増えた時の更新に使う。rgba は全体（width × height）の先頭。描画コマンド記録中は false。
	bool UpdateRGBA8Rows(const uint8_t* rgba, uint32_t width, uint32_t height, uint32_t rowBegin, uint32_t rowEnd);

	// RGBA8メモリからMipMap付きTextureを作る。
	// 高周波の地形Textureなどを遠距離表示した際のモアレ・ちらつきを防ぐ。
	// maxMipLevelsはBase Levelを含む。0なら可能な限り最後まで生成する。
	bool CreateFromRGBA8Mipmapped(ID3D12Device* device,
		ID3D12CommandQueue* queue,
		const uint8_t* rgba,
		uint32_t width,
		uint32_t height,
		ColorSpace colorSpace = ColorSpace::Linear,
		uint32_t maxMipLevels = 0,
		bool normalizeNormalMapMips = false);
	bool CreateFromRGBA8Mipmapped(const uint8_t* rgba,
		uint32_t width,
		uint32_t height,
		ColorSpace colorSpace = ColorSpace::Linear,
		uint32_t maxMipLevels = 0,
		bool normalizeNormalMapMips = false);

	bool CreateFromRenderTarget(ID3D12Device* device, ID3D12Resource* resource, DXGI_FORMAT format);

	// UTF-8パスと device/queue を指定して読み込む。
	bool LoadFromFile(ID3D12Device* dev,
		ID3D12CommandQueue* queue,
		const std::string& pathUtf8,
		ColorSpace colorSpace = ColorSpace::Auto);
	bool LoadFromFile(const wchar_t* filePath,
		ColorSpace colorSpace = ColorSpace::Auto);
	bool LoadFromFile(const std::string& pathUtf8,
		ColorSpace colorSpace = ColorSpace::Auto);

	ColorSpace GetColorSpace() const { return m_colorSpace; }
	bool IsSRGB() const { return m_colorSpace == ColorSpace::SRGB; }

	void GetSize(uint32_t& width, uint32_t& height) const;

	// Editor viewport picking uses a small CPU alpha mask. GPU-only/render-target
	// textures simply fall back to rectangle hit testing.
	bool IsAlphaVisible(float u, float v, uint8_t threshold = 8) const;

private:
	void BuildEditorAlphaMask(const uint8_t* rgba, uint32_t width, uint32_t height, size_t rowPitch);

	Microsoft::WRL::ComPtr<ID3D12Resource> m_texture;
	UINT m_srvIndex; // gSrvAllocator のインデックス。未割り当て時は UINT_MAX。

	// 内部リソースの状態追跡。
	D3D12_RESOURCE_STATES m_state = D3D12_RESOURCE_STATE_COMMON;
	uint64_t m_revision = 1;
	ColorSpace m_colorSpace = ColorSpace::Linear;

	std::vector<uint8_t> m_editorAlphaMask;
	uint32_t m_editorAlphaMaskWidth = 0;
	uint32_t m_editorAlphaMaskHeight = 0;
};
