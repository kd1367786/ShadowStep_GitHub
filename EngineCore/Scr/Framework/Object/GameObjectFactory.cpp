#include "GameObjectFactory.h"

GameObjectFactory& GameObjectFactory::Get()
{
	static GameObjectFactory s;
	return s;
}

void GameObjectFactory::Register(std::string_view key, std::string_view category,
	GameObjectCreateFn createFn, GameObjectDestroyFn destroyFn)
{
	RegisterOwned(key, category, createFn, destroyFn, 0);
}

void GameObjectFactory::RegisterOwned(std::string_view key, std::string_view category,
	GameObjectCreateFn createFn, GameObjectDestroyFn destroyFn, uint64_t ownerId)
{
	if (!createFn)
		return;

	std::lock_guard<std::mutex> lock(m_mutex);

	Entry e;
	e.key = std::string(key);
	e.category = std::string(category);
	e.create = createFn;
	e.destroy = destroyFn;
	e.ownerId = ownerId;

	m_entries[e.key] = e;
}

void GameObjectFactory::RegisterOwnedDynamic(std::string_view key, std::string_view category,
	GameObjectCreateFn createFn, GameObjectDestroyFn destroyFn, uint64_t ownerId,
	const std::type_info* dynamicType)
{
	RegisterOwned(key, category, createFn, destroyFn, ownerId);
	if (dynamicType)
	{
		RegisterTypeKeyForDynamicType(key, *dynamicType);
	}
}

void GameObjectFactory::RegisterTypeKeyForDynamicType(std::string_view key, const std::type_info& ti)
{
	std::lock_guard<std::mutex> lock(m_mutex);
	const char* name = ti.name();
	m_typeToKey[name ? std::string(name) : std::string()] = std::string(key);
}

bool GameObjectFactory::TryGet(std::string_view key, Entry& out) const
{
	std::lock_guard<std::mutex> lock(m_mutex);

	auto it = m_entries.find(std::string(key));
	if (it == m_entries.end())
		return false;

	out = it->second;
	return true;
}

std::shared_ptr<GameObject> GameObjectFactory::Create(std::string_view key) const
{
	GameObjectCreateFn createFn = nullptr;
	GameObjectDestroyFn destroyFn = nullptr;

	{
		std::lock_guard<std::mutex> lock(m_mutex);

		auto it = m_entries.find(std::string(key));
		if (it == m_entries.end() || !it->second.create)
			return nullptr;

		createFn = it->second.create;
		destroyFn = it->second.destroy;
	}

	GameObject* raw = createFn ? createFn() : nullptr;
	if (!raw)
		return nullptr;

	return std::shared_ptr<GameObject>(raw,
		[destroyFn](GameObject* p)
		{
			if (!p) return;
			if (destroyFn)
				destroyFn(p);
			else
				delete p;
		});
}

std::vector<GameObjectFactory::Entry> GameObjectFactory::List() const
{
	std::lock_guard<std::mutex> lock(m_mutex);

	std::vector<Entry> out;
	out.reserve(m_entries.size());
	for (const auto& kv : m_entries)
		out.push_back(kv.second);

	std::sort(out.begin(), out.end(),
		[](const Entry& a, const Entry& b)
		{
			if (a.category != b.category) return a.category < b.category;
			return a.key < b.key;
		});

	return out;
}

std::vector<std::string> GameObjectFactory::Categories() const
{
	auto list = List();
	std::vector<std::string> cats;
	cats.reserve(list.size());

	for (const auto& e : list)
	{
		if (e.category.empty())
			continue;

		if (std::find(cats.begin(), cats.end(), e.category) == cats.end())
			cats.push_back(e.category);
	}
	return cats;
}

size_t GameObjectFactory::UnregisterByOwner(uint64_t ownerId)
{
	if (ownerId == 0) return 0;

	std::lock_guard<std::mutex> lock(m_mutex);

	size_t removed = 0;
	for (auto it = m_entries.begin(); it != m_entries.end(); )
	{
		if (it->second.ownerId == ownerId)
		{
			it = m_entries.erase(it);
			++removed;
		}
		else
		{
			++it;
		}
	}

	for (auto it = m_typeToKey.begin(); it != m_typeToKey.end(); )
	{
		const auto itEntry = m_entries.find(it->second);
		if (itEntry == m_entries.end() || itEntry->second.ownerId == ownerId)
			it = m_typeToKey.erase(it);
		else
			++it;
	}

	return removed;
}

std::string GameObjectFactory::KeyFromObject(const GameObject& obj) const
{
	std::lock_guard<std::mutex> lock(m_mutex);

	const char* name = typeid(obj).name();
	auto it = m_typeToKey.find(name ? std::string(name) : std::string());
	if (it == m_typeToKey.end())
		return std::string();

	return it->second;
}
