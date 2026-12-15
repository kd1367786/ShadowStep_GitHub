#include "Pch.h"
#include "Framework/NodeGraph/NodeGraphSignalRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"

namespace Debug::NodeGraph
{
	namespace
	{
		bool IsSameKey(const NodeGraphSignalRegistry::Entry& entry, std::string_view key)
		{
			return entry.key.size() == key.size()
				&& std::equal(entry.key.begin(), entry.key.end(), key.begin(), key.end());
		}

		std::string ResolveText(std::string_view value, std::string_view fallback)
		{
			return value.empty() ? std::string(fallback) : std::string(value);
		}
	}

	NodeGraphSignalRegistry& NodeGraphSignalRegistry::Get()
	{
		static NodeGraphSignalRegistry s;
		return s;
	}

	void NodeGraphSignalRegistry::RegisterRaw(std::string_view key,
		std::string_view displayName,
		std::string_view category,
		std::string_view description,
		int order,
		uint64_t ownerId,
		const char* file,
		int line)
	{
		RegisterRaw(key, displayName, category, description, std::string_view(), order, ownerId, file, line);
	}

	void NodeGraphSignalRegistry::RegisterRaw(std::string_view key,
		std::string_view displayName,
		std::string_view category,
		std::string_view description,
		std::string_view requiredComponentKey,
		int order,
		uint64_t ownerId,
		const char* file,
		int line)
	{
		if (key.empty()) return;

		Entry entry;
		entry.key = std::string(key);
		entry.displayName = ResolveText(displayName, key);
		entry.category = ResolveText(category, "Program");
		entry.description = std::string(description);
		entry.requiredComponentKey = std::string(requiredComponentKey);
		entry.file = file ? std::string(file) : std::string();
		entry.line = line;
		entry.order = order;
		entry.ownerId = ownerId;

		std::lock_guard<std::mutex> lock(m_mutex);
		auto it = std::find_if(m_entries.begin(), m_entries.end(), [&](const Entry& current)
			{
				return current.key == entry.key;
			});

		if (it != m_entries.end())
		{
			// 既存ノードの表示名を無意味な短い値で上書きしない。
			if (displayName.empty()) entry.displayName = it->displayName;
			if (category.empty()) entry.category = it->category;
			if (description.empty()) entry.description = it->description;
			if (requiredComponentKey.empty()) entry.requiredComponentKey = it->requiredComponentKey;
			if (!file || !*file) entry.file = it->file;
			if (line <= 0) entry.line = it->line;
			*it = std::move(entry);
		}
		else
		{
			m_entries.push_back(std::move(entry));
		}

		std::stable_sort(m_entries.begin(), m_entries.end(), [](const Entry& a, const Entry& b)
			{
				if (a.category != b.category) return a.category < b.category;
				if (a.order != b.order) return a.order < b.order;
				return a.displayName < b.displayName;
			});
	}

	size_t NodeGraphSignalRegistry::UnregisterByOwner(uint64_t ownerId)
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

	std::vector<NodeGraphSignalRegistry::Entry> NodeGraphSignalRegistry::List() const
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		return m_entries;
	}

	NodeGraphSignalRegistry::Entry NodeGraphSignalRegistry::Find(std::string_view key) const
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		auto it = std::find_if(m_entries.begin(), m_entries.end(), [&](const Entry& entry)
			{
				return IsSameKey(entry, key);
			});
		if (it == m_entries.end()) return {};
		return *it;
	}

	void NodeGraphSignalRegistry::Emit(ECS::World& world,
		ECS::Entity entity,
		std::string_view key,
		std::string_view displayName,
		std::string_view category,
		std::string_view description,
		const char* file,
		int line)
	{
		Emit(world, entity, key, displayName, category, description, std::string_view(), file, line);
	}

	void NodeGraphSignalRegistry::Emit(ECS::World& world,
		ECS::Entity entity,
		std::string_view key,
		std::string_view displayName,
		std::string_view category,
		std::string_view description,
		std::string_view requiredComponentKey,
		const char* file,
		int line)
	{
		if (key.empty() || !entity.IsValid() || !world.IsAlive(entity)) return;

		std::string resolvedRequiredComponent(requiredComponentKey);

		bool shouldRegister = false;
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			auto it = std::find_if(m_entries.begin(), m_entries.end(), [&](const Entry& entry)
				{
					return IsSameKey(entry, key);
				});
			shouldRegister = (it == m_entries.end())
				|| (!displayName.empty() && it->displayName == it->key)
				|| (!category.empty() && it->category == "Program")
				|| (!description.empty() && it->description.empty())
				|| (!requiredComponentKey.empty() && it->requiredComponentKey.empty());

			if (resolvedRequiredComponent.empty() && it != m_entries.end())
			{
				resolvedRequiredComponent = it->requiredComponentKey;
			}
		}

		if (shouldRegister)
		{
			RegisterRaw(key, displayName, category, description, requiredComponentKey, 0, 0, file, line);
		}

		if (!resolvedRequiredComponent.empty())
		{
			ECS::ECSComponentFactory::Entry componentEntry;
			const bool knownComponent = ECS::ECSComponentFactory::Instance().TryGet(resolvedRequiredComponent, componentEntry);
			if (!knownComponent || !componentEntry.has || !componentEntry.has(world, entity))
			{
				return;
			}
		}

		// Scene復元やECS初期化のdt=0更新はゲームイベントではない。
		// GameOver等を次のPlayへ持ち越さないよう、登録情報は維持してSignalだけ捨てる。
		if (world.IsInitializationPass()) return;

		std::lock_guard<std::mutex> lock(m_mutex);
		PendingSignal pending;
		pending.world = &world;
		pending.entity = entity;
		pending.key = std::string(key);
		m_pending.push_back(std::move(pending));
	}

	std::vector<std::string> NodeGraphSignalRegistry::Consume(ECS::World& world, ECS::Entity entity)
	{
		std::vector<std::string> result;
		if (!entity.IsValid()) return result;

		std::lock_guard<std::mutex> lock(m_mutex);
		auto write = m_pending.begin();
		for (auto read = m_pending.begin(); read != m_pending.end(); ++read)
		{
			const bool match = read->world == &world && read->entity == entity;
			if (match)
			{
				result.push_back(std::move(read->key));
			}
			else
			{
				if (write != read) *write = std::move(*read);
				++write;
			}
		}
		m_pending.erase(write, m_pending.end());
		return result;
	}

	void NodeGraphSignalRegistry::ClearPending()
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_pending.clear();
	}

	void NodeGraphSignalRegistry::ClearPending(ECS::World& world)
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_pending.erase(std::remove_if(m_pending.begin(), m_pending.end(), [&world](const PendingSignal& pending)
			{
				return pending.world == &world;
			}), m_pending.end());
	}

	void NodeGraphSignalRegistry::ClearPending(ECS::World& world, ECS::Entity entity)
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_pending.erase(std::remove_if(m_pending.begin(), m_pending.end(), [&world, entity](const PendingSignal& pending)
			{
				return pending.world == &world && pending.entity == entity;
			}), m_pending.end());
	}

	namespace
	{
		std::string_view SafeText(const char* text)
		{
			return text ? std::string_view(text) : std::string_view();
		}
	}

	void RegisterProgramSignal(std::string_view key,
		std::string_view displayName,
		std::string_view category,
		std::string_view description,
		const char* file,
		int line)
	{
		RegisterProgramSignal(key, displayName, category, description, std::string_view(), file, line);
	}

	void RegisterProgramSignal(std::string_view key,
		std::string_view displayName,
		std::string_view category,
		std::string_view description,
		std::string_view requiredComponentKey,
		const char* file,
		int line)
	{
		NodeGraphSignalRegistry::Instance().RegisterRaw(key, displayName, category, description, requiredComponentKey, 0, 0, file, line);
	}

	void RegisterProgramSignal(const ProgramSignalHandle& signal)
	{
		RegisterProgramSignal(SafeText(signal.key),
			SafeText(signal.displayName),
			SafeText(signal.category),
			SafeText(signal.description),
			SafeText(signal.requiredComponentKey),
			signal.file,
			signal.line);
	}

	void EmitProgramSignal(ECS::World& world,
		ECS::Entity entity,
		std::string_view key,
		std::string_view displayName,
		std::string_view category,
		std::string_view description,
		const char* file,
		int line)
	{
		EmitProgramSignal(world, entity, key, displayName, category, description, std::string_view(), file, line);
	}

	void EmitProgramSignal(ECS::World& world,
		ECS::Entity entity,
		std::string_view key,
		std::string_view displayName,
		std::string_view category,
		std::string_view description,
		std::string_view requiredComponentKey,
		const char* file,
		int line)
	{
		NodeGraphSignalRegistry::Instance().Emit(world, entity, key, displayName, category, description, requiredComponentKey, file, line);
	}

	void EmitProgramSignal(ECS::World& world,
		ECS::Entity entity,
		std::string_view key,
		const char* file,
		int line)
	{
		EmitProgramSignal(world, entity, key, std::string_view(), std::string_view(), std::string_view(), std::string_view(), file, line);
	}

	void EmitProgramSignal(ECS::World& world,
		ECS::Entity entity,
		const ProgramSignalHandle& signal,
		const char* file,
		int line)
	{
		const char* registerFile = signal.file ? signal.file : file;
		const int registerLine = signal.line > 0 ? signal.line : line;
		NodeGraphSignalRegistry::Instance().Emit(world,
			entity,
			SafeText(signal.key),
			SafeText(signal.displayName),
			SafeText(signal.category),
			SafeText(signal.description),
			SafeText(signal.requiredComponentKey),
			registerFile,
			registerLine);
	}

	ProgramSignalAutoRegister::ProgramSignalAutoRegister(std::string_view key,
		std::string_view displayName,
		std::string_view category,
		std::string_view description,
		const char* file,
		int line)
	{
		RegisterProgramSignal(key, displayName, category, description, std::string_view(), file, line);
	}

	ProgramSignalAutoRegister::ProgramSignalAutoRegister(std::string_view key,
		std::string_view displayName,
		std::string_view category,
		std::string_view description,
		std::string_view requiredComponentKey,
		const char* file,
		int line)
	{
		RegisterProgramSignal(key, displayName, category, description, requiredComponentKey, file, line);
	}

	ProgramSignalAutoRegister::ProgramSignalAutoRegister(const ProgramSignalHandle& signal)
	{
		RegisterProgramSignal(signal);
	}
}
