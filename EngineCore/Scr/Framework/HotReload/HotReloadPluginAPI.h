#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <typeinfo>

#include "Framework/Core/FactoryRegistrationKey.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/Scene/SceneId.h"

class BaseScene;
class GameObject;
namespace ECS { class World; struct Entity; }

#ifndef HOTRELOAD_TYPE_KEY
#define HOTRELOAD_TYPE_KEY(TYPE) FACTORY_REGISTRATION_TYPE_KEY(TYPE)
#endif

#ifndef HOTRELOAD_SCENE_TYPE_KEY
#define HOTRELOAD_SCENE_TYPE_KEY(TYPE) FACTORY_REGISTRATION_TYPE_KEY(TYPE)
#endif

#ifndef HOTRELOAD_ECS_COMPONENT_TYPE_KEY
#define HOTRELOAD_ECS_COMPONENT_TYPE_KEY(TYPE) FACTORY_REGISTRATION_TYPE_KEY(TYPE)
#endif

#ifndef HOTRELOAD_ECS_SYSTEM_TYPE_KEY
#define HOTRELOAD_ECS_SYSTEM_TYPE_KEY(TYPE) FACTORY_REGISTRATION_TYPE_KEY(TYPE)
#endif

namespace HotReload
{
	inline std::string MakeCommandLabel(std::string_view name, std::string_view suffix)
	{
		return FactoryRegistration::MakeCommandLabel(name, suffix);
	}

	inline std::string MakePrefixedLabel(std::string_view prefix, std::string_view name)
	{
		return FactoryRegistration::MakePrefixedCommandLabel(prefix, name);
	}

	static constexpr uint32_t kPluginApiVersion = 8;

	struct SceneContext;
	struct HostContext;

	using LogFn = void(*)(const char* msg);
	using AllocateOwnerIdFn = uint32_t(*)();

	using CreateRawSceneFn = BaseScene* (*)();
	using DestroyRawSceneFn = void(*)(BaseScene*);

	using RegisterSceneTypeFn = bool(*)(const char* key,
										const char* label,
										const char* category,
										const std::type_info* typeInfo,
										CreateRawSceneFn createFn,
										DestroyRawSceneFn destroyFn);

	using RegisterFixedSceneTypeFn = bool(*)(SceneId id,
											 const char* key,
											 const char* label,
											 const char* category,
											 const std::type_info* typeInfo,
											 CreateRawSceneFn createFn,
											 DestroyRawSceneFn destroyFn);

	using RequestChangeSceneFn = bool(*)(SceneId id);
	using RequestChangeSceneByKeyFn = bool(*)(const char* key);

	using CreateRawGameObjectFn = GameObject* (*)();
	using DestroyRawGameObjectFn = void(*)(GameObject*);

	using RegisterGameObjectTypeFn = bool(*)(const char* key,
											 const char* category,
											 const std::type_info* typeInfo,
											 CreateRawGameObjectFn createFn,
											 DestroyRawGameObjectFn destroyFn);

	using SpawnGameObjectByKeyFn = bool(*)(SceneContext& scene, const char* key, bool deferredInit);

	using QueueSpawnGameObjectByKeyFn = bool(*)(SceneContext& scene, const char* key, bool deferredInit);

	using RegisterEcsInstallerFn = bool(*)(const char* group,
										   const char* name,
										   int order,
										   void(*installFn)(ECS::World&));

	using RebuildScenePipelinesFn = void(*)(SceneContext& scene);

	using GetEcsWorldFn = ECS::World* (*)(SceneContext& scene);

	using TickCallbackFn = void(*)(HostContext& host, SceneContext& scene, float dt);
	using RegisterTickCallbackFn = bool(*)(const char* name, int order, TickCallbackFn fn);

	using CommandCallbackFn = void(*)(HostContext& host, SceneContext& scene);
	using RegisterCommandFn = bool(*)(const char* label, CommandCallbackFn fn);

	using EcsHasFn = bool(*)(ECS::World&, ECS::Entity);
	using EcsAddFn = void(*)(ECS::World&, ECS::Entity);
	using EcsRemoveFn = void(*)(ECS::World&, ECS::Entity);
	using EcsDrawFn = void(*)(ECS::World&, ECS::Entity);

	using RegisterEcsEditorComponentFn = bool(*)(const char* displayName,
												 int order,
												 EcsHasFn hasFn,
												 EcsAddFn addFn,
												 EcsRemoveFn removeFn,
												 EcsDrawFn drawFn);

	using RegisterEcsEditorComponentWithCategoryFn = bool(*)(const char* displayName,
															 ECS::Editor::ComponentCategory category,
															 int order,
															 EcsHasFn hasFn,
															 EcsAddFn addFn,
															 EcsRemoveFn removeFn,
															 EcsDrawFn drawFn);

	struct HostContext
	{
		LogFn Log = nullptr;
		AllocateOwnerIdFn AllocateOwnerId = nullptr;

		RegisterSceneTypeFn RegisterSceneType = nullptr;
		RegisterFixedSceneTypeFn RegisterFixedSceneType = nullptr;
		RequestChangeSceneFn RequestChangeScene = nullptr;
		RequestChangeSceneByKeyFn RequestChangeSceneByKey = nullptr; // 互換用。新規Scene遷移では使わない。

		RegisterGameObjectTypeFn RegisterGameObjectType = nullptr;
		SpawnGameObjectByKeyFn SpawnGameObjectByKey = nullptr;
		QueueSpawnGameObjectByKeyFn QueueSpawnGameObjectByKey = nullptr;
		RegisterEcsInstallerFn RegisterEcsInstaller = nullptr;
		RebuildScenePipelinesFn RebuildScenePipelines = nullptr;

		GetEcsWorldFn GetEcsWorld = nullptr;
		RegisterTickCallbackFn RegisterTickCallback = nullptr;
		RegisterCommandFn RegisterCommand = nullptr;
		RegisterEcsEditorComponentFn RegisterEcsEditorComponent = nullptr;
		RegisterEcsEditorComponentWithCategoryFn RegisterEcsEditorComponentWithCategory = nullptr;
	};

	using OnLoadFn = void(*)(HostContext& host, SceneContext& scene);
	using OnUnloadFn = void(*)(HostContext& host, SceneContext& scene);

	struct PluginApi
	{
		uint32_t apiVersion = kPluginApiVersion;
		OnLoadFn onLoad = nullptr;
		OnUnloadFn onUnload = nullptr;
	};

	struct SceneContext
	{
		void* opaque = nullptr;
	};

	inline bool RegisterCommandLabel(HostContext& host, const std::string& label, CommandCallbackFn callback)
	{
		return host.RegisterCommand ? host.RegisterCommand(label.c_str(), callback) : false;
	}

	inline bool RegisterCommandWithSuffix(HostContext& host, std::string_view key, std::string_view suffix, CommandCallbackFn callback)
	{
		const std::string label = MakeCommandLabel(key, suffix);
		return RegisterCommandLabel(host, label, callback);
	}

	inline bool RegisterSpawnCommand(HostContext& host, std::string_view key, CommandCallbackFn callback)
	{
		const std::string label = MakePrefixedLabel("Spawn ", key);
		return RegisterCommandLabel(host, label, callback);
	}

	inline bool RegisterSceneChangeCommand(HostContext& host, std::string_view key, CommandCallbackFn callback)
	{
		const std::string label = MakePrefixedLabel("Change Scene ", key);
		return RegisterCommandLabel(host, label, callback);
	}

	inline bool RegisterSceneTypeByKey(HostContext& host,
		const char* key,
		const char* label,
		const char* category,
		const std::type_info* typeInfo,
		CreateRawSceneFn createFn,
		DestroyRawSceneFn destroyFn)
	{
		return host.RegisterSceneType
			? host.RegisterSceneType(key, label, category, typeInfo, createFn, destroyFn)
			: false;
	}

	inline bool RegisterFixedSceneTypeByKey(HostContext& host,
		SceneId id,
		const char* key,
		const char* label,
		const char* category,
		const std::type_info* typeInfo,
		CreateRawSceneFn createFn,
		DestroyRawSceneFn destroyFn)
	{
		if (host.RegisterFixedSceneType)
		{
			return host.RegisterFixedSceneType(id, key, label, category, typeInfo, createFn, destroyFn);
		}

		// 古いHostでは固定ID登録できないため、動的Scene登録へフォールバックする。
		return RegisterSceneTypeByKey(host, key, label, category, typeInfo, createFn, destroyFn);
	}

	inline bool RequestChangeSceneById(HostContext& host, SceneId id)
	{
		return host.RequestChangeScene ? host.RequestChangeScene(id) : false;
	}

	inline bool RegisterGameObjectTypeByKey(HostContext& host,
		const char* key,
		const char* category,
		const std::type_info* typeInfo,
		CreateRawGameObjectFn createFn,
		DestroyRawGameObjectFn destroyFn)
	{
		return host.RegisterGameObjectType
			? host.RegisterGameObjectType(key, category, typeInfo, createFn, destroyFn)
			: false;
	}

	inline bool RegisterEcsInstallerByKey(HostContext& host, const char* group, const char* key, int order, void(*installFn)(ECS::World&))
	{
		return host.RegisterEcsInstaller ? host.RegisterEcsInstaller(group, key, order, installFn) : false;
	}

	inline bool RegisterEcsEditorComponentByKey(HostContext& host,
		const char* key,
		ECS::Editor::ComponentCategory category,
		int order,
		EcsHasFn hasFn,
		EcsAddFn addFn,
		EcsRemoveFn removeFn,
		EcsDrawFn drawFn)
	{
		if (host.RegisterEcsEditorComponentWithCategory)
		{
			return host.RegisterEcsEditorComponentWithCategory(key, category, order, hasFn, addFn, removeFn, drawFn);
		}

		return host.RegisterEcsEditorComponent
			? host.RegisterEcsEditorComponent(key, order, hasFn, addFn, removeFn, drawFn)
			: false;
	}

	inline bool RegisterEcsEditorComponentByKey(HostContext& host,
		const char* key,
		int order,
		EcsHasFn hasFn,
		EcsAddFn addFn,
		EcsRemoveFn removeFn,
		EcsDrawFn drawFn)
	{
		return RegisterEcsEditorComponentByKey(
			host,
			key,
			ECS::Editor::ComponentCategory::Other,
			order,
			hasFn,
			addFn,
			removeFn,
			drawFn);
	}
}


#ifndef HOTRELOAD_REGISTER_SCENE_ID_AUTO
#define HOTRELOAD_REGISTER_SCENE_ID_AUTO(HOST, TYPE, ID, KEY, LABEL, CATEGORY, CREATE_FN, DESTROY_FN) \
	::HotReload::RegisterFixedSceneTypeByKey((HOST), (ID), (KEY), (LABEL), (CATEGORY), &typeid(TYPE), (CREATE_FN), (DESTROY_FN))
#endif

#ifndef HOTRELOAD_REGISTER_SCENE_TYPE_AUTO
#define HOTRELOAD_REGISTER_SCENE_TYPE_AUTO(HOST, TYPE, KEY, LABEL, CATEGORY, CREATE_FN, DESTROY_FN) \
	::HotReload::RegisterSceneTypeByKey((HOST), (KEY), (LABEL), (CATEGORY), &typeid(TYPE), (CREATE_FN), (DESTROY_FN))
#endif

#ifndef HOTRELOAD_REGISTER_FIXED_SCENE_TYPE_AUTO
#define HOTRELOAD_REGISTER_FIXED_SCENE_TYPE_AUTO(HOST, TYPE, ID, KEY, LABEL, CATEGORY, CREATE_FN, DESTROY_FN) \
	::HotReload::RegisterFixedSceneTypeByKey((HOST), (ID), (KEY), (LABEL), (CATEGORY), &typeid(TYPE), (CREATE_FN), (DESTROY_FN))
#endif

#ifndef HOTRELOAD_REGISTER_SCENE_CHANGE_COMMAND_AUTO
#define HOTRELOAD_REGISTER_SCENE_CHANGE_COMMAND_AUTO(HOST, TYPE, FN) \
	::HotReload::RegisterSceneChangeCommand((HOST), HOTRELOAD_SCENE_TYPE_KEY(TYPE), (FN))
#endif

#ifndef HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO
#define HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(HOST, GROUP, TYPE, ORDER, INSTALL_FN) \
	::HotReload::RegisterEcsInstallerByKey((HOST), (GROUP), HOTRELOAD_ECS_SYSTEM_TYPE_KEY(TYPE), (ORDER), (INSTALL_FN))
#endif

#ifndef HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO
#define HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(HOST, TYPE, FN) \
	::HotReload::RegisterCommandWithSuffix((HOST), HOTRELOAD_ECS_SYSTEM_TYPE_KEY(TYPE), " / Rebuild ECS", (FN))
#endif

#ifndef HOTRELOAD_REGISTER_TOGGLE_COMMAND_AUTO
#define HOTRELOAD_REGISTER_TOGGLE_COMMAND_AUTO(HOST, TYPE, FN) \
	::HotReload::RegisterCommandWithSuffix((HOST), HOTRELOAD_TYPE_KEY(TYPE), " / Toggle", (FN))
#endif

#ifndef HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO
#define HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(HOST, TYPE, CATEGORY, ORDER, HAS_FN, ADD_FN, REMOVE_FN, DRAW_FN) \
	::HotReload::RegisterEcsEditorComponentByKey((HOST), HOTRELOAD_ECS_COMPONENT_TYPE_KEY(TYPE), (CATEGORY), (ORDER), (HAS_FN), (ADD_FN), (REMOVE_FN), (DRAW_FN))
#endif

#ifndef HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_AUTO
#define HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_AUTO(HOST, TYPE, ORDER, HAS_FN, ADD_FN, REMOVE_FN, DRAW_FN) \
	HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO((HOST), TYPE, ::ECS::Editor::ComponentCategory::Other, (ORDER), (HAS_FN), (ADD_FN), (REMOVE_FN), (DRAW_FN))
#endif

#ifndef HOTRELOAD_REGISTER_ECS_COMPONENT_FACTORY_AUTO
#define HOTRELOAD_REGISTER_ECS_COMPONENT_FACTORY_AUTO(TYPE, ORDER, OWNER_ID) \
	::ECS::ECSComponentFactory::Instance().RegisterOwned<TYPE>(HOTRELOAD_ECS_COMPONENT_TYPE_KEY(TYPE), (ORDER), (OWNER_ID))
#endif

#ifndef HOTRELOAD_REGISTER_GAMEOBJECT_TYPE_AUTO
#define HOTRELOAD_REGISTER_GAMEOBJECT_TYPE_AUTO(HOST, TYPE, KEY, CATEGORY, CREATE_FN, DESTROY_FN) \
	::HotReload::RegisterGameObjectTypeByKey((HOST), (KEY), (CATEGORY), &typeid(TYPE), (CREATE_FN), (DESTROY_FN))
#endif
