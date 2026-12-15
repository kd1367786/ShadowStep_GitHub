#pragma once

// sys_Light の拡張窓口。
//
// Common のライトは「パラメータ・可視判定・描画提出」だけを扱う。
// ゲーム固有の状態（例: ゴールが非表示ならライトも消す）との連動はゲーム側がフィルタとして登録する。
// cmp_Light.enabled（保存値）は書き換えず、その フレームの提出だけを止める。

#include <cstdint>

#include "Framework/ECS/ECSWorld.h"
#include "Scr/Common/Integration/HookList.h"

namespace LightVisibilityHooks
{
	// false を返すとこのフレームはライトを提出しない。outStatus には Inspector 用の状態文字列を入れてよい。
	using VisibilityFilterFn = bool(*)(ECS::World& world, ECS::Entity entity, const char** outStatus);

	namespace Detail
	{
		inline CommonHooks::HookList<VisibilityFilterFn>& MutableFilters()
		{
			static CommonHooks::HookList<VisibilityFilterFn> list;
			return list;
		}
	}

	inline void RegisterFilter(uint64_t ownerId, VisibilityFilterFn fn)
	{
		if (fn) Detail::MutableFilters().Add(ownerId, fn);
	}

	inline size_t UnregisterByOwner(uint64_t ownerId)
	{
		return Detail::MutableFilters().RemoveByOwner(ownerId);
	}

	inline bool IsVisible(ECS::World& world, ECS::Entity entity, const char** outStatus)
	{
		for (const auto& entry : Detail::MutableFilters().Entries())
		{
			if (entry.value && !entry.value(world, entity, outStatus)) return false;
		}
		return true;
	}
}
