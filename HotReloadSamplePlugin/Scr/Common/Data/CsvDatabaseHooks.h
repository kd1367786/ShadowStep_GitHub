#pragma once

// fn_CsvDatabase（CSV.Settings ノード）の拡張窓口。
//
// Common の CSV ノードは「読み書き・テーブル処理」だけを扱う。
// 「Mark Cleared」アクションの自動解決（現在のシーンから対象CSV/行を推定して書き込む処理）は
// ゲーム側が登録する。登録が無い/解決できない場合は、ノードの手動設定（file / key / column）で書き込む。
// ノードのアクション番号・パラメータ名は従来のまま（保存互換）。

#include <cstdint>

#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Scr/Common/Integration/HookList.h"

namespace CsvDatabaseHooks
{
	struct AutoMarkClearedHandler
	{
		// 自動解決して書き込めたら true を返し、outOk に成否を入れる。
		// 解決できなければ false を返す（手動設定へフォールバック）。
		bool (*tryMarkCleared)(Debug::NodeGraph::FunctionContext& context, bool& outOk) = nullptr;

		// Inspector に自動解決の結果（対象CSVやキー）を表示する（ImGui）。
		void (*drawResolvedInfo)(Debug::NodeGraph::FunctionContext& context) = nullptr;
	};

	namespace Detail
	{
		inline CommonHooks::HookList<AutoMarkClearedHandler>& MutableHandlers()
		{
			static CommonHooks::HookList<AutoMarkClearedHandler> list;
			return list;
		}
	}

	inline void RegisterAutoMarkClearedHandler(uint64_t ownerId, const AutoMarkClearedHandler& handler)
	{
		Detail::MutableHandlers().Add(ownerId, handler);
	}

	inline size_t UnregisterByOwner(uint64_t ownerId)
	{
		return Detail::MutableHandlers().RemoveByOwner(ownerId);
	}

	inline bool HasAutoMarkClearedHandler()
	{
		return !Detail::MutableHandlers().Empty();
	}

	inline bool TryAutoMarkCleared(Debug::NodeGraph::FunctionContext& context, bool& outOk)
	{
		for (const auto& entry : Detail::MutableHandlers().Entries())
		{
			if (entry.value.tryMarkCleared && entry.value.tryMarkCleared(context, outOk)) return true;
		}
		return false;
	}

	inline void DrawAutoResolvedInfo(Debug::NodeGraph::FunctionContext& context)
	{
		for (const auto& entry : Detail::MutableHandlers().Entries())
		{
			if (entry.value.drawResolvedInfo) entry.value.drawResolvedInfo(context);
		}
	}
}
