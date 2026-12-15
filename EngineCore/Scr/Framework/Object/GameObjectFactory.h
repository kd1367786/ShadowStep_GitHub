#pragma once
#include "Framework/Core/EngineCoreAPI.h"
#include "Framework/Core/FactoryRegistrationKey.h"

#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <typeinfo>
#include <unordered_map>
#include <vector>
#include <cstdint>

class GameObject;

using GameObjectCreateFn = GameObject* (*)();
using GameObjectDestroyFn = void (*)(GameObject*);

class ENGINECORE_API GameObjectFactory
{
public:
	struct Entry
	{
		std::string key;
		std::string category;
		GameObjectCreateFn create = nullptr;
		GameObjectDestroyFn destroy = nullptr;
		uint64_t ownerId = 0;
	};

	static GameObjectFactory& Get();

	void Register(std::string_view key, std::string_view category,
		GameObjectCreateFn createFn, GameObjectDestroyFn destroyFn = nullptr);
	void RegisterOwned(std::string_view key, std::string_view category,
		GameObjectCreateFn createFn, GameObjectDestroyFn destroyFn, uint64_t ownerId);

	void RegisterTypeKeyForDynamicType(std::string_view key, const std::type_info& ti);
	void RegisterOwnedDynamic(std::string_view key, std::string_view category,
		GameObjectCreateFn createFn, GameObjectDestroyFn destroyFn, uint64_t ownerId,
		const std::type_info* dynamicType);

	template<class T>
	void Register(std::string_view key, std::string_view category)
	{
		RegisterOwned<T>(key, category, 0);
	}

	template<class T>
	void RegisterOwned(std::string_view key, std::string_view category, uint64_t ownerId)
	{
		RegisterOwned(key, category,
			&CreateGameObjectForFactory<T>,
			&DestroyGameObjectForFactory<T>,
			ownerId);

		std::lock_guard<std::mutex> lock(m_mutex);
		const char* name = typeid(T).name();
		m_typeToKey[name ? std::string(name) : std::string()] = std::string(key);
	}

	bool TryGet(std::string_view key, Entry& out) const;

	std::shared_ptr<GameObject> Create(std::string_view key) const;

	std::vector<Entry> List() const;

	std::vector<std::string> Categories() const;

	std::string KeyFromObject(const GameObject& obj) const;

	size_t UnregisterByOwner(uint64_t ownerId);

private:
	GameObjectFactory() = default;

	template<class T>
	static GameObject* CreateGameObjectForFactory()
	{
		return new T();
	}

	template<class T>
	static void DestroyGameObjectForFactory(GameObject* obj)
	{
		delete static_cast<T*>(obj);
	}

private:
	mutable std::mutex m_mutex;
	std::unordered_map<std::string, Entry> m_entries;
	std::unordered_map<std::string, std::string> m_typeToKey;
};

#define GAMEOBJECT_TYPE_KEY(TYPE) FACTORY_REGISTRATION_TYPE_KEY(TYPE)

#define REGISTER_GAMEOBJECT(TYPE, KEY, CATEGORY) \
namespace { \
	struct TYPE##__GameObjectRegistrar { \
		TYPE##__GameObjectRegistrar() { \
			GameObjectFactory::Get().Register<TYPE>((KEY), (CATEGORY)); \
		} \
	}; \
	static TYPE##__GameObjectRegistrar s_##TYPE##__GameObjectRegistrar; \
}

#define REGISTER_GAMEOBJECT_AUTO(TYPE, CATEGORY) REGISTER_GAMEOBJECT(TYPE, GAMEOBJECT_TYPE_KEY(TYPE), CATEGORY)

#define REGISTER_GAMEOBJECT_KEY_AS_CATEGORY(TYPE, KEY) REGISTER_GAMEOBJECT(TYPE, KEY, KEY)
