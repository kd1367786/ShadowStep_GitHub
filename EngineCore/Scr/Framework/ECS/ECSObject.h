#pragma once

#include <cassert>
#include <string>
#include <type_traits>
#include <utility>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/Core/Utf8StringUtil.h"

namespace ECS
{
	// ---------------------------------------------------------------------
	// ---------------------------------------------------------------------
	class ECSObject
	{
	public:
		ECSObject() = default;
		ECSObject(World& world, Entity e) : m_world(&world), m_entity(e) {}

		bool IsValid() const { return m_world != nullptr && m_entity.IsValid(); }
		bool IsAlive() const { return m_world && m_world->IsAlive(m_entity); }

		const std::string& GetName() const { return m_name; }
		void SetName(std::string name) { m_name = Utf8StringUtil::NormalizeUtf8(name); }

		Entity Handle() const { return m_entity; }

		template<class T>
		bool Has() const
		{
			return (m_world != nullptr) ? m_world->Has<T>(m_entity) : false;
		}

		template<class T>
		T* TryGet()
		{
			return (m_world != nullptr) ? m_world->Get<T>(m_entity) : nullptr;
		}

		template<class T>
		const T* TryGet() const
		{
			return (m_world != nullptr) ? m_world->Get<T>(m_entity) : nullptr;
		}

		template<class T>
		T& Get()
		{
			T* p = TryGet<T>();
			assert(p && "ECSObject::Get<T>() failed. Component missing or entity dead.");
			return *p;
		}

		template<class T>
		const T& Get() const
		{
			const T* p = TryGet<T>();
			assert(p && "ECSObject::Get<T>() failed. Component missing or entity dead.");
			return *p;
		}

		template<class T, class... Args>
		T& Add(Args&&... args)
		{
			assert(m_world && "ECSObject::Add<T>() world is null");
			T* p = m_world->Emplace<T>(m_entity, std::forward<Args>(args)...);
			assert(p && "ECSObject::Add<T>() failed. Entity dead?");
			return *p;
		}



		template<class T, class... Args>
		ECSObject& With(Args&&... args)
		{
			Add<T>(std::forward<Args>(args)...);
			return *this;
		}

		template<class T>
		ECSObject& With(const T& value)
		{
			auto& c = Add<T>();
			c = value;
			return *this;
		}

		template<class T>
		ECSObject& With(T&& value)
		{
			auto& c = Add<std::decay_t<T>>();
			c = std::forward<T>(value);
			return *this;
		}

		template<class T, class Fn>
		ECSObject& WithInit(Fn&& fn)
		{
			auto& c = Add<T>();
			fn(c);
			return *this;
		}

		template<class T>
		void Remove()
		{
			if (!m_world) return;
			m_world->Remove<T>(m_entity);
		}

		void Destroy()
		{
			if (!m_world) return;
			m_world->Destroy(m_entity);
		}

		World* GetWorld() { return m_world; }

	private:
		World* m_world = nullptr;
		Entity m_entity{};
		std::string m_name{};
	};

	// ---------------------------------------------------------------------
	// ---------------------------------------------------------------------
	inline ECSObject MakeObject(World& world)
	{
		return ECSObject(world, world.Create());
	}
}
