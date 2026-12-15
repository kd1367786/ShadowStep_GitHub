#include "BaseScene.h"
#include "Framework/Core/ExceptionDiagnostics.h"
#include "Framework/Core/Logger.h"

#include <exception>
#include <typeinfo>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

#include "Framework/ECS/ECSConvenience.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/ECS/Systems/Move/TransformHierarchySystem.h"

#include "Framework/Debug/CpuScopeProfiler.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/Core/EngineEvents.h"
#include "Framework/Core/Utf8StringUtil.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Framework/Platform/Win32PathUtils.h"


namespace
{
	using EcsKey = uint64_t;

	BaseScene::SceneJsonSaveHook g_sceneJsonSaveHook = nullptr;
	BaseScene::SceneJsonLoadHook g_sceneJsonLoadHook = nullptr;
	void* g_sceneJsonHookUserData = nullptr;

	std::mutex g_preloadedSceneJsonMutex;
	std::unordered_map<std::string, std::shared_ptr<const Json>> g_preloadedSceneJsonByPath;
	// Editor Play開始時のSnapshotは、同名の.scene.binより必ず優先する。
	// 非同期I/Oの通常preload(SetPreloadedJsonFileShared)とは区別して管理する。
	std::unordered_set<std::string> g_authoritativePreloadedSceneJsonPaths;
	// エディタの Play 中のリトライ用（SetPlaySessionSceneSnapshot）。g_preloadedSceneJsonMutex で守る。
	std::string g_playSessionSceneJsonPath;
	std::shared_ptr<const Json> g_playSessionSceneJson;
	std::mutex g_nextSceneJsonLoadFileMutex;
	std::string g_nextSceneJsonLoadFile;
	thread_local bool g_incrementalSceneLoadRequested = false;

	static std::string NormalizeSceneJsonPath_BaseScene(std::string path)
	{
		for (char& c : path)
		{
			if (c == '\\') c = '/';
			else c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		}
		while (path.find("//") != std::string::npos)
		{
			path.erase(path.find("//"), 1);
		}
		return path;
	}

	static bool IsAuthoritativePreloadedSceneJson_BaseScene(const std::string& filename)
	{
		if (filename.empty()) return false;
		std::lock_guard<std::mutex> lock(g_preloadedSceneJsonMutex);
		return g_authoritativePreloadedSceneJsonPaths.find(
			NormalizeSceneJsonPath_BaseScene(filename)) != g_authoritativePreloadedSceneJsonPaths.end();
	}

	static std::shared_ptr<const Json> TryConsumePreloadedSceneJson_BaseScene(const std::string& filename)
	{
		if (filename.empty()) return {};
		std::lock_guard<std::mutex> lock(g_preloadedSceneJsonMutex);
		const std::string key = NormalizeSceneJsonPath_BaseScene(filename);
		auto it = g_preloadedSceneJsonByPath.find(key);
		if (it == g_preloadedSceneJsonByPath.end()) return {};
		auto outJson = std::move(it->second);
		g_preloadedSceneJsonByPath.erase(it);
		g_authoritativePreloadedSceneJsonPaths.erase(key);
		return outJson;
	}

	static std::string ConsumeNextSceneJsonLoadFile_BaseScene()
	{
		std::lock_guard<std::mutex> lock(g_nextSceneJsonLoadFileMutex);
		std::string filename = std::move(g_nextSceneJsonLoadFile);
		g_nextSceneJsonLoadFile.clear();
		return filename;
	}

	static EcsKey PackEntityKey(uint32_t index, uint32_t generation)
	{
		return (static_cast<uint64_t>(generation) << 32) | static_cast<uint64_t>(index);
	}

	// 保存時の Entity 番号で記録された親を、読み込み後の Entity へ付け替える。対応が無ければ親なしにする。
	static void RemapLoadedParent(ECS::TransformComponent& tr, const std::unordered_map<uint64_t, ECS::Entity>& remap)
	{
		if (!tr.hasParent) return;
		auto it = remap.find(PackEntityKey(tr.parent.index, tr.parent.generation));
		if (it != remap.end()) tr.parent = it->second;
		else { tr.hasParent = false; tr.parent = {}; }
		tr.dirty = true;
		tr.transform.MarkDirty();
	}

	// Cache の旧 GameObject 1個を作って初期化する。未登録の種類は素の GameObject。
	static std::shared_ptr<GameObject> CreateGameObjectFromCacheJson(const Json& objJson)
	{
		const std::string typeKey = objJson.value("type", "");
		std::shared_ptr<GameObject> obj;
		if (!typeKey.empty()) obj = GameObjectFactory::Get().Create(typeKey);
		if (!obj) obj = std::make_shared<GameObject>();
		Json mutableObjJson = objJson;
		obj->LoadData(mutableObjJson);
		obj->Init();
		return obj;
	}

	static bool IsHeavySceneSnapshotComponent_BaseScene(std::string_view type)
	{
		// NodeGraphはruntime変数/cooldown/wait状態をComponent内に持つため、
		// Play停止時には軽量LoadDataで必ず初期状態へ戻す。
		return type == "cmp_TerrainRenderer" ||
			type == "cmp_ModelRenderer" ||
			type == "cmp_DeformableModelRenderer" ||
			type == "cmp_ModelBatchRenderer" ||
			type == "cmp_DeformableModelBatchRenderer" ||
			type == "cmp_Collider" ||
			type == "cmp_ModelBatchCollider";
	}

	static EcsKey PackEntityKey(ECS::Entity e)
	{
		return PackEntityKey(e.index, e.generation);
	}

	// Scene JSON の ECS Object 配列 (新形式 ecsObjects / 旧形式 ecsGameObjects)。無ければ null。
	const Json* FindSceneEcsObjectArray(const Json& json)
	{
		if (auto it = json.find("ecsObjects"); it != json.end() && it->is_array()) return &*it;
		if (auto it = json.find("ecsGameObjects"); it != json.end() && it->is_array()) return &*it;
		return nullptr;
	}

#if defined(_WIN32)
	static std::wstring MultiByteToWide_BaseScene(const std::string& text, UINT codePage, DWORD flags)
	{
		if (text.empty()) return std::wstring();
		const int srcLen = static_cast<int>(text.size());
		int count = MultiByteToWideChar(codePage, flags, text.data(), srcLen, nullptr, 0);
		if (count <= 0) return std::wstring();

		std::wstring out(static_cast<size_t>(count), L'\0');
		const int written = MultiByteToWideChar(codePage, flags, text.data(), srcLen, out.data(), count);
		if (written <= 0) return std::wstring();
		if (written < count) out.resize(static_cast<size_t>(written));
		return out;
	}

	static std::wstring ToWidePathString_BaseScene(const std::string& text)
	{
		std::wstring wide = MultiByteToWide_BaseScene(text, CP_UTF8, MB_ERR_INVALID_CHARS);
		if (!wide.empty() || text.empty()) return wide;

		wide = MultiByteToWide_BaseScene(text, CP_ACP, 0);
		if (!wide.empty()) return wide;

		wide.reserve(text.size());
		for (unsigned char c : text)
		{
			wide.push_back((c >= 32 && c < 127) ? static_cast<wchar_t>(c) : L'_');
		}
		return wide;
	}
#endif

	static std::filesystem::path MakeFilesystemPath_BaseScene(const std::string& text)
	{
		// Entity library / SceneNodeGraph / AssetBrowser で同じUTF-8変換を使う。
		// 個別実装が混在すると、日本語ファイル名が CP932 / UTF-8 の多重変換で
		// 別名ファイルとして増えるため、Win32PathUtilsへ一本化する。
		return Win32PathUtils::Utf8ToFsPath(Utf8StringUtil::NormalizeUtf8(text));
	}

	static bool EndsWithIgnoreCase_BaseScene(std::string_view text, std::string_view suffix)
	{
		if (text.size() < suffix.size()) return false;
		const size_t offset = text.size() - suffix.size();
		for (size_t i = 0; i < suffix.size(); ++i)
		{
			const unsigned char a = static_cast<unsigned char>(text[offset + i]);
			const unsigned char b = static_cast<unsigned char>(suffix[i]);
			if (std::tolower(a) != std::tolower(b)) return false;
		}
		return true;
	}

	static std::filesystem::path CanonicalizeEcsObjectSavePath_BaseScene(std::filesystem::path path)
	{
		std::string file = Win32PathUtils::FsPathToUtf8Generic(path.filename());
		if (EndsWithIgnoreCase_BaseScene(file, ".ecsobj.json")) return path;

		if (EndsWithIgnoreCase_BaseScene(file, ".json"))
			file.resize(file.size() - std::string(".json").size());
		if (EndsWithIgnoreCase_BaseScene(file, ".ecsobj"))
			file.resize(file.size() - std::string(".ecsobj").size());
		if (file.empty()) file = "ECSObject";

		return path.parent_path() / Win32PathUtils::Utf8ToFsPath(file + ".ecsobj.json");
	}


	static const ECS::ECSObject* FindECSWrapper(const std::vector<ECS::ECSObject>& all, ECS::Entity e)
	{
		for (const auto& o : all)
		{
			if (!o.IsValid()) continue;
			if (o.Handle() == e) return &o;
		}
		return nullptr;
	}

	static ECS::ECSObject* FindECSWrapper(std::vector<ECS::ECSObject>& all, ECS::Entity e)
	{
		for (auto& o : all)
		{
			if (!o.IsValid()) continue;
			if (o.Handle() == e) return &o;
		}
		return nullptr;
	}

	// 複製名の元になる名前を取り出す。旧方式の " Copy" の連結や、連番 " (N)" を外す。
	// 例: "足場 Copy Copy" -> "足場", "足場 (3)" -> "足場"
	static std::string StripDuplicateSuffix_BaseScene(std::string name)
	{
		for (;;)
		{
			while (!name.empty() && name.back() == ' ') name.pop_back();

			static constexpr std::string_view kCopy = " Copy";
			if (name.size() > kCopy.size() &&
				std::string_view(name).substr(name.size() - kCopy.size()) == kCopy)
			{
				name.resize(name.size() - kCopy.size());
				continue;
			}

			if (name.size() >= 4 && name.back() == ')')
			{
				const size_t open = name.rfind(" (");
				if (open != std::string::npos && open > 0 && open + 2 < name.size() - 1)
				{
					bool digits = true;
					for (size_t i = open + 2; i < name.size() - 1; ++i)
					{
						if (name[i] < '0' || name[i] > '9') { digits = false; break; }
					}
					if (digits)
					{
						name.resize(open);
						continue;
					}
				}
			}
			break;
		}
		return name;
	}

	// Scene内で未使用の "base (N)" を返す。Unityと同じく1から順に空き番号を探す。
	static std::string MakeUniqueDuplicateName_BaseScene(
		const std::vector<ECS::ECSObject>& all,
		ECS::Entity self,
		const std::string& sourceName)
	{
		std::string base = StripDuplicateSuffix_BaseScene(sourceName);
		if (base.empty()) base = "ECSObject";

		std::unordered_set<std::string> used;
		for (const auto& o : all)
		{
			if (!o.IsValid() || o.Handle() == self) continue;
			used.insert(o.GetName());
		}

		for (int n = 1;; ++n)
		{
			std::string candidate = base + " (" + std::to_string(n) + ")";
			if (used.find(candidate) == used.end()) return candidate;
		}
	}

	static Json SerializeECSObjectEntry(
		ECS::World& world,
		ECS::Entity e,
		const std::string& name,
		const std::vector<ECS::ECSComponentFactory::Entry>& ecsEntries)
	{
		Json objJson;
		objJson["name"] = Utf8StringUtil::NormalizeUtf8(name);
		objJson["entity"] = {
			{ "index", e.index },
			{ "generation", e.generation }
		};

		Json comps = Json::array();
		comps.get_ref<Json::array_t&>().reserve(ecsEntries.size());
		std::unordered_set<std::string> savedTypes;
		savedTypes.reserve(ecsEntries.size());
		for (const auto& entry : ecsEntries)
		{
			if (!entry.has) continue;
			if (!entry.has(world, e)) continue;

			Json compData = Json::object();
			bool ok = true;
			if (entry.save)
			{
				ok = entry.save(world, e, compData);
			}
			if (!ok) continue;

			Json compJson;
			compJson["type"] = entry.key;
			compJson["data"] = std::move(compData);
			comps.push_back(std::move(compJson));
			savedTypes.insert(entry.key);
		}

		objJson["updateMask"] = world.GetEntityUpdateMask(e);
		objJson["components"] = std::move(comps);
		return objJson;
	}

	static void CollectECSSubtreeEntities(
		ECS::World& world,
		const std::vector<ECS::ECSObject>& all,
		ECS::Entity root,
		bool includeChildren,
		std::vector<ECS::Entity>& out)
	{
		out.clear();
		if (!world.IsAlive(root)) return;

		if (!includeChildren)
		{
			out.push_back(root);
			return;
		}

		std::unordered_map<ECS::Entity, std::vector<ECS::Entity>, ECS::EntityHash> children;
		children.reserve(all.size());
		for (const auto& obj : all)
		{
			if (!obj.IsValid()) continue;
			const ECS::Entity e = obj.Handle();
			if (!world.IsAlive(e)) continue;
			const auto* tr = world.Get<ECS::TransformComponent>(e);
			if (!tr || !tr->hasParent) continue;
			if (!world.IsAlive(tr->parent)) continue;
			children[tr->parent].push_back(e);
		}

		std::unordered_set<EcsKey> visited;
		visited.reserve(all.size() * 2 + 1);
		std::vector<ECS::Entity> stack;
		stack.push_back(root);
		while (!stack.empty())
		{
			const ECS::Entity e = stack.back();
			stack.pop_back();
			if (!world.IsAlive(e)) continue;
			if (!visited.insert(PackEntityKey(e)).second) continue;
			out.push_back(e);

			auto it = children.find(e);
			if (it == children.end()) continue;
			auto& v = it->second;
			for (auto rit = v.rbegin(); rit != v.rend(); ++rit)
			{
				stack.push_back(*rit);
			}
		}
	}

	static bool IsValidECSParent_BaseScene(ECS::World& world, ECS::Entity child, ECS::Entity parent)
	{
		return child.IsValid() &&
			parent.IsValid() &&
			child != parent &&
			world.IsAlive(parent) &&
			world.Has<ECS::TransformComponent>(parent);
	}

	static Math::Matrix ComputeECSWorldMatrixRecursive_BaseScene(
		ECS::World& world,
		ECS::Entity e,
		std::unordered_set<EcsKey>& visiting,
		int depth = 0)
	{
		auto* tr = world.Get<ECS::TransformComponent>(e);
		if (!tr) return Math::Matrix::Identity;

		Math::Matrix local = tr->transform.GetLocalMatrixSM();
		if (depth > 64) return local;

		if (!tr->hasParent || !IsValidECSParent_BaseScene(world, e, tr->parent))
		{
			return local;
		}

		const EcsKey key = PackEntityKey(e);
		if (!visiting.insert(key).second)
		{
			return local;
		}

		const Math::Matrix parentWorld = ComputeECSWorldMatrixRecursive_BaseScene(world, tr->parent, visiting, depth + 1);
		visiting.erase(key);
		return local * parentWorld;
	}

	static Math::Matrix ComputeECSWorldMatrix_BaseScene(ECS::World& world, ECS::Entity e)
	{
		std::unordered_set<EcsKey> visiting;
		visiting.reserve(16);
		return ComputeECSWorldMatrixRecursive_BaseScene(world, e, visiting, 0);
	}

	static void DetachECSChildKeepWorld_BaseScene(ECS::World& world, ECS::Entity e)
	{
		auto* tr = world.Get<ECS::TransformComponent>(e);
		if (!tr) return;

		const Math::Matrix keepWorld = ComputeECSWorldMatrix_BaseScene(world, e);
		tr->hasParent = false;
		tr->parent = {};
		tr->transform.SetParent(nullptr);
		tr->transform.SetWorldMatrix(keepWorld);
		tr->world = keepWorld;
		tr->prevWorld = keepWorld;
		tr->hasPrevWorld = true;
		tr->dirty = true;
		tr->transform.MarkDirty();
	}

	static Json* FindECSObjectComponentData_BaseScene(
		Json& json,
		ECS::Entity entity,
		const char* componentType)
	{
		if (!componentType || !componentType[0]) return nullptr;
		if (!json.is_object() || !json.contains("objects") || !json["objects"].is_array()) return nullptr;

		for (auto& obj : json["objects"])
		{
			if (!obj.is_object() || !obj.contains("entity") || !obj["entity"].is_object()) continue;
			const Json& savedEntity = obj["entity"];
			if (savedEntity.value("index", UINT32_MAX) != entity.index) continue;
			if (savedEntity.value("generation", 0u) != entity.generation) continue;
			if (!obj.contains("components") || !obj["components"].is_array()) return nullptr;

			for (auto& comp : obj["components"])
			{
				if (!comp.is_object()) continue;
				if (comp.value("type", "") != componentType) continue;
				if (!comp.contains("data") || !comp["data"].is_object())
				{
					comp["data"] = Json::object();
				}
				return &comp["data"];
			}
			return nullptr;
		}
		return nullptr;
	}

	static void BakeECSObjectLibraryRootTransform_BaseScene(
		ECS::World& world,
		ECS::Entity root,
		Json& json)
	{
		if (!world.IsAlive(root)) return;
		if (!world.Has<ECS::TransformComponent>(root)) return;

		Json* transformData = FindECSObjectComponentData_BaseScene(
			json, root, "TransformComponent");
		if (!transformData) return;

		// 個別ライブラリへ保存するrootは、元の外部親から切り離された状態で生成される。
		// Local Transformをそのまま保存すると、親のScale/Rotationが失われて見た目が変わるため、
		// rootだけは現在のWorld Matrixを新しいLocal Matrixとして焼き込む。
		// 生成位置はライブラリオブジェクトとして扱いやすいよう原点へ正規化するが、
		// 回転・Scale・非一様Scale由来のshearを含む3x3成分はそのまま保持する。
		Math::Matrix libraryRootMatrix = ComputeECSWorldMatrix_BaseScene(world, root);
		libraryRootMatrix._41 = 0.0f;
		libraryRootMatrix._42 = 0.0f;
		libraryRootMatrix._43 = 0.0f;
		libraryRootMatrix._44 = 1.0f;

		ECS::TransformComponent bakedTransform;
		bakedTransform.transform.SetLocalMatrix(libraryRootMatrix);
		bakedTransform.hasParent = false;
		bakedTransform.parent = {};
		bakedTransform.dirty = true;

		Json bakedData = Json::object();
		bakedTransform.SaveData(bakedData);
		*transformData = std::move(bakedData);
	}

	static void StripExternalParentsFromECSObjectSetJson_BaseScene(Json& json)
	{
		if (!json.is_object() || !json.contains("objects") || !json["objects"].is_array()) return;

		std::unordered_set<EcsKey> targetSet;
		targetSet.reserve(json["objects"].size() * 2 + 1);
		for (const auto& obj : json["objects"])
		{
			if (!obj.is_object() || !obj.contains("entity") || !obj["entity"].is_object()) continue;
			const Json& entity = obj["entity"];
			const uint32_t index = entity.value("index", UINT32_MAX);
			const uint32_t generation = entity.value("generation", 0u);
			if (index == UINT32_MAX) continue;
			targetSet.insert(PackEntityKey(index, generation));
		}
		if (targetSet.empty()) return;

		for (auto& obj : json["objects"])
		{
			if (!obj.is_object() || !obj.contains("components") || !obj["components"].is_array()) continue;
			for (auto& comp : obj["components"])
			{
				if (!comp.is_object()) continue;
				if (comp.value("type", "") != "TransformComponent") continue;
				if (!comp.contains("data") || !comp["data"].is_object()) continue;
				Json& data = comp["data"];
				if (!data.value("hasParent", false)) continue;
				if (!data.contains("parent") || !data["parent"].is_object()) continue;
				const Json& parent = data["parent"];
				const uint32_t pi = parent.value("index", UINT32_MAX);
				const uint32_t pg = parent.value("generation", 0u);
				if (targetSet.find(PackEntityKey(pi, pg)) == targetSet.end())
				{
					data["hasParent"] = false;
					data.erase("parent");
				}
			}
		}
	}

}

struct BaseScene::IncrementalRuntimeLoadState
{
	enum class Stage
	{
		GameObjects,
		CreateEntities,
		BuildComponentQueue,
		ReserveStorage,
		LoadComponents,
		RemapParents,
		Finalize,
		Done,
		Failed
	};

	struct ComponentLoadItem
	{
		ECS::Entity entity{};
		const Json* data = nullptr;
	};

	std::shared_ptr<const SceneRuntimeCache> cache;
	bool clearGlobalPhysics = false;
	bool runInitializationPass = false;
	Stage stage = Stage::GameObjects;
	size_t gameObjectIndex = 0;
	size_t entityIndex = 0;
	size_t queueEntityIndex = 0;
	size_t reserveGroupIndex = 0;
	size_t componentGroupIndex = 0;
	size_t componentItemIndex = 0;
	size_t parentIndex = 0;
	uint64_t maxUploadFence = 0;

	std::vector<ECS::ECSComponentFactory::Entry> entries;
	std::unordered_map<std::string, size_t> entryIndexByType;
	std::vector<std::vector<ComponentLoadItem>> componentGroups;
	std::vector<ECS::Entity> loadedEntities;
	std::unordered_map<uint64_t, ECS::Entity> entityRemap;
};

BaseScene::BaseScene()
{
	m_ecs.InstallAuto("Default");
	Debug::Logger::Instance().Info("BaseScene", "scene created");
}

BaseScene::~BaseScene()
{
	Term();
}

void BaseScene::SetSceneJsonHooks(SceneJsonSaveHook saveHook, SceneJsonLoadHook loadHook, void* userData)
{
	g_sceneJsonSaveHook = saveHook;
	g_sceneJsonLoadHook = loadHook;
	g_sceneJsonHookUserData = userData;
}

void BaseScene::ClearSceneJsonHooks()
{
	g_sceneJsonSaveHook = nullptr;
	g_sceneJsonLoadHook = nullptr;
	g_sceneJsonHookUserData = nullptr;
}

void BaseScene::PublishPendingSceneJsonExternalState()
{
	if (!m_hasPendingSceneJsonExternalState || !g_sceneJsonLoadHook) return;
	if (!m_ecs.IsGlobalRenderStatePublishingEnabled()) return;

	try
	{
		g_sceneJsonLoadHook(m_pendingSceneJsonExternalState, g_sceneJsonHookUserData);
	}
	catch (const std::exception& e)
	{
		Debug::Logger::Instance().Error("BaseScene", "Scene JSON extension load hook failed: %s", e.what());
	}
	catch (...)
	{
		Debug::Logger::Instance().Error("BaseScene", "Scene JSON extension load hook failed (unknown exception).");
	}

	// 非同期ロード中だけ保持し、currentへ昇格して公開した後はEnvironment JSONを解放する。
	m_pendingSceneJsonExternalState = Json::object();
	m_hasPendingSceneJsonExternalState = false;
}

void BaseScene::SetPreloadedJsonFile(const std::string& filename, const Json& json)
{
	if (filename.empty()) return;
	SetPreloadedJsonFileShared(filename, std::make_shared<const Json>(json.is_object() ? json : Json::object()));
	std::lock_guard<std::mutex> lock(g_preloadedSceneJsonMutex);
	g_authoritativePreloadedSceneJsonPaths.insert(NormalizeSceneJsonPath_BaseScene(filename));
}

void BaseScene::SetPreloadedJsonFile(const std::string& filename, Json&& json)
{
	if (filename.empty()) return;
	if (!json.is_object()) json = Json::object();
	SetPreloadedJsonFileShared(filename, std::make_shared<const Json>(std::move(json)));
	std::lock_guard<std::mutex> lock(g_preloadedSceneJsonMutex);
	g_authoritativePreloadedSceneJsonPaths.insert(NormalizeSceneJsonPath_BaseScene(filename));
}

void BaseScene::SetPreloadedJsonFileShared(const std::string& filename, std::shared_ptr<const Json> json)
{
	if (filename.empty()) return;
	if (!json) json = std::make_shared<const Json>(Json::object());
	std::lock_guard<std::mutex> lock(g_preloadedSceneJsonMutex);
	const std::string key = NormalizeSceneJsonPath_BaseScene(filename);
	g_preloadedSceneJsonByPath[key] = std::move(json);
	// Shared版は通常のasync preload。Editor Snapshotのauthoritative印を持ち越さない。
	g_authoritativePreloadedSceneJsonPaths.erase(key);
}

void BaseScene::SetPlaySessionSceneSnapshot(const std::string& filename, std::shared_ptr<const Json> json)
{
	std::lock_guard<std::mutex> lock(g_preloadedSceneJsonMutex);
	if (filename.empty() || !json || !json->is_object())
	{
		g_playSessionSceneJsonPath.clear();
		g_playSessionSceneJson.reset();
		return;
	}
	g_playSessionSceneJsonPath = NormalizeSceneJsonPath_BaseScene(filename);
	g_playSessionSceneJson = std::move(json);
}

void BaseScene::ClearPlaySessionSceneSnapshot()
{
	std::lock_guard<std::mutex> lock(g_preloadedSceneJsonMutex);
	g_playSessionSceneJsonPath.clear();
	g_playSessionSceneJson.reset();
}

void BaseScene::ClearPreloadedJsonFile(const std::string& filename)
{
	if (filename.empty()) return;
	std::lock_guard<std::mutex> lock(g_preloadedSceneJsonMutex);
	const std::string key = NormalizeSceneJsonPath_BaseScene(filename);
	g_preloadedSceneJsonByPath.erase(key);
	g_authoritativePreloadedSceneJsonPaths.erase(key);
}

void BaseScene::SetNextSceneJsonLoadFile(const std::string& filename)
{
	std::lock_guard<std::mutex> lock(g_nextSceneJsonLoadFileMutex);
	g_nextSceneJsonLoadFile = filename;
}


void BaseScene::ClearNextSceneJsonLoadFile()
{
	std::lock_guard<std::mutex> lock(g_nextSceneJsonLoadFileMutex);
	g_nextSceneJsonLoadFile.clear();
}

void BaseScene::SetIncrementalSceneLoadRequested(bool enabled)
{
	g_incrementalSceneLoadRequested = enabled;
}

bool BaseScene::IsIncrementalSceneLoadRequested()
{
	return g_incrementalSceneLoadRequested;
}

bool BaseScene::IsIncrementalRuntimeLoadActive() const
{
	if (!m_incrementalRuntimeLoad) return false;
	const auto stage = m_incrementalRuntimeLoad->stage;
	return stage != IncrementalRuntimeLoadState::Stage::Done && stage != IncrementalRuntimeLoadState::Stage::Failed;
}

float BaseScene::GetIncrementalRuntimeLoadProgress() const
{
	if (!m_incrementalRuntimeLoad) return 1.0f;
	const auto& s = *m_incrementalRuntimeLoad;
	if (s.stage == IncrementalRuntimeLoadState::Stage::Done) return 1.0f;
	if (s.stage == IncrementalRuntimeLoadState::Stage::Failed) return 0.0f;

	const size_t goCount = (s.cache && s.cache->gameObjects.is_array()) ? s.cache->gameObjects.size() : 0u;
	const size_t entityCount = s.cache ? s.cache->entities.size() : 0u;
	const size_t compCount = s.cache ? s.cache->componentRefCount : 0u;
	const size_t total = (std::max)(size_t(1), goCount + entityCount * 3u + compCount + s.entries.size());

	size_t done = s.gameObjectIndex + s.entityIndex;
	if (s.stage >= IncrementalRuntimeLoadState::Stage::BuildComponentQueue) done += s.queueEntityIndex;
	if (s.stage >= IncrementalRuntimeLoadState::Stage::ReserveStorage) done += entityCount;
	if (s.stage >= IncrementalRuntimeLoadState::Stage::LoadComponents)
	{
		done += s.reserveGroupIndex;
		for (size_t i = 0; i < s.componentGroupIndex && i < s.componentGroups.size(); ++i) done += s.componentGroups[i].size();
		done += s.componentItemIndex;
	}
	if (s.stage >= IncrementalRuntimeLoadState::Stage::RemapParents) done += s.parentIndex;
	return static_cast<float>((std::min)(done, total)) / static_cast<float>(total);
}

uint64_t BaseScene::GetIncrementalRuntimeLoadUploadFence() const
{
	return m_incrementalRuntimeLoad ? m_incrementalRuntimeLoad->maxUploadFence : 0ull;
}

void BaseScene::CancelIncrementalRuntimeLoad()
{
	m_incrementalRuntimeLoad.reset();
}

bool BaseScene::IsTransitionVisualContentReady() const
{
	// The compiled Scene builder may already be finished while objects created by the
	// first runtime update are still waiting for Init()/GPU upload. Revealing the Scene
	// at that point produces a camera/sky-only frame. Keep the transition fully closed
	// until all visual content owned by the Scene has reached a stable state.
	if (IsIncrementalRuntimeLoadActive()) return false;
	if (!m_pendingInit.empty()) return false;
	if (!m_pendingUpload.empty()) return false;
	if (!m_pendingECSComponentLoads.empty()) return false;
	return true;
}

bool BaseScene::Has3DRenderableContent()
{
	DrawPhase3D activePhases = m_ecs.CollectActiveDrawPhases();
	for (const auto& obj : m_gameObjects)
	{
		if (!obj || obj->IsDestroyed()) continue;
		activePhases |= obj->GetDrawPhase();
	}
	return activePhases != DrawPhase3D::None;
}

bool BaseScene::BeginIncrementalRuntimeLoad(std::shared_ptr<const SceneRuntimeCache> cache, bool clearGlobalPhysics, bool runInitializationPass)
{
	if (!cache) return false;

	CancelIncrementalRuntimeLoad();
	auto state = std::make_unique<IncrementalRuntimeLoadState>();
	state->cache = std::move(cache);
	state->clearGlobalPhysics = clearGlobalPhysics;
	state->runInitializationPass = runInitializationPass;

	// Pending SceneのPhysicsWorldリセットはSceneManagerがSwitching開始時に一度だけ行う。
	// ここでは再度Clearせず、新SceneのColliderを分割構築中も保持する。
	m_pendingSceneJsonExternalState = state->cache->externalState.is_object() ? state->cache->externalState : Json::object();
	m_hasPendingSceneJsonExternalState = true;

	ResetSceneContentForLoad();

	Json sceneData = state->cache->sceneData.is_object() ? state->cache->sceneData : Json::object();
	try { LoadData(sceneData); }
	catch (...) { Debug::LogCaughtExceptionNoThrow("BaseScene", "シーンデータ復元"); }

	state->entries = ECS::ECSComponentFactory::Instance().List();
	state->entryIndexByType.reserve(state->entries.size() * 2u + 1u);
	state->componentGroups.resize(state->entries.size());
	for (size_t i = 0; i < state->entries.size(); ++i) state->entryIndexByType.emplace(state->entries[i].key, i);

	const size_t entityCount = state->cache->entities.size();
	state->loadedEntities.reserve(entityCount);
	state->entityRemap.reserve(entityCount * 2u + 1u);
	m_ecs.ReserveEntities(entityCount);
	m_ecsGameObjects.reserve(m_ecsGameObjects.size() + entityCount);
	if (state->cache->gameObjects.is_array()) m_gameObjects.reserve(m_gameObjects.size() + state->cache->gameObjects.size());

	m_incrementalRuntimeLoad = std::move(state);
	return true;
}

// 1フレームの予算 (時間と操作数) の範囲で、Cache からの Scene 構築を少しずつ進める。
bool BaseScene::StepIncrementalRuntimeLoad(double budgetMs)
{
	if (!m_incrementalRuntimeLoad) return true;
	using Stage = IncrementalRuntimeLoadState::Stage;
	auto& s = *m_incrementalRuntimeLoad;
	if (s.stage == Stage::Done) return true;
	if (s.stage == Stage::Failed) return false;
	if (!s.cache) { s.stage = Stage::Failed; return false; }

	budgetMs = (std::max)(0.25, (std::min)(budgetMs, 32.0));
	const auto begin = std::chrono::steady_clock::now();
	const auto elapsedMs = [&]() -> double
	{
		return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
	};

	auto& dev = Dx12Device::Instance();
	const bool ownsUploadBatch = !dev.IsUploadBatchActive();
	if (ownsUploadBatch) dev.BeginUploadBatch();

	constexpr size_t kMaxOperationsPerFrame = 512u;
	size_t operations = 0u;
	try
	{
		while (operations < kMaxOperationsPerFrame && elapsedMs() < budgetMs &&
			s.stage != Stage::Done && s.stage != Stage::Failed)
		{
			if (StepIncrementalRuntimeLoadStage(s)) ++operations;
		}
	}
	catch (...)
	{
		s.stage = Stage::Failed;
	}

	if (ownsUploadBatch)
	{
		const uint64_t fence = dev.EndUploadBatch();
		s.maxUploadFence = (std::max)(s.maxUploadFence, fence);
	}
	return s.stage == Stage::Done;
}

// 今の段階の処理を1つ進める。段階を終えて次へ移っただけの時は false (操作数に数えない)。
bool BaseScene::StepIncrementalRuntimeLoadStage(IncrementalRuntimeLoadState& s)
{
	using Stage = IncrementalRuntimeLoadState::Stage;
	const auto advance = [&](Stage next) { s.stage = next; return false; };
	const SceneRuntimeCache& cache = *s.cache;
	switch (s.stage)
	{
	case Stage::GameObjects:
	{
		if (!cache.gameObjects.is_array() || s.gameObjectIndex >= cache.gameObjects.size()) return advance(Stage::CreateEntities);
		const Json& objJson = cache.gameObjects[s.gameObjectIndex++];
		if (objJson.is_object()) m_gameObjects.push_back(CreateGameObjectFromCacheJson(objJson));
		return true;
	}
	case Stage::CreateEntities:
	{
		if (s.entityIndex >= cache.entities.size()) return advance(Stage::BuildComponentQueue);
		const SceneRuntimeEntity& saved = cache.entities[s.entityIndex++];
		const ECS::Entity e = CreateECSGameObject(saved.name).Handle();
		m_ecs.SetEntityUpdateMask(e, saved.updateMask);
		s.loadedEntities.push_back(e);
		if (saved.sourceIndex != UINT32_MAX) s.entityRemap[PackEntityKey(saved.sourceIndex, saved.sourceGeneration)] = e;
		return true;
	}
	case Stage::BuildComponentQueue:
	{
		if (s.queueEntityIndex >= cache.entities.size()) return advance(Stage::ReserveStorage);
		const size_t i = s.queueEntityIndex++;
		if (i < s.loadedEntities.size()) QueueIncrementalEntityComponents(s, cache.entities[i], s.loadedEntities[i]);
		return true;
	}
	case Stage::ReserveStorage:
	{
		if (s.reserveGroupIndex >= s.entries.size()) return advance(Stage::LoadComponents);
		const size_t gi = s.reserveGroupIndex++;
		if (!s.componentGroups[gi].empty() && s.entries[gi].reserve)
			s.entries[gi].reserve(m_ecs, m_ecs.EntityCapacity(), s.componentGroups[gi].size());
		return true;
	}
	case Stage::LoadComponents:
	{
		while (s.componentGroupIndex < s.componentGroups.size() && s.componentItemIndex >= s.componentGroups[s.componentGroupIndex].size())
		{
			++s.componentGroupIndex;
			s.componentItemIndex = 0;
		}
		if (s.componentGroupIndex >= s.componentGroups.size()) return advance(Stage::RemapParents);
		const size_t gi = s.componentGroupIndex;
		const auto& item = s.componentGroups[gi][s.componentItemIndex++];
		const auto& entry = s.entries[gi];
		if (m_ecs.IsAlive(item.entity))
		{
			// どの種類のComponent読み込みが1フレームの予算を超えたかを計測で追えるようにする（計測OFFなら何もしない）。
			Debug::CpuScope componentScope("BaseScene/IncrementalLoad/Component", entry.key.c_str());
			if (entry.create) entry.create(m_ecs, item.entity);
			if (entry.load && item.data) entry.load(m_ecs, item.entity, *item.data);
		}
		return true;
	}
	case Stage::RemapParents:
	{
		if (s.parentIndex >= s.loadedEntities.size()) return advance(Stage::Finalize);
		const ECS::Entity e = s.loadedEntities[s.parentIndex++];
		if (auto* tr = m_ecs.IsAlive(e) ? m_ecs.Get<ECS::TransformComponent>(e) : nullptr) RemapLoadedParent(*tr, s.entityRemap);
		return true;
	}
	case Stage::Finalize:
		// Pending normal scenes deliberately skip the full dt=0 system pass. Their first
		// real Pre/Update/Post happens only after SceneManager swaps ownership.
		if (s.runInitializationPass) { Debug::CpuScope finalizeScope("BaseScene/IncrementalLoad/InitializationPass"); RunECSInitializationPass(); }
		else RefreshECSWorldTransformsForRuntime();
		ResolvePendingECSComponents();
		ResetRuntimeUpdateControl();
		s.stage = Stage::Done;
		return true;
	case Stage::Done:
	case Stage::Failed:
		break;
	}
	return false;
}

// 1 Entity 分の Component を種類ごとの読み込み列へ振り分ける。未登録の種類は後で解決する保留へ回す。
void BaseScene::QueueIncrementalEntityComponents(IncrementalRuntimeLoadState& s, const SceneRuntimeEntity& saved, ECS::Entity e)
{
	const SceneRuntimeCache& cache = *s.cache;
	for (const SceneRuntimeComponentRef& ref : saved.components)
	{
		if (ref.typeIndex >= cache.componentTypes.size() || ref.payloadIndex >= cache.uniquePayloads.size()) continue;
		const std::string& typeKey = cache.componentTypes[ref.typeIndex];
		const Json* data = &cache.uniquePayloads[ref.payloadIndex];
		auto it = s.entryIndexByType.find(typeKey);
		if (it == s.entryIndexByType.end())
			m_pendingECSComponentLoads.push_back(PendingECSComponentLoad{ e, typeKey, *data });
		else
			s.componentGroups[it->second].push_back(IncrementalRuntimeLoadState::ComponentLoadItem{ e, data });
	}
}

void BaseScene::Term()
{
	m_incrementalRuntimeLoad.reset();
	// WorldのEntity番号はResetEntities後に再利用されるため、前Sceneの未処理Signalを残さない。
	Debug::NodeGraph::NodeGraphSignalRegistry::Instance().ClearPending(m_ecs);

	for (auto& obj : m_pendingInit)
	{
		if (obj) obj->Release();
	}
	m_pendingInit.clear();
	for (auto& p : m_pendingUpload)
	{
		if (p.obj) p.obj->Release();
	}
	m_pendingUpload.clear();

	for (auto& obj : m_gameObjects)
	{
		if (obj) obj->Release();
	}
	m_gameObjects.clear();

	m_ecsGameObjects.clear();
	m_pendingECSComponentLoads.clear();

	// HotReload DLLを外す前に、DLL由来System/Componentの実体を必ず破棄する。
	// Systemを残したままFreeLibraryすると、次のClearPipeline/描画/終了処理で
	// 解放済みDLL上の仮想関数やデストラクタを参照して落ちる。
	m_ecs.ClearPipeline();
	m_ecs.ResetEntities();
	m_globallyStoppedUpdatePhases = ECS::SystemPhaseMask_None;


}

void BaseScene::AddObjectDeferred(const std::shared_ptr<GameObject>& obj)
{
	if (!obj) return;
	m_pendingInit.push_back(obj);
}

bool BaseScene::IsPendingObject(const GameObject* obj) const
{
	if (!obj) return false;
	for (const auto& p : m_pendingInit)
	{
		if (p.get() == obj) return true;
	}
	for (const auto& p : m_pendingUpload)
	{
		if (p.obj.get() == obj) return true;
	}
	return false;
}

void BaseScene::PreUpdate()
{

	{
		const UINT64 completed = Dx12Device::Instance().GetCompletedUploadFenceValue();
		for (auto it = m_pendingUpload.begin(); it != m_pendingUpload.end();)
		{
			auto& p = *it;
			if (!p.obj)
			{
				it = m_pendingUpload.erase(it);
				continue;
			}

			if (p.uploadFence == 0 || completed >= p.uploadFence)
			{
				if (p.obj->IsDestroyed())
				{
					p.obj->Release();
				}
				else
				{
					m_gameObjects.push_back(p.obj);
				}
				it = m_pendingUpload.erase(it);
				continue;
			}

			++it;
		}
	}

	if (!m_pendingInit.empty())
	{
		auto obj = m_pendingInit.front();
		m_pendingInit.pop_front();
		if (obj)
		{
			if (obj->IsDestroyed())
			{
				obj->Release();
			}
			else
			{
				auto& dev = Dx12Device::Instance();
				dev.BeginUploadBatch();
				obj->Init();
				const UINT64 fence = dev.EndUploadBatch();

				if (fence == 0 || dev.GetCompletedUploadFenceValue() >= fence)
				{
					m_gameObjects.push_back(obj);
				}
				else
				{
					m_pendingUpload.push_back(PendingUpload{ obj, fence });
				}
			}
		}
	}

	for (auto& obj : m_gameObjects)
	{
		obj->GetTransform().StorePrevWorld();
	}


	for (auto& obj : m_gameObjects)
	{
		if (obj && obj->IsDestroyed())
		{
			obj->Release();
			obj.reset();
		}
	}
	m_gameObjects.erase(
		std::remove(m_gameObjects.begin(), m_gameObjects.end(), nullptr),
		m_gameObjects.end()
	);

	// 初期化処理。
	for (auto& obj : m_gameObjects)
	{
		if (!GamePauseState::IsGameplayStopped() && obj && !obj->IsDestroyed() && obj->ShouldRunPhase(ECS::SystemPhase::PreUpdate, m_globallyStoppedUpdatePhases)) obj->PreUpdate();
	}

	const float dt = DELTA_TIME;
	m_ecs.PreUpdateSystems(dt);
}

void BaseScene::Update()
{
	const float dt = DELTA_TIME;

	for (auto& obj : m_gameObjects)
	{
		if (!GamePauseState::IsGameplayStopped() && obj && !obj->IsDestroyed() && obj->ShouldRunPhase(ECS::SystemPhase::Update, m_globallyStoppedUpdatePhases)) obj->Update();
	}

	m_ecs.UpdateSystems(dt);

	// 一括停止中でも個別に再開したEntity/Objectは更新できるよう、Scene Update自体は通す。
	// Scene固有Eventだけはゲーム進行処理なので、Updateフェーズの一括停止中は実行しない。
	if (!GamePauseState::IsGameplayStopped() && !IsGameUpdatePhaseGloballyStopped(ECS::SystemPhase::Update))
	{
		Event();
	}
}

void BaseScene::EditorPreview()
{
	// Editor preview is intentionally unscaled. Gameplay time control must not freeze editor tools/previews.
	const float dt = DELTA_TIME;
	m_ecs.EditorPreviewSystems(dt);
}

void BaseScene::RefreshECSWorldTransformsForRuntime()
{
	// TransformHierarchySystemは通常Update/EditorPreviewでworldを作る。
	// しかしSceneロードの初期化PreUpdateやF5直後は、それより先にPhysics/Cameraが
	// 走る経路があるため、ここで明示的にLocal→Worldを確定させる。
	if (auto* hierarchy = m_ecs.GetSystem<ECS::TransformHierarchySystem>())
	{
		hierarchy->Update(m_ecs, 0.0f);
	}
}

ECS::ECSObject& BaseScene::CreateECSGameObject(const std::string& name)
{
	return AddECSGameObject(ECS::MakeObject(m_ecs), name);
}

ECS::ECSObject& BaseScene::AddECSGameObject(ECS::ECSObject obj, const std::string& name)
{
	obj.SetName(name);
	m_ecsGameObjects.emplace_back(std::move(obj));
	return m_ecsGameObjects.back();
}


Json BaseScene::SaveECSObjectJson(ECS::Entity root, bool includeChildren)
{
	Json out = Json::object();
	out["version"] = 1;
	out["format"] = "ecsObjectSet";
	out["objects"] = Json::array();

	if (!m_ecs.IsAlive(root))
		return out;

	out["root"] = {
		{ "index", root.index },
		{ "generation", root.generation }
	};

	std::vector<ECS::Entity> targets;
	CollectECSSubtreeEntities(m_ecs, m_ecsGameObjects, root, includeChildren, targets);

	const auto ecsEntries = ECS::ECSComponentFactory::Instance().List();
	for (const ECS::Entity e : targets)
	{
		const ECS::ECSObject* wrapper = FindECSWrapper(m_ecsGameObjects, e);
		const std::string name = wrapper ? wrapper->GetName() : std::string();
		out["objects"].push_back(SerializeECSObjectEntry(m_ecs, e, name, ecsEntries));
	}

	return out;
}

ECS::ECSObject* BaseScene::RestoreECSObjectJson(const Json& json, ECS::Entity* outRoot)
{
	if (outRoot) *outRoot = {};

	const Json* pArray = nullptr;
	Json tempArray = Json::array();
	const bool preserveExternalParents = json.is_object() && json.value("preserveExternalParents", false);
	EcsKey oldRootKey = 0;
	bool hasOldRootKey = false;

	if (json.is_object() && json.contains("root") && json["root"].is_object())
	{
		const auto& r = json["root"];
		oldRootKey = PackEntityKey(r.value("index", 0u), r.value("generation", 0u));
		hasOldRootKey = true;
	}

	if (json.is_object() && json.contains("objects") && json["objects"].is_array())
	{
		pArray = &json["objects"];
	}
	else if (json.is_object() && json.contains("ecsObjects") && json["ecsObjects"].is_array())
	{
		pArray = &json["ecsObjects"];
	}
	else if (json.is_array())
	{
		pArray = &json;
	}
	else if (json.is_object() && json.contains("components") && json["components"].is_array())
	{
		tempArray.push_back(json);
		pArray = &tempArray;
	}

	if (!pArray || !pArray->is_array() || pArray->empty())
		return nullptr;

	const auto& ecsArray = *pArray;
	std::unordered_map<EcsKey, ECS::Entity> entityRemap;
	entityRemap.reserve(ecsArray.size() * 2 + 1);
	std::vector<ECS::Entity> loadedEntities;
	std::vector<const Json*> loadedJsons;
	loadedEntities.reserve(ecsArray.size());
	loadedJsons.reserve(ecsArray.size());

	for (const auto& objJson : ecsArray)
	{
		if (!objJson.is_object()) continue;
		const std::string name = Utf8StringUtil::NormalizeUtf8(objJson.value("name", ""));
		auto& ecsObj = CreateECSGameObject(name);
		const ECS::Entity newE = ecsObj.Handle();
		m_ecs.SetEntityUpdateMask(newE, objJson.value("updateMask", ECS::SystemPhaseMask_All));
		loadedEntities.push_back(newE);
		loadedJsons.push_back(&objJson);

		if (objJson.contains("entity") && objJson["entity"].is_object())
		{
			const auto& e = objJson["entity"];
			const uint32_t oldIdx = e.value("index", UINT32_MAX);
			const uint32_t oldGen = e.value("generation", 0u);
			if (oldIdx != UINT32_MAX)
			{
				entityRemap[PackEntityKey(oldIdx, oldGen)] = newE;
				if (!hasOldRootKey)
				{
					oldRootKey = PackEntityKey(oldIdx, oldGen);
					hasOldRootKey = true;
				}
			}
		}
	}

	for (size_t i = 0, n = (std::min)(loadedJsons.size(), loadedEntities.size()); i < n; ++i)
	{
		const auto& objJson = *loadedJsons[i];
		const ECS::Entity e = loadedEntities[i];
		if (!m_ecs.IsAlive(e)) continue;
		if (!objJson.is_object()) continue;
		if (!objJson.contains("components") || !objJson["components"].is_array()) continue;

		for (const auto& compJson : objJson["components"])
		{
			if (!compJson.is_object()) continue;
			const std::string typeKey = compJson.value("type", "");
			if (typeKey.empty()) continue;

			const Json* pData = nullptr;
			if (compJson.contains("data")) pData = &compJson["data"];
			static const Json kEmptyObj = Json::object();
			if (!pData) pData = &kEmptyObj;

			ECS::ECSComponentFactory::Entry entry;
			if (!ECS::ECSComponentFactory::Instance().TryGet(typeKey, entry))
			{
				m_pendingECSComponentLoads.push_back(PendingECSComponentLoad{ e, typeKey, *pData });
				continue;
			}


			if (entry.create) entry.create(m_ecs, e);
			if (entry.load) entry.load(m_ecs, e, *pData);
		}
	}

	for (const ECS::Entity e : loadedEntities)
	{
		if (!m_ecs.IsAlive(e)) continue;
		auto* tr = m_ecs.Get<ECS::TransformComponent>(e);
		if (!tr || !tr->hasParent) continue;

		const ECS::Entity savedParent = tr->parent;
		auto it = entityRemap.find(PackEntityKey(savedParent));
		if (it != entityRemap.end())
		{
			tr->parent = it->second;
		}
		else if (preserveExternalParents && savedParent.IsValid() && m_ecs.IsAlive(savedParent))
		{
			// Undoで「親の子だけ」を消して戻す場合だけ、現在Sceneに生きている外部親へ戻す。
			// ライブラリLoadやDuplicateでは、別Scene由来のEntity番号が偶然一致して親へ付かないようroot化する。
			tr->parent = savedParent;
		}
		else
		{
			tr->hasParent = false;
			tr->parent = {};
		}
		tr->dirty = true;
		tr->transform.SetParent(nullptr);
		tr->transform.MarkDirty();
	}

	RunECSInitializationPass();

	ECS::Entity newRoot{};
	if (hasOldRootKey)
	{
		auto it = entityRemap.find(oldRootKey);
		if (it != entityRemap.end())
			newRoot = it->second;
	}
	if (!newRoot.IsValid() && !loadedEntities.empty())
		newRoot = loadedEntities.front();

	if (outRoot) *outRoot = newRoot;
	return newRoot.IsValid() ? FindECSWrapper(m_ecsGameObjects, newRoot) : nullptr;
}

ECS::ECSObject* BaseScene::DuplicateECSObject(ECS::Entity root, bool includeChildren)
{
	if (!m_ecs.IsAlive(root)) return nullptr;

	ECS::Entity sourceParent{};
	bool sourceHasParent = false;
	if (auto* srcTr = m_ecs.Get<ECS::TransformComponent>(root))
	{
		sourceHasParent = srcTr->hasParent && m_ecs.IsAlive(srcTr->parent);
		if (sourceHasParent) sourceParent = srcTr->parent;
	}

	Json saved = SaveECSObjectJson(root, includeChildren);
	ECS::Entity newRoot{};
	ECS::ECSObject* dup = RestoreECSObjectJson(saved, &newRoot);
	if (!dup || !m_ecs.IsAlive(newRoot)) return nullptr;

	if (sourceHasParent)
	{
		if (auto* tr = m_ecs.Get<ECS::TransformComponent>(newRoot))
		{
			tr->hasParent = true;
			tr->parent = sourceParent;
			tr->dirty = true;
			tr->transform.MarkDirty();
		}
	}

	if (auto* wrapper = FindECSWrapper(m_ecsGameObjects, newRoot))
	{
		// " Copy" を連結すると複製を繰り返すたびに "X Copy Copy Copy" と伸びるため、
		// Unity同様 "X (1)", "X (2)" の連番にする。
		wrapper->SetName(MakeUniqueDuplicateName_BaseScene(m_ecsGameObjects, newRoot, wrapper->GetName()));
		dup = wrapper;
	}

	RunECSInitializationPass();
	return dup;
}

bool BaseScene::SaveECSObjectJsonFile(ECS::Entity root, const std::string& filename, bool includeChildren)
{
	if (filename.empty()) return false;

	try
	{
		if (!root.IsValid() || !m_ecs.IsAlive(root)) return false;
		Json json = SaveECSObjectJson(root, includeChildren);
		if (!json.is_object() || !json.contains("objects") || !json["objects"].is_array() || json["objects"].empty()) return false;

		// 個別保存はScene復元/Undoとは用途が異なる。rootの座標だけを0へ正規化し、
		// 外部親込みの回転・Scaleを生成後も維持できる形式へ変換してから保存する。
		BakeECSObjectLibraryRootTransform_BaseScene(m_ecs, root, json);
		StripExternalParentsFromECSObjectSetJson_BaseScene(json);

		std::filesystem::path path = CanonicalizeEcsObjectSavePath_BaseScene(MakeFilesystemPath_BaseScene(filename));
		auto dir = path.parent_path();
		std::error_code ec;
		if (!dir.empty() && !std::filesystem::exists(dir, ec))
		{
			ec.clear();
			if (!std::filesystem::create_directories(dir, ec) && ec)
			{
				return false;
			}
		}

		// 途中で終了して壊れたJSONを残さないよう、一度テンポラリへ完全に書いてから置換する。
		std::filesystem::path tempPath = path;
		tempPath += ".tmp";
		{
			std::ofstream ofs(tempPath, std::ios::out | std::ios::trunc | std::ios::binary);
			if (!ofs.is_open()) return false;
			ofs << json.dump(2);
			ofs.flush();
			if (!ofs.good())
			{
				ofs.close();
				std::filesystem::remove(tempPath, ec);
				return false;
			}
		}

		// 書き込み済みテンポラリが本当にJSONとして読めることも確認する。
		{
			std::ifstream verify(tempPath, std::ios::in | std::ios::binary);
			Json verifyJson;
			if (!verify.is_open())
			{
				std::filesystem::remove(tempPath, ec);
				return false;
			}
			try { verify >> verifyJson; }
			catch (...)
			{
				verify.close();
				std::filesystem::remove(tempPath, ec);
				return false;
			}
			if (!verifyJson.is_object() || verifyJson.value("format", std::string()) != "ecsObjectSet")
			{
				verify.close();
				std::filesystem::remove(tempPath, ec);
				return false;
			}
		}

#if defined(_WIN32)
		if (!::MoveFileExW(tempPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
		{
			std::filesystem::remove(tempPath, ec);
			return false;
		}
#else
		ec.clear();
		std::filesystem::rename(tempPath, path, ec);
		if (ec)
		{
			std::filesystem::remove(path, ec);
			ec.clear();
			std::filesystem::rename(tempPath, path, ec);
		}
		if (ec)
		{
			std::filesystem::remove(tempPath, ec);
			return false;
		}
#endif
		return true;
	}
	catch (...)
	{
		return false;
	}
}

ECS::ECSObject* BaseScene::LoadECSObjectJsonFile(const std::string& filename, ECS::Entity* outRoot)
{
	if (outRoot) *outRoot = {};
	if (filename.empty()) return nullptr;

	try
	{
		std::filesystem::path path = MakeFilesystemPath_BaseScene(filename);
		std::ifstream ifs(path);
		if (!ifs.is_open()) return nullptr;

		Json json;
		ifs >> json;
		return RestoreECSObjectJson(json, outRoot);
	}
	catch (...)
	{
		return nullptr;
	}
}

void BaseScene::ResolvePendingECSComponents()
{
	if (m_pendingECSComponentLoads.empty()) return;

	std::vector<PendingECSComponentLoad> stillPending;
	stillPending.reserve(m_pendingECSComponentLoads.size());
	bool resolvedAny = false;

	for (const auto& pending : m_pendingECSComponentLoads)
	{
		if (pending.type.empty()) continue;
		if (!m_ecs.IsAlive(pending.entity)) continue;

		ECS::ECSComponentFactory::Entry entry;
		if (!ECS::ECSComponentFactory::Instance().TryGet(pending.type, entry))
		{
			stillPending.push_back(pending);
			continue;
		}

		if (entry.create) entry.create(m_ecs, pending.entity);
		if (entry.load) entry.load(m_ecs, pending.entity, pending.data);
		resolvedAny = true;
	}

	m_pendingECSComponentLoads = std::move(stillPending);

	if (resolvedAny)
	{
		RunECSInitializationPass();
	}
}



ECS::SystemPhaseMask BaseScene::AddGlobalUpdateStopRefs(ECS::SystemPhaseMask phases)
{
	ECS::SystemPhaseMask newlyStopped = ECS::SystemPhaseMask_None;
	for (uint32_t i = 0; i < static_cast<uint32_t>(ECS::SystemPhase::Count); ++i)
	{
		const ECS::SystemPhaseMask bit = (1u << i);
		if ((phases & bit) == 0) continue;
		if (m_globalUpdateStopRefCounts[i] == 0) newlyStopped |= bit;
		++m_globalUpdateStopRefCounts[i];
	}
	m_globallyStoppedUpdatePhases |= phases;
	return newlyStopped;
}

ECS::SystemPhaseMask BaseScene::ReleaseGlobalUpdateStopRefs(ECS::SystemPhaseMask phases)
{
	ECS::SystemPhaseMask released = ECS::SystemPhaseMask_None;
	for (uint32_t i = 0; i < static_cast<uint32_t>(ECS::SystemPhase::Count); ++i)
	{
		const ECS::SystemPhaseMask bit = (1u << i);
		if ((phases & bit) == 0) continue;
		if (m_globalUpdateStopRefCounts[i] > 0)
		{
			--m_globalUpdateStopRefCounts[i];
			if (m_globalUpdateStopRefCounts[i] == 0) released |= bit;
		}
		else if ((m_globallyStoppedUpdatePhases & bit) != 0)
		{
			released |= bit;
		}
	}
	m_globallyStoppedUpdatePhases &= ~released;
	return released;
}

void BaseScene::ForceClearGlobalUpdateStopRefs(ECS::SystemPhaseMask phases)
{
	ECS::SystemPhaseMask released = ECS::SystemPhaseMask_None;
	for (uint32_t i = 0; i < static_cast<uint32_t>(ECS::SystemPhase::Count); ++i)
	{
		const ECS::SystemPhaseMask bit = (1u << i);
		if ((phases & bit) == 0) continue;
		m_globalUpdateStopRefCounts[i] = 0;
		if ((m_globallyStoppedUpdatePhases & bit) != 0) released |= bit;
	}
	m_globallyStoppedUpdatePhases &= ~released;
}

void BaseScene::RunECSInitializationPass()
{
	// PreUpdateのPhysics同期より先にworld行列を確定する。
	// TransformComponent::LoadData直後はworldがIdentityなので、この順序が無いと
	// Dynamic/Static ColliderやCameraが原点に生成され、Play開始時にEntityまで
	// 原点へ書き戻されたり地形を貫通する。
	RefreshECSWorldTransformsForRuntime();

	// Scene復元中のUpdateSystems(0)はゲームの1フレームではない。
	// ここでGameOver等のSignalやUpdate Controlが発火すると、PostUpdateで行う
	// Collider再生成より先に全体停止され、次回Playの当たり判定が失われる。
	m_ecs.BeginInitializationPass();
	try
	{
		m_ecs.PreUpdateSystems(0.0f);
		m_ecs.UpdateSystems(0.0f);
		m_ecs.PostUpdateSystems(0.0f);
	}
	catch (...)
	{
		m_ecs.EndInitializationPass();
		throw;
	}
	m_ecs.EndInitializationPass();
}

void BaseScene::StopAllGameUpdates(ECS::SystemPhaseMask phases)
{
	phases &= kGameUpdatePhaseMask;
	if (m_ecs.IsInitializationPass()) return;
	if (phases == ECS::SystemPhaseMask_None) return;

	// 一括停止は参照カウント式にする。
	// RunOnlyが複数重なっても、後から来たRunOnlyが前の対象例外を消さない。
	const ECS::SystemPhaseMask newlyStopped = AddGlobalUpdateStopRefs(phases);

	// StopAll / RunOnly中でも、同じフレームに送られた別EntityへのSignalは残す。
	// ここで消すと、アイリス演出や開始モーションのような並行演出が停止解除後にずれて発火しやすい。

	if (newlyStopped != ECS::SystemPhaseMask_None)
	{
		for (auto& obj : m_gameObjects)
		{
			if (obj) obj->ClearGlobalUpdateRunMask(newlyStopped);
		}
		for (auto& p : m_pendingInit)
		{
			if (p) p->ClearGlobalUpdateRunMask(newlyStopped);
		}
		for (auto& p : m_pendingUpload)
		{
			if (p.obj) p.obj->ClearGlobalUpdateRunMask(newlyStopped);
		}
	}
	m_ecs.StopAllEntityUpdatesGlobally(phases);
}

void BaseScene::RestorePreviousGameUpdates(ECS::SystemPhaseMask phases)
{
	phases &= kGameUpdatePhaseMask;
	if (m_ecs.IsInitializationPass()) return;
	if (phases == ECS::SystemPhaseMask_None) return;

	// Restore Previousは「一括停止要求を1つ戻す」。
	// ほかのRunOnly / StopAllが重なっている間はScene全体停止を維持する。
	const ECS::SystemPhaseMask released = ReleaseGlobalUpdateStopRefs(phases);

	if (released != ECS::SystemPhaseMask_None)
	{
		for (auto& obj : m_gameObjects)
		{
			if (obj) obj->ClearGlobalUpdateRunMask(released);
		}
		for (auto& p : m_pendingInit)
		{
			if (p) p->ClearGlobalUpdateRunMask(released);
		}
		for (auto& p : m_pendingUpload)
		{
			if (p.obj) p.obj->ClearGlobalUpdateRunMask(released);
		}
	}
	m_ecs.ClearGlobalEntityUpdateStop(phases);
}

void BaseScene::ResumeAllGameUpdates(ECS::SystemPhaseMask phases)
{
	phases &= kGameUpdatePhaseMask;
	if (m_ecs.IsInitializationPass()) return;
	if (phases == ECS::SystemPhaseMask_None) return;

	// 「一括動作」は重なっている一括停止要求もすべて解除する。
	ForceClearGlobalUpdateStopRefs(phases);
	m_ecs.ForceClearGlobalEntityUpdateStop(phases);

	for (auto& obj : m_gameObjects)
	{
		if (obj)
		{
			obj->ClearGlobalUpdateRunMask(phases);
			obj->ResumeUpdatePhases(phases);
		}
	}
	for (auto& p : m_pendingInit)
	{
		if (p)
		{
			p->ClearGlobalUpdateRunMask(phases);
			p->ResumeUpdatePhases(phases);
		}
	}
	for (auto& p : m_pendingUpload)
	{
		if (p.obj)
		{
			p.obj->ClearGlobalUpdateRunMask(phases);
			p.obj->ResumeUpdatePhases(phases);
		}
	}
	m_ecs.ResumeAllEntities(phases);
}

void BaseScene::RuntimeStopAllGameUpdates(ECS::SystemPhaseMask phases)
{
	StopAllGameUpdates(phases);
}

void BaseScene::RuntimeRestorePreviousGameUpdates(ECS::SystemPhaseMask phases)
{
	RestorePreviousGameUpdates(phases);
}

void BaseScene::RuntimeRunOnlyEntity(ECS::Entity entity, ECS::SystemPhaseMask phases)
{
	RunOnlyEntity(entity, phases);
}

void BaseScene::RuntimeRunOnlyGameObject(GameObject* obj, ECS::SystemPhaseMask phases)
{
	RunOnlyGameObject(obj, phases);
}

void BaseScene::RuntimeAllowEntityDuringGlobalStop(ECS::Entity entity, ECS::SystemPhaseMask phases)
{
	AllowEntityDuringGlobalStop(entity, phases);
}

void BaseScene::RuntimeAllowGameObjectDuringGlobalStop(GameObject* obj, ECS::SystemPhaseMask phases)
{
	AllowGameObjectDuringGlobalStop(obj, phases);
}

void BaseScene::RuntimeResumeAllGameUpdates(ECS::SystemPhaseMask phases)
{
	phases &= kGameUpdatePhaseMask;
	if (m_ecs.IsInitializationPass()) return;
	if (phases == ECS::SystemPhaseMask_None) return;

	// NodeGraphの「すべて動かす」は実行時停止と重なった一括停止要求をすべて解除する。
	// 編集・保存用の個別updateMaskは変更しない。
	ForceClearGlobalUpdateStopRefs(phases);
	m_ecs.ForceClearGlobalEntityUpdateStop(phases);

	for (auto& obj : m_gameObjects)
	{
		if (obj)
		{
			obj->ClearGlobalUpdateRunMask(phases);
			obj->ClearRuntimeUpdateStopMask(phases);
		}
	}
	for (auto& p : m_pendingInit)
	{
		if (p)
		{
			p->ClearGlobalUpdateRunMask(phases);
			p->ClearRuntimeUpdateStopMask(phases);
		}
	}
	for (auto& p : m_pendingUpload)
	{
		if (p.obj)
		{
			p.obj->ClearGlobalUpdateRunMask(phases);
			p.obj->ClearRuntimeUpdateStopMask(phases);
		}
	}
	m_ecs.ClearRuntimeEntityStops(phases);
}

void BaseScene::RuntimeStopGameObject(GameObject* obj, ECS::SystemPhaseMask phases)
{
	phases &= kGameUpdatePhaseMask;
	if (m_ecs.IsInitializationPass()) return;
	if (!obj || phases == ECS::SystemPhaseMask_None) return;
	obj->RuntimeStopUpdatePhases(phases);
	obj->DisallowUpdateDuringGlobalStop(phases);
}

void BaseScene::RuntimeResumeGameObject(GameObject* obj, ECS::SystemPhaseMask phases)
{
	phases &= kGameUpdatePhaseMask;
	if (m_ecs.IsInitializationPass()) return;
	if (!obj || phases == ECS::SystemPhaseMask_None) return;
	obj->RuntimeResumeUpdatePhases(phases);
	obj->AllowUpdateDuringGlobalStop(phases & m_globallyStoppedUpdatePhases);
}

void BaseScene::RuntimeStopEntity(ECS::Entity e, ECS::SystemPhaseMask phases)
{
	phases &= kGameUpdatePhaseMask;
	if (m_ecs.IsInitializationPass()) return;
	if (phases == ECS::SystemPhaseMask_None) return;
	if ((phases & kUpdatePhaseMask) != 0)
	{
		Debug::NodeGraph::NodeGraphSignalRegistry::Instance().ClearPending(m_ecs, e);
	}
	m_ecs.RuntimeStopEntityPhases(e, phases);
}

void BaseScene::RuntimeResumeEntity(ECS::Entity e, ECS::SystemPhaseMask phases)
{
	phases &= kGameUpdatePhaseMask;
	if (m_ecs.IsInitializationPass()) return;
	if (phases == ECS::SystemPhaseMask_None) return;
	m_ecs.RuntimeResumeEntityPhases(e, phases);
}

void BaseScene::ResetRuntimeUpdateControl()
{
	// Update Controlと同様、NodeGraphの未処理SignalもPlayを跨がせない。
	Debug::NodeGraph::NodeGraphSignalRegistry::Instance().ClearPending(m_ecs);
	m_globallyStoppedUpdatePhases = ECS::SystemPhaseMask_None;
	m_globalUpdateStopRefCounts.fill(0);

	for (auto& obj : m_gameObjects)
	{
		if (obj) obj->ResetRuntimeUpdateControl();
	}
	for (auto& p : m_pendingInit)
	{
		if (p) p->ResetRuntimeUpdateControl();
	}
	for (auto& p : m_pendingUpload)
	{
		if (p.obj) p.obj->ResetRuntimeUpdateControl();
	}
	m_ecs.ResetRuntimeUpdateControl();
}

void BaseScene::RunOnlyEntity(ECS::Entity entity, ECS::SystemPhaseMask phases)
{
	phases &= kGameUpdatePhaseMask;
	if (m_ecs.IsInitializationPass()) return;
	if (!m_ecs.IsAlive(entity) || phases == ECS::SystemPhaseMask_None) return;

	StopAllGameUpdates(phases);
	// RunOnlyは一時的な例外だけを設定し、個別の保存設定は変更しない。
	// 既存のRunOnly例外は保持するため、複数対象を同時に動かせる。
	m_ecs.AllowEntityDuringGlobalStop(entity, phases);
}

void BaseScene::RunOnlyGameObject(GameObject* obj, ECS::SystemPhaseMask phases)
{
	phases &= kGameUpdatePhaseMask;
	if (m_ecs.IsInitializationPass()) return;
	if (!obj || phases == ECS::SystemPhaseMask_None) return;

	StopAllGameUpdates(phases);
	// RunOnlyは一時的な例外だけを設定し、個別の保存設定は変更しない。
	obj->AllowUpdateDuringGlobalStop(phases & m_globallyStoppedUpdatePhases);
}

void BaseScene::AllowEntityDuringGlobalStop(ECS::Entity entity, ECS::SystemPhaseMask phases)
{
	phases &= kGameUpdatePhaseMask;
	if (m_ecs.IsInitializationPass()) return;
	if (!m_ecs.IsAlive(entity) || phases == ECS::SystemPhaseMask_None) return;
	m_ecs.AllowEntityDuringGlobalStop(entity, phases);
}

void BaseScene::AllowGameObjectDuringGlobalStop(GameObject* obj, ECS::SystemPhaseMask phases)
{
	phases &= kGameUpdatePhaseMask;
	if (m_ecs.IsInitializationPass()) return;
	if (!obj || phases == ECS::SystemPhaseMask_None) return;
	obj->AllowUpdateDuringGlobalStop(phases & m_globallyStoppedUpdatePhases);
}

void BaseScene::StopGameObject(GameObject* obj, ECS::SystemPhaseMask phases)
{
	phases &= kGameUpdatePhaseMask;
	if (m_ecs.IsInitializationPass()) return;
	if (!obj || phases == ECS::SystemPhaseMask_None) return;
	obj->StopUpdatePhases(phases);
	obj->DisallowUpdateDuringGlobalStop(phases);
}

void BaseScene::ResumeGameObject(GameObject* obj, ECS::SystemPhaseMask phases)
{
	phases &= kGameUpdatePhaseMask;
	if (m_ecs.IsInitializationPass()) return;
	if (!obj || phases == ECS::SystemPhaseMask_None) return;
	obj->ResumeUpdatePhases(phases);
	obj->AllowUpdateDuringGlobalStop(phases & m_globallyStoppedUpdatePhases);
}

void BaseScene::StopEntity(ECS::Entity e, ECS::SystemPhaseMask phases)
{
	phases &= kGameUpdatePhaseMask;
	if (m_ecs.IsInitializationPass()) return;
	if (phases == ECS::SystemPhaseMask_None) return;
	m_ecs.StopEntityPhases(e, phases);
}

void BaseScene::ResumeEntity(ECS::Entity e, ECS::SystemPhaseMask phases)
{
	phases &= kGameUpdatePhaseMask;
	if (m_ecs.IsInitializationPass()) return;
	if (phases == ECS::SystemPhaseMask_None) return;
	m_ecs.ResumeEntityPhases(e, phases);
}

void BaseScene::PostUpdate()
{
	const float dt = DELTA_TIME;
	m_ecs.PostUpdateSystems(dt);


	for (auto& obj : m_gameObjects)
	{
		if (!GamePauseState::IsGameplayStopped() && obj && !obj->IsDestroyed() && obj->ShouldRunPhase(ECS::SystemPhase::PostUpdate, m_globallyStoppedUpdatePhases)) obj->PostUpdate();
	}
}

void BaseScene::PreDraw()
{
	for (auto& obj : m_gameObjects)
	{
		if (obj && !obj->IsDestroyed()) obj->PreDraw();
	}

	m_ecs.PreDraw();

}

void BaseScene::Draw()
{
	auto& std = ShaderManager::Instance().Standard();
	auto& pst = ShaderManager::Instance().PostProcess();

	// Query ECS render systems once instead of invoking every Draw system for empty visual phases.
	// GameScene has no Cartoon/Bright ECS renderer, so these empty passes previously rescanned the same views.
	DrawPhase3D activePhases = m_ecs.CollectActiveDrawPhases();
	for (const auto& obj : m_gameObjects)
	{
		if (obj && !obj->IsDestroyed()) activePhases |= obj->GetDrawPhase();
	}
	auto hasPhase = [&](DrawPhase3D phase) -> bool
		{
			return (activePhases & phase) != DrawPhase3D::None;
		};
	auto drawObjectsForPhase = [&](DrawPhase3D phase)
		{
			for (auto& obj : m_gameObjects)
			{
				if (obj && !obj->IsDestroyed() && (obj->GetDrawPhase() & phase) != DrawPhase3D::None)
				{
					obj->Draw();
				}
			}
		};
	auto drawEcsForPhase = [&](DrawPhase3D phase)
		{
			m_ecs.SetCurrentDrawPass(phase);
			m_ecs.Draw();
		};

	std.BeginShadow();
	if (hasPhase(DrawPhase3D::Shadow))
	{
		drawObjectsForPhase(DrawPhase3D::Shadow);
		drawEcsForPhase(DrawPhase3D::Shadow);
	}
	std.EndShadow();

	std.BeginLit();
	if (hasPhase(DrawPhase3D::Lit))
	{
		drawObjectsForPhase(DrawPhase3D::Lit);
		drawEcsForPhase(DrawPhase3D::Lit);
	}
	std.EndLit();

	if (hasPhase(DrawPhase3D::Cartoon))
	{
		std.BeginCartoon();
		drawObjectsForPhase(DrawPhase3D::Cartoon);
		drawEcsForPhase(DrawPhase3D::Cartoon);
		std.EndCartoon();
	}

	if (hasPhase(DrawPhase3D::Unlit))
	{
		std.BeginUnlit();
		drawObjectsForPhase(DrawPhase3D::Unlit);
		drawEcsForPhase(DrawPhase3D::Unlit);
		std.EndUnlit();
	}

	std.SetBrightEmissiveAdd(6.0f);
	pst.BeginRit(); // Keep the clear even when Bright has no draw item; this prevents stale bloom.
	if (hasPhase(DrawPhase3D::Bright))
	{
		drawObjectsForPhase(DrawPhase3D::Bright);
		drawEcsForPhase(DrawPhase3D::Bright);
	}
	pst.EndBright();
	std.SetBrightEmissiveAdd(0.0f);
}

void BaseScene::DrawMotionVectors()
{
	// Velocity shader is already active here. Unlike the normal geometry path, Lit/Cartoon/Unlit/Bright
	// do not need separate shader passes; those bits are only a visibility filter for scene objects.
	// Drawing each bit separately caused the ECS render systems and every multi-phase object to be
	// traversed up to four times in GameScene. Use one combined visual mask and draw each object once.
	constexpr DrawPhase3D kVelocityVisualPhases = static_cast<DrawPhase3D>(
		static_cast<std::uint32_t>(DrawPhase3D::Lit) |
		static_cast<std::uint32_t>(DrawPhase3D::Cartoon) |
		static_cast<std::uint32_t>(DrawPhase3D::Unlit) |
		static_cast<std::uint32_t>(DrawPhase3D::Bright));

	for (auto& obj : m_gameObjects)
	{
		if (!obj || obj->IsDestroyed()) continue;
		if ((obj->GetDrawPhase() & kVelocityVisualPhases) != DrawPhase3D::None)
		{
			obj->Draw();
		}
	}

	m_ecs.SetCurrentDrawPass(kVelocityVisualPhases);
	m_ecs.Draw();
}


void BaseScene::PostDraw()
{
	for (auto& obj : m_gameObjects)
	{
		if (obj && !obj->IsDestroyed()) obj->PostDraw();
	}

	m_ecs.PostDraw();

}

void BaseScene::DrawSprite()
{
	for (auto& obj : m_gameObjects)
	{
		if (obj && !obj->IsDestroyed()) obj->DrawSprite();
	}
	m_ecs.DrawSprite2D();
}



void BaseScene::SaveJson()
{
	(void)SaveJsonImpl(m_saveLoad, nullptr);
}

bool BaseScene::SaveJsonFile(const std::string& filename)
{
	if (filename.empty()) return false;
	SaveLoad io;
	return SaveJsonImpl(io, &filename);
}

void BaseScene::LoadJson()
{
	(void)LoadJsonImpl(m_saveLoad, nullptr);
}

bool BaseScene::LoadJsonFile(const std::string& filename)
{
	return LoadJsonFile(filename, true);
}

bool BaseScene::LoadJsonFile(const std::string& filename, bool clearGlobalPhysics)
{
	if (filename.empty()) return false;
	SaveLoad io;
	const bool loaded = LoadJsonImpl(io, &filename, clearGlobalPhysics);

	// Editorで明示的に別Scene JSONをロードした場合、そのJSONを現在Sceneの正式な
	// sourceとして採用する。以前は中身だけ差し替えてm_saveLoad / SceneManagerのpathが
	// 元Sceneのままだったため、F5 fallbackで元JSON/.scene.binへ戻ることがあった。
	if (loaded && clearGlobalPhysics &&
		SceneManager::Instance().GetCurrentScene() == this &&
		!EditorRuntimeState::IsPlayMode())
	{
		m_saveLoad.SetFilename(filename);
		SceneManager::Instance().AdoptCurrentSceneJsonPath(this, filename);
		EngineEvents::Notify(EngineEvents::Event::SceneContentChangedExternally);
	}
	return loaded;
}

Json BaseScene::CaptureEditorJsonSnapshot()
{
	return BuildSceneJsonSnapshot();
}

bool BaseScene::CanApplySceneJsonSnapshotInPlace(const Json& json)
{
	if (!json.is_object()) return false;

	// GameObjectは派生Init()が任意のGPU/外部状態を持てるため、汎用のin-place再初期化は危険。
	// このプロジェクトの大規模SceneはECS主体なので、GameObjectが無いSceneだけ高速経路に乗せる。
	const size_t targetGameObjectCount =
		(json.contains("gameObjects") && json["gameObjects"].is_array())
		? json["gameObjects"].size()
		: 0u;
	if (targetGameObjectCount != 0u || !m_gameObjects.empty()) return false;
	if (!m_pendingInit.empty() || !m_pendingUpload.empty()) return false;

	const Json* ecsArray = FindSceneEcsObjectArray(json);
	if (!ecsArray) return m_ecsGameObjects.empty();

	std::vector<ECS::ECSObject*> liveObjects;
	liveObjects.reserve(m_ecsGameObjects.size());
	for (auto& object : m_ecsGameObjects)
	{
		if (!object.IsValid()) continue;
		if (!m_ecs.IsAlive(object.Handle())) continue;
		liveObjects.push_back(&object);
	}
	if (ecsArray->size() != liveObjects.size()) return false;

	const auto entries = ECS::ECSComponentFactory::Instance().List();
	for (size_t i = 0; i < liveObjects.size(); ++i)
	{
		const Json& saved = (*ecsArray)[i];
		if (!saved.is_object()) return false;
		ECS::ECSObject* current = liveObjects[i];
		if (!current) return false;
		const ECS::Entity entity = current->Handle();

		// 同じSceneを再読込した場合は保存時indexが一致する。世代番号はResetEntitiesを跨ぐと
		// 変わり得るので比較しない。indexが異なる場合だけ名前一致を要求して誤適用を避ける。
		uint32_t savedIndex = UINT32_MAX;
		if (saved.contains("entity") && saved["entity"].is_object())
			savedIndex = saved["entity"].value("index", UINT32_MAX);
		const std::string savedName = Utf8StringUtil::NormalizeUtf8(saved.value("name", ""));
		const std::string currentName = Utf8StringUtil::NormalizeUtf8(current->GetName());
		if (savedIndex != entity.index && savedName != currentName) return false;

		if (!saved.contains("components") || !saved["components"].is_array()) return false;
		std::unordered_set<std::string> targetTypes;
		for (const Json& comp : saved["components"])
		{
			if (!comp.is_object()) return false;
			const std::string type = comp.value("type", "");
			if (type.empty()) return false;
			targetTypes.insert(type);
		}
		if (targetTypes.size() != saved["components"].size()) return false;

		std::unordered_set<std::string> currentTypes;
		for (const auto& entry : entries)
		{
			if (!entry.has || entry.key.empty()) continue;
			if (entry.has(m_ecs, entity)) currentTypes.insert(entry.key);
		}
		for (const auto& pending : m_pendingECSComponentLoads)
		{
			if (pending.entity == entity && !pending.type.empty()) currentTypes.insert(pending.type);
		}
		if (currentTypes != targetTypes) return false;
	}
	return true;
}

bool BaseScene::ApplySceneJsonSnapshotInPlace(
	const Json& json,
	bool clearGlobalPhysics,
	bool resetEditorHistory,
	bool skipHeavyStaticComponents,
	bool runInitializationPass,
	bool skipUnchangedHeavyComponents)
{
	if (!CanApplySceneJsonSnapshotInPlace(json)) return false;
	const auto beginTime = std::chrono::steady_clock::now();

	if (clearGlobalPhysics)
	{
		StagePendingSceneJsonExternalState(json);
		// in-place経路はEntity/Component構造が完全一致していることを先に検証済み。
		// PhysicsWorldまでClearするとTerrain TriMeshや家のColliderを全生成し直してしまう。
		// sys_PhysicsColliderはComponent/Transformの変更キーを比較して必要なBodyだけ更新できるため、
		// 既存Runtimeを保持して初期化Passで差分同期する。
		// Entity handle自体は維持するが、Loadで値が巻き戻るため古いUndo baselineは破棄する。
		if (resetEditorHistory) EngineEvents::Notify(EngineEvents::Event::SceneReloaded);
	}
	LoadSceneTopLevelData(json, "[BaseScene::FastLoad]");

	std::vector<ECS::ECSObject*> liveObjects;
	liveObjects.reserve(m_ecsGameObjects.size());
	for (auto& object : m_ecsGameObjects)
	{
		if (object.IsValid() && m_ecs.IsAlive(object.Handle())) liveObjects.push_back(&object);
	}

	auto& device = Dx12Device::Instance();
	// Warm restart / delta restoreではGPU資源を再生成しない。空のUploadBatchを開始して
	// EndUploadBatchAndWait()でFence待ちするだけでもF5往復の停止要因になるため避ける。
	const bool wantsUploadBatch = runInitializationPass || (!skipHeavyStaticComponents && !skipUnchangedHeavyComponents);
	const bool ownsUploadBatch = wantsUploadBatch && !device.IsUploadBatchActive();
	if (ownsUploadBatch) device.BeginUploadBatch();

	if (const Json* ecsArray = FindSceneEcsObjectArray(json))
	{
		const auto entityRemap = RestoreEcsObjectsInPlace(*ecsArray, liveObjects, skipHeavyStaticComponents, skipUnchangedHeavyComponents);
		RemapInPlaceEcsParents(liveObjects, entityRemap);
	}

	if (runInitializationPass)
	{
		RunECSInitializationPass();
	}
	else
	{
		// Warm pathでは全Systemのdt=0初期化を再実行しない。Transformだけ即時同期し、
		// Terrain/Physics/Rendererは既存Runtimeを次の通常frameへ引き継ぐ。
		RefreshECSWorldTransformsForRuntime();
	}
	ResolvePendingECSComponents();
	ResetRuntimeUpdateControl();
	if (ownsUploadBatch) device.EndUploadBatchAndWait();
	if (clearGlobalPhysics) SceneManager::Instance().NotifyCurrentSceneContentReloaded(this);

	const double elapsedMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - beginTime).count();
	if (elapsedMs >= 10.0)
	{
		Debug::Logger::Instance().Info(
			"SceneLoadPerf",
			"In-place scene restore completed in %.2f ms (ecs=%zu skipHeavy=%s diffHeavy=%s init=%s).",
			elapsedMs,
			liveObjects.size(),
			skipHeavyStaticComponents ? "true" : "false",
			skipUnchangedHeavyComponents ? "true" : "false",
			runInitializationPass ? "true" : "false");
	}
	return true;
}

// 構造が一致している既存 Entity へ、保存値を順番どおりに書き戻す。保存時 handle → 現在 handle の対応を返す。
std::unordered_map<uint64_t, ECS::Entity> BaseScene::RestoreEcsObjectsInPlace(const Json& ecsArray,
	const std::vector<ECS::ECSObject*>& liveObjects, bool skipHeavyStaticComponents, bool skipUnchangedHeavyComponents)
{
	const auto entries = ECS::ECSComponentFactory::Instance().List();
	std::unordered_map<std::string, ECS::ECSComponentFactory::Entry> entryByKey;
	entryByKey.reserve(entries.size() * 2u + 1u);
	for (const auto& entry : entries)
	{
		if (!entry.key.empty()) entryByKey.emplace(entry.key, entry);
	}

	std::unordered_map<uint64_t, ECS::Entity> entityRemap;
	entityRemap.reserve(liveObjects.size() * 2u + 1u);
	static const Json kEmptyObject = Json::object();
	for (size_t i = 0; i < liveObjects.size(); ++i)
	{
		ECS::ECSObject* current = liveObjects[i];
		const Json& saved = ecsArray[i];
		const ECS::Entity entity = current->Handle();
		if (auto savedEntity = saved.find("entity"); savedEntity != saved.end() && savedEntity->is_object())
		{
			const uint32_t oldIndex = savedEntity->value("index", UINT32_MAX);
			if (oldIndex != UINT32_MAX) entityRemap[PackEntityKey(oldIndex, savedEntity->value("generation", 0u))] = entity;
		}

		current->SetName(Utf8StringUtil::NormalizeUtf8(saved.value("name", current->GetName())));
		m_ecs.SetEntityUpdateMask(entity, saved.value("updateMask", ECS::SystemPhaseMask_All));
		for (const Json& comp : saved["components"])
		{
			const std::string type = comp.value("type", "");
			if (type.empty()) continue;
			// Play開始時は編集内容とSnapshotが同一なので、Terrain/Model/Collider等の
			// 重い静的Componentを再デシリアライズしない。NodeGraphはruntime値を持つため
			// 軽量LoadData対象に残し、Terrain/GPU/Bullet資源はそのまま再利用する。
			// F5 starts from the exact editor snapshot we just captured. Reloading these
			// components would reacquire/clone models, import animation sources, decode terrain
			// blobs, touch texture upload state, or increment Collider::version and force every
			// Bullet mesh/BVH to rebuild even though serialized values did not change. Runtime
			// systems are reset below by the initialization pass.
			if (skipHeavyStaticComponents && IsHeavySceneSnapshotComponent_BaseScene(type)) continue;

			const auto dataIt = comp.find("data");
			const Json& data = dataIt != comp.end() ? *dataIt : kEmptyObject;
			auto found = entryByKey.find(type);
			if (found == entryByKey.end())
			{
				// 未登録 Component は保留中の読み込みデータだけ差し替える。
				for (auto& pending : m_pendingECSComponentLoads)
				{
					if (pending.entity == entity && pending.type == type)
					{
						pending.data = data;
						break;
					}
				}
				continue;
			}

			const auto& entry = found->second;
			const bool componentAlreadyExists = entry.has && entry.has(m_ecs, entity);
			// Play停止時は、Terrain/Model/Collider等を無条件LoadDataしない。
			// 同一ならGPU mesh/texture、ModelData、Bullet body/BVHを維持でき、
			// 次回F5をwarm restartにできる。Play中に実際に編集された物だけ戻す。
			if (skipUnchangedHeavyComponents && componentAlreadyExists &&
				IsHeavySceneSnapshotComponent_BaseScene(type) && entry.save)
			{
				Json currentData = Json::object();
				bool sameSerializedState = false;
				try
				{
					sameSerializedState = entry.save(m_ecs, entity, currentData) && currentData == data;
				}
				catch (...)
				{
					sameSerializedState = false;
				}
				if (sameSerializedState) continue;
			}
			if (!componentAlreadyExists && entry.create) entry.create(m_ecs, entity);
			if (entry.load) entry.load(m_ecs, entity, data);
		}
	}
	return entityRemap;
}

// TransformComponent内の親Entityは保存時handleなので、現在Worldのhandleへ張り直す。
void BaseScene::RemapInPlaceEcsParents(const std::vector<ECS::ECSObject*>& liveObjects,
	const std::unordered_map<uint64_t, ECS::Entity>& entityRemap)
{
	for (ECS::ECSObject* current : liveObjects)
	{
		if (!current) continue;
		auto* transform = m_ecs.Get<ECS::TransformComponent>(current->Handle());
		if (!transform || !transform->hasParent) continue;
		auto found = entityRemap.find(PackEntityKey(transform->parent));
		if (found != entityRemap.end())
		{
			transform->parent = found->second;
		}
		else if (!m_ecs.IsAlive(transform->parent))
		{
			transform->hasParent = false;
			transform->parent = {};
		}
		transform->dirty = true;
		transform->transform.MarkDirty();
	}
}

bool BaseScene::PreparePlayModeFromEditorSnapshot(const Json& json, bool warmRestart)
{
	if (warmRestart)
	{
		// Stop側ですでにEditor snapshotへ戻してあり、その後Scene/Undo revisionも変化していない。
		// ここで全Componentをもう一度JSON Loadすると、軽いComponentだけでもEntity数に比例して
		// 無駄が積み上がる。EditorManager側でScene serial + Undo revisionの一致を確認済みなので、
		// JSONには触れず既存Terrain/GPU/Bullet/Model runtimeをそのままPlayへ直結する。
		(void)json;
		RefreshECSWorldTransformsForRuntime();
		ResolvePendingECSComponents();
		ResetRuntimeUpdateControl();
		SceneManager::Instance().NotifyCurrentSceneContentReloaded(this);
		return true;
	}

	// 初回F5はRuntime stateを揃えるため初期化Passを1回通す。重い静的Componentは
	// Editor Previewで完成しているため再Loadせず、Physics/SystemにPlay遷移だけ通知する。
	const bool applied = ApplySceneJsonSnapshotInPlace(json, false, false, true, true, false);
	if (applied)
	{
		SceneManager::Instance().NotifyCurrentSceneContentReloaded(this);
	}
	return applied;
}

bool BaseScene::RestorePlayModeEditorSnapshot(const Json& json, bool heavyEditorDataUnchanged)
{
	// 通常PlayではTerrain/Model/Colliderの設定値は変化しない。Play中にEditor操作が無ければ
	// SaveDataによる差分比較すら省いてTerrain/Model/Collider等を完全に素通しする。
	// NodeGraphはruntime値を持つため常に軽量LoadDataで戻す。Play中にInspector等で
	// 重いComponentを編集した時だけserialized差分比較して元へ戻す。
	if (heavyEditorDataUnchanged)
	{
		return ApplySceneJsonSnapshotInPlace(json, true, false, true, false, false);
	}
	return ApplySceneJsonSnapshotInPlace(json, true, false, false, false, true);
}

bool BaseScene::RestoreEditorJsonSnapshotInPlace(const Json& json, bool clearGlobalPhysics)
{
	return ApplySceneJsonSnapshotInPlace(json, clearGlobalPhysics, true, false, true, false);
}

bool BaseScene::RestoreEditorJsonSnapshot(const Json& json, bool clearGlobalPhysics)
{
	if (RestoreEditorJsonSnapshotInPlace(json, clearGlobalPhysics))
	{
		return true;
	}
	return ApplySceneJsonSnapshot(json, clearGlobalPhysics);
}

Json BaseScene::CaptureEditorGameObjectSnapshot(GameObject* obj)
{
	Json out = Json::object();
	if (!obj) return out;

	// Scene reload後の古いraw pointerを先にdereferenceしない。現在Sceneが所有する
	// shared_ptrとの一致を確認してから、GameObjectの状態へアクセスする。
	std::shared_ptr<GameObject> ownedObject;
	uint32_t index = 0;
	for (uint32_t i = 0; i < static_cast<uint32_t>(m_gameObjects.size()); ++i)
	{
		if (m_gameObjects[i] && m_gameObjects[i].get() == obj)
		{
			ownedObject = m_gameObjects[i];
			index = i;
			break;
		}
	}
	if (!ownedObject || ownedObject->IsDestroyed()) return out;

	std::string key = GameObjectFactory::Get().KeyFromObject(*obj);
	if (key.empty())
	{
		key = typeid(*obj).name();
	}

	Json data = Json::object();
	obj->SaveData(data);

	int parentIndex = -1;
	Transform* parent = obj->GetTransform().parent;
	if (parent)
	{
		for (uint32_t i = 0; i < static_cast<uint32_t>(m_gameObjects.size()); ++i)
		{
			GameObject* candidate = m_gameObjects[i].get();
			if (candidate && &candidate->GetTransform() == parent)
			{
				parentIndex = static_cast<int>(i);
				break;
			}
		}
	}

	out["version"] = 1;
	out["format"] = "editorGameObject";
	out["index"] = index;
	out["parentIndex"] = parentIndex;
	out["type"] = std::move(key);
	out["data"] = std::move(data);
	return out;
}

bool BaseScene::RestoreEditorGameObjectSnapshot(GameObject* obj, const Json& json)
{
	if (!obj || !json.is_object()) return false;
	if (json.value("format", "") != "editorGameObject") return false;

	std::shared_ptr<GameObject> ownedObject;
	for (const auto& it : m_gameObjects)
	{
		if (it && it.get() == obj)
		{
			ownedObject = it;
			break;
		}
	}
	if (!ownedObject || ownedObject->IsDestroyed()) return false;

	const Json* data = nullptr;
	if (json.contains("data") && json["data"].is_object())
	{
		data = &json["data"];
	}
	if (!data) return false;

	Json copy = *data;
	obj->LoadData(copy);

	Transform* parent = nullptr;
	const int parentIndex = json.value("parentIndex", -1);
	if (parentIndex >= 0 && parentIndex < static_cast<int>(m_gameObjects.size()))
	{
		GameObject* parentObj = m_gameObjects[static_cast<size_t>(parentIndex)].get();
		if (parentObj && parentObj != obj && !parentObj->IsDestroyed())
		{
			parent = &parentObj->GetTransform();
		}
	}
	obj->GetTransform().SetParent(parent);
	obj->GetTransform().MarkDirty();
	return true;
}

Json BaseScene::CaptureEditorECSObjectSnapshot(ECS::Entity entity)
{
	Json out = Json::object();
	if (!m_ecs.IsAlive(entity)) return out;

	const ECS::ECSObject* wrapper = FindECSWrapper(m_ecsGameObjects, entity);
	const std::string name = wrapper ? wrapper->GetName() : std::string();
	Json objJson = SerializeECSObjectEntry(m_ecs, entity, name, ECS::ECSComponentFactory::Instance().List());

	out["version"] = 1;
	out["format"] = "editorECSObject";
	out["object"] = std::move(objJson);
	return out;
}

bool BaseScene::RestoreEditorECSObjectSnapshot(ECS::Entity entity, const Json& json)
{
	if (!entity.IsValid() || !m_ecs.IsAlive(entity) || !json.is_object()) return false;
	if (json.value("format", "") != "editorECSObject") return false;
	if (!json.contains("object") || !json["object"].is_object()) return false;

	const Json& objJson = json["object"];

	if (ECS::ECSObject* wrapper = FindECSWrapper(m_ecsGameObjects, entity))
	{
		wrapper->SetName(Utf8StringUtil::NormalizeUtf8(objJson.value("name", wrapper->GetName())));
	}
	m_ecs.SetEntityUpdateMask(entity, objJson.value("updateMask", ECS::SystemPhaseMask_All));

	std::unordered_set<std::string> savedTypes;
	if (objJson.contains("components") && objJson["components"].is_array())
	{
		for (const auto& compJson : objJson["components"])
		{
			if (!compJson.is_object()) continue;
			const std::string typeKey = compJson.value("type", "");
			if (!typeKey.empty()) savedTypes.insert(typeKey);
		}
	}

	// Undo/Redoで「コンポーネント削除」も戻せるように、Snapshotに存在しない登録済みComponentは外す。
	// remove未登録の古い/特殊Componentは安全のため残す。
	const auto ecsEntries = ECS::ECSComponentFactory::Instance().List();
	for (const auto& entry : ecsEntries)
	{
		if (entry.key.empty() || !entry.has || !entry.remove) continue;
		if (!entry.has(m_ecs, entity)) continue;
		if (savedTypes.find(entry.key) != savedTypes.end()) continue;
		entry.remove(m_ecs, entity);
	}

	if (objJson.contains("components") && objJson["components"].is_array())
	{
		for (const auto& compJson : objJson["components"])
		{
			if (!compJson.is_object()) continue;
			const std::string typeKey = compJson.value("type", "");
			if (typeKey.empty()) continue;

			const Json* pData = nullptr;
			if (compJson.contains("data")) pData = &compJson["data"];
			static const Json kEmptyObj = Json::object();
			if (!pData) pData = &kEmptyObj;

			ECS::ECSComponentFactory::Entry entry;
			if (!ECS::ECSComponentFactory::Instance().TryGet(typeKey, entry))
			{
				// HotReload前など、まだComponentが登録されていない場合は従来通り保留する。
				m_pendingECSComponentLoads.push_back(PendingECSComponentLoad{ entity, typeKey, *pData });
				continue;
			}

			if (entry.create) entry.create(m_ecs, entity);
			if (entry.load) entry.load(m_ecs, entity, *pData);
		}
	}

	if (auto* tr = m_ecs.Get<ECS::TransformComponent>(entity))
	{
		if (tr->hasParent && !m_ecs.IsAlive(tr->parent))
		{
			tr->hasParent = false;
			tr->parent = {};
		}
		tr->dirty = true;
		tr->transform.SetParent(nullptr);
		tr->transform.MarkDirty();
	}

	RunECSInitializationPass();
	ResolvePendingECSComponents();
	return true;
}

GameObject* BaseScene::CreateEditorGameObject(const std::string& typeKey)
{
	if (typeKey.empty()) return nullptr;
	std::shared_ptr<GameObject> obj = GameObjectFactory::Get().Create(typeKey);
	if (!obj) return nullptr;

	try
	{
		Dx12Device::Instance().BeginUploadBatch();
		obj->Init();
		Dx12Device::Instance().EndUploadBatchAndWait();
	}
	catch (...)
	{
		try { obj->Release(); } catch (...) { Debug::LogCaughtExceptionNoThrow("BaseScene", "オブジェクト初期化失敗時の後始末"); }
		return nullptr;
	}

	GameObject* raw = obj.get();
	m_gameObjects.push_back(std::move(obj));
	return raw;
}

GameObject* BaseScene::RestoreEditorGameObjectSnapshotAsNew(const Json& json)
{
	if (!json.is_object()) return nullptr;
	if (json.value("format", "") != "editorGameObject") return nullptr;

	const std::string typeKey = json.value("type", "");
	if (typeKey.empty()) return nullptr;

	std::shared_ptr<GameObject> obj = GameObjectFactory::Get().Create(typeKey);
	if (!obj) return nullptr;

	const Json* data = nullptr;
	if (json.contains("data") && json["data"].is_object())
	{
		data = &json["data"];
	}
	if (!data) return nullptr;

	Json copy = *data;
	obj->LoadData(copy);

	try
	{
		Dx12Device::Instance().BeginUploadBatch();
		obj->Init();
		Dx12Device::Instance().EndUploadBatchAndWait();
	}
	catch (...)
	{
		try { obj->Release(); } catch (...) { Debug::LogCaughtExceptionNoThrow("BaseScene", "アップロード失敗時の後始末"); }
		return nullptr;
	}

	const uint32_t savedIndex = json.value("index", static_cast<uint32_t>(m_gameObjects.size()));
	size_t insertIndex = static_cast<size_t>(savedIndex);
	if (insertIndex > m_gameObjects.size())
	{
		insertIndex = m_gameObjects.size();
	}
	GameObject* raw = obj.get();
	m_gameObjects.insert(m_gameObjects.begin() + static_cast<std::ptrdiff_t>(insertIndex), std::move(obj));

	Transform* parent = nullptr;
	const int parentIndex = json.value("parentIndex", -1);
	if (parentIndex >= 0 && parentIndex < static_cast<int>(m_gameObjects.size()))
	{
		GameObject* parentObj = m_gameObjects[static_cast<size_t>(parentIndex)].get();
		if (parentObj && parentObj != raw && !parentObj->IsDestroyed())
		{
			parent = &parentObj->GetTransform();
		}
	}
	raw->GetTransform().SetParent(parent);
	raw->GetTransform().MarkDirty();

	if (json.contains("detachedChildren") && json["detachedChildren"].is_array())
	{
		for (const auto& childSnapshot : json["detachedChildren"])
		{
			if (!childSnapshot.is_object()) continue;
			const int childIndex = childSnapshot.value("index", -1);
			if (childIndex < 0 || childIndex >= static_cast<int>(m_gameObjects.size())) continue;
			GameObject* child = m_gameObjects[static_cast<size_t>(childIndex)].get();
			if (!child || child == raw || child->IsDestroyed()) continue;
			RestoreEditorGameObjectSnapshot(child, childSnapshot);
		}
	}
	return raw;
}

bool BaseScene::DeleteEditorGameObject(GameObject* obj, Json* outSnapshot)
{
	if (!obj) return false;

	Json rootSnapshot = outSnapshot ? CaptureEditorGameObjectSnapshot(obj) : Json::object();
	Json detachedChildren = Json::array();

	Transform* removedTransform = &obj->GetTransform();
	for (auto& other : m_gameObjects)
	{
		if (!other || other.get() == obj) continue;
		Transform& childTr = other->GetTransform();
		if (childTr.parent != removedTransform) continue;
		if (outSnapshot)
		{
			detachedChildren.push_back(CaptureEditorGameObjectSnapshot(other.get()));
		}
		const DirectX::SimpleMath::Matrix keepWorld = childTr.GetWorldMatrixSM();
		childTr.SetParent(nullptr);
		// 削除による親解除でも World Matrix をそのまま保持し、TRS 再分解誤差を増やさない。
		childTr.SetWorldMatrix(keepWorld);
		childTr.MarkDirty();
	}

	if (outSnapshot)
	{
		if (rootSnapshot.is_object())
		{
			rootSnapshot["detachedChildren"] = std::move(detachedChildren);
		}
		*outSnapshot = std::move(rootSnapshot);
	}

	bool removed = false;

	for (auto it = m_pendingInit.begin(); it != m_pendingInit.end(); )
	{
		if (it->get() == obj)
		{
			try { (*it)->Release(); } catch (...) { Debug::LogCaughtExceptionNoThrow("BaseScene", "初期化待ちオブジェクトの開放"); }
			it = m_pendingInit.erase(it);
			removed = true;
			continue;
		}
		++it;
	}

	for (auto it = m_pendingUpload.begin(); it != m_pendingUpload.end(); )
	{
		if (it->obj && it->obj.get() == obj)
		{
			try { it->obj->Release(); } catch (...) { Debug::LogCaughtExceptionNoThrow("BaseScene", "アップロード待ちオブジェクトの開放"); }
			it = m_pendingUpload.erase(it);
			removed = true;
			continue;
		}
		++it;
	}

	const bool deferActiveRelease = EditorRuntimeState::ShouldRunGameSimulation();

	for (auto it = m_gameObjects.begin(); it != m_gameObjects.end(); )
	{
		if (it->get() == obj)
		{
			if (deferActiveRelease)
			{
				// Play中は同じフレームの描画・GPU参照と衝突しないよう、
				// ここでは破棄予約だけにする。PreUpdate先頭の既存掃除処理でReleaseされる。
				obj->Destroy();
				removed = true;
				break;
			}

			try { (*it)->Release(); } catch (...) { Debug::LogCaughtExceptionNoThrow("BaseScene", "オブジェクト除去時の開放"); }
			it = m_gameObjects.erase(it);
			removed = true;
			continue;
		}
		++it;
	}

	return removed;
}

ECS::ECSObject* BaseScene::RestoreEditorECSObjectSetSnapshot(const Json& json, ECS::Entity* outRoot)
{
	if (outRoot) *outRoot = {};
	if (!json.is_object()) return nullptr;
	if (json.value("format", "") == "editorECSObjectSet")
	{
		if (!json.contains("set")) return nullptr;

		ECS::Entity newRoot{};
		ECS::ECSObject* restored = RestoreECSObjectJson(json["set"], &newRoot);
		if (outRoot) *outRoot = newRoot;

		if (restored && newRoot.IsValid() && json.contains("detachedChildren") && json["detachedChildren"].is_array())
		{
			ECS::Entity oldRoot{};
			if (json.contains("oldRoot") && json["oldRoot"].is_object())
			{
				const Json& r = json["oldRoot"];
				oldRoot.index = r.value("index", UINT32_MAX);
				oldRoot.generation = r.value("generation", 0u);
			}

			for (const auto& childSnapshotRaw : json["detachedChildren"])
			{
				if (!childSnapshotRaw.is_object()) continue;
				Json childSnapshot = childSnapshotRaw;
				if (!childSnapshot.contains("object") || !childSnapshot["object"].is_object()) continue;
				Json& obj = childSnapshot["object"];

				ECS::Entity child{};
				if (obj.contains("entity") && obj["entity"].is_object())
				{
					const Json& e = obj["entity"];
					child.index = e.value("index", UINT32_MAX);
					child.generation = e.value("generation", 0u);
				}
				if (!child.IsValid() || !m_ecs.IsAlive(child)) continue;

				if (obj.contains("components") && obj["components"].is_array())
				{
					for (auto& comp : obj["components"])
					{
						if (!comp.is_object() || !comp.contains("data") || !comp["data"].is_object()) continue;
						Json& data = comp["data"];
						if (!data.value("hasParent", false)) continue;
						if (!data.contains("parent") || !data["parent"].is_object()) continue;
						Json& p = data["parent"];
						const uint32_t pi = p.value("index", UINT32_MAX);
						const uint32_t pg = p.value("generation", 0u);
						if (oldRoot.IsValid() && pi == oldRoot.index && pg == oldRoot.generation)
						{
							p["index"] = newRoot.index;
							p["generation"] = newRoot.generation;
						}
					}
				}

				RestoreEditorECSObjectSnapshot(child, childSnapshot);
			}
		}

		return restored;
	}
	return RestoreECSObjectJson(json, outRoot);
}

bool BaseScene::DeleteEditorECSObject(ECS::Entity root, bool includeChildren, Json* outSnapshot)
{
	if (outSnapshot)
	{
		Json snap = Json::object();
		snap["version"] = 1;
		snap["format"] = "editorECSObjectSet";
		snap["includeChildren"] = includeChildren;
		snap["set"] = SaveECSObjectJson(root, includeChildren);
		if (snap["set"].is_object())
		{
			snap["set"]["preserveExternalParents"] = true;
		}
		*outSnapshot = std::move(snap);
	}

	if (!root.IsValid() || !m_ecs.IsAlive(root)) return false;

	std::vector<ECS::Entity> targets;
	CollectECSSubtreeEntities(m_ecs, m_ecsGameObjects, root, includeChildren, targets);
	if (targets.empty()) return false;

	std::unordered_set<EcsKey> deleteSet;
	deleteSet.reserve(targets.size() * 2 + 1);
	for (const ECS::Entity e : targets)
	{
		deleteSet.insert(PackEntityKey(e));
	}

	if (outSnapshot && !includeChildren && outSnapshot->is_object())
	{
		(*outSnapshot)["oldRoot"] = { { "index", root.index }, { "generation", root.generation } };
		Json detached = Json::array();
		for (const auto& obj : m_ecsGameObjects)
		{
			if (!obj.IsValid()) continue;
			const ECS::Entity e = obj.Handle();
			if (!m_ecs.IsAlive(e)) continue;
			if (deleteSet.find(PackEntityKey(e)) != deleteSet.end()) continue;
			auto* tr = m_ecs.Get<ECS::TransformComponent>(e);
			if (!tr || !tr->hasParent) continue;
			if (deleteSet.find(PackEntityKey(tr->parent)) != deleteSet.end())
			{
				detached.push_back(CaptureEditorECSObjectSnapshot(e));
			}
		}
		(*outSnapshot)["detachedChildren"] = std::move(detached);
	}

	// 子を一緒に消さない場合、消える親を参照している子はルート化する。
	for (auto& obj : m_ecsGameObjects)
	{
		if (!obj.IsValid()) continue;
		const ECS::Entity e = obj.Handle();
		if (!m_ecs.IsAlive(e)) continue;
		if (deleteSet.find(PackEntityKey(e)) != deleteSet.end()) continue;

		auto* tr = m_ecs.Get<ECS::TransformComponent>(e);
		if (!tr || !tr->hasParent) continue;
		if (deleteSet.find(PackEntityKey(tr->parent)) != deleteSet.end())
		{
			// 親だけを削除する場合、子Entityは現在のワールド位置を保ったままルートへ戻す。
			// 旧処理は hasParent を外すだけだったため、Transform詳細やツリーを開いて
			// ワールド行列が更新されている時だけ正しく見え、閉じている時は子が跳ぶことがあった。
			DetachECSChildKeepWorld_BaseScene(m_ecs, e);
		}
	}

	for (const ECS::Entity e : targets)
	{
		Debug::NodeGraph::NodeGraphSignalRegistry::Instance().ClearPending(m_ecs, e);
		m_pendingECSComponentLoads.erase(
			std::remove_if(m_pendingECSComponentLoads.begin(), m_pendingECSComponentLoads.end(),
				[&](const PendingECSComponentLoad& pending) { return pending.entity == e; }),
			m_pendingECSComponentLoads.end());
		m_ecs.Destroy(e);
	}

	m_ecsGameObjects.erase(
		std::remove_if(m_ecsGameObjects.begin(), m_ecsGameObjects.end(),
			[&](const ECS::ECSObject& obj)
			{
				if (!obj.IsValid()) return true;
				const ECS::Entity e = obj.Handle();
				if (deleteSet.find(PackEntityKey(e)) != deleteSet.end()) return true;
				return !m_ecs.IsAlive(e);
			}),
		m_ecsGameObjects.end());

	return true;
}

Json BaseScene::BuildSceneJsonSnapshot()
{
	Json json = Json::object();

	SaveData(json);

	json["version"] = 1;
	json["gameObjects"] = Json::array();
	json["gameObjects"].get_ref<Json::array_t&>().reserve(m_gameObjects.size());

	for (auto& obj : m_gameObjects)
	{
		if (!obj) continue;

		Json objJson;

		std::string key = GameObjectFactory::Get().KeyFromObject(*obj);
		if (key.empty())
		{
			key = typeid(*obj).name();
		}

		objJson["type"] = key;

		obj->SaveData(objJson);

		json["gameObjects"].push_back(std::move(objJson));
	}

	json["ecsObjects"] = Json::array();
	json["ecsObjects"].get_ref<Json::array_t&>().reserve(m_ecsGameObjects.size());
	const auto ecsEntries = ECS::ECSComponentFactory::Instance().List();
	for (auto& ecsObj : m_ecsGameObjects)
	{
		if (!ecsObj.IsAlive()) continue;

		Json objJson;
		objJson["name"] = ecsObj.GetName();
		const auto h = ecsObj.Handle();
		objJson["entity"] = {
			{ "index", h.index },
			{ "generation", h.generation }
		};

		Json comps = Json::array();
		std::unordered_set<std::string> savedTypes;
		for (const auto& entry : ecsEntries)
		{
			if (!entry.has) continue;
			if (!entry.has(m_ecs, h)) continue;

			Json compData = Json::object();
			bool ok = true;
			if (entry.save)
			{
				ok = entry.save(m_ecs, h, compData);
			}
			if (!ok) continue;

			Json compJson;
			compJson["type"] = entry.key;
			compJson["data"] = std::move(compData);
			comps.push_back(std::move(compJson));
			savedTypes.insert(entry.key);
		}
		for (const auto& pending : m_pendingECSComponentLoads)
		{
			if (pending.entity != h) continue;
			if (pending.type.empty()) continue;
			if (savedTypes.find(pending.type) != savedTypes.end()) continue;

			Json compJson;
			compJson["type"] = pending.type;
			compJson["data"] = pending.data;
			comps.push_back(std::move(compJson));
			savedTypes.insert(pending.type);
		}

		objJson["updateMask"] = m_ecs.GetEntityUpdateMask(h);
		objJson["components"] = std::move(comps);
		json["ecsObjects"].push_back(std::move(objJson));
	}

	if (g_sceneJsonSaveHook)
	{
		try
		{
			g_sceneJsonSaveHook(json, g_sceneJsonHookUserData);
		}
		catch (const std::exception& e)
		{
			Debug::Logger::Instance().Error("BaseScene", "Scene JSON extension save hook failed: %s", e.what());
		}
		catch (...)
		{
			Debug::Logger::Instance().Error("BaseScene", "Scene JSON extension save hook failed (unknown exception).");
		}
	}

	return json;
}

bool BaseScene::SaveJsonImpl(SaveLoad& io, const std::string* filename)
{
	// BeginSaveは保存先ファイル名の設定と親ディレクトリ作成だけに使う。
	// 実際のJSON生成はメモリUndoでも使える共通経路へ集約する。
	if (filename) (void)io.BeginSave(*filename);
	else (void)io.BeginSave();

	Json json = BuildSceneJsonSnapshot();
	io.EndSave(json);
	return true;
}


bool BaseScene::ApplyCompiledSceneRuntimeCache(
	const SceneRuntimeCache& cache,
	bool clearGlobalPhysics,
	bool runInitializationPass)
{
	if (clearGlobalPhysics)
	{
		m_pendingSceneJsonExternalState = cache.externalState.is_object() ? cache.externalState : Json::object();
		m_hasPendingSceneJsonExternalState = true;
		PublishPendingSceneJsonExternalState();

		Physics::PhysicsWorld::Instance().ClearAll();
		EngineEvents::Notify(EngineEvents::Event::SceneReloaded);
	}
	ResetSceneContentForLoad();

	// Scene固有Dataは小さいので、既存のmutable LoadData(Json&) APIとの互換性のためだけcopyする。
	Json sceneData = cache.sceneData.is_object() ? cache.sceneData : Json::object();
	try
	{
		LoadData(sceneData);
	}
	catch (const std::exception& e)
	{
		Debug::Logger::Instance().Error("BaseScene", "Scene LoadData skipped due to cache data error: %s", e.what());
	}

	auto& uploadDevice = Dx12Device::Instance();
	const bool ownsUploadBatch = !uploadDevice.IsUploadBatchActive();
	if (ownsUploadBatch) uploadDevice.BeginUploadBatch();

	if (cache.gameObjects.is_array())
	{
		m_gameObjects.reserve(m_gameObjects.size() + cache.gameObjects.size());
		for (const Json& objJson : cache.gameObjects)
		{
			if (objJson.is_object()) m_gameObjects.push_back(CreateGameObjectFromCacheJson(objJson));
		}
	}

	if (!cache.entities.empty())
	{
		LoadCompiledEcsEntities(cache);
		if (runInitializationPass) RunECSInitializationPass();
		else RefreshECSWorldTransformsForRuntime();
	}

	ResolvePendingECSComponents();
	ResetRuntimeUpdateControl();
	if (ownsUploadBatch) uploadDevice.EndUploadBatchAndWait();
	if (clearGlobalPhysics) SceneManager::Instance().NotifyCurrentSceneContentReloaded(this);
	return true;
}

namespace
{
	struct CompiledComponentLoadItem
	{
		ECS::Entity entity{};
		const Json* data = nullptr;
	};

	struct CompiledComponentLoadGroup
	{
		ECS::ECSComponentFactory::Entry entry{};
		std::vector<CompiledComponentLoadItem> items;
	};

	struct ComponentLoadPerfRow
	{
		std::string key;
		double ms = 0.0;
		size_t count = 0;
	};

	// 読み込みに 5ms 以上かかった Component の種類を、重い順に最大8件ログへ出す。
	void LogSlowComponentLoads(std::vector<ComponentLoadPerfRow>& rows)
	{
		std::sort(rows.begin(), rows.end(), [](const ComponentLoadPerfRow& a, const ComponentLoadPerfRow& b) { return a.ms > b.ms; });
		int emitted = 0;
		for (const auto& row : rows)
		{
			if (row.ms < 5.0 || emitted >= 8) break;
			Debug::Logger::Instance().Info(
				"SceneLoadComponentPerf", "type='%s' count=%zu compiled-load=%.2f ms",
				row.key.c_str(), row.count, row.ms);
			++emitted;
		}
	}
}

// Cache の Entity を全部作り、Component は種類ごとにまとめて (保存領域を一度確保してから) 読む。
void BaseScene::LoadCompiledEcsEntities(const SceneRuntimeCache& cache)
{
	const auto registeredEntries = ECS::ECSComponentFactory::Instance().List();
	std::vector<CompiledComponentLoadGroup> loadGroups;
	loadGroups.reserve(registeredEntries.size());
	std::unordered_map<std::string, size_t> groupIndex;
	groupIndex.reserve(registeredEntries.size() * 2u + 1u);
	for (const auto& registered : registeredEntries)
	{
		groupIndex.emplace(registered.key, loadGroups.size());
		CompiledComponentLoadGroup group;
		group.entry = registered;
		loadGroups.push_back(std::move(group));
	}

	std::unordered_map<uint64_t, ECS::Entity> entityRemap;
	entityRemap.reserve(cache.entities.size() * 2u + 1u);
	std::vector<ECS::Entity> loadedEntities;
	loadedEntities.reserve(cache.entities.size());
	m_ecs.ReserveEntities(cache.entities.size());
	m_ecsGameObjects.reserve(m_ecsGameObjects.size() + cache.entities.size());

	for (const SceneRuntimeEntity& saved : cache.entities)
	{
		const ECS::Entity newEntity = CreateECSGameObject(saved.name).Handle();
		m_ecs.SetEntityUpdateMask(newEntity, saved.updateMask);
		loadedEntities.push_back(newEntity);
		if (saved.sourceIndex != UINT32_MAX) entityRemap[PackEntityKey(saved.sourceIndex, saved.sourceGeneration)] = newEntity;

		for (const SceneRuntimeComponentRef& ref : saved.components)
		{
			if (ref.typeIndex >= cache.componentTypes.size() || ref.payloadIndex >= cache.uniquePayloads.size()) continue;
			const std::string& typeKey = cache.componentTypes[ref.typeIndex];
			const Json* data = &cache.uniquePayloads[ref.payloadIndex];
			auto groupIt = groupIndex.find(typeKey);
			if (groupIt == groupIndex.end())
				m_pendingECSComponentLoads.push_back(PendingECSComponentLoad{ newEntity, typeKey, *data });
			else
				loadGroups[groupIt->second].items.push_back(CompiledComponentLoadItem{ newEntity, data });
		}
	}

	const size_t entityCapacity = m_ecs.EntityCapacity();
	for (auto& group : loadGroups)
	{
		if (!group.items.empty() && group.entry.reserve) group.entry.reserve(m_ecs, entityCapacity, group.items.size());
	}

	std::vector<ComponentLoadPerfRow> componentPerf;
	componentPerf.reserve(loadGroups.size());
	for (auto& group : loadGroups)
	{
		if (group.items.empty()) continue;
		const auto groupBegin = std::chrono::steady_clock::now();
		for (const CompiledComponentLoadItem& item : group.items)
		{
			if (!m_ecs.IsAlive(item.entity)) continue;
			if (group.entry.create) group.entry.create(m_ecs, item.entity);
			if (group.entry.load && item.data) group.entry.load(m_ecs, item.entity, *item.data);
		}
		const double groupMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - groupBegin).count();
		componentPerf.push_back(ComponentLoadPerfRow{ group.entry.key, groupMs, group.items.size() });
	}
	if (cache.entities.size() >= 32u) LogSlowComponentLoads(componentPerf);

	for (const ECS::Entity e : loadedEntities)
	{
		if (!m_ecs.IsAlive(e)) continue;
		if (auto* tr = m_ecs.Get<ECS::TransformComponent>(e)) RemapLoadedParent(*tr, entityRemap);
	}
}

// ECS オブジェクト配列を読む間の作業データ。Component は種類ごとにまとめてから一括で作る。
struct BaseScene::EcsLoadPlan
{
	struct Item
	{
		ECS::Entity entity{};
		const Json* data = nullptr;
	};
	struct Group
	{
		ECS::ECSComponentFactory::Entry entry{};
		std::vector<Item> items;
	};
	std::vector<Group> groups;
	std::unordered_map<std::string, size_t> groupIndex;
	// 保存時の Entity 番号 → 読み込みで作った Entity。親子関係の付け直しに使う。
	std::unordered_map<uint64_t, ECS::Entity> entityRemap;
	std::vector<ECS::Entity> loadedEntities;
};

bool BaseScene::ApplySceneJsonSnapshot(const Json& sourceJson, bool clearGlobalPhysics, bool runInitializationPass)
{
	// 解析済みScene JSONはprocess-local cacheからshared_ptrで共有される。
	// Full load側もread-only参照で扱い、2MB級JSONをScene切替ごとにdeep-copyしない。
	static const Json kEmptySceneJson = Json::object();
	const Json& json = sourceJson.is_object() ? sourceJson : kEmptySceneJson;

	PrepareForFullSceneLoad(json, clearGlobalPhysics);
	LoadSceneTopLevelData(json, "[BaseScene::LoadJson]");

	auto& uploadDevice = Dx12Device::Instance();
	const bool ownsUploadBatch = !uploadDevice.IsUploadBatchActive();
	if (ownsUploadBatch) uploadDevice.BeginUploadBatch();

	LoadLegacyGameObjects(json);
	if (const Json* ecsArray = FindSceneEcsObjectArray(json))
	{
		LoadEcsObjects(*ecsArray);
		if (runInitializationPass)
		{
			RunECSInitializationPass();
		}
		else
		{
			// SceneManagerがcurrentへ差し替える同じUpdate内でPre/Update/Postが必ず1回走る。
			// JSON適用中にも全Systemをdt=0で回すと、Physics/AI/Player/Render系を
			// 直後の本番Updateと二重実行することになる。Transformだけここで確定し、
			// Runtime生成はcurrent昇格後の本番フェーズへ任せる。
			RefreshECSWorldTransformsForRuntime();
		}
	}

	ResolvePendingECSComponents();
	// Scene全体のLoadは新しい実行状態の開始点。復元処理中の一時停止やSignalを残さない。
	ResetRuntimeUpdateControl();
	if (ownsUploadBatch) uploadDevice.EndUploadBatchAndWait();

	// 同じSceneインスタンスへJSONを読み直した場合も、Play開始時の
	// SceneStage.FirstStart / RetryStart 判定を古いScene Serialへ縛らない。
	// Transition用の一時World(clearGlobalPhysics=false)では本編Sceneの開始判定を変えない。
	if (clearGlobalPhysics)
	{
		SceneManager::Instance().NotifyCurrentSceneContentReloaded(this);
	}
	return true;
}

// Scene JSON の Environment を外部状態として予約し、公開できるなら公開する。
// 通常Sceneでも非同期ロード中はWorldの公開権がfalseなので、Environmentを一時保持し、
// SceneManagerがcurrentへ昇格した時点で初めて適用する。これによりロード先Sceneの
// 露出・影設定が、まだ表示中のTitleやStageへ先行して漏れることを防ぐ。
void BaseScene::StagePendingSceneJsonExternalState(const Json& json)
{
	m_pendingSceneJsonExternalState = Json::object();
	if (auto it = json.find("environment"); it != json.end())
		m_pendingSceneJsonExternalState["environment"] = *it;
	else if (auto legacyIt = json.find("sceneEnvironment"); legacyIt != json.end())
		m_pendingSceneJsonExternalState["sceneEnvironment"] = *legacyIt;
	// environmentが無い旧Sceneも「既定値へ戻す」という意味を持つため公開対象にする。
	m_hasPendingSceneJsonExternalState = true;
	PublishPendingSceneJsonExternalState();
}

// 外部状態 (Environment) の予約、PhysicsWorld の掃除、既存内容の破棄。
void BaseScene::PrepareForFullSceneLoad(const Json& json, bool clearGlobalPhysics)
{
	// SceneTransition用の一時World(clearGlobalPhysics=false)は外部状態を保持・公開せず、
	// 本編Sceneと並行して存在するので PhysicsWorld も消さない (本編Sceneの当たり判定を壊すため)。
	if (clearGlobalPhysics)
	{
		StagePendingSceneJsonExternalState(json);

		// 同じ通常シーンを再読み込みする場合も、ECSのEntityだけ作り直して
		// Bullet側のTrigger/RigidBodyが残ると誤接触になる。
		Physics::PhysicsWorld::Instance().ClearAll();
		// Reset editor state before Term()/ResetEntities recycle GameObject addresses
		// and ECS handles. Keeping old selections or undo targets can make them point
		// at unrelated objects created by this load.
		EngineEvents::Notify(EngineEvents::Event::SceneReloaded);
	}

	ResetSceneContentForLoad();
}

// 読み込み前に今の中身を捨てる。
// SceneFactoryで生成した直後のSceneは、BaseScene ctorでECS Pipelineが既に構築済み。
// 以前は空Sceneに対してもTerm()でそのPipelineを捨て、同じSystemをInstallAllAuto()で
// 直後に作り直していた。通常のScene切替では完全な二重初期化になるため、内容が空なら保持する。
void BaseScene::ResetSceneContentForLoad()
{
	const bool freshScene =
		m_gameObjects.empty() && m_pendingInit.empty() && m_pendingUpload.empty() &&
		m_ecsGameObjects.empty() && m_pendingECSComponentLoads.empty();
	if (freshScene)
	{
		// Entityはまだ無いが、前回の外部停止状態だけは持ち越さない。
		m_globallyStoppedUpdatePhases = ECS::SystemPhaseMask_None;
		return;
	}
	Term();
	// Term()でECS Pipelineも破棄するため、Json復元前に再インストールする。
	m_ecs.InstallAllAuto();
}

// Scene固有top-level値だけを小さなJSONへコピーして LoadData へ渡す。巨大ecsObjects配列は
// LoadData()へ渡す必要がなく、shared JSONをmutable化するための全体copyも不要。
void BaseScene::LoadSceneTopLevelData(const Json& json, const char* logTag)
{
	Json sceneData = Json::object();
	for (auto it = json.begin(); it != json.end(); ++it)
	{
		const std::string& key = it.key();
		if (key == "gameObjects" || key == "ecsObjects" || key == "ecsGameObjects" ||
			key == "environment" || key == "sceneEnvironment")
			continue;
		sceneData[key] = it.value();
	}
	try
	{
		LoadData(sceneData);
	}
	catch (const std::exception& e)
	{
		Debug::Logger::Instance().Error("BaseScene", "%s Scene LoadData skipped due to JSON error: %s", logTag, e.what());
	}
}

void BaseScene::LoadLegacyGameObjects(const Json& json)
{
	if (!json.contains("gameObjects") || !json["gameObjects"].is_array()) return;
	const auto& savedObjects = json["gameObjects"];
	m_gameObjects.reserve(m_gameObjects.size() + savedObjects.size());
	for (const auto& objJson : savedObjects)
	{
		if (!objJson.is_object()) continue;
		const std::string typeKey = objJson.value("type", "");
		std::shared_ptr<GameObject> obj = typeKey.empty() ? nullptr : GameObjectFactory::Get().Create(typeKey);
		if (!obj) obj = std::make_shared<GameObject>();

		// GameObject::LoadDataは既存API上mutable Json&を受け取る。
		// shared scene JSONはconstで保持しているため、Legacy GameObject分だけ
		// 小さな局所copyを作る。巨大ecsObjects全体のdeep-copyは行わない。
		Json mutableObjJson = objJson;
		obj->LoadData(mutableObjJson);
		obj->Init();
		m_gameObjects.push_back(obj);
	}
}

void BaseScene::LoadEcsObjects(const Json& ecsArray)
{
	EcsLoadPlan plan;
	CreateEcsEntitiesForLoad(ecsArray, plan);
	LoadEcsComponentGroups(plan, ecsArray.size() >= 32u);
	RemapLoadedEcsParents(plan);
}

// Entity を作り、Component を種類ごとのグループへ振り分ける (未登録の種類は後で解決する)。
void BaseScene::CreateEcsEntitiesForLoad(const Json& ecsArray, EcsLoadPlan& plan)
{
	// FactoryをComponentごとにmutex付きTryGetするのではなく、Scene Load開始時に
	// 一度だけSnapshot化する。さらにComponent typeごとにまとめてLoadすることで、
	// Storage切替・hash lookup・vector再確保をEntityごとに繰り返さない。
	const auto registeredEntries = ECS::ECSComponentFactory::Instance().List();
	plan.groups.reserve(registeredEntries.size());
	plan.groupIndex.reserve(registeredEntries.size() * 2u + 1u);
	for (const auto& registered : registeredEntries)
	{
		plan.groupIndex.emplace(registered.key, plan.groups.size());
		EcsLoadPlan::Group group;
		group.entry = registered;
		plan.groups.push_back(std::move(group));
	}

	plan.entityRemap.reserve(ecsArray.size() * 2u + 1u);
	plan.loadedEntities.reserve(ecsArray.size());
	m_ecs.ReserveEntities(ecsArray.size());
	m_ecsGameObjects.reserve(m_ecsGameObjects.size() + ecsArray.size());

	static const Json kEmptyObj = Json::object();
	for (const auto& objJson : ecsArray)
	{
		if (!objJson.is_object()) continue;

		// SetName()側でUTF-8正規化するため、ここでは二重Normalizeしない。
		std::string name;
		if (auto nameIt = objJson.find("name"); nameIt != objJson.end() && nameIt->is_string())
			name = nameIt->get_ref<const std::string&>();
		const ECS::Entity newEntity = CreateECSGameObject(name).Handle();
		m_ecs.SetEntityUpdateMask(newEntity, objJson.value("updateMask", ECS::SystemPhaseMask_All));
		plan.loadedEntities.push_back(newEntity);

		if (objJson.contains("entity") && objJson["entity"].is_object())
		{
			const auto& e = objJson["entity"];
			const uint32_t oldIdx = e.value("index", UINT32_MAX);
			if (oldIdx != UINT32_MAX)
			{
				plan.entityRemap[PackEntityKey(oldIdx, e.value("generation", 0u))] = newEntity;
			}
		}

		if (!objJson.contains("components") || !objJson["components"].is_array()) continue;
		for (const auto& compJson : objJson["components"])
		{
			if (!compJson.is_object()) continue;
			auto typeIt = compJson.find("type");
			if (typeIt == compJson.end() || !typeIt->is_string()) continue;
			const std::string& typeKey = typeIt->get_ref<const std::string&>();
			if (typeKey.empty()) continue;

			const Json* pData = &kEmptyObj;
			if (auto dataIt = compJson.find("data"); dataIt != compJson.end()) pData = &(*dataIt);

			auto groupIt = plan.groupIndex.find(typeKey);
			if (groupIt == plan.groupIndex.end())
			{
				m_pendingECSComponentLoads.push_back(PendingECSComponentLoad{ newEntity, typeKey, *pData });
				continue;
			}
			plan.groups[groupIt->second].items.push_back(EcsLoadPlan::Item{ newEntity, pData });
		}
	}
}

// Component を種類ごとにまとめて作る。logSlowGroups なら遅かった種類をログへ出す。
void BaseScene::LoadEcsComponentGroups(EcsLoadPlan& plan, bool logSlowGroups)
{
	// 全Entity indexと各Component数が分かった時点でStorageを一括確保する。
	// これによりTransform/Model/Collider等のStorageがEntity追加のたびに伸びるのを防ぐ。
	const size_t entityCapacity = m_ecs.EntityCapacity();
	for (auto& group : plan.groups)
	{
		if (!group.items.empty() && group.entry.reserve)
			group.entry.reserve(m_ecs, entityCapacity, group.items.size());
	}

	struct ComponentPerfRow
	{
		const std::string* key = nullptr;
		double ms = 0.0;
		size_t count = 0;
	};
	std::vector<ComponentPerfRow> componentPerf;
	componentPerf.reserve(plan.groups.size());
	for (auto& group : plan.groups)
	{
		if (group.items.empty()) continue;
		const auto groupBegin = std::chrono::steady_clock::now();
		for (const auto& item : group.items)
		{
			if (!m_ecs.IsAlive(item.entity)) continue;
			if (group.entry.create) group.entry.create(m_ecs, item.entity);
			if (group.entry.load && item.data) group.entry.load(m_ecs, item.entity, *item.data);
		}
		const double groupMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - groupBegin).count();
		componentPerf.push_back(ComponentPerfRow{ &group.entry.key, groupMs, group.items.size() });
	}
	if (!logSlowGroups) return;

	// 大量Entity Sceneで残っている真のボトルネックをログから即座に追えるよう、
	// 5ms以上のComponent groupだけ上位順で出す。通常Sceneではログを汚さない。
	std::sort(componentPerf.begin(), componentPerf.end(),
		[](const ComponentPerfRow& a, const ComponentPerfRow& b) { return a.ms > b.ms; });
	int emitted = 0;
	for (const auto& row : componentPerf)
	{
		if (row.ms < 5.0 || emitted >= 8) break;
		Debug::Logger::Instance().Info("SceneLoadComponentPerf", "type='%s' count=%zu load=%.2f ms", row.key->c_str(), row.count, row.ms);
		++emitted;
	}
}

// 保存時の親 Entity 番号を、読み込みで作った Entity へ付け直す。親が見つからなければ親子を解く。
void BaseScene::RemapLoadedEcsParents(const EcsLoadPlan& plan)
{
	for (const ECS::Entity e : plan.loadedEntities)
	{
		if (!m_ecs.IsAlive(e)) continue;
		if (auto* tr = m_ecs.Get<ECS::TransformComponent>(e)) RemapLoadedParent(*tr, plan.entityRemap);
	}
}

bool BaseScene::LoadJsonImpl(SaveLoad& io, const std::string* filename, bool clearGlobalPhysics)
{
	const auto loadBegin = std::chrono::steady_clock::now();
	if (filename) io.SetFilename(*filename);

	std::string effectiveFilename = io.GetFilename();
	if (!filename)
	{
		const std::string overrideFilename = ConsumeNextSceneJsonLoadFile_BaseScene();
		if (!overrideFilename.empty())
		{
			io.SetFilename(overrideFilename);
			effectiveFilename = overrideFilename;
		}
	}

	// Editorの明示Reloadは既存ECS/GPU資源を維持するin-place経路を優先する。
	// 通常の起動/Scene切替では、Visual Studio processをまたいで残る .scene.bin を先に使う。
	const bool canTryInPlace =
		clearGlobalPhysics &&
		SceneManager::Instance().GetCurrentScene() == this &&
		!EditorRuntimeState::IsPlayMode();

	// SetPreloadedJsonFile() で渡されたEditor Snapshotはディスク上のJSONではなく、
	// 「今この瞬間のEditor状態」そのもの。古い.scene.binを先に読むとSnapshotが捨てられ、
	// F5開始時にEntity位置/構成が元Sceneへ巻き戻るため、authoritative preload時はcacheを迂回する。
	// エディタの Play 中に F5 した時のSceneを読み直す（リトライなど）時は、F5 した時の状態を使う。
	std::shared_ptr<const Json> playSessionJson;
	if (clearGlobalPhysics && EditorRuntimeState::IsPlayMode())
	{
		std::lock_guard<std::mutex> lock(g_preloadedSceneJsonMutex);
		if (g_playSessionSceneJson && !effectiveFilename.empty() &&
			g_playSessionSceneJsonPath == NormalizeSceneJsonPath_BaseScene(effectiveFilename))
		{
			playSessionJson = g_playSessionSceneJson;
		}
	}
	if (playSessionJson) ClearPreloadedJsonFile(effectiveFilename);
	const bool hasAuthoritativePreloaded = playSessionJson || IsAuthoritativePreloadedSceneJson_BaseScene(effectiveFilename);
	if (!canTryInPlace && !hasAuthoritativePreloaded)
	{
		const auto compiled = SaveLoad::LoadSceneRuntimeCacheShared(effectiveFilename);
		const auto compiledReadEnd = std::chrono::steady_clock::now();
		if (compiled)
		{
			// Async loaderが旧JSON preloadを同時に用意していても、compiled runtime cacheが
			// authoritative source hashと一致しているなら不要。process-local保持も解放する。
			ClearPreloadedJsonFile(effectiveFilename);
			const bool pendingNormalScene =
				clearGlobalPhysics && SceneManager::Instance().GetCurrentScene() != this;

			if (g_incrementalSceneLoadRequested && pendingNormalScene)
			{
				// SceneManager already cleared the shared PhysicsWorld at the start of Switching.
				// Keep it intact here so colliders built across incremental frames survive the swap.
				const bool loaded = BeginIncrementalRuntimeLoad(compiled, false, false);
				io.EndLoad(Json::object());
				return loaded;
			}

			const bool loaded = ApplyCompiledSceneRuntimeCache(*compiled, clearGlobalPhysics, !pendingNormalScene);
			io.EndLoad(Json::object());
			const auto loadEnd = std::chrono::steady_clock::now();
			const double readMs = std::chrono::duration<double, std::milli>(compiledReadEnd - loadBegin).count();
			const double applyMs = std::chrono::duration<double, std::milli>(loadEnd - compiledReadEnd).count();
			const double totalMs = std::chrono::duration<double, std::milli>(loadEnd - loadBegin).count();
			if (totalMs >= 10.0)
			{
				Debug::Logger::Instance().Info(
					"SceneLoadPerf",
					"Scene runtime cache path='%s' cache-read=%.2f ms apply=%.2f ms total=%.2f ms entities=%zu components=%zu uniquePayloads=%zu",
					effectiveFilename.c_str(), readMs, applyMs, totalMs,
					compiled->entities.size(), compiled->componentRefCount, compiled->uniquePayloads.size());
			}
			return loaded;
		}
	}

	// Cache miss/stale: JSON is authoritative. This path also rebuilds .json.meta/.scene.bin,
	// so the next Visual Studio run enters the compiled path above.
	std::shared_ptr<const Json> sharedJson = playSessionJson ? playSessionJson : TryConsumePreloadedSceneJson_BaseScene(effectiveFilename);
	const bool usedPreloadedJson = static_cast<bool>(sharedJson);
	if (!sharedJson) sharedJson = SaveLoad::LoadJsonFileSharedCached(effectiveFilename);
	static const auto kEmptyJsonShared = std::make_shared<const Json>(Json::object());
	if (!sharedJson) sharedJson = kEmptyJsonShared;
	const Json& json = *sharedJson;
	const auto readEnd = std::chrono::steady_clock::now();

	bool loaded = false;
	bool usedInPlace = false;
	if (canTryInPlace)
	{
		usedInPlace = ApplySceneJsonSnapshotInPlace(json, true, true, false);
		loaded = usedInPlace;
	}
	if (!loaded)
	{
		const bool pendingNormalScene =
			clearGlobalPhysics && SceneManager::Instance().GetCurrentScene() != this;

		// The async loader rebuilds .scene.bin on a JSON cache miss. Retry that freshly generated
		// compiled cache here before falling back to a synchronous full JSON apply. This keeps an
		// Editor "Load Scene" responsive even when the sidecar did not exist before the request.
		if (g_incrementalSceneLoadRequested && pendingNormalScene && !hasAuthoritativePreloaded)
		{
			if (const auto refreshedCompiled = SaveLoad::LoadSceneRuntimeCacheShared(effectiveFilename))
			{
				ClearPreloadedJsonFile(effectiveFilename);
				loaded = BeginIncrementalRuntimeLoad(refreshedCompiled, false, false);
				io.EndLoad(Json::object());
				return loaded;
			}
		}

		loaded = ApplySceneJsonSnapshot(json, clearGlobalPhysics, !pendingNormalScene);
	}
	io.EndLoad(Json::object());

	const auto loadEnd = std::chrono::steady_clock::now();
	const double readMs = std::chrono::duration<double, std::milli>(readEnd - loadBegin).count();
	const double applyMs = std::chrono::duration<double, std::milli>(loadEnd - readEnd).count();
	const double totalMs = std::chrono::duration<double, std::milli>(loadEnd - loadBegin).count();
	if (totalMs >= 20.0)
	{
		Debug::Logger::Instance().Info(
			"SceneLoadPerf",
			"Scene JSON fallback path='%s' read=%.2f ms apply=%.2f ms total=%.2f ms mode=%s preload=%s; runtime cache refreshed for next process",
			effectiveFilename.c_str(), readMs, applyMs, totalMs,
			usedInPlace ? "in-place" : "rebuild",
			usedPreloadedJson ? "true" : "false");
	}
	return loaded;
}
