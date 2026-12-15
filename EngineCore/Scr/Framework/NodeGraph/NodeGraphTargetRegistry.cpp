#include "Pch.h"
#include "Framework/NodeGraph/NodeGraphTargetRegistry.h"

namespace Debug::NodeGraph
{
	NodeGraphTargetRegistry& NodeGraphTargetRegistry::Get()
	{
		static NodeGraphTargetRegistry s;
		return s;
	}

	void NodeGraphTargetRegistry::RegisterRaw(std::string_view name,
		int order,
		uint64_t ownerId,
		HasFn has,
		AddFn add,
		RemoveFn remove,
		GetDataFn getData)
	{
		if (name.empty() || !has || !add || !remove || !getData) return;

		Entry entry;
		entry.name = std::string(name);
		entry.order = order;
		entry.ownerId = ownerId;
		entry.has = has;
		entry.add = add;
		entry.remove = remove;
		entry.getData = getData;

		std::lock_guard<std::mutex> lock(m_mutex);
		auto it = std::find_if(m_entries.begin(), m_entries.end(), [&](const Entry& e)
			{
				return e.name == entry.name || (entry.ownerId != 0 && e.ownerId == entry.ownerId && e.name == entry.name);
			});
		if (it != m_entries.end()) *it = std::move(entry);
		else m_entries.push_back(std::move(entry));

		std::stable_sort(m_entries.begin(), m_entries.end(), [](const Entry& a, const Entry& b)
			{
				if (a.order != b.order) return a.order < b.order;
				return a.name < b.name;
			});
	}

	size_t NodeGraphTargetRegistry::UnregisterByOwner(uint64_t ownerId)
	{
		if (ownerId == 0) return 0;
		std::lock_guard<std::mutex> lock(m_mutex);
		const size_t before = m_entries.size();
		m_entries.erase(std::remove_if(m_entries.begin(), m_entries.end(), [ownerId](const Entry& e)
			{
				return e.ownerId == ownerId;
			}), m_entries.end());
		return before - m_entries.size();
	}

	std::vector<NodeGraphTargetRegistry::Entry> NodeGraphTargetRegistry::List() const
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		return m_entries;
	}

	const NodeGraphTargetRegistry::Entry* NodeGraphTargetRegistry::FindFirstTarget(ECS::World& world, ECS::Entity entity) const
	{
		static Entry s_copy;
		std::lock_guard<std::mutex> lock(m_mutex);
		for (const auto& entry : m_entries)
		{
			if (!entry.has) continue;
			if (entry.has(world, entity))
			{
				s_copy = entry;
				return &s_copy;
			}
		}
		return nullptr;
	}

	NodeGraphData* NodeGraphTargetRegistry::GetFirstGraph(ECS::World& world, ECS::Entity entity) const
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		for (const auto& entry : m_entries)
		{
			if (!entry.has || !entry.getData) continue;
			if (!entry.has(world, entity)) continue;
			if (NodeGraphData* graph = entry.getData(world, entity)) return graph;
		}
		return nullptr;
	}
}
