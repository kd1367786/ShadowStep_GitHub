#pragma once

// 汎用 NodeGraph（sys_NodeGraphExecutor / SceneNodes）の拡張窓口。
//
// Common は汎用ノードの登録・実行だけを担当する。
// ゲーム固有ノード（例: StageClear 系）はゲーム側が NodeGraphFunctionRegistry へ直接登録し、
// それらが毎フレーム必要とするランタイム更新はここへ登録する。

#include <cstdint>
#include <string>

#include "Framework/ECS/ECSWorld.h"
#include "Scr/Common/Integration/HookList.h"

namespace NodeGraphExtensionHooks
{
	// sys_NodeGraphExecutor::Update の先頭（各Graph実行より前）で呼ばれる。
	using RuntimeUpdateFn = void(*)(ECS::World& world, float dt);

	// Change Scene ノードなどが Scene Key を解決するときの正規化（ゲーム固有のシーン別名の吸収など）。
	using SceneKeyNormalizerFn = std::string(*)(const std::string& sceneKey);

	// シーンJSON選択リストに追加で並べるフォルダ（表示名とプロジェクト相対パス。どちらも寿命の長い文字列）。
	struct SceneJsonFolder
	{
		const char* label = nullptr;
		const char* folder = nullptr;
	};

	namespace Detail
	{
		inline CommonHooks::HookList<RuntimeUpdateFn>& MutableRuntimeUpdates()
		{
			static CommonHooks::HookList<RuntimeUpdateFn> list;
			return list;
		}

		inline CommonHooks::HookList<SceneKeyNormalizerFn>& MutableSceneKeyNormalizers()
		{
			static CommonHooks::HookList<SceneKeyNormalizerFn> list;
			return list;
		}

		inline CommonHooks::HookList<SceneJsonFolder>& MutableSceneJsonFolders()
		{
			static CommonHooks::HookList<SceneJsonFolder> list;
			return list;
		}
	}

	inline void RegisterRuntimeUpdate(uint64_t ownerId, RuntimeUpdateFn fn)
	{
		if (fn) Detail::MutableRuntimeUpdates().Add(ownerId, fn);
	}

	inline void RegisterSceneKeyNormalizer(uint64_t ownerId, SceneKeyNormalizerFn fn)
	{
		if (fn) Detail::MutableSceneKeyNormalizers().Add(ownerId, fn);
	}

	inline void RegisterSceneJsonFolder(uint64_t ownerId, const char* label, const char* folder)
	{
		if (label && folder) Detail::MutableSceneJsonFolders().Add(ownerId, SceneJsonFolder{ label, folder });
	}

	inline size_t UnregisterByOwner(uint64_t ownerId)
	{
		return Detail::MutableRuntimeUpdates().RemoveByOwner(ownerId) +
			Detail::MutableSceneKeyNormalizers().RemoveByOwner(ownerId) +
			Detail::MutableSceneJsonFolders().RemoveByOwner(ownerId);
	}

	template <class Fn>
	void ForEachSceneJsonFolder(Fn&& fn)
	{
		Detail::MutableSceneJsonFolders().ForEach(fn);
	}

	inline void RunRuntimeUpdates(ECS::World& world, float dt)
	{
		Detail::MutableRuntimeUpdates().ForEach([&](RuntimeUpdateFn fn)
			{
				if (fn) fn(world, dt);
			});
	}

	inline std::string NormalizeSceneKey(std::string sceneKey)
	{
		for (const auto& entry : Detail::MutableSceneKeyNormalizers().Entries())
		{
			if (entry.value) sceneKey = entry.value(sceneKey);
		}
		return sceneKey;
	}
}
