#pragma once

#include <cstddef>
#include <cstring>
#include <cstdint>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

namespace Utf8StringUtil
{
	inline bool IsContinuation(unsigned char c)
	{
		return (c & 0xC0u) == 0x80u;
	}

	inline bool IsValidUtf8(const std::string& text)
	{
		const unsigned char* s = reinterpret_cast<const unsigned char*>(text.data());
		const size_t n = text.size();
		size_t i = 0;
		while (i < n)
		{
			const unsigned char c = s[i];
			if (c <= 0x7Fu)
			{
				++i;
				continue;
			}

			if (c >= 0xC2u && c <= 0xDFu)
			{
				if (i + 1 >= n || !IsContinuation(s[i + 1])) return false;
				i += 2;
				continue;
			}

			if (c == 0xE0u)
			{
				if (i + 2 >= n || s[i + 1] < 0xA0u || s[i + 1] > 0xBFu || !IsContinuation(s[i + 2])) return false;
				i += 3;
				continue;
			}
			if ((c >= 0xE1u && c <= 0xECu) || (c >= 0xEEu && c <= 0xEFu))
			{
				if (i + 2 >= n || !IsContinuation(s[i + 1]) || !IsContinuation(s[i + 2])) return false;
				i += 3;
				continue;
			}
			if (c == 0xEDu)
			{
				if (i + 2 >= n || s[i + 1] < 0x80u || s[i + 1] > 0x9Fu || !IsContinuation(s[i + 2])) return false;
				i += 3;
				continue;
			}

			if (c == 0xF0u)
			{
				if (i + 3 >= n || s[i + 1] < 0x90u || s[i + 1] > 0xBFu || !IsContinuation(s[i + 2]) || !IsContinuation(s[i + 3])) return false;
				i += 4;
				continue;
			}
			if (c >= 0xF1u && c <= 0xF3u)
			{
				if (i + 3 >= n || !IsContinuation(s[i + 1]) || !IsContinuation(s[i + 2]) || !IsContinuation(s[i + 3])) return false;
				i += 4;
				continue;
			}
			if (c == 0xF4u)
			{
				if (i + 3 >= n || s[i + 1] < 0x80u || s[i + 1] > 0x8Fu || !IsContinuation(s[i + 2]) || !IsContinuation(s[i + 3])) return false;
				i += 4;
				continue;
			}

			return false;
		}
		return true;
	}

#if defined(_WIN32)
	inline std::string WideToUtf8(const std::wstring& text)
	{
		if (text.empty()) return std::string();
		const int srcLen = static_cast<int>(text.size());
		const int count = WideCharToMultiByte(CP_UTF8, 0, text.data(), srcLen, nullptr, 0, nullptr, nullptr);
		if (count <= 0) return std::string();

		std::string out(static_cast<size_t>(count), '\0');
		const int written = WideCharToMultiByte(CP_UTF8, 0, text.data(), srcLen, out.data(), count, nullptr, nullptr);
		if (written <= 0) return std::string();
		if (written < count) out.resize(static_cast<size_t>(written));
		return out;
	}

	inline std::string MultiByteToUtf8(const std::string& text, UINT codePage, DWORD flags)
	{
		if (text.empty()) return std::string();
		const int srcLen = static_cast<int>(text.size());
		const int count = MultiByteToWideChar(codePage, flags, text.data(), srcLen, nullptr, 0);
		if (count <= 0) return std::string();

		std::wstring wide(static_cast<size_t>(count), L'\0');
		const int written = MultiByteToWideChar(codePage, flags, text.data(), srcLen, wide.data(), count);
		if (written <= 0) return std::string();
		if (written < count) wide.resize(static_cast<size_t>(written));
		return WideToUtf8(wide);
	}
#endif

	inline std::string ReplaceInvalidUtf8Bytes(const std::string& text)
	{
		std::string out;
		out.reserve(text.size());

		const unsigned char* s = reinterpret_cast<const unsigned char*>(text.data());
		const size_t n = text.size();
		size_t i = 0;
		while (i < n)
		{
			const unsigned char c = s[i];
			size_t len = 0;

			if (c <= 0x7Fu) len = 1;
			else if (c >= 0xC2u && c <= 0xDFu && i + 1 < n && IsContinuation(s[i + 1])) len = 2;
			else if (c == 0xE0u && i + 2 < n && s[i + 1] >= 0xA0u && s[i + 1] <= 0xBFu && IsContinuation(s[i + 2])) len = 3;
			else if (((c >= 0xE1u && c <= 0xECu) || (c >= 0xEEu && c <= 0xEFu)) && i + 2 < n && IsContinuation(s[i + 1]) && IsContinuation(s[i + 2])) len = 3;
			else if (c == 0xEDu && i + 2 < n && s[i + 1] >= 0x80u && s[i + 1] <= 0x9Fu && IsContinuation(s[i + 2])) len = 3;
			else if (c == 0xF0u && i + 3 < n && s[i + 1] >= 0x90u && s[i + 1] <= 0xBFu && IsContinuation(s[i + 2]) && IsContinuation(s[i + 3])) len = 4;
			else if (c >= 0xF1u && c <= 0xF3u && i + 3 < n && IsContinuation(s[i + 1]) && IsContinuation(s[i + 2]) && IsContinuation(s[i + 3])) len = 4;
			else if (c == 0xF4u && i + 3 < n && s[i + 1] >= 0x80u && s[i + 1] <= 0x8Fu && IsContinuation(s[i + 2]) && IsContinuation(s[i + 3])) len = 4;

			if (len > 0)
			{
				out.append(text.data() + i, len);
				i += len;
			}
			else
			{
				out += '?';
				++i;
			}
		}

		return out;
	}


	inline void AppendCodepointUtf8(std::string& out, uint32_t cp)
	{
		if (cp <= 0x7Fu)
		{
			out.push_back(static_cast<char>(cp));
		}
		else if (cp <= 0x7FFu)
		{
			out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
			out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
		}
		else if (cp <= 0xFFFFu)
		{
			out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
			out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
			out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
		}
		else if (cp <= 0x10FFFFu)
		{
			out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
			out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
			out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
			out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
		}
	}

	inline std::vector<uint32_t> DecodeUtf8Codepoints(const std::string& text)
	{
		std::vector<uint32_t> out;
		out.reserve(text.size());

		const unsigned char* s = reinterpret_cast<const unsigned char*>(text.data());
		const size_t n = text.size();
		size_t i = 0;
		while (i < n)
		{
			const unsigned char c = s[i];
			uint32_t cp = 0;
			size_t len = 0;

			if (c <= 0x7Fu)
			{
				cp = c;
				len = 1;
			}
			else if (c >= 0xC2u && c <= 0xDFu && i + 1 < n && IsContinuation(s[i + 1]))
			{
				cp = ((uint32_t)(c & 0x1Fu) << 6) | (uint32_t)(s[i + 1] & 0x3Fu);
				len = 2;
			}
			else if (c >= 0xE0u && c <= 0xEFu && i + 2 < n && IsContinuation(s[i + 1]) && IsContinuation(s[i + 2]))
			{
				cp = ((uint32_t)(c & 0x0Fu) << 12) | ((uint32_t)(s[i + 1] & 0x3Fu) << 6) | (uint32_t)(s[i + 2] & 0x3Fu);
				len = 3;
			}
			else if (c >= 0xF0u && c <= 0xF4u && i + 3 < n && IsContinuation(s[i + 1]) && IsContinuation(s[i + 2]) && IsContinuation(s[i + 3]))
			{
				cp = ((uint32_t)(c & 0x07u) << 18) | ((uint32_t)(s[i + 1] & 0x3Fu) << 12) | ((uint32_t)(s[i + 2] & 0x3Fu) << 6) | (uint32_t)(s[i + 3] & 0x3Fu);
				len = 4;
			}

			if (len == 0)
			{
				out.push_back(static_cast<uint32_t>('?'));
				++i;
			}
			else
			{
				out.push_back(cp);
				i += len;
			}
		}
		return out;
	}

	inline bool TryComposeJapaneseVoiceMark(uint32_t base, uint32_t mark, uint32_t& out)
	{
		const bool dakuten = (mark == 0x3099u || mark == 0x309Bu || mark == 0xFF9Eu);
		const bool handakuten = (mark == 0x309Au || mark == 0x309Cu || mark == 0xFF9Fu);
		if (!dakuten && !handakuten) return false;

		if (handakuten)
		{
			switch (base)
			{
			case 0x306Fu: out = 0x3071u; return true; // は -> ぱ
			case 0x3072u: out = 0x3074u; return true; // ひ -> ぴ
			case 0x3075u: out = 0x3077u; return true; // ふ -> ぷ
			case 0x3078u: out = 0x307Au; return true; // へ -> ぺ
			case 0x307Bu: out = 0x307Du; return true; // ほ -> ぽ
			case 0x30CFu: out = 0x30D1u; return true; // ハ -> パ
			case 0x30D2u: out = 0x30D4u; return true; // ヒ -> ピ
			case 0x30D5u: out = 0x30D7u; return true; // フ -> プ
			case 0x30D8u: out = 0x30DAu; return true; // ヘ -> ペ
			case 0x30DBu: out = 0x30DDu; return true; // ホ -> ポ
			default: return false;
			}
		}

		switch (base)
		{
		case 0x3046u: out = 0x3094u; return true; // う -> ゔ
		case 0x304Bu: out = 0x304Cu; return true;
		case 0x304Du: out = 0x304Eu; return true;
		case 0x304Fu: out = 0x3050u; return true;
		case 0x3051u: out = 0x3052u; return true;
		case 0x3053u: out = 0x3054u; return true;
		case 0x3055u: out = 0x3056u; return true;
		case 0x3057u: out = 0x3058u; return true;
		case 0x3059u: out = 0x305Au; return true;
		case 0x305Bu: out = 0x305Cu; return true;
		case 0x305Du: out = 0x305Eu; return true;
		case 0x305Fu: out = 0x3060u; return true;
		case 0x3061u: out = 0x3062u; return true;
		case 0x3064u: out = 0x3065u; return true;
		case 0x3066u: out = 0x3067u; return true;
		case 0x3068u: out = 0x3069u; return true;
		case 0x306Fu: out = 0x3070u; return true;
		case 0x3072u: out = 0x3073u; return true;
		case 0x3075u: out = 0x3076u; return true;
		case 0x3078u: out = 0x3079u; return true;
		case 0x307Bu: out = 0x307Cu; return true;

		case 0x30A6u: out = 0x30F4u; return true; // ウ -> ヴ
		case 0x30ABu: out = 0x30ACu; return true;
		case 0x30ADu: out = 0x30AEu; return true;
		case 0x30AFu: out = 0x30B0u; return true;
		case 0x30B1u: out = 0x30B2u; return true;
		case 0x30B3u: out = 0x30B4u; return true;
		case 0x30B5u: out = 0x30B6u; return true;
		case 0x30B7u: out = 0x30B8u; return true;
		case 0x30B9u: out = 0x30BAu; return true;
		case 0x30BBu: out = 0x30BCu; return true;
		case 0x30BDu: out = 0x30BEu; return true;
		case 0x30BFu: out = 0x30C0u; return true;
		case 0x30C1u: out = 0x30C2u; return true;
		case 0x30C4u: out = 0x30C5u; return true;
		case 0x30C6u: out = 0x30C7u; return true;
		case 0x30C8u: out = 0x30C9u; return true;
		case 0x30CFu: out = 0x30D0u; return true;
		case 0x30D2u: out = 0x30D3u; return true;
		case 0x30D5u: out = 0x30D6u; return true;
		case 0x30D8u: out = 0x30D9u; return true;
		case 0x30DBu: out = 0x30DCu; return true;
		case 0x30EFu: out = 0x30F7u; return true;
		case 0x30F0u: out = 0x30F8u; return true;
		case 0x30F1u: out = 0x30F9u; return true;
		case 0x30F2u: out = 0x30FAu; return true;
		default: return false;
		}
	}

	inline std::string ComposeJapaneseVoiceMarks(const std::string& utf8)
	{
		if (utf8.empty()) return std::string();

		std::vector<uint32_t> codepoints = DecodeUtf8Codepoints(utf8);
		std::vector<uint32_t> composed;
		composed.reserve(codepoints.size());

		for (uint32_t cp : codepoints)
		{
			uint32_t merged = 0;
			if (!composed.empty() && TryComposeJapaneseVoiceMark(composed.back(), cp, merged))
			{
				composed.back() = merged;
				continue;
			}
			composed.push_back(cp);
		}

		std::string out;
		out.reserve(utf8.size());
		for (uint32_t cp : composed)
		{
			AppendCodepointUtf8(out, cp);
		}
		return out;
	}

	inline std::string NormalizeUtf8(const std::string& text)
	{
		if (text.empty()) return std::string();

		std::string normalized;
		if (IsValidUtf8(text))
		{
			normalized = text;
		}
		else
		{
#if defined(_WIN32)
			// 既存データやC++リテラルが実行文字セット(CP932等)のまま入っている場合、
			// ImGuiへ渡す前にUTF-8へ直す。ImGuiは常にUTF-8を前提に描画する。
			std::string converted = MultiByteToUtf8(text, CP_ACP, 0);
			if (!converted.empty() && IsValidUtf8(converted))
			{
				normalized = converted;
			}
#endif
			if (normalized.empty())
			{
				normalized = ReplaceInvalidUtf8Bytes(text);
			}
		}

		// macOS由来や一部ツール由来の濁点/半濁点分解文字を合成する。
		// ImGuiは複雑な合成文字描画をしないため、"ホ + ゚" のような名前が欠けて見える。
		return ComposeJapaneseVoiceMarks(normalized);
	}

	inline std::string TruncateUtf8Bytes(const std::string& text, size_t maxBytes)
	{
		if (text.size() <= maxBytes) return text;

		size_t i = 0;
		size_t lastGood = 0;
		const unsigned char* s = reinterpret_cast<const unsigned char*>(text.data());
		const size_t n = text.size();
		while (i < n && i < maxBytes)
		{
			const unsigned char c = s[i];
			size_t len = 0;
			if (c <= 0x7Fu) len = 1;
			else if (c >= 0xC2u && c <= 0xDFu) len = 2;
			else if (c >= 0xE0u && c <= 0xEFu) len = 3;
			else if (c >= 0xF0u && c <= 0xF4u) len = 4;
			else len = 1;

			if (i + len > maxBytes) break;
			lastGood = i + len;
			i += len;
		}

		return text.substr(0, lastGood);
	}

	inline void CopyUtf8ToBuffer(char* dst, size_t dstSize, const std::string& value)
	{
		if (!dst || dstSize == 0) return;
		std::string normalized = NormalizeUtf8(value);
		normalized = TruncateUtf8Bytes(normalized, dstSize - 1);
		std::memcpy(dst, normalized.data(), normalized.size());
		dst[normalized.size()] = '\0';
	}
}
