#include "Framework/Scene/Loading/SceneAssetWarmup.h"
#include "Framework/Core/ExceptionDiagnostics.h"

#include <condition_variable>
#include <cstdarg>
#include <deque>
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Debug/CpuScopeProfiler.h"
#include "Framework/Core/Logger.h"
#include "Framework/Core/JobSystem.h"
#include "Framework/Runtime/RuntimePlainFogSettings.h"
#include "Framework/Runtime/RuntimeShadowQuery.h"
#include "Framework/Asset/AssetMeta.h"
#include "Framework/Scene/Loading/SceneTransitionIris.h"

namespace SceneLoading
{
	namespace
	{
	std::unordered_map<std::string, size_t> g_coldGpuWarmupSceneTotal;
	std::unordered_set<std::string> g_coldGpuWarmupSceneDiscovered;
	std::unordered_set<std::string> g_startupPrefetchScenePaths;
	}

	std::string NormalizeSceneWarmupPath(std::string path)
	{
		for (char& c : path) if (c == '\\') c = '/';
	#if defined(_WIN32)
		for (char& c : path)
		{
			const unsigned char u = static_cast<unsigned char>(c);
			if (u >= 'A' && u <= 'Z') c = static_cast<char>(u - 'A' + 'a');
		}
	#endif
		return path;
	}
	namespace
	{

	bool IsGpuWarmupModelPath(const std::string& pathText)
	{
		std::filesystem::path p = Win32PathUtils::Utf8ToFsPath(pathText);
		std::string ext = p.extension().string();
		for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		return ext == ".gltf" || ext == ".glb";
	}

	int SceneWarmupPathPriority(const std::string& pathText)
	{
		std::filesystem::path p = Win32PathUtils::Utf8ToFsPath(pathText);
		std::string ext = p.extension().string();
		for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		if (ext == ".gltf" || ext == ".glb") return 0;
		if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".dds" || ext == ".tga" || ext == ".bmp" || ext == ".tif" || ext == ".tiff") return 1;
		if (ext == ".bin") return 2;
		if (ext == ".ttf" || ext == ".ttc" || ext == ".otf") return 3;
		if (ext == ".hdr" || ext == ".exr") return 5;
		return 4;
	}
	}

	std::vector<std::string> PrioritizeSceneWarmupPaths(std::vector<std::string> paths)
	{
		std::stable_sort(paths.begin(), paths.end(), [](const std::string& a, const std::string& b)
		{
			return SceneWarmupPathPriority(a) < SceneWarmupPathPriority(b);
		});
		return paths;
	}
	std::vector<std::string> PrioritizeCompiledSceneWarmupPaths(const SceneRuntimeCache& cache)
	{
		// .scene.bin already contains the entity/component layout. Use it to identify only the
		// models required for the first controllable frame, without reopening/parsing source JSON.
		// Ground terrain models go first; the remaining dependency list
		// keeps the normal model->texture->buffer->other ordering.
		std::unordered_set<std::string> criticalModels;
		constexpr std::uint32_t kGroundTypeBit = 1u << 1; // Physics::CollisionType::Ground
		constexpr int kTriMeshShapeType = 6;

		for (const SceneRuntimeEntity& entity : cache.entities)
		{
			std::string modelPath;
			bool hasGroundTriMesh = false;

			for (const SceneRuntimeComponentRef& ref : entity.components)
			{
				if (ref.typeIndex >= cache.componentTypes.size() || ref.payloadIndex >= cache.uniquePayloads.size()) continue;
				const std::string& type = cache.componentTypes[ref.typeIndex];
				const Json& payload = cache.uniquePayloads[ref.payloadIndex];
				if (!payload.is_object()) continue;

				if (type == "cmp_ModelRenderer")
				{
					modelPath = payload.value("path", std::string{});
				}
				else if (type == "cmp_Collider" && payload.value("enabled", true))
				{
					const std::uint32_t typeMask = payload.value("typeMask", 0xffffffffu);
					int shapeType = -1;
					if (auto it = payload.find("shape"); it != payload.end() && it->is_object())
						shapeType = it->value("type", -1);
					hasGroundTriMesh = hasGroundTriMesh || ((typeMask & kGroundTypeBit) != 0u && shapeType == kTriMeshShapeType);
				}
			}

			if (!modelPath.empty() && hasGroundTriMesh)
				criticalModels.insert(NormalizeSceneWarmupPath(modelPath));
		}

		auto paths = PrioritizeSceneWarmupPaths(cache.assetPaths);
		std::stable_partition(paths.begin(), paths.end(), [&](const std::string& path)
		{
			return criticalModels.find(NormalizeSceneWarmupPath(path)) != criticalModels.end();
		});
		return paths;
	}
	void RegisterStartupPrefetchScenePath(const std::string& scenePath)
	{
		if (scenePath.empty()) return;
		std::lock_guard<std::mutex> lock(g_coldGpuWarmupMutex);
		g_startupPrefetchScenePaths.insert(NormalizeSceneWarmupPath(scenePath));
	}
	bool IsStartupPrefetchScenePath(const std::string& scenePath)
	{
		if (scenePath.empty()) return false;
		std::lock_guard<std::mutex> lock(g_coldGpuWarmupMutex);
		return g_startupPrefetchScenePaths.find(NormalizeSceneWarmupPath(scenePath)) != g_startupPrefetchScenePaths.end();
	}
	void EnqueueSceneGpuWarmupModels(const std::string& scenePath, const std::vector<std::string>& paths)
	{
		if (scenePath.empty()) return;
		const std::string sceneKey = NormalizeSceneWarmupPath(scenePath);
		std::lock_guard<std::mutex> lock(g_coldGpuWarmupMutex);
		g_coldGpuWarmupSceneDiscovered.insert(sceneKey);
		auto& pending = g_coldGpuWarmupScenePending[sceneKey];
		for (const std::string& rawPath : paths)
		{
			if (!IsGpuWarmupModelPath(rawPath)) continue;
			const std::string pathKey = NormalizeSceneWarmupPath(rawPath);
			if (g_coldGpuWarmupLoaded.find(pathKey) != g_coldGpuWarmupLoaded.end()) continue;
			auto [it, inserted] = g_coldGpuWarmupEntries.emplace(pathKey, ColdGpuWarmupEntry{ rawPath, {} });
			if (it->second.scenes.emplace(sceneKey).second) { ++pending; ++g_coldGpuWarmupSceneTotal[sceneKey]; }
			if (inserted) g_coldGpuWarmupQueue.push_back(pathKey);
		}
	}
	bool IsSceneGpuWarmupReady(const std::string& scenePath)
	{
		const std::string sceneKey = NormalizeSceneWarmupPath(scenePath);
		UINT64 fence = 0;
		{
			std::lock_guard<std::mutex> lock(g_coldGpuWarmupMutex);
			if (g_coldGpuWarmupSceneDiscovered.find(sceneKey) == g_coldGpuWarmupSceneDiscovered.end()) return false;
			auto pending = g_coldGpuWarmupScenePending.find(sceneKey);
			if (pending != g_coldGpuWarmupScenePending.end() && pending->second != 0u) return false;
			auto fenceIt = g_coldGpuWarmupSceneFence.find(sceneKey);
			if (fenceIt != g_coldGpuWarmupSceneFence.end()) fence = fenceIt->second;
		}
		return fence == 0 || Dx12Device::Instance().GetCompletedUploadFenceValue() >= fence;
	}
	float GetSceneGpuWarmupProgress(const std::string& scenePath)
	{
		const std::string sceneKey = NormalizeSceneWarmupPath(scenePath);
		std::lock_guard<std::mutex> lock(g_coldGpuWarmupMutex);
		if (g_coldGpuWarmupSceneDiscovered.find(sceneKey) == g_coldGpuWarmupSceneDiscovered.end()) return 0.0f;
		size_t pending = 0;
		auto pendingIt = g_coldGpuWarmupScenePending.find(sceneKey);
		if (pendingIt != g_coldGpuWarmupScenePending.end()) pending = pendingIt->second;
		size_t total = 0;
		auto totalIt = g_coldGpuWarmupSceneTotal.find(sceneKey);
		if (totalIt != g_coldGpuWarmupSceneTotal.end()) total = totalIt->second;
		if (total == 0) return 1.0f;
		return std::clamp(1.0f - static_cast<float>(pending) / static_cast<float>(total), 0.0f, 1.0f);
	}
	std::shared_ptr<const Json> LoadSceneJsonFast(const std::string& jsonPath)
	{
		// Parsed Scene JSON itself is process-cached. The async future and BaseScene share the
		// same immutable object, so repeat transitions do not parse or deep-copy multi-MB JSON.
		return SaveLoad::LoadJsonFileSharedCached(jsonPath);
	}
	namespace
	{

	std::filesystem::path MakeUtf8Path(const std::string& text)
	{
		// C++20: filesystem::path accepts UTF-8 through std::u8string.
		// Copy the bytes explicitly so Japanese asset/scene paths remain UTF-8.
		std::u8string utf8;
		utf8.reserve(text.size());
		for (const unsigned char ch : text)
		{
			utf8.push_back(static_cast<char8_t>(ch));
		}
		return std::filesystem::path(utf8);
	}

	bool LooksLikeSceneAssetPath(const std::string& value)
	{
		if (value.size() < 5 || value.size() > 1024) return false;
		std::filesystem::path p = MakeUtf8Path(value);
		std::string ext = p.extension().string();
		for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		static const std::unordered_set<std::string> kWarmExtensions =
		{
			".gltf", ".glb", ".fbx", ".obj", ".bin", ".png", ".jpg", ".jpeg", ".dds", ".tga",
			".bmp", ".hdr", ".exr", ".tif", ".tiff", ".efkefc", ".efk", ".efkproj",
			".wav", ".xwb", ".ogg", ".mp3", ".flac", ".wma",
			".ttf", ".ttc", ".otf"
		};
		return kWarmExtensions.find(ext) != kWarmExtensions.end();
	}
	}

	void CollectSceneAssetPaths(const Json& value, std::unordered_set<std::string>& out)
	{
		// Large NodeGraph/terrain JSON can be deeply nested. Keep traversal state on the heap
		// instead of growing the C++ call stack during cold-start asset discovery.
		std::vector<const Json*> work;
		work.reserve(256);
		work.push_back(&value);
		while (!work.empty())
		{
			const Json* current = work.back();
			work.pop_back();
			if (!current) continue;
			if (current->is_string())
			{
				const std::string& path = current->get_ref<const std::string&>();
				if (LooksLikeSceneAssetPath(path)) out.insert(path);
				continue;
			}
			if (current->is_array())
			{
				for (const Json& child : *current) work.push_back(&child);
				continue;
			}
			if (current->is_object())
			{
				for (auto it = current->begin(); it != current->end(); ++it) work.push_back(&it.value());
			}
		}
	}
	namespace
	{

	AssetMeta::AssetType GuessWarmupAssetType(const std::filesystem::path& path)
	{
		return AssetMeta::GuessAssetType(path);
	}

	std::filesystem::path RecentSceneRuntimeManifestPath()
	{
		return std::filesystem::path("AssetCache") / "StartupWarmup" / "RecentSceneRuntime.txt";
	}
	}

	std::string LoadRecentSceneRuntimePath()
	{
		std::ifstream in(RecentSceneRuntimeManifestPath(), std::ios::binary);
		if (!in.is_open()) return {};
		std::string path((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
		while (!path.empty() && (path.back() == '\r' || path.back() == '\n')) path.pop_back();
		if (path.size() > 2048u) return {};
		return path;
	}
	namespace
	{

	std::filesystem::path RecentSceneAssetManifestPath()
	{
		return std::filesystem::path("AssetCache") / "StartupWarmup" / "RecentSceneAssets.txt";
	}
	}

	void StoreRecentSceneAssetManifest(const std::unordered_set<std::string>& uniquePaths)
	{
		if (uniquePaths.empty()) return;
		static std::mutex manifestMutex;
		std::lock_guard<std::mutex> lock(manifestMutex);

		const auto path = RecentSceneAssetManifestPath();
		std::error_code ec;
		std::filesystem::create_directories(path.parent_path(), ec);
		if (ec) return;
		auto tmp = path;
		tmp += ".tmp";
		std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
		if (!out.is_open()) return;

		std::vector<std::string> sorted(uniquePaths.begin(), uniquePaths.end());
		std::sort(sorted.begin(), sorted.end());
		constexpr std::size_t kMaxManifestEntries = 4096u;
		std::size_t written = 0;
		for (const std::string& value : sorted)
		{
			if (written >= kMaxManifestEntries) break;
			if (value.empty() || value.size() > 2048u || value.find('\n') != std::string::npos || value.find('\r') != std::string::npos) continue;
			out.write(value.data(), static_cast<std::streamsize>(value.size()));
			out.put('\n');
			++written;
		}
		out.flush();
		if (!out.good())
		{
			out.close();
			std::filesystem::remove(tmp, ec);
			return;
		}
		out.close();
		std::filesystem::remove(path, ec);
		ec.clear();
		std::filesystem::rename(tmp, path, ec);
		if (ec) std::filesystem::remove(tmp, ec);
	}
	std::vector<std::string> LoadRecentSceneAssetManifest()
	{
		std::vector<std::string> paths;
		std::ifstream in(RecentSceneAssetManifestPath(), std::ios::binary);
		if (!in.is_open()) return paths;
		std::string line;
		constexpr std::size_t kMaxManifestEntries = 4096u;
		while (paths.size() < kMaxManifestEntries && std::getline(in, line))
		{
			if (!line.empty() && line.back() == '\r') line.pop_back();
			if (!line.empty() && line.size() <= 2048u) paths.push_back(std::move(line));
		}
		return paths;
	}
	namespace
	{


	struct AssetWarmSlot
	{
		bool working = true;
		bool done = false;
		std::condition_variable ready;
	};

	std::mutex g_assetWarmSlotMutex;
	std::unordered_map<std::string, std::shared_ptr<AssetWarmSlot>> g_assetWarmSlots;

	std::string MakeAssetWarmKey(const std::filesystem::path& path)
	{
		std::string key = Win32PathUtils::FsPathToUtf8Generic(path.lexically_normal());
	#if defined(_WIN32)
		for (char& c : key)
		{
			const unsigned char u = static_cast<unsigned char>(c);
			if (u >= 'A' && u <= 'Z') c = static_cast<char>(u - 'A' + 'a');
		}
	#endif
		std::error_code ec;
		const auto bytes = std::filesystem::file_size(path, ec);
		const std::uint64_t size64 = ec ? 0ull : static_cast<std::uint64_t>(bytes);
		ec.clear();
		const auto wt = std::filesystem::last_write_time(path, ec);
		const std::int64_t stamp = ec ? 0ll : static_cast<std::int64_t>(wt.time_since_epoch().count());
		key += '#';
		key += std::to_string(size64);
		key += '#';
		key += std::to_string(stamp);
		return key;
	}

	void WarmFileIntoOsCache(const std::filesystem::path& path, std::uint64_t maxBytes = 32ull * 1024ull * 1024ull)
	{
		std::error_code ec;
		const auto size = std::filesystem::file_size(path, ec);
		if (ec || size == 0 || static_cast<std::uint64_t>(size) > maxBytes) return;
		std::ifstream file(path, std::ios::binary);
		if (!file.is_open()) return;
		std::vector<char> buffer(512u * 1024u);
		std::uint64_t readTotal = 0;
		while (file && readTotal < static_cast<std::uint64_t>(size))
		{
			const std::uint64_t remain = static_cast<std::uint64_t>(size) - readTotal;
			const std::streamsize request = static_cast<std::streamsize>((std::min)(remain, static_cast<std::uint64_t>(buffer.size())));
			file.read(buffer.data(), request);
			const std::streamsize got = file.gcount();
			if (got <= 0) break;
			readTotal += static_cast<std::uint64_t>(got);
		}
	}


	std::vector<std::filesystem::path> DiscoverGltfFileDependencies(const std::filesystem::path& gltfPath)
	{
		std::vector<std::filesystem::path> out;
		std::ifstream in(gltfPath, std::ios::binary);
		if (!in.is_open()) return out;
		try
		{
			Json root;
			in >> root;
			const std::filesystem::path base = gltfPath.parent_path();
			auto collectUris = [&](const char* key)
			{
				auto it = root.find(key);
				if (it == root.end() || !it->is_array()) return;
				for (const auto& item : *it)
				{
					if (!item.is_object()) continue;
					const std::string uri = item.value("uri", std::string{});
					if (uri.empty() || uri.rfind("data:", 0) == 0) continue;
					std::filesystem::path dep = Win32PathUtils::Utf8ToFsPath(uri);
					if (dep.is_relative()) dep = base / dep;
					out.push_back(dep.lexically_normal());
				}
			};
			collectUris("buffers");
			collectUris("images");
		}
		catch (...) { Debug::LogCaughtExceptionNoThrow("SceneLoading", "glTF依存アセット列挙"); }
		return out;
	}

	void WarmOneAssetPathBlocking(const std::string& pathText)
	{
		if (pathText.empty()) return;
		std::string resolvedText = Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(pathText.c_str());
		if (resolvedText.empty()) resolvedText = pathText;
		const std::filesystem::path p = Win32PathUtils::Utf8ToFsPath(resolvedText).lexically_normal();
		const std::string warmKey = MakeAssetWarmKey(p);

		std::shared_ptr<AssetWarmSlot> slot;
		bool owner = false;
		{
			std::unique_lock<std::mutex> lock(g_assetWarmSlotMutex);
			auto it = g_assetWarmSlots.find(warmKey);
			if (it == g_assetWarmSlots.end())
			{
				slot = std::make_shared<AssetWarmSlot>();
				g_assetWarmSlots.emplace(warmKey, slot);
				owner = true;
			}
			else
			{
				slot = it->second;
				if (slot->done) return;
				slot->ready.wait(lock, [&slot] { return slot->done; });
				return;
			}
		}

		if (!owner) return;
		try
		{
			std::string ext = p.extension().string();
			for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

			if (ext == ".gltf" || ext == ".glb")
			{
				// Use the persistent model CPU cache when present. More importantly, follow the
				// model's recorded .meta dependencies here so textures are converted to DDS before
				// the main thread creates cmp_ModelRenderer. The old warmup stopped at the .gltf.
				const bool modelCpuReady = ModelData::PrimePersistentCpuCache(resolvedText);
				auto dependencies = AssetMeta::GetRecordedDependencies(p);
				// Fresh copies may have only the binary-buffer dependency recorded in <model>.meta.
				// Merge the lightweight glTF URI table as well so image DDS conversion always happens
				// on the async worker before Scene creation.
				if (ext == ".gltf")
				{
					const auto discovered = DiscoverGltfFileDependencies(p);
					std::unordered_set<std::string> depKeys;
					for (const auto& dep : dependencies) depKeys.insert(Win32PathUtils::FsPathToUtf8Generic(dep.lexically_normal()));
					for (const auto& dep : discovered)
					{
						const std::string key = Win32PathUtils::FsPathToUtf8Generic(dep.lexically_normal());
						if (depKeys.emplace(key).second) dependencies.push_back(dep);
					}
				}
				for (const auto& dep : dependencies)
				{
					const std::string depText = Win32PathUtils::FsPathToUtf8Generic(dep);
					if (!depText.empty()) WarmOneAssetPathBlocking(depText);
				}
				if (!modelCpuReady)
				{
					// No GPU work on this worker. Keep source/buffer pages hot so the unavoidable
					// first import is still cheaper and never competes with cold disk I/O.
					WarmFileIntoOsCache(p);
					if (ext == ".gltf")
					{
						std::filesystem::path likelyBin = p;
						likelyBin.replace_extension(L".bin");
						std::error_code existsEc;
						if (std::filesystem::is_regular_file(likelyBin, existsEc) && !existsEc) WarmFileIntoOsCache(likelyBin);
					}
				}
			}
			else
			{
				const auto metaType = GuessWarmupAssetType(p);
				if (metaType == AssetMeta::AssetType::Texture)
				{
					if (!Texture::PrimePersistentCache(resolvedText, Texture::ColorSpace::Auto)) WarmFileIntoOsCache(p);
				}
				else if (metaType == AssetMeta::AssetType::Sound)
				{
					std::string cacheExt = p.extension().string();
					if (cacheExt.empty()) cacheExt = ".wav";
					auto soundCache = AssetMeta::EnsureSourceCopyCache(
						p, metaType, "source-copy", 1u,
						std::filesystem::path("AssetCache") / "SoundCache", cacheExt, "runtime");
					if (!soundCache.valid) WarmFileIntoOsCache(p);
				}
				else if (metaType == AssetMeta::AssetType::Font)
				{
					auto fontCache = AssetMeta::EnsureSourceCopyCache(
						p, metaType, "font-binary", 1u,
						std::filesystem::path("AssetCache") / "FontCache", ".fontbin", "runtime");
					if (!fontCache.valid) WarmFileIntoOsCache(p);
				}
				else
				{
					if (metaType != AssetMeta::AssetType::Other) AssetMeta::EnsureMeta(p, metaType);
					WarmFileIntoOsCache(p);
				}
			}
		}
		catch (...) { Debug::LogCaughtExceptionNoThrow("SceneLoading", "アセット先読み処理"); }

		{
			std::lock_guard<std::mutex> lock(g_assetWarmSlotMutex);
			slot->working = false;
			slot->done = true;
		}
		slot->ready.notify_all();
	}
	}

	void WarmAssetPathsBlocking(const std::vector<std::string>& paths)
	{
		for (const std::string& path : paths)
		{
			// Keep cache warmup opportunistic. During FadeOut/FadeIn the render thread owns the
			// frame budget; resume this worker once the screen is fully covered or the transition ends.
			while (g_pauseAssetWarmupForVisibleTransition.load(std::memory_order_relaxed)
				&& !JobSystem::Instance().IsBackgroundStopRequested())
			{
				::Sleep(1);
			}
			if (JobSystem::Instance().IsBackgroundStopRequested()) return;
			WarmOneAssetPathBlocking(path);
		}
	}
	bool IsAssetCpuWarmReadyNonBlocking(const std::string& pathText)
	{
		if (pathText.empty()) return false;
		std::string resolvedText = Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(pathText.c_str());
		if (resolvedText.empty()) resolvedText = pathText;
		const std::filesystem::path p = Win32PathUtils::Utf8ToFsPath(resolvedText).lexically_normal();
		const std::string warmKey = MakeAssetWarmKey(p);
		std::lock_guard<std::mutex> lock(g_assetWarmSlotMutex);
		auto it = g_assetWarmSlots.find(warmKey);
		return it != g_assetWarmSlots.end() && it->second && it->second->done;
	}
	std::vector<std::string> LoadStartupPrefetchScenePaths()
	{
		std::vector<std::string> scenes;
		const std::filesystem::path configPath = std::filesystem::path("Data") / "Runtime" / "StartupScenePrefetch.json";
		std::ifstream in(configPath, std::ios::binary);
		if (!in.is_open()) return scenes;
		try
		{
			Json root;
			in >> root;
			auto it = root.find("scenes");
			if (it == root.end() || !it->is_array()) return scenes;
			for (const auto& value : *it)
			{
				if (!value.is_string()) continue;
				std::string scene = value.get<std::string>();
				if (!scene.empty() && scene.size() <= 2048u) scenes.push_back(std::move(scene));
			}
		}
		catch (...) { Debug::LogCaughtExceptionNoThrow("SceneLoading", "シーン一覧先読み"); }
		return scenes;
	}
	void StartAssetPathFileCacheWarmup(std::vector<std::string> requestedPaths)
	{
		if (requestedPaths.empty()) return;
		// Persistent import may touch large glTF/bin/texture files. Low priority runs in background
		// mode so this optional warmup does not steal disk/memory priority from the Iris render thread.
		(void)JobSystem::Instance().RunBackground("AssetFileCacheWarmup", BackgroundPriority::Low,
			[paths = std::move(requestedPaths)]()
		{
			WarmAssetPathsBlocking(paths);
		});
	}
	namespace
	{

	void StartSceneFileCacheWarmup(const Json& json)
	{
		// GPU/AssetsDX12へ触れず、Scene JSONが直接参照するファイルだけをOS file cacheへ先読みする。
		// 実際のModel/Texture生成は従来通りMain Threadなのでthread-safetyを崩さない。
		std::unordered_set<std::string> uniquePaths;
		CollectSceneAssetPaths(json, uniquePaths);
		if (uniquePaths.empty()) return;
		StoreRecentSceneAssetManifest(uniquePaths);
		StartAssetPathFileCacheWarmup(std::vector<std::string>(uniquePaths.begin(), uniquePaths.end()));
	}
	}
}
