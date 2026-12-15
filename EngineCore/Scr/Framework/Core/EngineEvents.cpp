#include "Framework/Core/EngineEvents.h"

namespace EngineEvents
{
	namespace
	{
		constexpr size_t kEventCount = static_cast<size_t>(Event::PluginUnloading) + 1;
		std::mutex g_mutex;
		std::array<std::vector<Listener>, kEventCount> g_listeners;
	}

	void AddListener(Event event, Listener listener)
	{
		if (!listener) return;
		std::lock_guard<std::mutex> lock(g_mutex);
		g_listeners[static_cast<size_t>(event)].push_back(std::move(listener));
	}

	void ClearListeners()
	{
		std::lock_guard<std::mutex> lock(g_mutex);
		for (auto& list : g_listeners) list.clear();
	}

	void Notify(Event event)
	{
		// 受け手の中から AddListener されても壊れないよう、写してから呼ぶ。
		std::vector<Listener> listeners;
		{
			std::lock_guard<std::mutex> lock(g_mutex);
			listeners = g_listeners[static_cast<size_t>(event)];
		}
		for (const Listener& listener : listeners)
			listener();
	}
}
