#pragma once

#include "Framework/Core/EngineCoreAPI.h"
#include "Framework/ECS/ECSWorld.h"
#include "Framework/NodeGraph/NodeGraphTypes.h"

#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace Debug::NodeGraph
{
	class ENGINECORE_API NodeGraphTargetRegistry
	{
	public:
		using HasFn = bool(*)(ECS::World&, ECS::Entity);
		using AddFn = void(*)(ECS::World&, ECS::Entity);
		using RemoveFn = void(*)(ECS::World&, ECS::Entity);
		using GetDataFn = NodeGraphData* (*)(ECS::World&, ECS::Entity);

		struct Entry
		{
			std::string name;
			int order = 0;
			uint64_t ownerId = 0;
			HasFn has = nullptr;
			AddFn add = nullptr;
			RemoveFn remove = nullptr;
			GetDataFn getData = nullptr;
		};

		static NodeGraphTargetRegistry& Get();
		// 呼び出し側の表記を統一する。Get() は従来DLLとの互換のため保持。
		static NodeGraphTargetRegistry& Instance() { return Get(); }

		void RegisterRaw(std::string_view name,
			int order,
			uint64_t ownerId,
			HasFn has,
			AddFn add,
			RemoveFn remove,
			GetDataFn getData);

		size_t UnregisterByOwner(uint64_t ownerId);
		std::vector<Entry> List() const;
		const Entry* FindFirstTarget(ECS::World& world, ECS::Entity entity) const;
		NodeGraphData* GetFirstGraph(ECS::World& world, ECS::Entity entity) const;

	private:
		mutable std::mutex m_mutex;
		std::vector<Entry> m_entries;
	};
}
