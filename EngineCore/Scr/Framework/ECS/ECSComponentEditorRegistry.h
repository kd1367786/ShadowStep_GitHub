#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/Core/FactoryRegistrationKey.h"

namespace ECS
{
	namespace Editor
	{
		enum class ComponentCategory : uint8_t
		{
			Basic,
			Transform,
			Render,
			Light,
			Physics,
			Audio,
			Effect,
			Camera,
			Node,
			NodeRuntime,
			Gameplay,
			Other,
		};

		inline const char* ComponentCategoryLabel(ComponentCategory category)
		{
			switch (category)
			{
			case ComponentCategory::Basic: return "基本";
			case ComponentCategory::Transform: return "Transform";
			case ComponentCategory::Render: return "描画";
			case ComponentCategory::Light: return "光";
			case ComponentCategory::Physics: return "物理 / 当たり判定";
			case ComponentCategory::Audio: return "音";
			case ComponentCategory::Effect: return "エフェクト";
			case ComponentCategory::Camera: return "カメラ";
			case ComponentCategory::Node: return "ノードグラフ";
			case ComponentCategory::NodeRuntime: return "ノード連動 / Cue";
			case ComponentCategory::Gameplay: return "ゲーム固有";
			case ComponentCategory::Other: return "Other";
			default: return "Other";
			}
		}

		// Editor Inspector 用のリンク時自動登録の仕組み。
		//
		// 目的:
		//  - コンポーネント追加のたびに Inspector.cpp へ `if (obj.Has<T>())` を増やさなくて済むようにする。
		//  - 各コンポーネントが表示/追加/削除方法とカテゴリを自己登録できるようにする。
		//
		// 使い方（コンポーネントヘッダー内）:
		struct ComponentEntry
		{
			std::string name;
			ComponentCategory category = ComponentCategory::Other;
			int order = 0;
			uint64_t ownerId = 0;
			bool (*has)(World&, Entity) = nullptr;
			void (*add)(World&, Entity) = nullptr;
			void (*remove)(World&, Entity) = nullptr;
			void (*draw)(World&, Entity) = nullptr;
		};

		inline std::vector<ComponentEntry>& Components()
		{
			static std::vector<ComponentEntry> v;
			return v;
		}

		inline size_t& RegistryVersion()
		{
			static size_t v = 0;
			return v;
		}

		inline void RegisterRawEx(std::string_view name,
			ComponentCategory category,
			int order,
			uint64_t ownerId,
			bool (*has)(World&, Entity),
			void (*add)(World&, Entity),
			void (*remove)(World&, Entity),
			void (*draw)(World&, Entity))
		{
			auto& v = Components();
			for (auto& it : v)
			{
				if (it.has == has || it.name == name)
				{
					it = ComponentEntry{ std::string(name), category, order, ownerId, has, add, remove, draw };
					++RegistryVersion();
					return;
				}
			}
			v.push_back(ComponentEntry{ std::string(name), category, order, ownerId, has, add, remove, draw });
			++RegistryVersion();
		}

		inline void RegisterRawEx(std::string_view name,
			int order,
			uint64_t ownerId,
			bool (*has)(World&, Entity),
			void (*add)(World&, Entity),
			void (*remove)(World&, Entity),
			void (*draw)(World&, Entity))
		{
			RegisterRawEx(name, ComponentCategory::Other, order, ownerId, has, add, remove, draw);
		}

		inline void RegisterRaw(std::string_view name,
			ComponentCategory category,
			int order,
			bool (*has)(World&, Entity),
			void (*add)(World&, Entity),
			void (*remove)(World&, Entity),
			void (*draw)(World&, Entity))
		{
			RegisterRawEx(name, category, order, 0, has, add, remove, draw);
		}

		inline void RegisterRaw(std::string_view name,
			int order,
			bool (*has)(World&, Entity),
			void (*add)(World&, Entity),
			void (*remove)(World&, Entity),
			void (*draw)(World&, Entity))
		{
			RegisterRaw(name, ComponentCategory::Other, order, has, add, remove, draw);
		}

		inline size_t UnregisterByOwner(uint64_t ownerId)
		{
			if (ownerId == 0) return 0;
			auto& v = Components();
			const size_t before = v.size();
			v.erase(std::remove_if(v.begin(), v.end(), [ownerId](const ComponentEntry& e) { return e.ownerId == ownerId; }), v.end());
			if (v.size() != before) ++RegistryVersion();
			return before - v.size();
		}

		inline void SortOnce()
		{
			static size_t lastVersion = static_cast<size_t>(-1);
			const size_t version = RegistryVersion();
			if (lastVersion == version) return;
			auto& v = Components();
			std::stable_sort(v.begin(), v.end(),
				[](const ComponentEntry& a, const ComponentEntry& b)
				{
					if (a.category != b.category) return static_cast<uint8_t>(a.category) < static_cast<uint8_t>(b.category);
					if (a.order != b.order) return a.order < b.order;
					return a.name < b.name;
				});
			lastVersion = version;
		}

		template<class T>
		inline void Register(std::string_view name, ComponentCategory category, int order, uint64_t ownerId)
		{
			RegisterRawEx(
				name,
				category,
				order,
				ownerId,
				[](World& w, Entity e) { return w.Has<T>(e); },
				[](World& w, Entity e)
				{
					if (!w.Has<T>(e))
					{
						w.Emplace<T>(e);
					}
				},
				[](World& w, Entity e) { w.Remove<T>(e); },
				[](World& w, Entity e)
				{
					if (T* c = w.Get<T>(e))
					{
						if constexpr (requires(T& component, World& world, Entity entity)
							{
								component.ExposeToEditor(world, entity);
							})
						{
							c->ExposeToEditor(w, e);
						}
						else
						{
							c->ExposeToEditor();
						}
					}
				});
		}

		template<class T>
		inline void Register(std::string_view name, int order, uint64_t ownerId)
		{
			Register<T>(name, ComponentCategory::Other, order, ownerId);
		}

		template<class T>
		inline void Register(std::string_view name, ComponentCategory category, int order = 0)
		{
			Register<T>(name, category, order, 0);
		}

		template<class T>
		inline void Register(std::string_view name, int order = 0)
		{
			Register<T>(name, ComponentCategory::Other, order, 0);
		}
	}
}

#define ECS_EDITOR_COMPONENT_TYPE_KEY(TYPE) FACTORY_REGISTRATION_TYPE_KEY(TYPE)

#define ECS_AUTO_EDITOR_COMPONENT_CATEGORY(IDENT, TYPE, NAME, CATEGORY, ORDER) \
	namespace ECS { namespace Editor { namespace detail { \
		struct ECS_AutoEditorComponent_##IDENT { \
			ECS_AutoEditorComponent_##IDENT() { ::ECS::Editor::Register<TYPE>((NAME), (CATEGORY), (ORDER)); } \
		}; \
		inline ECS_AutoEditorComponent_##IDENT g_ECS_AutoEditorComponent_##IDENT; \
	} } }

#define ECS_AUTO_EDITOR_COMPONENT(IDENT, TYPE, NAME, ORDER) \
	ECS_AUTO_EDITOR_COMPONENT_CATEGORY(IDENT, TYPE, NAME, ::ECS::Editor::ComponentCategory::Other, ORDER)

#define ECS_AUTO_EDITOR_COMPONENT0(IDENT, TYPE, NAME) \
	ECS_AUTO_EDITOR_COMPONENT(IDENT, TYPE, NAME, 0)
