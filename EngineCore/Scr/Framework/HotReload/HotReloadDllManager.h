#pragma once

#include <string>
#include <cstdint>
#include <cstddef>
#include <mutex>
#include <atomic>

#include "Framework/Core/EngineCoreAPI.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"
#include "Framework/Scene/SceneId.h"

class BaseScene;

namespace HotReload
{
	class ENGINECORE_API DllManager
	{
	public:
		static DllManager& Instance();

		DllManager() = default;
		~DllManager();

		DllManager(const DllManager&) = delete;
		DllManager& operator=(const DllManager&) = delete;

		bool Load(const std::wstring& dllPath, BaseScene* sceneForStateReload = nullptr);
		bool Reload(BaseScene* sceneForStateReload = nullptr);
		bool ReloadIfChanged(BaseScene* sceneForStateReload = nullptr);

		// ImGui 内ビルド完了時に、DLL ファイルのタイムスタンプだけを
		// 「確認済み」にする。
		// これを行わないと、成功後に自動再読込OFFでも
		// RuntimeUpdate の ReloadIfChanged() が直後に反応して、
		// ビルドボタンを押しただけで Scene 破棄/Load が走って固まる。
		bool AcknowledgeSourceTimestamp();

		void Unload(BaseScene* sceneForStateReload = nullptr);

		// ImGui のビルド/リビルド用。
		// 現在シーン内の DLL 型 GameObject / ECS / Scene を先に退避・破棄してから
		// DLL を外すことで、FreeLibrary 後に解放済みコードへ飛ぶ事故を防ぐ。
		bool UnloadForBuild(BaseScene* sceneForStateReload = nullptr);

		bool IsLoaded() const { return m_module != nullptr; }

		void Tick(BaseScene* scene, float dt);
		size_t GetCommandCount() const;
		std::string GetCommandLabel(size_t filteredIndex) const;
		bool RunCommand(size_t filteredIndex, BaseScene* scene);
		size_t GetTickCallbackCount() const;
		const std::wstring& GetSourcePath() const { return m_sourcePath; }
		const std::wstring& GetLoadedCopyPath() const { return m_loadedCopyPath; }
		uint64_t GetOwnerId() const { return m_ownerId; }
		const std::string& GetLastError() const { return m_lastError; }
		const char* GetPluginName() const { return m_pluginName.empty() ? "" : m_pluginName.c_str(); }

		void ResetLastError() { m_lastError.clear(); }

		bool GetPreserveSceneSnapshotOnReload() const { return m_preserveSceneSnapshotOnReload; }
		void SetPreserveSceneSnapshotOnReload(bool enabled) { m_preserveSceneSnapshotOnReload = enabled; }

		void AddLogLine(const char* utf8Line);
		void AddLogLine(const std::string& utf8Line);
		void AddLogRaw(const char* utf8Text, size_t len = 0);
		void ClearLog();
		std::string GetLogTextCopy() const;
		uint64_t GetLogVersion() const;

	private:
		bool LoadInternal(const std::wstring& dllPath, BaseScene* sceneForStateReload);
		// LoadInternal の段階。
		void ClearOwnedSceneRestore();
		void BuildHostContext();
		bool LoadPluginModuleCopy(const std::wstring& srcPath, std::wstring& outCopyPathW, void*& outModule, const PluginApi*& outApi);
		BaseScene* RestoreSceneAfterSuccessfulLoad(BaseScene* sceneForStateReload, bool hadSnapshot);
		void UnloadInternal(bool willReload, BaseScene* sceneForStateReload);

		bool PrepareSceneForReload(BaseScene* scene);
		void RestoreSceneAfterReload(BaseScene* scene, bool hadSnapshot);

		void UnregisterOwner();
		void RebuildScenePipelines(BaseScene* scene);
		bool UpdateSourceTimestamp();
		void ResetAutoReloadWatch();
		void TrimLogLocked();
		void SetError(const std::string& msg) { m_lastError = msg; }

	private:
		std::wstring m_sourcePath;
		std::wstring m_loadedCopyPath;
		void* m_module = nullptr;

		const PluginApi* m_pluginApi = nullptr;
		HostContext m_hostContext{};

		uint64_t m_ownerId = 0;
		std::string m_pluginName;
		std::string m_lastError;
		uint64_t m_sourceWriteStamp = 0;
		uint64_t m_pendingSourceWriteStamp = 0;
		uint64_t m_pendingChangeDetectedTickMs = 0;
		uint64_t m_lastAutoReloadAttemptTickMs = 0;
		// DLL 変更検出からリロード開始までの待機時間。ビルド中の中途半端なファイルを拾わないための猶予。
		static constexpr uint32_t kDefaultAutoReloadDebounceMs = 350;
		// リロード失敗後の再試行間隔。DLL がまだロック中の場合などを想定。
		static constexpr uint32_t kDefaultAutoReloadRetryIntervalMs = 250;

		uint32_t m_autoReloadDebounceMs = kDefaultAutoReloadDebounceMs;
		uint32_t m_autoReloadRetryIntervalMs = kDefaultAutoReloadRetryIntervalMs;

		mutable std::mutex m_logMutex;
		std::string m_logText;
		std::atomic<uint64_t> m_logVersion{ 0 };
		std::atomic<bool> m_operationInProgress{ false };

		bool m_preserveSceneSnapshotOnReload = true;

		bool m_restoreOwnedSceneAfterReload = false;
		bool m_restoreOwnedSceneJsonAfterReload = false;
		SceneId m_restoreOwnedSceneId = kDefaultSceneId;
		// DLLの作り直し前に開いていたJSON。SceneIdだけで戻すと既定のJSON（<既定シーン>.json など）に戻ってしまう。
		std::string m_restoreOwnedSceneJsonPath;

		bool m_hasPreparedReloadSnapshot = false;
		BaseScene* m_preparedReloadScene = nullptr;
	};
}
