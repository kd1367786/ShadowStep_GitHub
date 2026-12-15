#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "Framework/Core/EngineCoreAPI.h"
#include "Framework/Core/FactoryRegistrationKey.h"

#include "Framework/Scene/SceneId.h"
#include "Framework/Scene/BaseScene.h"

using SceneCreateFn = BaseScene * (*)();
using SceneDestroyFn = BaseScene::ExternalDestroyFn;

struct ENGINECORE_API SceneDeleter
{
	void operator()(BaseScene* scene) const noexcept;
};

using ScenePtr = std::unique_ptr<BaseScene, SceneDeleter>;

struct SceneEntry
{
	SceneId id{};
	std::string key;
	std::string label;
	std::string category;
	uint64_t ownerId = 0;
	SceneCreateFn create = nullptr;
	SceneDestroyFn destroy = nullptr;
};

class ENGINECORE_API SceneFactory
{
public:
	static SceneFactory& Instance();

	// DLL境界をまたぐSceneは、createFnと同じDLL側のdestroyFnで破棄する。
	static ScenePtr MakeScenePtr(BaseScene* scene, SceneDestroyFn destroyFn = nullptr);

	// 固定SceneId用。アプリ本体のシーンは ownerId=0 として登録する。
	void Register(SceneId id, std::string_view label, std::string_view category,
		SceneCreateFn createFn, SceneDestroyFn destroyFn = nullptr);

	// DLL/HotReload用。ownerIdを持たせることで、DLLアンロード時に登録を安全に解除できる。
	void RegisterOwned(SceneId id,
		std::string_view key,
		std::string_view label,
		std::string_view category,
		uint64_t ownerId,
		SceneCreateFn createFn,
		SceneDestroyFn destroyFn = nullptr);

	ScenePtr Create(SceneId id) const;

	const SceneEntry* Find(SceneId id) const;
	bool TryFindIdByKey(std::string_view key, SceneId& outId) const;
	bool IsOwnedBy(SceneId id, uint64_t ownerId) const;
	uint64_t GetOwnerId(SceneId id) const;
	uint64_t GetRevision() const { return m_revision; }

	// 反映/再読込中にUI側が古い参照を持たないよう、一覧はコピーで返す。
	std::vector<SceneEntry> List() const;

	// scn_* などの文字列キーから、固定enumと衝突しにくい動的SceneIdを作る。
	static SceneId MakeDynamicSceneId(std::string_view key);

	// DLLアンロード時の所有登録解除。
	size_t UnregisterByOwner(uint64_t ownerId);

private:
	SceneFactory() = default;

	struct SceneIdHash
	{
		size_t operator()(SceneId v) const noexcept { return static_cast<size_t>(v); }
	};

	void RebuildIndex();
	void TouchRevision() { ++m_revision; }

	std::vector<SceneEntry> m_entries;
	std::unordered_map<SceneId, int, SceneIdHash> m_byId;
	uint64_t m_revision = 1;
};


template<class T>
BaseScene* CreateSceneForFactory()
{
	return new T();
}

template<class T>
void DestroySceneForFactory(BaseScene* scene)
{
	delete static_cast<T*>(scene);
}

template<class T>
struct SceneAutoRegister
{
	SceneAutoRegister(SceneId id, std::string_view label, std::string_view category)
	{
		SceneFactory::Instance().Register(
			id, label, category,
			&CreateSceneForFactory<T>,
			&DestroySceneForFactory<T>
		);
	}

	SceneAutoRegister(SceneId id, std::string_view category)
		: SceneAutoRegister(id, FactoryRegistration::EnumName(id), category)
	{
	}
};

#define SCN_CONCAT_INNER(a,b) a##b
#define SCN_CONCAT(a,b) SCN_CONCAT_INNER(a,b)

#define REGISTER_SCENE(T, ID, LABEL, CATEGORY) \
	static SceneAutoRegister<T> SCN_CONCAT(_auto_scene_reg_, __LINE__){ ID, LABEL, CATEGORY };

#define REGISTER_SCENE_AUTO(T, ID, CATEGORY) \
	static SceneAutoRegister<T> SCN_CONCAT(_auto_scene_reg_, __LINE__){ ID, CATEGORY };
