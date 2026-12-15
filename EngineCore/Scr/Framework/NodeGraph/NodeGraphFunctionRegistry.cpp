#include "Pch.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"

namespace Debug::NodeGraph
{
	namespace
	{
		bool IsSameKey(const NodeGraphFunctionRegistry::Entry& entry, std::string_view key)
		{
			return entry.key.size() == key.size()
				&& std::equal(entry.key.begin(), entry.key.end(), key.begin(), key.end());
		}

		std::string_view TrimRequiredComponentKey(std::string_view value)
		{
			while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.remove_prefix(1);
			while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.remove_suffix(1);
			return value;
		}

		bool HasRequiredComponent(const NodeGraphFunctionRegistry::Entry& entry, const FunctionContext& context)
		{
			if (entry.requiredComponentKey.empty()) return true;
			if (!context.world || !context.entity.IsValid() || !context.world->IsAlive(context.entity)) return false;

			// "cmp_A|cmp_B" / "cmp_A,cmp_B" / "cmp_A;cmp_B" はOR条件。
			// Editor側と実行側の判定を揃え、Camera系など複数Component対応ノードを正しく実行する。
			std::string_view keys(entry.requiredComponentKey);
			bool hasToken = false;
			size_t start = 0;
			while (start <= keys.size())
			{
				const size_t end = keys.find_first_of("|,;", start);
				const std::string_view token = TrimRequiredComponentKey(keys.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start));
				if (!token.empty())
				{
					hasToken = true;
					ECS::ECSComponentFactory::Entry componentEntry;
					if (ECS::ECSComponentFactory::Instance().TryGet(token, componentEntry) &&
						componentEntry.has &&
						componentEntry.has(*context.world, context.entity))
					{
						return true;
					}
				}
				if (end == std::string_view::npos) break;
				start = end + 1;
			}
			return !hasToken;
		}
	}

	NodeGraphFunctionRegistry& NodeGraphFunctionRegistry::Get()
	{
		static NodeGraphFunctionRegistry s;
		return s;
	}

	void NodeGraphFunctionRegistry::RegisterRaw(std::string_view key,
		std::string_view displayName,
		std::string_view category,
		std::string_view description,
		int order,
		uint64_t ownerId,
		ConfigureNodeFn configureNode,
		DrawInspectorFn drawInspector,
		ExecuteFn execute,
		DrawAddMenuFn drawAddMenu,
		std::string_view requiredComponentKey)
	{
		if (key.empty() || displayName.empty() || !execute) return;

		Entry entry;
		entry.key = std::string(key);
		entry.displayName = std::string(displayName);
		entry.category = category.empty() ? "General" : std::string(category);
		entry.description = std::string(description);
		entry.requiredComponentKey = std::string(requiredComponentKey);
		entry.order = order;
		entry.ownerId = ownerId;
		entry.configureNode = configureNode;
		entry.drawInspector = drawInspector;
		entry.drawAddMenu = drawAddMenu;
		entry.execute = execute;

		std::lock_guard<std::mutex> lock(m_mutex);
		auto it = std::find_if(m_entries.begin(), m_entries.end(), [&](const Entry& current)
			{
				return current.key == entry.key;
			});

		if (it != m_entries.end()) *it = std::move(entry);
		else m_entries.push_back(std::move(entry));

		std::stable_sort(m_entries.begin(), m_entries.end(), [](const Entry& a, const Entry& b)
			{
				if (a.category != b.category) return a.category < b.category;
				if (a.order != b.order) return a.order < b.order;
				return a.displayName < b.displayName;
			});
	}

	size_t NodeGraphFunctionRegistry::UnregisterByOwner(uint64_t ownerId)
	{
		if (ownerId == 0) return 0;

		std::lock_guard<std::mutex> lock(m_mutex);
		const size_t before = m_entries.size();
		m_entries.erase(std::remove_if(m_entries.begin(), m_entries.end(), [ownerId](const Entry& entry)
			{
				return entry.ownerId == ownerId;
			}), m_entries.end());
		return before - m_entries.size();
	}

	std::vector<NodeGraphFunctionRegistry::Entry> NodeGraphFunctionRegistry::List() const
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		return m_entries;
	}

	bool NodeGraphFunctionRegistry::Execute(std::string_view key, FunctionContext& context) const
	{
		ExecuteFn fn = nullptr;
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			auto it = std::find_if(m_entries.begin(), m_entries.end(), [&](const Entry& entry)
				{
					return IsSameKey(entry, key);
				});
			if (it == m_entries.end()) return false;
			if (!HasRequiredComponent(*it, context)) return false;
			fn = it->execute;
		}

		if (!fn) return false;
		fn(context);
		return true;
	}

	bool NodeGraphFunctionRegistry::ConfigureNode(std::string_view key, NodeGraphNode& node) const
	{
		ConfigureNodeFn fn = nullptr;
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			auto it = std::find_if(m_entries.begin(), m_entries.end(), [&](const Entry& entry)
				{
					return IsSameKey(entry, key);
				});
			if (it == m_entries.end()) return false;
			fn = it->configureNode;
		}

		if (!fn) return false;
		fn(node);
		return true;
	}

	bool NodeGraphFunctionRegistry::DrawInspector(std::string_view key, FunctionContext& context) const
	{
		DrawInspectorFn fn = nullptr;
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			auto it = std::find_if(m_entries.begin(), m_entries.end(), [&](const Entry& entry)
				{
					return IsSameKey(entry, key);
				});
			if (it == m_entries.end()) return false;
			fn = it->drawInspector;
		}

		if (!fn) return false;
		fn(context);
		return true;
	}

	bool NodeGraphFunctionRegistry::DrawAddMenus(FunctionContext& context, NodeGraphData& graph) const
	{
		std::vector<DrawAddMenuFn> callbacks;
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			for (const auto& entry : m_entries)
			{
				if (entry.drawAddMenu) callbacks.push_back(entry.drawAddMenu);
			}
		}

		bool drewAny = false;
		for (auto* callback : callbacks)
		{
			if (!callback) continue;
			drewAny = callback(context, graph) || drewAny;
		}
		return drewAny;
	}

	NodeGraphFunctionRegistry::Entry NodeGraphFunctionRegistry::Find(std::string_view key) const
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		auto it = std::find_if(m_entries.begin(), m_entries.end(), [&](const Entry& entry)
			{
				return IsSameKey(entry, key);
			});
		if (it == m_entries.end()) return {};
		return *it;
	}
}
