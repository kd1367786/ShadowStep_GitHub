#include "Pch.h"
#include "Framework/Runtime/RuntimeBlackboard.h"
#include "Framework/Security/ProtectedValue.h"

namespace RuntimeBlackboard
{
	namespace
	{
		// bool / int はゲーム進行（能力アンロック等）の共有に使われるため、
		// メモリ改造ツールで直接書き換えられないよう難読化して保持する。
		struct Value
		{
			Security::ProtectedValue<bool> b{ false };
			Security::ProtectedValue<int64_t> i{ 0 };
			std::vector<float> f;
		};

		std::mutex& Mutex()
		{
			static std::mutex m;
			return m;
		}

		std::unordered_map<std::string, Value>& Map()
		{
			static std::unordered_map<std::string, Value> map;
			return map;
		}
	}

	void SetBool(const char* key, bool value) noexcept
	{
		if (!key) return;
		try
		{
			std::lock_guard<std::mutex> lock(Mutex());
			Map()[key].b = value;
		}
		catch (...)
		{
			// 意図的に回復: noexceptの共有状態更新。割当失敗時は更新しない。Loggerへの再帰を防ぐ。
		}
	}

	bool GetBool(const char* key, bool defaultValue) noexcept
	{
		if (!key) return defaultValue;
		try
		{
			std::lock_guard<std::mutex> lock(Mutex());
			const auto it = Map().find(key);
			return it != Map().end() ? it->second.b : defaultValue;
		}
		catch (...) { return defaultValue; }
	}

	bool ExchangeBool(const char* key, bool newValue, bool defaultValue) noexcept
	{
		if (!key) return defaultValue;
		try
		{
			std::lock_guard<std::mutex> lock(Mutex());
			auto& map = Map();
			const auto it = map.find(key);
			const bool previous = it != map.end() ? it->second.b : defaultValue;
			map[key].b = newValue;
			return previous;
		}
		catch (...) { return defaultValue; }
	}

	void SetInt(const char* key, int64_t value) noexcept
	{
		if (!key) return;
		try
		{
			std::lock_guard<std::mutex> lock(Mutex());
			Map()[key].i = value;
		}
		catch (...)
		{
			// 意図的に回復: noexceptの共有状態更新。割当失敗時は更新しない。Loggerへの再帰を防ぐ。
		}
	}

	int64_t GetInt(const char* key, int64_t defaultValue) noexcept
	{
		if (!key) return defaultValue;
		try
		{
			std::lock_guard<std::mutex> lock(Mutex());
			const auto it = Map().find(key);
			return it != Map().end() ? it->second.i : defaultValue;
		}
		catch (...) { return defaultValue; }
	}

	void SetFloats(const char* key, const float* values, size_t count) noexcept
	{
		if (!key) return;
		try
		{
			std::lock_guard<std::mutex> lock(Mutex());
			auto& f = Map()[key].f;
			// nullptrに +0 する式も未定義動作になり得るため、空入力は明示的にクリアする。
			if (!values || count == 0)
			{
				f.clear();
			}
			else
			{
				f.assign(values, values + count);
			}
		}
		catch (...)
		{
			// 意図的に回復: noexceptの共有状態更新。割当失敗時は更新しない。Loggerへの再帰を防ぐ。
		}
	}

	size_t GetFloats(const char* key, float* out, size_t maxCount) noexcept
	{
		if (!key || !out) return 0;
		try
		{
			std::lock_guard<std::mutex> lock(Mutex());
			const auto it = Map().find(key);
			if (it == Map().end()) return 0;
			const size_t n = (std::min)(maxCount, it->second.f.size());
			std::copy_n(it->second.f.begin(), n, out);
			return n;
		}
		catch (...) { return 0; }
	}

	bool Has(const char* key) noexcept
	{
		if (!key) return false;
		try
		{
			std::lock_guard<std::mutex> lock(Mutex());
			return Map().find(key) != Map().end();
		}
		catch (...) { return false; }
	}

	void Remove(const char* key) noexcept
	{
		if (!key) return;
		try
		{
			std::lock_guard<std::mutex> lock(Mutex());
			Map().erase(key);
		}
		catch (...)
		{
			// 意図的に回復: noexceptの共有状態更新。削除失敗時は現状を維持しLoggerへの再帰を防ぐ。
		}
	}
}
