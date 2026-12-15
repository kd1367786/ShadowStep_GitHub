#pragma once

#include "Framework/Core/Logger.h"

#include <atomic>
#include <exception>

// 例外を回復して処理を継続する場所で、失敗原因だけを記録する。
// 終了処理 / noexcept / メモリ枯渇時も Logger の例外を外へ漏らさない。
// 「何をしようとしたか」は呼び出し側で固定文字列として指定する。
namespace Debug
{
	inline void LogCaughtExceptionNoThrow(const char* category, const char* operation) noexcept
	{
		try
		{
			const std::exception_ptr current = std::current_exception();
			if (!current) return;

			try
			{
				std::rethrow_exception(current);
			}
			catch (const std::exception& e)
			{
				Logger::Instance().Warn(category, "%s: %s", operation, e.what());
			}
			catch (...)
			{
				Logger::Instance().Warn(category, "%s: 不明な例外", operation);
			}
		}
		catch (...)
		{
			// ログへの書き込みが失敗しても、元の例外処理の継続動作を壊さない。
			// Logger内部の障害からLoggerを再度呼び出すと再帰するため出力しない。
		}
	}
	// 毎フレーム呼ばれるフォールバックで同じ例外を連打しない。
	// 呼び出し箇所ごとに static atomic_flag を渡す（Logger への再帰は上の関数が防ぐ）。
	inline void LogCaughtExceptionOnceNoThrow(std::atomic_flag& alreadyLogged, const char* category, const char* operation) noexcept
	{
		if (!alreadyLogged.test_and_set(std::memory_order_relaxed))
		{
			LogCaughtExceptionNoThrow(category, operation);
		}
	}

}
