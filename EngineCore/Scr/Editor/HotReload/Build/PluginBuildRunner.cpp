#include "Editor/HotReload/Build/PluginBuildRunner.h"

#include "Editor/HotReload/HotReloadEditorCommon.h"
#include "Editor/HotReload/HotReloadEditorSettings.h"
#include "Editor/HotReload/HotReloadOperationQueue.h"
#include "Editor/HotReload/Generator/SourceGenerator.h"
#include "Editor/HotReload/VisualStudio/VsProjectFile.h"
#include "Editor/HotReload/Generator/GeneratorPaths.h"
#include "Editor/HotReload/Generator/SourceTemplates.h"
#include "Editor/HotReload/Generator/ManagedSources.h"
#include "Editor/HotReload/VisualStudio/VsDteAutomation.h"
#include "Editor/HotReload/ShellOpen.h"
#include "Framework/Core/ProjectSettingsBridge.h"

namespace HotReloadTools
{
	PluginBuildTaskState& PluginBuildTask()
	{
		static PluginBuildTaskState s;
		return s;
	}
	uint64_t MakeHotReloadBuildStamp()
	{
		static std::atomic<uint64_t> s_counter{ 0 };
		const uint64_t tick = static_cast<uint64_t>(::GetTickCount64());
		const uint64_t seq = s_counter.fetch_add(1, std::memory_order_relaxed);
		return (tick << 8) ^ (seq & kBuildStampSequenceMask);
	}
	bool TryConvertBytesToUtf8(std::string& outUtf8, const char* bytes, int len, UINT codePage, DWORD flags)
	{
		outUtf8.clear();
		if (!bytes || len <= 0) return true;
		const int wlen = ::MultiByteToWideChar(codePage, flags, bytes, len, nullptr, 0);
		if (wlen <= 0) return false;
		std::wstring w(static_cast<size_t>(wlen), L'\0');
		if (::MultiByteToWideChar(codePage, flags, bytes, len, w.data(), wlen) != wlen) return false;
		const int u8len = ::WideCharToMultiByte(CP_UTF8, 0, w.data(), wlen, nullptr, 0, nullptr, nullptr);
		if (u8len <= 0) return false;
		outUtf8.resize(static_cast<size_t>(u8len));
		if (::WideCharToMultiByte(CP_UTF8, 0, w.data(), wlen, outUtf8.data(), u8len, nullptr, nullptr) != u8len) return false;
		return true;
	}
	namespace
	{

	void AppendProcessBytesAsUtf8(HotReload::DllManager& hr, std::string& pending, const char* bytes, size_t len)
	{
		if (!bytes || len == 0) return;
		pending.append(bytes, bytes + len);
		if (pending.empty()) return;

		// まずUTF-8として解釈する。
		std::string out;
		if (TryConvertBytesToUtf8(out, pending.data(), static_cast<int>(pending.size()), CP_UTF8, MB_ERR_INVALID_CHARS))
		{
			// すでにUTF-8なので二重変換せず、そのまま追加する。
			hr.AddLogRaw(pending.data(), pending.size());
			pending.clear();
			return;
		}

		// 次にシステムコードページ（日本語WindowsではCP932）からUTF-8へ変換する。
		if (TryConvertBytesToUtf8(out, pending.data(), static_cast<int>(pending.size()), CP_ACP, MB_ERR_INVALID_CHARS))
		{
			hr.AddLogRaw(out.data(), out.size());
			pending.clear();
			return;
		}

		// マルチバイト文字が読み取り境界で分断された可能性があるため、変換できる最長の先頭部分だけ処理する。
		const size_t maxTry = (pending.size() > 16) ? 16 : pending.size();
		for (size_t cut = 1; cut <= maxTry; ++cut)
		{
			const size_t prefixLen = pending.size() - cut;
			if (prefixLen == 0) break;
			if (TryConvertBytesToUtf8(out, pending.data(), static_cast<int>(prefixLen), CP_ACP, MB_ERR_INVALID_CHARS))
			{
				hr.AddLogRaw(out.data(), out.size());
				pending.erase(0, prefixLen);
				return;
			}
		}

		// 先頭部分も変換できない場合は破棄せず、次の読み取り分と合わせて再試行する。
	}

	std::filesystem::path FindSolutionRootFromExe()
	{
		namespace fs = std::filesystem;
		fs::path exe = fs::path(GetExePathW());
		fs::path dir = exe.parent_path();
		for (int i = 0; i < kSolutionSearchMaxDepth && !dir.empty(); ++i)
		{
			if (fs::exists(dir / "Project1.sln")) return dir;
			// 名前が違うソリューションにも対応する。
			std::error_code ec;
			for (auto& e : fs::directory_iterator(dir, ec))
			{
				if (ec) break;
				if (e.is_regular_file(ec) && e.path().extension() == ".sln")
					return dir;
			}
			dir = dir.parent_path();
		}
		// フォールバック: .../x64/Debug からプロジェクトルートを推定する。
		fs::path fallback = exe.parent_path().parent_path().parent_path();
		return fallback;
	}
	}

	bool RunProcessCaptureStdoutToString(const std::wstring& app, const std::wstring& args, const std::wstring& workDir, std::string& outRaw, std::wstring& outError)
	{
		outRaw.clear();
		outError.clear();

		SECURITY_ATTRIBUTES sa{};
		sa.nLength = sizeof(sa);
		sa.bInheritHandle = TRUE;

		HANDLE hRead = nullptr;
		HANDLE hWrite = nullptr;
		if (!::CreatePipe(&hRead, &hWrite, &sa, 0))
		{
			outError = L"CreatePipe failed";
			return false;
		}
		::SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

		STARTUPINFOW si{};
		si.cb = sizeof(si);
		si.dwFlags |= STARTF_USESTDHANDLES;
		si.hStdOutput = hWrite;
		si.hStdError = hWrite;
		si.hStdInput = ::GetStdHandle(STD_INPUT_HANDLE);

		PROCESS_INFORMATION pi{};
		std::wstring cmdLine = L"\"" + app + L"\" " + args;
		std::vector<wchar_t> cmdBuf(cmdLine.begin(), cmdLine.end());
		cmdBuf.push_back(L'\0');

		BOOL ok = ::CreateProcessW(
			app.c_str(),
			cmdBuf.data(),
			nullptr,
			nullptr,
			TRUE,
			CREATE_NO_WINDOW,
			nullptr,
			workDir.empty() ? nullptr : workDir.c_str(),
			&si,
			&pi);

		::CloseHandle(hWrite);
		hWrite = nullptr;

		if (!ok)
		{
			outError = L"CreateProcessW failed";
			::CloseHandle(hRead);
			return false;
		}

		std::string pending;
		char buf[kProcessReadBufferSize];
		DWORD exitCode = STILL_ACTIVE;
		for (;;)
		{
			DWORD avail = 0;
			if (::PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0)
			{
				DWORD readBytes = 0;
				if (::ReadFile(hRead, buf, (DWORD)std::min<size_t>(sizeof(buf), avail), &readBytes, nullptr) && readBytes > 0)
				{
					outRaw.append(buf, buf + readBytes);
				}
			}

			if (::GetExitCodeProcess(pi.hProcess, &exitCode) && exitCode != STILL_ACTIVE)
			{
				for (;;)
				{
					DWORD avail2 = 0;
					if (!::PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail2, nullptr) || avail2 == 0)
						break;
					DWORD readBytes = 0;
					if (!::ReadFile(hRead, buf, (DWORD)std::min<size_t>(sizeof(buf), avail2), &readBytes, nullptr) || readBytes == 0)
						break;
					outRaw.append(buf, buf + readBytes);
				}
				break;
			}

			::Sleep(kProcessPollSleepMs);
		}

		::CloseHandle(hRead);
		::CloseHandle(pi.hThread);
		::CloseHandle(pi.hProcess);
		return true;
	}
	std::filesystem::path FindVsWhereExe()
	{
		namespace fs = std::filesystem;
		wchar_t buf[MAX_PATH] = {};
		DWORD n = ::GetEnvironmentVariableW(L"ProgramFiles(x86)", buf, MAX_PATH);
		if (n > 0)
		{
			fs::path p = fs::path(buf) / "Microsoft Visual Studio" / "Installer" / "vswhere.exe";
			std::error_code ec;
			if (fs::exists(p, ec)) return p;
		}
		// vswhere の標準インストール先を最後に確認する。
		fs::path p2 = L"C:/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe";
		std::error_code ec;
		if (fs::exists(p2, ec)) return p2;
		return {};
	}
	namespace
	{

	std::filesystem::path FindMSBuildExe(std::wstring& outReason)
	{
		namespace fs = std::filesystem;
		outReason.clear();
		static std::mutex s_cacheMutex;
		static fs::path s_cached;
		{
			std::lock_guard<std::mutex> lock(s_cacheMutex);
			std::error_code ec;
			if (!s_cached.empty() && fs::exists(s_cached, ec))
				return s_cached;
		}

		// 1) vswhere で最新の MSBuild を探す。
		fs::path vswhere = FindVsWhereExe();
		if (!vswhere.empty())
		{
			std::string raw;
			std::wstring err;
			const std::wstring args = L"-latest -products * -requires Microsoft.Component.MSBuild -find MSBuild\\**\\Bin\\MSBuild.exe";
			if (RunProcessCaptureStdoutToString(vswhere.wstring(), args, L"", raw, err))
			{
				// 複数行が返る場合は先頭行だけ使う。
				size_t pos = raw.find_first_of("\r\n");
				std::string first = (pos == std::string::npos) ? raw : raw.substr(0, pos);
				first = TrimCopy(first);
				if (!first.empty())
				{
					std::wstring w = Utf8ToWide(first.c_str());
					if (w.empty())
					{
						// vswhere の出力が ANSI の場合は、ACP として UTF-8 に変換する。
						std::string u8;
						if (TryConvertBytesToUtf8(u8, first.data(), (int)first.size(), CP_ACP, 0))
							w = Utf8ToWide(u8.c_str());
					}
					fs::path p = w;
					std::error_code ec;
					if (fs::exists(p, ec))
					{
						std::lock_guard<std::mutex> lock(s_cacheMutex);
						s_cached = p;
						return s_cached;
					}
				}
			}
		}

		// 2) よく使われるインストール先を順に確認する。
		const wchar_t* candidates[] = {
			L"C:/Program Files/Microsoft Visual Studio/2022/Community/MSBuild/Current/Bin/MSBuild.exe",
			L"C:/Program Files/Microsoft Visual Studio/2022/Professional/MSBuild/Current/Bin/MSBuild.exe",
			L"C:/Program Files/Microsoft Visual Studio/2022/Enterprise/MSBuild/Current/Bin/MSBuild.exe",
			L"C:/Program Files (x86)/Microsoft Visual Studio/2019/Community/MSBuild/Current/Bin/MSBuild.exe",
			L"C:/Program Files (x86)/Microsoft Visual Studio/2019/Professional/MSBuild/Current/Bin/MSBuild.exe",
			L"C:/Program Files (x86)/Microsoft Visual Studio/2019/Enterprise/MSBuild/Current/Bin/MSBuild.exe",
		};
		for (auto* c : candidates)
		{
			fs::path p = c;
			std::error_code ec;
			if (fs::exists(p, ec))
			{
				std::lock_guard<std::mutex> lock(s_cacheMutex);
				s_cached = p;
				return s_cached;
			}
		}

		outReason = L"MSBuild.exe が見つかりませんでした（vswhere 未導入、または Visual Studio 未インストール）";
		return {};
	}

	bool RunMSBuildAndStreamToHotReloadLog(const std::filesystem::path& msbuildExe,
		const std::wstring& args,
		const std::filesystem::path& workDir,
		HotReload::DllManager& hr,
		bool lowPriority,
		int& outExitCode,
		std::wstring& outError)
	{
		outExitCode = -1;
		outError.clear();

		SECURITY_ATTRIBUTES sa{};
		sa.nLength = sizeof(sa);
		sa.bInheritHandle = TRUE;

		HANDLE hRead = nullptr;
		HANDLE hWrite = nullptr;
		if (!::CreatePipe(&hRead, &hWrite, &sa, 0))
		{
			outError = L"CreatePipe failed";
			return false;
		}
		::SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

		STARTUPINFOW si{};
		si.cb = sizeof(si);
		si.dwFlags |= STARTF_USESTDHANDLES;
		si.hStdOutput = hWrite;
		si.hStdError = hWrite;
		si.hStdInput = ::GetStdHandle(STD_INPUT_HANDLE);

		PROCESS_INFORMATION pi{};
		std::wstring cmdLine = L"\"" + msbuildExe.wstring() + L"\" " + args;
		std::vector<wchar_t> cmdBuf(cmdLine.begin(), cmdLine.end());
		cmdBuf.push_back(L'\0');

		const DWORD createFlags = CREATE_NO_WINDOW | (lowPriority ? BELOW_NORMAL_PRIORITY_CLASS : 0);
		BOOL ok = ::CreateProcessW(
			msbuildExe.wstring().c_str(),
			cmdBuf.data(),
			nullptr,
			nullptr,
			TRUE,
			createFlags,
			nullptr,
			workDir.empty() ? nullptr : workDir.wstring().c_str(),
			&si,
			&pi);

		::CloseHandle(hWrite);
		hWrite = nullptr;

		if (!ok)
		{
			outError = L"CreateProcessW failed";
			::CloseHandle(hRead);
			return false;
		}

		std::string pending;
		char buf[kProcessReadBufferSize];
		DWORD exitCode = STILL_ACTIVE;
		for (;;)
		{
			DWORD avail = 0;
			if (::PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0)
			{
				DWORD readBytes = 0;
				if (::ReadFile(hRead, buf, (DWORD)std::min<size_t>(sizeof(buf), avail), &readBytes, nullptr) && readBytes > 0)
				{
					AppendProcessBytesAsUtf8(hr, pending, buf, readBytes);
				}
			}

			if (::GetExitCodeProcess(pi.hProcess, &exitCode) && exitCode != STILL_ACTIVE)
			{
				for (;;)
				{
					DWORD avail2 = 0;
					if (!::PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail2, nullptr) || avail2 == 0)
						break;
					DWORD readBytes = 0;
					if (!::ReadFile(hRead, buf, (DWORD)std::min<size_t>(sizeof(buf), avail2), &readBytes, nullptr) || readBytes == 0)
						break;
					AppendProcessBytesAsUtf8(hr, pending, buf, readBytes);
				}
				break;
			}

			::Sleep(kProcessPollSleepMs);
		}

		::CloseHandle(hRead);
		::CloseHandle(pi.hThread);
		::CloseHandle(pi.hProcess);
		outExitCode = static_cast<int>(exitCode);
		return true;
	}
	}

	namespace
	{
		// ビルド開始時点の設定 (ワーカースレッドへ値で渡す)。
		struct PluginBuildOptions
		{
			bool rebuild = false;
			int configIndex = 0;
			bool useSolutionBuild = false;
			bool syncBeforeBuild = false;
			bool separatePdb = false;
			bool lowPriority = false;
			std::filesystem::path root;
		};

		void FinishPluginBuild(int code, const std::wstring& err)
		{
			auto& task = PluginBuildTask();
			task.exitCode.store(code, std::memory_order_relaxed);
			if (!err.empty())
			{
				std::lock_guard<std::mutex> lock(task.metaMutex);
				task.lastError = err;
			}
			std::ostringstream oss;
			oss << HR_U8("\n==== MSBuild 完了 ==== ") << "ExitCode=" << code << "\n";
			const std::string text = oss.str();
			HotReloadMgr().AddLogRaw(text.c_str(), text.size());
			task.finished.store(true, std::memory_order_release);
			task.running.store(false, std::memory_order_release);
		}

		std::filesystem::path FindSolutionFileIn(const std::filesystem::path& root)
		{
			std::error_code ec;
			for (auto& e : std::filesystem::directory_iterator(root, ec))
			{
				if (ec) break;
				if (e.is_regular_file(ec) && e.path().extension() == ".sln") return e.path();
			}
			return {};
		}

		// ビルド前に .vcxproj / .filters を実フォルダ構成へ同期する。
		// 同期は MSBuild 準備スレッド側で行い、UIを止めない。
		void SyncPluginProjectBeforeBuild(const std::filesystem::path& root)
		{
			namespace fs = std::filesystem;
			auto& hr = HotReloadMgr();
			const fs::path pluginProjectDir = ResolveHotReloadPluginProjectDirFromSolutionDir(root);
			const fs::path generatedDir = pluginProjectDir.empty() ? fs::path() : (pluginProjectDir / "Scr" / "Generated");
			std::string rebuildMsg;
			std::string syncMsg;
			bool rebuildOk = true;
			bool syncOk = true;
			std::error_code ec;
			if (!generatedDir.empty() && fs::exists(generatedDir, ec)) rebuildOk = RebuildGeneratedHotReloadLists(generatedDir, rebuildMsg);
			ec.clear();
			if (!pluginProjectDir.empty() && fs::exists(pluginProjectDir / PROJECT_PLUGIN_NAME ".vcxproj", ec))
				syncOk = SynchronizePluginProjectFiles(pluginProjectDir, syncMsg);
			if (!rebuildMsg.empty() || !syncMsg.empty())
			{
				hr.AddLogLine(std::string(HR_U8("ビルド前同期: "))
					+ (rebuildMsg.empty() ? std::string(HR_U8("Generated 変更なし")) : rebuildMsg)
					+ " / "
					+ (syncMsg.empty() ? std::string(HR_U8("vcxproj 変更なし")) : syncMsg));
			}
			if (!rebuildOk || !syncOk) hr.AddLogLine(HR_U8("ビルド前同期で一部失敗しました。ログを確認してください。"));
		}

		// MSBuild の対象 (ソリューション or プロジェクト) と引数。
		std::wstring BuildMsBuildArguments(const PluginBuildOptions& options, const std::filesystem::path& sln, std::filesystem::path& outTargetPath)
		{
			namespace fs = std::filesystem;
			const std::wstring config = (options.configIndex == 0) ? L"Debug" : L"Release";
			const std::wstring common = L" /m:1 /nodeReuse:false /nologo /v:minimal /t:";
			const std::wstring properties = L" /p:Configuration=" + config + L" /p:Platform=x64 /p:UseUtf8Output=true";
			if (options.useSolutionBuild && !sln.empty())
			{
				outTargetPath = sln;
				// ソリューションビルドでは、通常のプロジェクト名が既定の Build ターゲットに対応する。
				// 環境によっては "ゲームプラグイン:Build" が受け付けられない。
				const std::wstring target = options.rebuild ? PROJECT_PLUGIN_NAME_W L":Rebuild" : PROJECT_PLUGIN_NAME_W;
				return L"\"" + outTargetPath.wstring() + L"\"" + common + target + properties;
			}

			const fs::path pluginProjectDir = ResolveHotReloadPluginProjectDirFromSolutionDir(options.root);
			outTargetPath = pluginProjectDir.empty()
				? (options.root / PROJECT_PLUGIN_NAME / PROJECT_PLUGIN_NAME ".vcxproj")
				: (pluginProjectDir / PROJECT_PLUGIN_NAME ".vcxproj");
			std::wstring args = L"\"" + outTargetPath.wstring() + L"\"" + common + (options.rebuild ? L"Rebuild" : L"Build") + properties +
				L" /p:BuildProjectReferences=false /p:SolutionDir=\"" + options.root.generic_wstring() + L"/\"";
			if (options.separatePdb)
			{
				const uint64_t buildStamp = MakeHotReloadBuildStamp();
				const fs::path hotReloadPdbDir = options.root / "x64" / config / "HotReloadPdb";
				std::error_code mkEc;
				fs::create_directories(hotReloadPdbDir, mkEc);
				const fs::path hotReloadPdbPath = hotReloadPdbDir / (PROJECT_PLUGIN_NAME_W L".hotreload." + std::to_wstring(buildStamp) + L".pdb");
				args += L" /p:HotReloadPdbPath=\"" + hotReloadPdbPath.generic_wstring() + L"\"";
			}
			return args;
		}

		// ワーカースレッド本体。MSBuild を探し、同期・引数作成・実行・ログ出力まで行う。
		void RunPluginBuildWorker(const PluginBuildOptions& options)
		{
			namespace fs = std::filesystem;
			auto& task = PluginBuildTask();
			auto& hr = HotReloadMgr();
			std::wstring err;
			try
			{
				std::wstring reason;
				const fs::path msbuild = FindMSBuildExe(reason);
				if (msbuild.empty())
				{
					hr.AddLogLine(std::string(HR_U8("MSBuild が見つかりませんでした: ")) + WideToUtf8(reason));
					FinishPluginBuild(-1, reason);
					return;
				}

				const fs::path sln = FindSolutionFileIn(options.root);
				if (options.syncBeforeBuild) SyncPluginProjectBeforeBuild(options.root);
				else hr.AddLogLine(HR_U8("ビルド前同期: OFFのためスキップしました。"));

				fs::path targetPath;
				const std::wstring args = BuildMsBuildArguments(options, sln, targetPath);
				std::error_code existsEc;
				if (targetPath.empty() || !fs::exists(targetPath, existsEc))
				{
					hr.AddLogLine(std::string(HR_U8("MSBuild対象が見つかりません: ")) + WideToUtf8(targetPath.wstring()));
					FinishPluginBuild(-1, L"MSBuild target project/solution was not found");
					return;
				}

				// ビルド情報を保存する。
				{
					std::lock_guard<std::mutex> lock(task.metaMutex);
					task.lastMsBuild = msbuild.wstring();
					task.lastTarget = targetPath.wstring();
					task.lastArgs = args;
					task.lastWorkDir = options.root.wstring();
					task.lastError.clear();
				}
				// ログのヘッダーを出力する。
				std::ostringstream oss;
				oss << HR_U8("\n==== MSBuild 実行 ====\n");
				oss << "MSBuild: " << WideToUtf8(msbuild.wstring()) << "\n";
				oss << "Target : " << WideToUtf8(targetPath.wstring()) << "\n";
				oss << "Args   : " << WideToUtf8(args) << "\n";
				const std::string header = oss.str();
				hr.AddLogRaw(header.c_str(), header.size());

				int exitCode = -1;
				if (!RunMSBuildAndStreamToHotReloadLog(msbuild, args, options.root, hr, options.lowPriority, exitCode, err))
				{
					hr.AddLogLine(std::string(HR_U8("MSBuild起動に失敗しました: ")) + WideToUtf8(err));
					exitCode = -1;
				}
				FinishPluginBuild(exitCode, err);
			}
			catch (...)
			{
				hr.AddLogLine(HR_U8("HotReloadビルドワーカーで例外が発生しました。"));
				FinishPluginBuild(-1, L"HotReload build worker caused an unknown exception");
			}
		}
	}

	bool StartPluginBuildTask(BaseScene* scene, bool rebuild)
	{
		(void)scene;
		auto& task = PluginBuildTask();
		if (task.running.load(std::memory_order_relaxed)) return false;

		auto& hr = HotReloadMgr();
		if (HotReloadBuildClearLogBeforeFlag()) hr.ClearLog();

		// 重要:
		// 実行中ビルドで先に DLL をアンロードすると、Scene::SaveJson / Term / ECS ClearPipeline /
		// GPU 待機がメインスレッドで走り、ここだけで固まったように見えることがある。
		// この環境では DLL の実体ではなく .hotreload.*.dll のコピーを LoadLibrary しているため、
		// 元の ゲームプラグイン.dll をビルドするために事前アンロードする必要はない。
		if (HotReloadBuildUnloadBeforeFlag())
		{
			HotReloadBuildUnloadBeforeFlag() = false;
			hr.AddLogLine(HR_U8("ビルド前アンロードは固まりの原因になるため無効化しました。ビルド後に必要なら手動で再読込してください。"));
		}

		PluginBuildOptions options{};
		options.rebuild = rebuild;
		options.root = FindSolutionRootFromExe();
		options.configIndex = HotReloadBuildConfigIndex();
		options.useSolutionBuild = HotReloadBuildUseSolutionFlag();
		options.syncBeforeBuild = HotReloadBuildSyncBeforeFlag();
		options.separatePdb = HotReloadBuildSeparatePdbFlag();
		options.lowPriority = HotReloadBuildLowPriorityFlag();

		task.exitCode.store(-1, std::memory_order_relaxed);
		task.finished.store(false, std::memory_order_relaxed);
		// ビルド完了後の再読込は重いので、既定では自動実行しない。
		// 反映したい場合は UI の「ビルド結果を反映」または通常の「再読込」を押す。
		task.wantReloadAfterSuccess.store(HotReloadBuildReloadAfterFlag(), std::memory_order_relaxed);
		task.wantLoadIfNotLoaded.store(false, std::memory_order_relaxed);
		{
			std::lock_guard<std::mutex> lock(task.metaMutex);
			task.lastMsBuild.clear();
			task.lastTarget.clear();
			task.lastArgs.clear();
			task.lastWorkDir = options.root.wstring();
			task.lastError.clear();
		}

		task.running.store(true, std::memory_order_release);
		hr.AddLogLine(HR_U8("MSBuild準備をバックグラウンドで開始しました。UIは止めずに進めます。"));
		// JobSystem のバックグラウンドスレッドは使わない。MSBuild は数十秒〜数分かかる外部プロセス待ちで、
		// プールの 1 本を占有するとシーン読み込みや HDRI 読み込みが待たされるため。
		// 状態は PluginBuildTask() のプロセス寿命の領域にだけ書くので、切り離しても安全。
		std::thread([options]() { RunPluginBuildWorker(options); }).detach();
		return true;
	}
	void PollPluginBuildTaskAndMaybeReload(BaseScene* scene)
	{
		auto& task = PluginBuildTask();
		if (!task.finished.load(std::memory_order_relaxed))
			return;

		// 1回だけ実行するため、ここでフラグを戻す。
		task.finished.store(false);

		const int exitCode = task.exitCode.load();
		const bool mustReloadToRestore = task.wantLoadIfNotLoaded.load();
		auto& hr = HotReloadMgr();

		auto& dllPathBuf = HotReloadPathBuffer();
		const std::wstring dllPath = Utf8ToWide(dllPathBuf.data());

		if (exitCode == 0)
		{
			// 重要:
			// ImGui からのビルドが成功した直後は ゲームプラグイン.dll の
			// タイムスタンプが必ず変わる。ここで m_sourceWriteStamp を更新しないと、
			// 「成功後にDLLを自動再読込」がOFFでも、下の RuntimeUpdate の
			// ReloadIfChanged() が同じフレーム/次フレームで反応して Reload してしまう。
			// その結果、ユーザーからは「DLLビルドを押しただけで固まる」に見える。
			hr.AcknowledgeSourceTimestamp();
		}

		if (exitCode == 0 && task.wantReloadAfterSuccess.load())
		{
			if (!dllPath.empty())
			{
				hr.AddLogLine(HR_U8("ビルド成功: DLL再読込を安全タイミングへ予約します..."));
				RequestHotReloadUiOperation(HotReloadUiOperation::ApplyBuildResult, dllPath);
			}
		}
		else if (exitCode == 0)
		{
			hr.AddLogLine(HR_U8("ビルド成功: 自動再読込は抑止済みです。反映する場合は『ビルド結果を反映』または『再読込』を押してください。"));
		}
		else if (exitCode != 0)
		{
			hr.AddLogLine(HR_U8("ビルド失敗: ログを確認してください。"));

			// ビルド前にDLLを外した後で失敗すると、Sceneが退避されたままになる。
			// 古いDLLが残っている場合は読み直して、退避したScene/ECSを復元する。
			if (mustReloadToRestore && !dllPath.empty() && !hr.IsLoaded())
			{
				hr.AddLogLine(HR_U8("ビルド失敗: 復元のため旧DLLを再読込します..."));
				hr.Load(dllPath, scene);
			}
		}
	}
}
