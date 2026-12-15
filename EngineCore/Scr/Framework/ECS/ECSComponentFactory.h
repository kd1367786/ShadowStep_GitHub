#pragma once
#include "Framework/Core/EngineCoreAPI.h"
#include "Framework/Core/FactoryRegistrationKey.h"

#include <algorithm>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>
#include <cstdint>
#include <cstddef>

#include "Framework/ECS/ECSWorld.h"

namespace ECS
{
	class ENGINECORE_API ECSComponentFactory
	{
	public:
		// DLL/HotReload 側のコンポーネントも安全に登録解除できるよう、
		// std::function ではなく生関数ポインタで保持する。
		//
		// std::function に DLL 側で生成されたラムダを入れると、DLL アンロード後に
		// std::function の破棄・代入が走ったとき、解放済み DLL 内の _Func_impl を
		// 参照してアクセス違反になることがある。
		using HasFn = bool(*)(World&, Entity);
		using CreateFn = void(*)(World&, Entity);
		using SaveFn = bool(*)(World&, Entity, Json&);
		using LoadFn = void(*)(World&, Entity, const Json&);
		using RemoveFn = void(*)(World&, Entity);
		using ReserveFn = void(*)(World&, size_t, size_t);

		struct Entry
		{
			std::string key;
			int order = 0;
			uint64_t ownerId = 0;
			HasFn has = nullptr;
			CreateFn create = nullptr;
			SaveFn save = nullptr;
			LoadFn load = nullptr;
			RemoveFn remove = nullptr;
			ReserveFn reserve = nullptr;
		};

		static ECSComponentFactory& Get();
		// 呼び出し側の表記を統一する。Get() は従来DLLとの互換のため保持。
		static ECSComponentFactory& Instance() { return Get(); }

		// DLL境界をまたいでゲームプラグインから呼ばれるため、非template APIは
		// ヘッダ内inline実装にしない。ENGINECORE_API付きclassのout-of-line定義を
		// EngineCore.dllから確実にexportし、Plugin側の__declspec(dllimport)と一致させる。
		void RegisterRaw(std::string_view key, int order, HasFn has, CreateFn create, SaveFn save, LoadFn load, RemoveFn remove = nullptr, ReserveFn reserve = nullptr);
		void RegisterRawOwned(std::string_view key, int order, uint64_t ownerId, HasFn has, CreateFn create, SaveFn save, LoadFn load, RemoveFn remove = nullptr, ReserveFn reserve = nullptr);

		template<class T>
		void Register(std::string_view key, int order = 0)
		{
			RegisterOwned<T>(key, order, 0);
		}

		template<class T>
		void RegisterOwned(std::string_view key, int order, uint64_t ownerId)
		{
			RegisterRawOwned(
				key,
				order,
				ownerId,
				[](World& w, Entity e) -> bool {
					return w.Has<T>(e);
				},
				[](World& w, Entity e) {
					if (!w.Has<T>(e)) w.Emplace<T>(e);
				},
				[](World& w, Entity e, Json& out) -> bool {
					T* c = w.Get<T>(e);
					if (!c) return false;
					c->SaveData(out);
					return true;
				},
				[](World& w, Entity e, const Json& in) {
					T* c = w.Get<T>(e);
					if (!c) c = w.Emplace<T>(e);
					if (c) c->LoadData(in);
				},
				[](World& w, Entity e) {
					w.Remove<T>(e);
				},
				[](World& w, size_t entityCapacity, size_t denseCount) {
					w.ReserveStorage<T>(entityCapacity, denseCount);
				}
			);
		}

		bool TryGet(std::string_view key, Entry& out) const;
		std::vector<Entry> List() const;
		size_t UnregisterByOwner(uint64_t ownerId);

	private:
		ECSComponentFactory() = default;

		mutable std::mutex m_mutex;
		std::vector<Entry> m_entries;
	};
}

#define ECS_COMPONENT_TYPE_KEY(TYPE) FACTORY_REGISTRATION_TYPE_KEY(TYPE)

// 補助マクロ: シリアライズ可能なECSコンポーネントを静的初期化時に登録する。
// KEY はJSON保存用の安定したコンポーネントID。
#define ECS_AUTO_SERIALIZE_COMPONENT(NAME, TYPE, KEY, ORDER) \
namespace { \
	struct NAME##__ECSComponentSerializeRegistrar { \
		NAME##__ECSComponentSerializeRegistrar() { \
			ECS::ECSComponentFactory::Instance().Register<TYPE>((KEY), (ORDER)); \
		} \
	}; \
	static NAME##__ECSComponentSerializeRegistrar s_##NAME##__ECSComponentSerializeRegistrar; \
}

#define ECS_AUTO_SERIALIZE_COMPONENT0(NAME, TYPE, KEY) ECS_AUTO_SERIALIZE_COMPONENT(NAME, TYPE, KEY, 0)
