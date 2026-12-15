#pragma once

#include <algorithm>
#include <cctype>
#include <cstring>
#include <string>

#include "Framework/Core/Utf8StringUtil.h"

namespace StringUtil
{
	inline std::string TrimCopy(std::string value)
	{
		const char* whitespace = " \t\r\n";
		const size_t first = value.find_first_not_of(whitespace);
		if (first == std::string::npos) return std::string();

		const size_t last = value.find_last_not_of(whitespace);
		return value.substr(first, last - first + 1);
	}


	inline std::string ToLowerAsciiCopy(std::string value)
	{
		std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c)
		{
			return static_cast<char>(std::tolower(c));
		});
		return value;
	}

	inline std::string NormalizeSlashesCopy(std::string value)
	{
		for (char& ch : value)
		{
			if (ch == '\\') ch = '/';
		}
		return value;
	}

	inline int BoolToInt(bool value)
	{
		return value ? 1 : 0;
	}

	inline bool ParseBool01(const std::string& value, bool fallback)
	{
		std::string normalized = TrimCopy(value);
		std::transform(normalized.begin(), normalized.end(), normalized.begin(), [](unsigned char c)
		{
			return static_cast<char>(std::tolower(c));
		});

		if (normalized == "1" || normalized == "true" || normalized == "on" || normalized == "yes") return true;
		if (normalized == "0" || normalized == "false" || normalized == "off" || normalized == "no") return false;
		return fallback;
	}

	inline float ParseFloatSafe(const std::string& value, float fallback)
	{
		try
		{
			return std::stof(TrimCopy(value));
		}
		catch (...)
		{
			return fallback;
		}
	}

	inline int ParseIntSafe(const std::string& value, int fallback)
	{
		try
		{
			return std::stoi(TrimCopy(value));
		}
		catch (...)
		{
			return fallback;
		}
	}

	inline void CopyUtf8ToFixed(char* dst, size_t dstSize, const std::string& value)
	{
		Utf8StringUtil::CopyUtf8ToBuffer(dst, dstSize, value);
	}
}
