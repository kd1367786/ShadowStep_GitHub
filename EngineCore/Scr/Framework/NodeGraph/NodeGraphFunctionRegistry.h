#pragma once

#include "Framework/Core/EngineCoreAPI.h"
#include "Framework/NodeGraph/NodeGraphTypes.h"
#include "Framework/ECS/ECSWorld.h"

#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace Debug::NodeGraph
{
	struct FunctionContext
	{
		ECS::World* world = nullptr;
		ECS::Entity entity{};
		NodeGraphNode* node = nullptr;
		NodeGraphData* graph = nullptr;
		float deltaTime = 0.0f;

		// Functionノードがこの値をfalseにすると、そのフレームのOUT実行を止める。
		// 条件分岐・Gateノード用。既存ノードは既定trueなので従来通り次へ進む。
		bool continueExecution = true;

		// -2: 通常の nextId を使う / -1: OUTなしで停止 / 0以上: 指定ノードへ進む。
		// If/Branch のような複数OUTノードで使う。
		int nextOverrideId = -2;
	};

	class ENGINECORE_API NodeGraphFunctionRegistry
	{
	public:
		using ConfigureNodeFn = void(*)(NodeGraphNode&);
		using DrawInspectorFn = void(*)(FunctionContext&);
		using DrawAddMenuFn = bool(*)(FunctionContext&, NodeGraphData&);
		using ExecuteFn = void(*)(FunctionContext&);

		struct Entry
		{
			std::string key;
			std::string displayName;
			std::string category;
			std::string description;
			// 空なら全ECS対象。値がある場合は、対象Entityがこのコンポーネントを持つときだけ追加・実行できる。
			std::string requiredComponentKey;
			int order = 0;
			uint64_t ownerId = 0;
			ConfigureNodeFn configureNode = nullptr;
			DrawInspectorFn drawInspector = nullptr;
			DrawAddMenuFn drawAddMenu = nullptr;
			ExecuteFn execute = nullptr;
		};

		static NodeGraphFunctionRegistry& Get();
		// 呼び出し側の表記を統一する。Get() は従来DLLとの互換のため保持。
		static NodeGraphFunctionRegistry& Instance() { return Get(); }

		void RegisterRaw(std::string_view key,
			std::string_view displayName,
			std::string_view category,
			std::string_view description,
			int order,
			uint64_t ownerId,
			ConfigureNodeFn configureNode,
			DrawInspectorFn drawInspector,
			ExecuteFn execute,
			DrawAddMenuFn drawAddMenu = nullptr,
			std::string_view requiredComponentKey = {});

		size_t UnregisterByOwner(uint64_t ownerId);
		std::vector<Entry> List() const;
		bool Execute(std::string_view key, FunctionContext& context) const;
		bool ConfigureNode(std::string_view key, NodeGraphNode& node) const;
		bool DrawInspector(std::string_view key, FunctionContext& context) const;
		bool DrawAddMenus(FunctionContext& context, NodeGraphData& graph) const;
		Entry Find(std::string_view key) const;

	private:
		mutable std::mutex m_mutex;
		std::vector<Entry> m_entries;
	};
}
