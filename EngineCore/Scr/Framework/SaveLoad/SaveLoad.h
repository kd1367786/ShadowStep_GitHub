#pragma once
#include "Framework/Core/EngineCoreAPI.h"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// JSON Scene の runtime 用コンパイル済み表現。
// 元 JSON は編集・保存の正本として残し、実行時はこの sidecar cache を使うことで
// nlohmann::json の巨大 root tree 構築と Entity/Component 構成走査を省く。
struct SceneRuntimeComponentRef
{
	std::uint32_t typeIndex = 0;
	std::uint32_t payloadIndex = 0;
};

struct SceneRuntimeEntity
{
	std::uint32_t sourceIndex = 0xffffffffu;
	std::uint32_t sourceGeneration = 0;
	std::uint32_t updateMask = 0x1ffu;
	std::string name;
	std::vector<SceneRuntimeComponentRef> components;
};

struct SceneRuntimeCache
{
	std::uint64_t sourceSize = 0;
	std::uint64_t sourceHash = 0;
	std::string sourcePath;

	Json sceneData = Json::object();
	Json externalState = Json::object();
	Json gameObjects = Json::array();

	std::vector<std::string> componentTypes;
	// 同一 Component data は Scene 内で 1 回だけ MessagePack -> Json 展開する。
	// 大量に同じ ModelRenderer/Collider を置いた Scene ほど効く。
	std::vector<Json> uniquePayloads;
	std::vector<SceneRuntimeEntity> entities;
	std::vector<std::string> assetPaths;
	std::size_t componentRefCount = 0;
};

class ENGINECORE_API SaveLoad
{
public:

	SaveLoad() = default;
	~SaveLoad() = default;

	// 引数のファイル名を保存先として使う。
	Json BeginSave(std::string filename);
	// 事前に設定されたファイル名を保存先として使う。
	Json BeginSave();
	void EndSave(Json json);

	// 引数のファイル名を読み込み元として使う。
	Json BeginLoad(std::string filename);
	// 事前に設定されたファイル名を読み込み元として使う。
	Json BeginLoad();
	void EndLoad(Json json);

	void SetFilename(const std::string& filename) { m_filename = filename; }
	const std::string& GetFilename() const { return m_filename; }

	// Large scene JSON persistent cache. The source JSON remains authoritative; the cache is
	// automatically invalidated when file size or last-write time changes.
	static Json LoadJsonFileCached(const std::string& filename);
	// SceneManager向け。更新されていないSceneは解析済みJsonをshared_ptrでそのまま再利用し、
	// MessagePack再展開とmulti-MB deep-copyを避ける。
	static std::shared_ptr<const Json> LoadJsonFileSharedCached(const std::string& filename);
	static void RefreshJsonFileCache(const std::string& filename, const Json& json);

	// Visual Studio の停止/再実行をまたいで残る Scene runtime cache。
	// <scene>.json.meta : 人が確認できる metadata
	// <scene>.scene.bin : Entity/Component 構成 + 重複排除済み payload
	// cache が有効で size + last-write が一致すれば元JSONを一切読まない。
	// timestamp が変わった場合だけ FNV64 で再検証し、JSON parse は行わない。
	static std::shared_ptr<const SceneRuntimeCache> LoadSceneRuntimeCacheShared(const std::string& filename);
	static bool PrimeSceneRuntimeCache(const std::string& filename);
	static void RefreshSceneRuntimeCache(const std::string& filename, const Json& json);

	static SaveLoad& Instance();

private:

	Json m_jsonData;
	std::string m_filename;

};
