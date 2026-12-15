#pragma once

#include "Framework/Core/EngineCoreAPI.h"
#include "Framework/ECS/ECSWorld.h"

#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace Debug::NodeGraph
{
	class ENGINECORE_API NodeGraphSignalRegistry
	{
	public:
		struct Entry
		{
			std::string key;
			std::string displayName;
			std::string category;
			std::string description;
			// 空なら全ECS対象。値がある場合は、対象Entityがこのコンポーネントを持つときだけ追加・発火できる。
			std::string requiredComponentKey;
			std::string file;
			int line = 0;
			int order = 0;
			uint64_t ownerId = 0;
		};

		static NodeGraphSignalRegistry& Get();
		// 呼び出し側の表記を統一する。Get() は従来DLLとの互換のため保持。
		static NodeGraphSignalRegistry& Instance() { return Get(); }

		void RegisterRaw(std::string_view key,
			std::string_view displayName,
			std::string_view category,
			std::string_view description,
			int order,
			uint64_t ownerId,
			const char* file = nullptr,
			int line = 0);

		void RegisterRaw(std::string_view key,
			std::string_view displayName,
			std::string_view category,
			std::string_view description,
			std::string_view requiredComponentKey,
			int order,
			uint64_t ownerId,
			const char* file = nullptr,
			int line = 0);

		size_t UnregisterByOwner(uint64_t ownerId);
		std::vector<Entry> List() const;
		Entry Find(std::string_view key) const;

		// コード側からイベントを発火する。登録済みでなければ同時に登録する。
		void Emit(ECS::World& world,
			ECS::Entity entity,
			std::string_view key,
			std::string_view displayName,
			std::string_view category,
			std::string_view description,
			const char* file,
			int line);

		void Emit(ECS::World& world,
			ECS::Entity entity,
			std::string_view key,
			std::string_view displayName = {},
			std::string_view category = {},
			std::string_view description = {},
			std::string_view requiredComponentKey = {},
			const char* file = nullptr,
			int line = 0);

		// sys_NodeGraphExecutor が対象Entityの未処理イベントを取り出す。
		std::vector<std::string> Consume(ECS::World& world, ECS::Entity entity);

		// 未処理イベントはPlay / Sceneを跨がせない。WorldやEntityハンドルが再利用された時に、
		// 前回のイベントが新しいEntityへ誤発火するのを防ぐ。
		void ClearPending();
		void ClearPending(ECS::World& world);
		void ClearPending(ECS::World& world, ECS::Entity entity);

	private:
		struct PendingSignal
		{
			ECS::World* world = nullptr;
			ECS::Entity entity{};
			std::string key;
		};

		mutable std::mutex m_mutex;
		std::vector<Entry> m_entries;
		std::vector<PendingSignal> m_pending;
	};

	struct ENGINECORE_API ProgramSignalHandle
	{
		const char* key = nullptr;
		const char* displayName = nullptr;
		const char* category = nullptr;
		const char* description = nullptr;
		const char* requiredComponentKey = nullptr;
		const char* file = nullptr;
		int line = 0;
	};

	ENGINECORE_API void RegisterProgramSignal(std::string_view key,
		std::string_view displayName,
		std::string_view category,
		std::string_view description,
		const char* file,
		int line);

	ENGINECORE_API void RegisterProgramSignal(std::string_view key,
		std::string_view displayName = {},
		std::string_view category = {},
		std::string_view description = {},
		std::string_view requiredComponentKey = {},
		const char* file = nullptr,
		int line = 0);

	ENGINECORE_API void RegisterProgramSignal(const ProgramSignalHandle& signal);

	ENGINECORE_API void EmitProgramSignal(ECS::World& world,
		ECS::Entity entity,
		std::string_view key,
		std::string_view displayName,
		std::string_view category,
		std::string_view description,
		const char* file,
		int line);

	ENGINECORE_API void EmitProgramSignal(ECS::World& world,
		ECS::Entity entity,
		std::string_view key,
		std::string_view displayName = {},
		std::string_view category = {},
		std::string_view description = {},
		std::string_view requiredComponentKey = {},
		const char* file = nullptr,
		int line = 0);

	// 文字列を直接渡す互換用。新規コードではProgramSignalHandle版を推奨。
	ENGINECORE_API void EmitProgramSignal(ECS::World& world,
		ECS::Entity entity,
		std::string_view key,
		const char* file,
		int line);

	// NODEGRAPH_DEFINE_SIGNAL / NODEGRAPH_DEFINE_SIGNAL_KEY で作った定数名を渡す推奨版。
	ENGINECORE_API void EmitProgramSignal(ECS::World& world,
		ECS::Entity entity,
		const ProgramSignalHandle& signal,
		const char* file = nullptr,
		int line = 0);

	struct ENGINECORE_API ProgramSignalAutoRegister
	{
		ProgramSignalAutoRegister(std::string_view key,
			std::string_view displayName,
			std::string_view category,
			std::string_view description,
			const char* file,
			int line);

		ProgramSignalAutoRegister(std::string_view key,
			std::string_view displayName,
			std::string_view category,
			std::string_view description,
			std::string_view requiredComponentKey,
			const char* file,
			int line);

		explicit ProgramSignalAutoRegister(const ProgramSignalHandle& signal);
	};
}

#define NODEGRAPH_DETAIL_CONCAT_IMPL(a, b) a##b
#define NODEGRAPH_DETAIL_CONCAT(a, b) NODEGRAPH_DETAIL_CONCAT_IMPL(a, b)

// ソース上に置くだけでNode Graphの「プログラムイベント」候補に出す。
// 互換用。新規コードではNODEGRAPH_DEFINE_SIGNAL_KEYまたはNODEGRAPH_DEFINE_SIGNALを推奨。
#define NODEGRAPH_DECLARE_SIGNAL(key, displayName, category, description) \
	namespace \
	{ \
		const ::Debug::NodeGraph::ProgramSignalAutoRegister NODEGRAPH_DETAIL_CONCAT(g_nodeGraphSignalAutoRegister_, __LINE__)( \
			(key), (displayName), (category), (description), {}, __FILE__, __LINE__); \
	}

// イベントキーを1か所だけに集約する推奨マクロ。
// 例: NODEGRAPH_DEFINE_SIGNAL_KEY(kPlayerJump, "Player.Jump", "ジャンプ", "Player", "ジャンプ時に発火")
//     NODEGRAPH_SIGNAL(world, entity, kPlayerJump);
#define NODEGRAPH_DEFINE_SIGNAL_KEY(identifier, key, displayName, category, description) \
	namespace \
	{ \
		constexpr ::Debug::NodeGraph::ProgramSignalHandle identifier{ (key), (displayName), (category), (description), nullptr, __FILE__, __LINE__ }; \
		const ::Debug::NodeGraph::ProgramSignalAutoRegister NODEGRAPH_DETAIL_CONCAT(g_nodeGraphSignalAutoRegister_, __LINE__)(identifier); \
	}

// キー名も自動化したい場合はこちら。保存されるイベントキーは識別子名になる。
// 例: NODEGRAPH_DEFINE_SIGNAL(PlayerJump, "ジャンプ", "Player", "ジャンプ時に発火")
//     NODEGRAPH_SIGNAL(world, entity, PlayerJump);
#define NODEGRAPH_DEFINE_SIGNAL(identifier, displayName, category, description) \
	NODEGRAPH_DEFINE_SIGNAL_KEY(identifier, #identifier, displayName, category, description)

// 必須コンポーネント付きのイベント。対象EntityがcomponentTypeを持つ場合だけ、候補から追加・実行できる。
// 例: NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(kJump, cmp_MyCharacter, "Character.Jump", "ジャンプ", "Character", "ジャンプ時に発火")
// 変数の意味　identifier: コード上で使う定数名。イベントの識別子にもなる。 componentType: 対象Entityがこのコンポーネントを持つときだけ候補に出る。キー名も自動化したい場合はNODEGRAPH_DEFINE_COMPONENT_SIGNALを使う。 key: イベントの識別子。保存されるイベントキーになる。
// displayName: NodeGraph上での表示名 category: NodeGraph上でのカテゴリ名 description: NodeGraph上での説明文
#define NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(identifier, componentType, key, displayName, category, description) \
	namespace \
	{ \
		constexpr ::Debug::NodeGraph::ProgramSignalHandle identifier{ (key), (displayName), (category), (description), #componentType, __FILE__, __LINE__ }; \
		const ::Debug::NodeGraph::ProgramSignalAutoRegister NODEGRAPH_DETAIL_CONCAT(g_nodeGraphSignalAutoRegister_, __LINE__)(identifier); \
	}

// キー名も自動化したい場合の必須コンポーネント付きイベント。保存されるイベントキーは識別子名になる。
#define NODEGRAPH_DEFINE_COMPONENT_SIGNAL(identifier, componentType, displayName, category, description) \
	NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(identifier, componentType, #identifier, displayName, category, description)

// 宣言を分けず、その場所で登録と発火を同時に行う簡易版.
// その処理が一度実行されるまで候補一覧には出ないため、基本はDEFINE版を使う。
#define NODEGRAPH_SIGNAL_AUTO(world, entity, identifier, displayName, category, description) \
	do \
	{ \
		static constexpr ::Debug::NodeGraph::ProgramSignalHandle NODEGRAPH_DETAIL_CONCAT(s_nodeGraphSignal_, __LINE__){ \
			#identifier, (displayName), (category), (description), nullptr, __FILE__, __LINE__ }; \
		static const ::Debug::NodeGraph::ProgramSignalAutoRegister NODEGRAPH_DETAIL_CONCAT(s_nodeGraphSignalRegister_, __LINE__)( \
			NODEGRAPH_DETAIL_CONCAT(s_nodeGraphSignal_, __LINE__)); \
		::Debug::NodeGraph::EmitProgramSignal((world), (entity), NODEGRAPH_DETAIL_CONCAT(s_nodeGraphSignal_, __LINE__), __FILE__, __LINE__); \
	} while (false)

// 任意の処理位置で呼ぶ。対象EntityのNodeGraphにある同じイベントノードからOUT先へ流れる。
// ProgramSignalHandle定数と従来の文字列キーの両方に対応。
#define NODEGRAPH_SIGNAL(world, entity, signal) \
	::Debug::NodeGraph::EmitProgramSignal((world), (entity), (signal), __FILE__, __LINE__)

#define NODEGRAPH_SIGNAL_NAMED(world, entity, key, displayName, category, description) \
	::Debug::NodeGraph::EmitProgramSignal((world), (entity), (key), (displayName), (category), (description), {}, __FILE__, __LINE__)

#define NODEGRAPH_SIGNAL_NAMED_FOR_COMPONENT(world, entity, key, displayName, category, description, componentType) \
	::Debug::NodeGraph::EmitProgramSignal((world), (entity), (key), (displayName), (category), (description), #componentType, __FILE__, __LINE__)
