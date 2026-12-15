#pragma once

// シーン切り替えを速くするための先読み（ファイルキャッシュ・GPU/コライダーのウォームアップ・最近使ったアセットの記録）。

#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include <unordered_set>
#include <filesystem>
#include "Framework/Scene/SceneManager.h"
#include "Framework/Graphics/Geometry/Model.h"
#include "Framework/Asset/AssetMeta.h"
#include <atomic>
#include <mutex>
#include <deque>
#include <unordered_map>
#include <map>

namespace SceneLoading
{
	struct ColdGpuWarmupEntry
	{
		std::string path;
		std::unordered_set<std::string> scenes;
	};


	inline std::mutex g_coldGpuWarmupMutex;

	inline std::deque<std::string> g_coldGpuWarmupQueue;

	inline std::unordered_map<std::string, ColdGpuWarmupEntry> g_coldGpuWarmupEntries;

	inline std::unordered_set<std::string> g_coldGpuWarmupLoaded;

	inline std::unordered_map<std::string, size_t> g_coldGpuWarmupScenePending;

	inline std::unordered_map<std::string, UINT64> g_coldGpuWarmupSceneFence;

	// Background persistent-cache generation must yield while a visible transition is moving.
	// Otherwise a cold model/texture import can contend for CPU/disk/cache locks and make Iris
	// appear frozen even though the actual Scene JSON load is already fast.

	inline std::atomic<bool> g_pauseAssetWarmupForVisibleTransition{ false };



	std::string NormalizeSceneWarmupPath(std::string path);


	std::vector<std::string> PrioritizeSceneWarmupPaths(std::vector<std::string> paths);


	std::vector<std::string> PrioritizeCompiledSceneWarmupPaths(const SceneRuntimeCache& cache);


	void RegisterStartupPrefetchScenePath(const std::string& scenePath);


	bool IsStartupPrefetchScenePath(const std::string& scenePath);


	void EnqueueSceneGpuWarmupModels(const std::string& scenePath, const std::vector<std::string>& paths);


	bool IsSceneGpuWarmupReady(const std::string& scenePath);


	float GetSceneGpuWarmupProgress(const std::string& scenePath);


	std::shared_ptr<const Json> LoadSceneJsonFast(const std::string& jsonPath);


	void CollectSceneAssetPaths(const Json& value, std::unordered_set<std::string>& out);


	std::string LoadRecentSceneRuntimePath();


	void StoreRecentSceneAssetManifest(const std::unordered_set<std::string>& uniquePaths);


	std::vector<std::string> LoadRecentSceneAssetManifest();


	void WarmAssetPathsBlocking(const std::vector<std::string>& paths);



	bool IsAssetCpuWarmReadyNonBlocking(const std::string& pathText);


	std::vector<std::string> LoadStartupPrefetchScenePaths();


	void StartAssetPathFileCacheWarmup(std::vector<std::string> requestedPaths);

}
