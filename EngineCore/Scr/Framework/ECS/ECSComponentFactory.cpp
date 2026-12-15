#include "Pch.h"
#include "ECSComponentFactory.h"

namespace ECS
{
	ECSComponentFactory& ECSComponentFactory::Get()
	{
		static ECSComponentFactory s;
		return s;
	}

	void ECSComponentFactory::RegisterRaw(
		std::string_view key,
		int order,
		HasFn has,
		CreateFn create,
		SaveFn save,
		LoadFn load,
		RemoveFn remove,
		ReserveFn reserve)
	{
		RegisterRawOwned(key, order, 0, has, create, save, load, remove, reserve);
	}

	void ECSComponentFactory::RegisterRawOwned(
		std::string_view key,
		int order,
		uint64_t ownerId,
		HasFn has,
		CreateFn create,
		SaveFn save,
		LoadFn load,
		RemoveFn remove,
		ReserveFn reserve)
	{
		std::lock_guard<std::mutex> lock(m_mutex);

		Entry e;
		e.key = std::string(key);
		e.order = order;
		e.ownerId = ownerId;
		e.has = has;
		e.create = create;
		e.save = save;
		e.load = load;
		e.remove = remove;
		e.reserve = reserve;

		auto it = std::find_if(
			m_entries.begin(),
			m_entries.end(),
			[&](const Entry& x) { return x.key == e.key; });

		if (it != m_entries.end())
		{
			*it = std::move(e);
		}
		else
		{
			m_entries.emplace_back(std::move(e));
		}

		std::sort(
			m_entries.begin(),
			m_entries.end(),
			[](const Entry& a, const Entry& b)
			{
				if (a.order != b.order) return a.order < b.order;
				return a.key < b.key;
			});
	}

	bool ECSComponentFactory::TryGet(std::string_view key, Entry& out) const
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		auto it = std::find_if(
			m_entries.begin(),
			m_entries.end(),
			[&](const Entry& e) { return e.key == key; });

		if (it == m_entries.end())
		{
			return false;
		}

		out = *it;
		return true;
	}

	std::vector<ECSComponentFactory::Entry> ECSComponentFactory::List() const
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		return m_entries;
	}

	size_t ECSComponentFactory::UnregisterByOwner(uint64_t ownerId)
	{
		if (ownerId == 0)
		{
			return 0;
		}

		std::lock_guard<std::mutex> lock(m_mutex);
		const size_t before = m_entries.size();

		m_entries.erase(
			std::remove_if(
				m_entries.begin(),
				m_entries.end(),
				[ownerId](const Entry& e) { return e.ownerId == ownerId; }),
			m_entries.end());

		return before - m_entries.size();
	}
}
