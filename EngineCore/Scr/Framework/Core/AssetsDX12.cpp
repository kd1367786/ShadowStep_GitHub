#include "Pch.h"
#include "AssetsDX12.h"

AssetsDX12& AssetsDX12::Instance()
{
	static AssetsDX12 inst;
	return inst;
}

AssetsDX12::AssetsDX12() = default;

AssetsDX12::~AssetsDX12()
{
	ClearData(true);
}

std::shared_ptr<Texture> AssetsDX12::LoadTexture(const std::filesystem::path& path)
{
	return m_textures.Load(path);
}

std::shared_ptr<Texture> AssetsDX12::LoadTexture(const std::filesystem::path& path, bool srgb)
{
	std::error_code ec;
	std::filesystem::path normalized = std::filesystem::absolute(path, ec);
	if (ec) normalized = path;
	normalized = normalized.lexically_normal();
#if defined(_WIN32)
	auto u8 = normalized.generic_u8string();
	std::string key(u8.begin(), u8.end());
	for (char& ch : key)
	{
		const unsigned char c = static_cast<unsigned char>(ch);
		if (c >= 'A' && c <= 'Z') ch = static_cast<char>(c - 'A' + 'a');
	}
#else
	std::string key = normalized.generic_string();
#endif
	key += srgb ? "|srgb" : "|linear";

	auto& devMgr = Dx12Device::Instance();
	auto* device = devMgr.GetDevice();
	auto* queue = devMgr.GetCommandQueue();
	if (!device || !queue) return nullptr;

	return m_textures.Load(key, [device, queue, normalized, srgb](Texture& texture)
	{
#if defined(_WIN32)
		auto p8 = normalized.generic_u8string();
		const std::string pathUtf8(p8.begin(), p8.end());
#else
		const std::string pathUtf8 = normalized.generic_string();
#endif
		return texture.LoadFromFile(
			device, queue, pathUtf8,
			srgb ? Texture::ColorSpace::SRGB : Texture::ColorSpace::Linear);
	});
}

std::shared_ptr<ModelData> AssetsDX12::LoadModel(const std::filesystem::path& path)
{
	return m_models.Load(path);
}

void AssetsDX12::ClearData(bool force)
{
	m_textures.ClearData(force);
	m_models.ClearData(force);
}
