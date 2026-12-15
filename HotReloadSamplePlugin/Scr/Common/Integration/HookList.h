#pragma once

// Common(汎用機能) が Game(ゲーム固有) を知らずに拡張を受け付けるための登録リスト。
//
// 方針:
//   - Common は「何を聞くか」だけをフックとして公開し、Game 側が関数ポインタを登録する。
//   - std::function でゲーム型をキャプチャすると DLL アンロード後もゲーム側コードへの参照が残るため、
//     ここでは素の関数ポインタ(またはそれを並べた POD 構造体)だけを保持する。
//   - 登録は ownerId 単位で行い、Game モジュールの解除時に UnregisterByOwner で必ず外す。

#include <algorithm>
#include <cstdint>
#include <vector>

namespace CommonHooks
{
	template <class T>
	class HookList
	{
	public:
		struct Entry
		{
			uint64_t ownerId = 0;
			T value{};
		};

		void Add(uint64_t ownerId, const T& value)
		{
			m_entries.push_back(Entry{ ownerId, value });
		}

		size_t RemoveByOwner(uint64_t ownerId)
		{
			const size_t before = m_entries.size();
			m_entries.erase(
				std::remove_if(m_entries.begin(), m_entries.end(),
					[ownerId](const Entry& entry) { return entry.ownerId == ownerId; }),
				m_entries.end());
			return before - m_entries.size();
		}

		void Clear() { m_entries.clear(); }

		bool Empty() const noexcept { return m_entries.empty(); }

		const std::vector<Entry>& Entries() const noexcept { return m_entries; }

		// 登録順に value を列挙する。
		template <class Fn>
		void ForEach(Fn&& fn) const
		{
			// 呼び出し中に登録/解除されても壊れないよう、コピーに対して回す。
			const std::vector<Entry> snapshot = m_entries;
			for (const auto& entry : snapshot) fn(entry.value);
		}

	private:
		std::vector<Entry> m_entries;
	};
}
