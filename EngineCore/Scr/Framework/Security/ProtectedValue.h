#pragma once

// メモリ改造（Cheat Engine 等で値を検索して書き換える）対策。
//
// 値をそのままメモリに置かず、起動ごとに変わる乱数鍵で XOR した形で持つ。
// さらに別の形で符号化した検証用コピーを持ち、片方だけ書き換えられたら改ざんとして検知する。
//
//   Security::ProtectedValue<int> hp{ 100 };
//   hp = hp.Get() - 10;
//   int now = hp.Get();   // 改ざんされていたら Fallback（構築時の値）を返し、検知回数を増やす
//
// 「100 を検索 → 90 に減ったので 90 を再検索」という典型的な探し方では見つからない。

#include "Framework/Core/EngineCoreAPI.h"

#include <cstdint>
#include <cstring>
#include <type_traits>

namespace Security
{
	namespace Obfuscation
	{
		// プロセスごとに 1 回だけ乱数で決まる鍵。
		ENGINECORE_API std::uint64_t ProcessKey() noexcept;
		ENGINECORE_API void OnValueTampered() noexcept;

		inline std::uint64_t Rotl(std::uint64_t v, int s) noexcept { return (v << s) | (v >> (64 - s)); }
	}

	template <typename T>
	class ProtectedValue
	{
		static_assert(std::is_trivially_copyable_v<T> && sizeof(T) <= sizeof(std::uint64_t),
			"ProtectedValue supports trivially copyable types up to 8 bytes (bool/int/float/double/int64...).");

	public:
		ProtectedValue() noexcept : ProtectedValue(T{}) {}
		explicit ProtectedValue(T value) noexcept : m_fallback(value) { Set(value); }

		ProtectedValue(const ProtectedValue& other) noexcept : m_fallback(other.m_fallback) { Set(other.Get()); }
		ProtectedValue& operator=(const ProtectedValue& other) noexcept
		{
			if (this != &other) { m_fallback = other.m_fallback; Set(other.Get()); }
			return *this;
		}
		ProtectedValue& operator=(T value) noexcept { Set(value); return *this; }

		void Set(T value) noexcept
		{
			const std::uint64_t raw = ToRaw(value);
			// 書き込みごとに塩を変える（同じ値でもメモリ上の表現が毎回変わる）。
			m_salt = Obfuscation::Rotl(m_salt * 6364136223846793005ull + 1442695040888963407ull, 17) ^ Obfuscation::ProcessKey();
			m_encoded = raw ^ m_salt ^ Obfuscation::ProcessKey();
			m_check = Obfuscation::Rotl(~raw, 23) ^ Obfuscation::Rotl(m_salt, 41);
		}

		T Get() const noexcept
		{
			const std::uint64_t raw = m_encoded ^ m_salt ^ Obfuscation::ProcessKey();
			const std::uint64_t expectedCheck = Obfuscation::Rotl(~raw, 23) ^ Obfuscation::Rotl(m_salt, 41);
			if (expectedCheck != m_check)
			{
				Obfuscation::OnValueTampered();
				return m_fallback;
			}
			return FromRaw(raw);
		}

		operator T() const noexcept { return Get(); }

	private:
		static std::uint64_t ToRaw(T value) noexcept
		{
			std::uint64_t raw = 0;
			std::memcpy(&raw, &value, sizeof(T));
			return raw;
		}

		static T FromRaw(std::uint64_t raw) noexcept
		{
			T value{};
			std::memcpy(&value, &raw, sizeof(T));
			return value;
		}

		std::uint64_t m_encoded = 0;
		std::uint64_t m_check = 0;
		std::uint64_t m_salt = 0x9E3779B97F4A7C15ull;
		T m_fallback{};
	};
}
