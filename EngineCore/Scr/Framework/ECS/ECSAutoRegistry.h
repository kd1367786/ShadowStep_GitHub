#pragma once

#include <algorithm>
#include <string>
#include <string_view>
#include <cstdint>
#include <vector>

#include "Framework/Core/FactoryRegistrationKey.h"

namespace ECS
{
	class World;

	// リンク時に自動登録するための小さな仕組み。
	//
	// 目的:
	//  - 機能追加のたびに Scene / BaseScene 側で system をincludeして手動登録しなくて済むようにする。
	//  - 各機能を個別の .cpp に置き、installer（system/renderer/processor）として登録できるようにする。
	//
	// 使用例:
	//  1) 任意の .cpp で static void Install(World& w) { ... } を定義する。
	namespace AutoRegistry
	{
		struct Installer
		{
			std::string group;
			std::string name;
			int order = 0;
			uint64_t ownerId = 0;
			void(*fn)(World&) = nullptr;
		};

		inline std::vector<Installer>& Installers()
		{
			static std::vector<Installer> v;
			return v;
		}

		inline size_t& RegistryVersion()
		{
			static size_t v = 0;
			return v;
		}

		inline void RegisterInstallerEx(std::string_view group, std::string_view name, int order, uint64_t ownerId, void(*fn)(World&))
		{
			auto& v = Installers();
			v.push_back(Installer{ std::string(group), std::string(name), order, ownerId, fn });
			++RegistryVersion();
		}

		inline void RegisterInstaller(std::string_view group, std::string_view name, int order, void(*fn)(World&))
		{
			RegisterInstallerEx(group, name, order, 0, fn);
		}

		inline size_t UnregisterByOwner(uint64_t ownerId)
		{
			if (ownerId == 0) return 0;
			auto& v = Installers();
			const size_t before = v.size();
			v.erase(std::remove_if(v.begin(), v.end(), [ownerId](const Installer& i) { return i.ownerId == ownerId; }), v.end());
			if (v.size() != before) ++RegistryVersion();
			return before - v.size();
		}

		inline void SortOnce()
		{
			static size_t lastVersion = static_cast<size_t>(-1);
			const size_t vNow = RegistryVersion();
			if (lastVersion == vNow) return;
			auto& v = Installers();
			std::stable_sort(v.begin(), v.end(),
				[](const Installer& a, const Installer& b)
				{
					if (a.group != b.group) return a.group < b.group;
					if (a.order != b.order) return a.order < b.order;
					return a.name < b.name;
				});
			lastVersion = vNow;
		}
	}
}

#define ECS_SYSTEM_TYPE_KEY(TYPE) FACTORY_REGISTRATION_TYPE_KEY(TYPE)

// installer関数をグローバルレジストリへ登録する。
#define ECS_AUTO_INSTALLER(GROUP, IDENT, ORDER, FN) \
	namespace { struct ECS_AutoInstaller_##IDENT { ECS_AutoInstaller_##IDENT() { ECS::AutoRegistry::RegisterInstaller((GROUP), ECS_SYSTEM_TYPE_KEY(IDENT), (ORDER), (FN)); } }; \
	static ECS_AutoInstaller_##IDENT g_ECS_AutoInstaller_##IDENT; }

#define ECS_AUTO_INSTALLER_AUTO(GROUP, TYPE, ORDER, FN) ECS_AUTO_INSTALLER(GROUP, TYPE, ORDER, FN)
