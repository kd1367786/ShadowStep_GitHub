#include "Framework/Core/Logger.h"

#include <string_view>

namespace
{
	// 1 件のログ本文の最大長。超えた分は切り捨てる。
	constexpr size_t kFormatBufferSize = 2048;

	void FormatToBuffer(char* buf, size_t bufSize, const char* fmt, va_list args)
	{
		buf[0] = '\0';
#if defined(_MSC_VER)
		vsnprintf_s(buf, bufSize, _TRUNCATE, fmt, args);
#else
		vsnprintf(buf, bufSize, fmt, args);
#endif
	}

	std::wstring Utf8ToWide(const std::string& utf8)
	{
		if (utf8.empty()) return std::wstring();
		int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), (int)utf8.size(), nullptr, 0);
		if (wlen <= 0) return std::wstring();
		std::wstring w;
		w.resize((size_t)wlen);
		MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), (int)utf8.size(), &w[0], wlen);
		return w;
	}

	std::string ToUtf8Smart(const char* s)
	{
		if (!s) return std::string();

		// UTF-8の途中で文字列が終わっても、終端の先を読み出さない。
		// 不正なコードポイント/過長形式/サロゲートも除外し、従来どおりACP変換へフォールバックする。
		auto IsValidUtf8 = [](std::string_view bytes) -> bool
			{
				const auto* p = reinterpret_cast<const unsigned char*>(bytes.data());
				for (size_t i = 0; i < bytes.size();)
				{
					const unsigned char lead = p[i];
					if (lead < 0x80) { ++i; continue; }
					const size_t width = (lead >= 0xC2 && lead <= 0xDF) ? 2 :
						(lead >= 0xE0 && lead <= 0xEF) ? 3 :
						(lead >= 0xF0 && lead <= 0xF4) ? 4 : 0;
					if (width == 0 || width > bytes.size() - i) return false;
					for (size_t j = 1; j < width; ++j)
					{
						if ((p[i + j] & 0xC0) != 0x80) return false;
					}
					if ((lead == 0xE0 && p[i + 1] < 0xA0) ||
						(lead == 0xED && p[i + 1] >= 0xA0) ||
						(lead == 0xF0 && p[i + 1] < 0x90) ||
						(lead == 0xF4 && p[i + 1] > 0x8F)) return false;
					i += width;
				}
				return true;
			};

		if (IsValidUtf8(std::string_view(s)))
			return std::string(s);

		int wlen = MultiByteToWideChar(CP_ACP, 0, s, -1, nullptr, 0);
		if (wlen <= 0) return std::string(s);

		// -1入力の場合、変換APIは終端NULも書く。バッファ長に含めて確保する。
		std::wstring w(static_cast<size_t>(wlen), L'\0');
		if (MultiByteToWideChar(CP_ACP, 0, s, -1, w.data(), wlen) != wlen)
			return std::string(s);
		w.pop_back(); // 終端NULはstd::wstringの文字数に含めない

		int u8len = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
		if (u8len <= 0) return std::string(s);

		std::string out;
		out.resize((size_t)u8len);
		WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &out[0], u8len, nullptr, nullptr);
		return out;
	}
}

namespace Debug
{
	const char* GetLogLevelName(LogLevel level)
	{
		switch (level)
		{
		case LogLevel::Trace: return "Trace";
		case LogLevel::Info:  return "Info";
		case LogLevel::Warn:  return "Warn";
		case LogLevel::Error: return "Error";
		default: return "Unknown";
		}
	}

	Logger& Logger::Instance()
	{
		static Logger s_logger;
		return s_logger;
	}

	Logger::Logger()
		: m_start(std::chrono::steady_clock::now())
	{
	}

	void Logger::SetMaxEntries(size_t maxEntries)
	{
		std::scoped_lock lock(m_mutex);
		m_maxEntries = (maxEntries == 0) ? 1 : maxEntries;
		while (m_entries.size() > m_maxEntries)
			m_entries.pop_front();
	}

	void Logger::Clear()
	{
		std::scoped_lock lock(m_mutex);
		m_entries.clear();
		m_nextId = 1;
		m_start = std::chrono::steady_clock::now();
	}

	size_t Logger::GetCount() const
	{
		std::scoped_lock lock(m_mutex);
		return m_entries.size();
	}

	void Logger::Add(LogLevel level, const char* category, const char* fmt, ...)
	{
		va_list args;
		va_start(args, fmt);
		AddV(level, category, fmt, args);
		va_end(args);
	}

	void Logger::Trace(const char* category, const char* fmt, ...)
	{
		va_list args;
		va_start(args, fmt);
		AddV(Debug::LogLevel::Trace, category, fmt, args);
		va_end(args);
	}

	void Logger::Info(const char* category, const char* fmt, ...)
	{
		va_list args;
		va_start(args, fmt);
		AddV(Debug::LogLevel::Info, category, fmt, args);
		va_end(args);
	}

	void Logger::Warn(const char* category, const char* fmt, ...)
	{
		va_list args;
		va_start(args, fmt);
		AddV(Debug::LogLevel::Warn, category, fmt, args);
		va_end(args);
	}

	void Logger::Error(const char* category, const char* fmt, ...)
	{
		va_list args;
		va_start(args, fmt);
		AddV(Debug::LogLevel::Error, category, fmt, args);
		va_end(args);
	}

#if defined(__cpp_char8_t)
	void Logger::Trace(const char* category, const char8_t* fmt, ...)
	{
		va_list args;
		va_start(args, fmt);
		AddVUtf8(Debug::LogLevel::Trace, category, reinterpret_cast<const char*>(fmt), args);
		va_end(args);
	}
#endif


#if defined(__cpp_char8_t)
	void Logger::Info(const char* category, const char8_t* fmt, ...)
	{
		va_list args;
		va_start(args, fmt);
		AddVUtf8(Debug::LogLevel::Info, category, reinterpret_cast<const char*>(fmt), args);
		va_end(args);
	}
#endif


#if defined(__cpp_char8_t)
	void Logger::Warn(const char* category, const char8_t* fmt, ...)
	{
		va_list args;
		va_start(args, fmt);
		AddVUtf8(Debug::LogLevel::Warn, category, reinterpret_cast<const char*>(fmt), args);
		va_end(args);
	}
#endif


#if defined(__cpp_char8_t)
	void Logger::Error(const char* category, const char8_t* fmt, ...)
	{
		va_list args;
		va_start(args, fmt);
		AddVUtf8(Debug::LogLevel::Error, category, reinterpret_cast<const char*>(fmt), args);
		va_end(args);
	}
#endif


	bool Logger::EraseById(uint64_t id)
	{
		if (id == 0) return false;
		std::scoped_lock lock(m_mutex);

		for (auto it = m_entries.begin(); it != m_entries.end(); ++it)
		{
			if (it->id == id)
			{
				m_entries.erase(it);
				return true;
			}
		}
		return false;
	}

	size_t Logger::EraseIds(const std::vector<uint64_t>& ids)
	{
		if (ids.empty()) return 0;
		std::unordered_set<uint64_t> set(ids.begin(), ids.end());

		std::scoped_lock lock(m_mutex);
		const size_t before = m_entries.size();
		m_entries.erase(
			std::remove_if(m_entries.begin(), m_entries.end(),
				[&](const LogEntry& e) { return set.find(e.id) != set.end(); }),
			m_entries.end());
		return before - m_entries.size();
	}

	void Logger::AddV(LogLevel level, const char* category, const char* fmt, va_list args)
	{
		if (!fmt) return;

		char buf[kFormatBufferSize];
		FormatToBuffer(buf, sizeof(buf), fmt, args);

		// 通常の char* 書式は ACP (Shift-JIS) の可能性があるため、UTF-8 へ寄せる。
		Commit(level, ToUtf8Smart(category ? category : ""), ToUtf8Smart(buf));
	}

	void Logger::AddVUtf8(LogLevel level, const char* category, const char* fmtUtf8, va_list args)
	{
		if (!fmtUtf8) return;

		char buf[kFormatBufferSize];
		FormatToBuffer(buf, sizeof(buf), fmtUtf8, args);

		// u8"..." 由来の書式は最初から UTF-8 なので、本文は変換しない。
		Commit(level, ToUtf8Smart(category ? category : ""), std::string(buf));
	}

	// AddV / AddVUtf8 の共通出力処理。
	// 以前は2か所に同じ処理を書いていたため、UTF-8 版だけ id 採番とファイル出力が抜けていた。
	void Logger::Commit(LogLevel level, std::string catU8, std::string msgU8)
	{
		{
			std::string line;
			line.reserve(msgU8.size() + catU8.size() + 64);

			line += "[";
			line += GetLogLevelName(level);
			line += "]";
			if (!catU8.empty())
			{
				line += "[";
				line += catU8;
				line += "]";
			}
			line += " ";
			line += msgU8;
			line += "\n";

			std::wstring w = Utf8ToWide(line);
			if (!w.empty())
				OutputDebugStringW(w.c_str());
		}

		std::scoped_lock lock(m_mutex);

		const auto now = std::chrono::steady_clock::now();
		const double t = std::chrono::duration<double>(now - m_start).count();

		// 環境変数 PROJECT1_LOG_FILE があれば、同じ内容をファイルにも追記する（自動テスト・不具合調査用）。
		// OutputDebugString をツールで受けると 1 行ごとに同期待ちが入り極端に遅くなるため、こちらを使う。
		{
			static FILE* s_logFile = []() -> FILE*
			{
				wchar_t path[MAX_PATH]{};
				const DWORD len = ::GetEnvironmentVariableW(L"PROJECT1_LOG_FILE", path, MAX_PATH);
				if (len == 0 || len >= MAX_PATH)
				{
#if defined(PROJECT1_SHIPPING) && PROJECT1_SHIPPING
					return nullptr;
#else
					// 開発ビルドでは、環境変数が無くても exe の隣の last_run.log に毎回書き出す
					// （VS の出力ウィンドウを開かなくても、直前の起動のログを確認できるようにする）。
					const DWORD exeLen = ::GetModuleFileNameW(nullptr, path, MAX_PATH);
					if (exeLen == 0 || exeLen >= MAX_PATH) return nullptr;
					wchar_t* slash = wcsrchr(path, L'\\');
					if (!slash || (slash - path) + 14 >= MAX_PATH) return nullptr;
					wcscpy_s(slash + 1, MAX_PATH - (slash + 1 - path), L"last_run.log");
#endif
				}
				FILE* f = nullptr;
				if (_wfopen_s(&f, path, L"wb") != 0) return nullptr;
				return f;
			}();
			if (s_logFile)
			{
				char stamp[32];
				std::snprintf(stamp, sizeof(stamp), "%9.3f ", t);
				std::fputs(stamp, s_logFile);
				std::fputs("[", s_logFile);
				std::fputs(GetLogLevelName(level), s_logFile);
				std::fputs("][", s_logFile);
				std::fputs(catU8.c_str(), s_logFile);
				std::fputs("] ", s_logFile);
				std::fputs(msgU8.c_str(), s_logFile);
				std::fputs("\n", s_logFile);
				std::fflush(s_logFile);
			}
		}

		Debug::LogEntry e;
		e.id = m_nextId++;
		e.timeSec = t;
		e.level = level;
		e.category = std::move(catU8);
		e.message = std::move(msgU8);

		m_entries.push_back(std::move(e));
		while (m_entries.size() > m_maxEntries)
			m_entries.pop_front();
	}

	Logger::LockedView Logger::Lock()
	{
		LockedView view;
		view.lock = std::unique_lock<std::mutex>(m_mutex);
		view.entries = &m_entries;
		view.maxEntries = m_maxEntries;
		return view;
	}
}
