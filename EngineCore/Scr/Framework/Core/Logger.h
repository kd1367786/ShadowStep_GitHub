#pragma once
#include "Framework/Core/EngineCoreAPI.h"

#include <cstdint>
#include <cstdarg>
#include <deque>
#include <mutex>
#include <string>
#include <chrono>
#include <vector>

// ログの蓄積・出力を行う基盤機能。
// 描画・シーン・HotReload などエンジン全体から呼ばれるため、Editor ではなく Framework に置く。
// 一覧表示用の ImGui ウィンドウ (LogEditor) は Editor/Log/Log.h 側にある。
namespace Debug
{
	enum class LogLevel : uint8_t
	{
		Trace = 0,
		Info,
		Warn,
		Error,
	};

	// ログレベルの表示名 ("Trace" / "Info" / "Warn" / "Error")。
	// 出力ファイルとエディタ表示で表記を揃えるため共通化している。
	ENGINECORE_API const char* GetLogLevelName(LogLevel level);

	struct LogEntry
	{
		uint64_t id = 0;
		double timeSec = 0.0;
		LogLevel level = LogLevel::Info;

		std::string category;
		std::string message;
	};

	class ENGINECORE_API Logger
	{
	public:
		static Logger& Instance();

		void SetMaxEntries(size_t maxEntries);
		void Clear();
		size_t GetCount() const;

		void Add(LogLevel level, const char* category, const char* fmt, ...);
		void Trace(const char* category, const char* fmt, ...);
		void Info(const char* category, const char* fmt, ...);
		void Warn(const char* category, const char* fmt, ...);
		void Error(const char* category, const char* fmt, ...);

#if defined(__cpp_char8_t)
		// C++20以降の UTF-8 リテラル（u8"..."）対応。内部では UTF-8 として扱う。
		void Trace(const char* category, const char8_t* fmt, ...);
		void Info(const char* category, const char8_t* fmt, ...);
		void Warn(const char* category, const char8_t* fmt, ...);
		void Error(const char* category, const char8_t* fmt, ...);
#endif

		bool EraseById(uint64_t id);
		size_t EraseIds(const std::vector<uint64_t>& ids);

		struct LockedView
		{
			std::unique_lock<std::mutex> lock;
			const std::deque<LogEntry>* entries = nullptr;
			size_t maxEntries = 0;
		};

		LockedView Lock();

	private:
		Logger();
		void AddV(LogLevel level, const char* category, const char* fmt, va_list args);
		void AddVUtf8(LogLevel level, const char* category, const char* fmtUtf8, va_list args);
		void Commit(LogLevel level, std::string catU8, std::string msgU8);

	private:
		mutable std::mutex m_mutex;
		std::deque<LogEntry> m_entries;
		size_t m_maxEntries = 4000;
		uint64_t m_nextId = 1;
		std::chrono::steady_clock::time_point m_start;
	};

}
