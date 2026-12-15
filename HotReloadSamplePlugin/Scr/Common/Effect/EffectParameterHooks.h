#pragma once

// sys_EffectEmitter の拡張窓口。
//
// Common のエフェクトは「エミッターと汎用演出パラメータ」だけを扱う。
// ゲームの演出状態（開始演出・ポーズ・ゲームオーバー中は2Dエフェクトを隠す等）に応じた
// フェード係数はゲーム側が登録する。複数登録された場合は乗算する。

#include <cstdint>

#include "Framework/ECS/ECSWorld.h"
#include "Scr/Common/Integration/HookList.h"

namespace EffectParameterHooks
{
	// 0..1 のアルファ係数を返す。
	using ScreenFxAlphaFn = float(*)(ECS::World* world);

	namespace Detail
	{
		inline CommonHooks::HookList<ScreenFxAlphaFn>& MutableScreenFxAlpha()
		{
			static CommonHooks::HookList<ScreenFxAlphaFn> list;
			return list;
		}
	}

	inline void RegisterScreenFxAlpha(uint64_t ownerId, ScreenFxAlphaFn fn)
	{
		if (fn) Detail::MutableScreenFxAlpha().Add(ownerId, fn);
	}

	inline size_t UnregisterByOwner(uint64_t ownerId)
	{
		return Detail::MutableScreenFxAlpha().RemoveByOwner(ownerId);
	}

	// 画面空間(2D)エフェクトのアルファ係数。登録が無ければ 1。
	inline float ResolveScreenFxAlpha(ECS::World* world)
	{
		float alpha = 1.0f;
		for (const auto& entry : Detail::MutableScreenFxAlpha().Entries())
		{
			if (entry.value) alpha *= entry.value(world);
		}
		return alpha;
	}
}
