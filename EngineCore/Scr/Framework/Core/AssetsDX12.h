#pragma once
#include <filesystem>
#include <memory>
#include "Framework/Core/EngineCoreAPI.h"
#include "DataStorageDX12.h"

class Texture;
class ModelData;
class ID3D12Device;
class ID3D12CommandQueue;

// DX12用の簡易アセット管理。
//
// 注意:
// HotReload DLL から DataStorageDX12::Load を直接インライン呼び出しすると、
// std::make_shared の control block / deleter が hotreload.N.dll 側に生成される。
// その DLL をアンロードしたあと EngineCore 側のキャッシュを破棄すると、
// shared_ptr の _Destroy / _Delete_this がアンロード済みDLLを指して終了時に落ちる。
// そのため LoadTexture / LoadModel / ClearData は AssetsDX12.cpp に実体を置き、
// 必ず EngineCore.dll 側で shared_ptr を生成・破棄する。
class ENGINECORE_API AssetsDX12
{
public:
	static AssetsDX12& Instance();

	// テクスチャ / モデルのロード管理。
	std::shared_ptr<Texture> LoadTexture(const std::filesystem::path& path);
	// glTF material import用。色空間までcache keyに含め、同じ画像のGPU uploadを
	// Model/primitiveごとに繰り返さない。srgb=falseはNormal/ORM/AO/Height用。
	std::shared_ptr<Texture> LoadTexture(const std::filesystem::path& path, bool srgb);

	// モデルデータをロードする。
	std::shared_ptr<ModelData> LoadModel(const std::filesystem::path& path);

	void ClearData(bool force = true);

private:
	AssetsDX12();
	~AssetsDX12();

	AssetsDX12(const AssetsDX12&) = delete;
	AssetsDX12& operator=(const AssetsDX12&) = delete;

	DataStorageDX12<Texture> m_textures;
	DataStorageDX12<ModelData> m_models;
};
