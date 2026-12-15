// 手書きでプラグイン GameObject を書く場合の参考例。
// ソース生成には使わず、ビルド対象にも入れていない（vcxproj では None 扱い）。
// 生成テンプレート本体は ../PluginGameObject/ を参照。
#include "Pch.h"

#if 0

#include "Framework/HotReload/HotReloadPluginAPI.h"
#include "Framework/Object/GameObject.h"

namespace SampleHotReloadAdvanced
{
	static bool TrySpawnAfterRestore(HotReload::HostContext& host,
		HotReload::SceneContext& scene,
		const char* key,
		bool deferredInit)
	{
		if (!key || !*key) return false;
		if (host.QueueSpawnGameObjectByKey) return host.QueueSpawnGameObjectByKey(scene, key, deferredInit);
		if (host.SpawnGameObjectByKey)      return host.SpawnGameObjectByKey(scene, key, deferredInit);
		return false;
	}

	class PluginMover : public GameObject
	{
	public:
		void Init() override
		{
			m_transform.scale = { 1.0f, 1.0f, 1.0f };
		}

		void Update() override
		{
			m_transform.position.x += 0.01f;
		}

		void SaveData(Json& json) override
		{
			GameObject::SaveData(json);
		}

		void LoadData(Json& json) override
		{
			GameObject::LoadData(json);
		}

		void ExposeToEditor() override
		{
			GameObject::ExposeToEditor();
		}
	};

	static GameObject* CreatePluginMover() { return new PluginMover(); }
	static void DestroyPluginMover(GameObject* p) { delete static_cast<PluginMover*>(p); }

	static void OnLoad(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		if (host.RegisterGameObjectType)
		{
			host.RegisterGameObjectType(
				"plugin_mover",
				"HotReload",
				&typeid(PluginMover),
				&CreatePluginMover,
				&DestroyPluginMover);
		}

		(void)TrySpawnAfterRestore(host, scene, "plugin_mover", true);
	}
}
#endif
