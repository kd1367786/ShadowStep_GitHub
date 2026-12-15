#include "SceneFactory.h"

void SceneDeleter::operator()(BaseScene* scene) const noexcept
{
	if (!scene)
		return;

	// HotReload DLL内で new されたSceneは、必ず同じDLL内のDestroyRawで破棄する。
	if (SceneDestroyFn destroyFn = scene->TakeExternalDestroyFn())
	{
		destroyFn(scene);
		return;
	}

	delete scene;
}

ScenePtr SceneFactory::MakeScenePtr(BaseScene* scene, SceneDestroyFn destroyFn)
{
	if (scene)
	{
		scene->SetExternalDestroyFn(destroyFn);
	}
	return ScenePtr(scene);
}

SceneFactory& SceneFactory::Instance()
{
	static SceneFactory inst;
	return inst;
}

void SceneFactory::Register(SceneId id, std::string_view label, std::string_view category,
	SceneCreateFn createFn, SceneDestroyFn destroyFn)
{
	RegisterOwned(id, FactoryRegistration::EnumName(id), label, category, 0ull, createFn, destroyFn);
}

void SceneFactory::RegisterOwned(SceneId id,
	std::string_view key,
	std::string_view label,
	std::string_view category,
	uint64_t ownerId,
	SceneCreateFn createFn,
	SceneDestroyFn destroyFn)
{
	if (!createFn)
		return;

	const std::string safeKey = key.empty() ? std::string(label) : std::string(key);
	const std::string safeLabel = label.empty() ? safeKey : std::string(label);
	const std::string safeCategory = category.empty() ? std::string("Other") : std::string(category);

	auto existing = m_byId.find(id);
	if (existing != m_byId.end())
	{
		SceneEntry& e = m_entries[static_cast<size_t>(existing->second)];
		e.id = id;
		e.key = safeKey;
		e.label = safeLabel;
		e.category = safeCategory;
		e.ownerId = ownerId;
		e.create = createFn;
		e.destroy = destroyFn;
		TouchRevision();
		return;
	}

	SceneEntry e;
	e.id = id;
	e.key = safeKey;
	e.label = safeLabel;
	e.category = safeCategory;
	e.ownerId = ownerId;
	e.create = createFn;
	e.destroy = destroyFn;

	m_entries.push_back(std::move(e));
	m_byId[id] = static_cast<int>(m_entries.size()) - 1;
	TouchRevision();
}

ScenePtr SceneFactory::Create(SceneId id) const
{
	auto it = m_byId.find(id);
	if (it == m_byId.end()) return {};

	const SceneEntry& e = m_entries[static_cast<size_t>(it->second)];
	if (!e.create) return {};

	BaseScene* raw = e.create();
	auto scene = MakeScenePtr(raw, e.destroy);
	if (scene)
	{
		scene->SetSceneRegistrationInfo(e.id, e.ownerId, e.key, e.label, e.category);
	}
	return scene;
}

const SceneEntry* SceneFactory::Find(SceneId id) const
{
	auto it = m_byId.find(id);
	if (it == m_byId.end()) return nullptr;
	return &m_entries[static_cast<size_t>(it->second)];
}

bool SceneFactory::TryFindIdByKey(std::string_view key, SceneId& outId) const
{
	for (const auto& e : m_entries)
	{
		if (e.key == key || e.label == key)
		{
			outId = e.id;
			return true;
		}
	}
	return false;
}

bool SceneFactory::IsOwnedBy(SceneId id, uint64_t ownerId) const
{
	if (ownerId == 0) return false;
	const SceneEntry* e = Find(id);
	return e && e->ownerId == ownerId;
}

uint64_t SceneFactory::GetOwnerId(SceneId id) const
{
	const SceneEntry* e = Find(id);
	return e ? e->ownerId : 0ull;
}

std::vector<SceneEntry> SceneFactory::List() const
{
	return m_entries;
}

SceneId SceneFactory::MakeDynamicSceneId(std::string_view key)
{
	// FNV-1a 32bit。最上位bitを立てて固定enumの低い値と分離する。
	uint32_t h = 2166136261u;
	for (const unsigned char c : key)
	{
		h ^= static_cast<uint32_t>(c);
		h *= 16777619u;
	}
	h = (h & 0x7fffffffu) | 0x80000000u;
	if (h == 0x80000000u)
		h = 0x80000001u;
	return static_cast<SceneId>(h);
}

size_t SceneFactory::UnregisterByOwner(uint64_t ownerId)
{
	if (ownerId == 0)
		return 0;

	const size_t before = m_entries.size();
	m_entries.erase(
		std::remove_if(m_entries.begin(), m_entries.end(), [ownerId](const SceneEntry& e)
		{
			return e.ownerId == ownerId;
		}),
		m_entries.end());

	const size_t removed = before - m_entries.size();
	if (removed > 0)
	{
		RebuildIndex();
		TouchRevision();
	}
	return removed;
}

void SceneFactory::RebuildIndex()
{
	m_byId.clear();
	for (size_t i = 0; i < m_entries.size(); ++i)
	{
		m_byId[m_entries[i].id] = static_cast<int>(i);
	}
}
