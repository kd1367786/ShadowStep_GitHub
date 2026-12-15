#pragma once

// cmp_SoundEmitter（NodeGraph の Play Sound Cue）の拡張窓口。
//
// Common の音は「再生/停止/音量/ループ」だけを扱う。
// ゲーム固有の条件（例: チュートリアル中は特定のSEを鳴らさない）はゲーム側が再生許可フィルタとして登録する。

#include <cstdint>
#include <string>

#include "Framework/ECS/ECSWorld.h"
#include "Scr/Common/Integration/HookList.h"

namespace SoundCueHooks
{
	// false を返すとその Cue の再生要求を取り下げる。
	using PlayFilterFn = bool(*)(ECS::World* world, ECS::Entity entity, const std::string& cueName);

	namespace Detail
	{
		inline CommonHooks::HookList<PlayFilterFn>& MutableFilters()
		{
			static CommonHooks::HookList<PlayFilterFn> list;
			return list;
		}
	}

	inline void RegisterPlayFilter(uint64_t ownerId, PlayFilterFn fn)
	{
		if (fn) Detail::MutableFilters().Add(ownerId, fn);
	}

	inline size_t UnregisterByOwner(uint64_t ownerId)
	{
		return Detail::MutableFilters().RemoveByOwner(ownerId);
	}

	inline bool IsPlayAllowed(ECS::World* world, ECS::Entity entity, const std::string& cueName)
	{
		for (const auto& entry : Detail::MutableFilters().Entries())
		{
			if (entry.value && !entry.value(world, entity, cueName)) return false;
		}
		return true;
	}
}
