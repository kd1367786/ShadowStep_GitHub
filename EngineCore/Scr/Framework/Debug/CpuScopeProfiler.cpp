#include "Framework/Debug/CpuScopeProfiler.h"

namespace
{
	struct Stat
	{
		double totalMs = 0.0;
		double maxMs = 0.0;
		uint64_t calls = 0;
	};

	std::atomic<bool> g_enabled{ false };
	std::atomic<bool> g_frameCapture{ false };
	std::unordered_map<std::string, double>& FrameStats()
	{
		static auto* stats = new std::unordered_map<std::string, double>();
		return *stats;
	}
	std::mutex g_mutex;
	std::unordered_map<std::string, Stat>& Stats()
	{
		static auto* stats = new std::unordered_map<std::string, Stat>();
		return *stats;
	}

	// MSVC の typeid 名は "class ECS::sys_Foo" の形なので、読みやすいよう接頭辞を落とす。
	std::string Pretty(const char* name)
	{
		std::string s = name ? name : "?";
		for (const char* prefix : { "class ", "struct " })
		{
			const size_t len = std::char_traits<char>::length(prefix);
			if (s.compare(0, len, prefix) == 0) s.erase(0, len);
		}
		return s;
	}
}

namespace Debug
{
	bool CpuScopeProfiler::IsEnabled()
	{
		return g_enabled.load(std::memory_order_relaxed);
	}

	void CpuScopeProfiler::SetEnabled(bool enabled)
	{
		g_enabled.store(enabled);
	}

	void CpuScopeProfiler::Record(const char* name, double ms, const char* suffix)
	{
		std::string key = Pretty(name);
		if (suffix && *suffix)
		{
			key += " [";
			key += suffix;
			key += "]";
		}
		std::lock_guard<std::mutex> lock(g_mutex);
		Stat& s = Stats()[key];
		s.totalMs += ms;
		s.maxMs = (std::max)(s.maxMs, ms);
		++s.calls;
		if (g_frameCapture.load(std::memory_order_relaxed)) FrameStats()[key] += ms;
	}

	void CpuScopeProfiler::SetFrameCaptureEnabled(bool enabled)
	{
		std::lock_guard<std::mutex> lock(g_mutex);
		g_frameCapture.store(enabled);
		FrameStats().clear();
	}

	std::string CpuScopeProfiler::TakeFrameReport(uint32_t topN, double minMs)
	{
		std::vector<std::pair<std::string, double>> rows;
		{
			std::lock_guard<std::mutex> lock(g_mutex);
			rows.assign(FrameStats().begin(), FrameStats().end());
			FrameStats().clear();
		}
		std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
		std::string out;
		char line[256];
		for (size_t i = 0; i < rows.size() && i < topN; ++i)
		{
			if (rows[i].second < minMs) break;
			std::snprintf(line, sizeof(line), "      %8.2f ms  %s\n", rows[i].second, rows[i].first.c_str());
			out += line;
		}
		return out;
	}

	void CpuScopeProfiler::Reset()
	{
		std::lock_guard<std::mutex> lock(g_mutex);
		Stats().clear();
	}

	std::string CpuScopeProfiler::BuildReport(uint32_t frameCount, uint32_t topN)
	{
		std::vector<std::pair<std::string, Stat>> rows;
		{
			std::lock_guard<std::mutex> lock(g_mutex);
			rows.assign(Stats().begin(), Stats().end());
		}
		std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.second.totalMs > b.second.totalMs; });

		const double frames = (std::max)(1.0, static_cast<double>(frameCount));
		std::string out;
		char line[256];
		for (size_t i = 0; i < rows.size() && i < topN; ++i)
		{
			const auto& [name, s] = rows[i];
			std::snprintf(line, sizeof(line), "    %7.3f ms/frame  (max %6.2f, calls/frame %5.1f)  %s\n",
				s.totalMs / frames, s.maxMs, static_cast<double>(s.calls) / frames, name.c_str());
			out += line;
		}
		return out;
	}
}
