#pragma once

// 名前付きの共有値（ブラックボード）。
//
// エンジンは値の意味を一切知らない。アプリ（Project1）とゲームプラグインのように、
// 互いにリンクできないモジュール同士がエンジン DLL を介して状態を受け渡すための入れ物。
// 値の意味づけ（キー名と型）は、使う側（例: Game/Shared/GameSharedState.h）が定義する。
//
// スレッドセーフ（内部で1つの mutex を使う）。毎フレーム大量に読む用途には向かない。

#include <cstddef>
#include <cstdint>

#include "Framework/Core/EngineCoreAPI.h"

namespace RuntimeBlackboard
{
	ENGINECORE_API void SetBool(const char* key, bool value) noexcept;
	ENGINECORE_API bool GetBool(const char* key, bool defaultValue = false) noexcept;
	// 現在値を返し、同時に newValue へ置き換える（「要求を1回だけ消費する」用途）。
	ENGINECORE_API bool ExchangeBool(const char* key, bool newValue, bool defaultValue = false) noexcept;

	ENGINECORE_API void SetInt(const char* key, int64_t value) noexcept;
	ENGINECORE_API int64_t GetInt(const char* key, int64_t defaultValue = 0) noexcept;

	// count 個の float をまとめて保存/取得する。取得は保存された個数分だけ out に書き、その個数を返す。
	ENGINECORE_API void SetFloats(const char* key, const float* values, size_t count) noexcept;
	ENGINECORE_API size_t GetFloats(const char* key, float* out, size_t maxCount) noexcept;

	ENGINECORE_API bool Has(const char* key) noexcept;
	ENGINECORE_API void Remove(const char* key) noexcept;
}
