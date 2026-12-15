#pragma once

#include "Framework/Core/EngineCoreAPI.h"

#include <functional>

// 基盤 (Framework) で起きた出来事を、上位 (エディタなど) へ知らせる口。
// 基盤は上位のクラスを知らないので、上位が受け手を登録しておき、基盤は Notify だけを呼ぶ。
namespace EngineEvents
{
	enum class Event
	{
		// シーンの中身を読み直した。古い Entity / GameObject を指す参照 (選択・Undo 履歴) は使えない。
		SceneReloaded,
		// エディタ以外の経路 (別 Scene JSON の読込など) でシーンの中身が置き換わった。
		SceneContentChangedExternally,
		// HotReload プラグインを外す直前。プラグイン内のオブジェクトを指す参照を切る。
		PluginUnloading,
	};

	using Listener = std::function<void()>;

	ENGINECORE_API void AddListener(Event event, Listener listener);
	ENGINECORE_API void ClearListeners();
	ENGINECORE_API void Notify(Event event);
}
