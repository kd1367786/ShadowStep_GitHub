#pragma once

// sys_ModelAnimator の拡張窓口。
//
// Common のアニメーション更新は「再生速度・停止・姿勢保持」の値だけを処理し、
// それをどう決めるか（接地しているか・時間制御の自動モード中か等）はゲーム側が登録する。

#include <cstdint>

#include "Framework/ECS/ECSWorld.h"
#include "Scr/Common/Integration/HookList.h"

namespace AnimationPlaybackHooks
{
	// ゲーム側が再生パラメータを管理する Entity の情報。
	struct EntityPlayback
	{
		// 物理/移動の後(PostUpdate)に見た目のY依存処理を評価する Entity か。
		// true の Entity は ModelRenderer の通常時間ではなく「管理Entity用のdt」で進む。
		bool controlled = false;

		// アンビエント揺れ（見た目の上下動）の位相を進めず保持するか（例: 空中）。
		bool holdAmbientMotion = false;

		// アニメーション(ModelWork)を dt=0 で保持するか（例: 空中。ただし演出モーション再生中は false）。
		bool holdAnimation = false;
	};

	struct Provider
	{
		// 管理Entityを、ポーズ倍率を掛けない生のdtで進めるべきか（例: 時間制御の自動モード中）。
		bool (*useUnscaledDtForControlled)(ECS::World& world) = nullptr;

		// Entity の再生パラメータを返す。管理対象でなければ false。
		bool (*queryEntity)(ECS::World& world, ECS::Entity entity, EntityPlayback& outPlayback) = nullptr;
	};

	namespace Detail
	{
		inline CommonHooks::HookList<Provider>& MutableProviders()
		{
			static CommonHooks::HookList<Provider> list;
			return list;
		}
	}

	inline void RegisterProvider(uint64_t ownerId, const Provider& provider)
	{
		Detail::MutableProviders().Add(ownerId, provider);
	}

	inline size_t UnregisterByOwner(uint64_t ownerId)
	{
		return Detail::MutableProviders().RemoveByOwner(ownerId);
	}

	inline bool UseUnscaledDtForControlled(ECS::World& world)
	{
		for (const auto& entry : Detail::MutableProviders().Entries())
		{
			if (entry.value.useUnscaledDtForControlled && entry.value.useUnscaledDtForControlled(world)) return true;
		}
		return false;
	}

	// 管理対象なら true を返し outPlayback を埋める。
	inline bool QueryEntity(ECS::World& world, ECS::Entity entity, EntityPlayback& outPlayback)
	{
		for (const auto& entry : Detail::MutableProviders().Entries())
		{
			EntityPlayback playback{};
			if (entry.value.queryEntity && entry.value.queryEntity(world, entity, playback))
			{
				outPlayback = playback;
				return true;
			}
		}
		outPlayback = {};
		return false;
	}

	inline bool HasProviders()
	{
		return !Detail::MutableProviders().Empty();
	}
}
