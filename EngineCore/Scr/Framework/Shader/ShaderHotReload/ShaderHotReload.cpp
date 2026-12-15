#include "Pch.h"
#include "Framework/Shader/ShaderHotReload/ShaderHotReload.h"

#include "Framework/Core/JobSystem.h"
#include "Framework/Core/Logger.h"

namespace
{
	namespace fs = std::filesystem;
	using Clock = std::chrono::steady_clock;

	constexpr const char* kLogCategory = "ShaderHotReload";

	// 監視ハンドルを覗く間隔。毎フレーム覗く必要はない。
	constexpr auto kPollInterval = std::chrono::milliseconds(100);
	// エディタは 1 回の保存で複数回書き込むことがある。最後の通知からこれだけ静かになったら処理する。
	constexpr auto kDebounceDelay = std::chrono::milliseconds(300);

	// 1 回のコンパイル要求。検証ではこれと同じ条件でコンパイルし直す。
	struct CompileRecord
	{
		fs::path source;
		std::string entry;
		std::string target;
		std::vector<std::pair<std::string, std::string>> defines;
		unsigned int flags1 = 0;
		unsigned int flags2 = 0;
		std::vector<std::string> dependencyKeys; // source 自身と include 先（NarrowPathKey）
	};

	struct TrackedFile
	{
		fs::path path;
		fs::file_time_type writeTime{};
		bool watchOnly = false; // DXC など、検証できないコンパイルだけが使っているファイル
	};

	struct ValidationResult
	{
		bool ok = true;
		std::string errors;
	};

	struct ReloadEntry
	{
		uint64_t id = 0;
		const char* name = nullptr;
		std::function<bool()> reload;
	};

	std::string MakeRecordKey(const fs::path& source, const D3D_SHADER_MACRO* defines,
		const char* entry, const char* target, unsigned int flags1, unsigned int flags2)
	{
		const uint64_t key = EngineShaderBytecodeCache::BuildCacheKey(source, defines, entry, target, flags1, flags2);
		return std::to_string(key);
	}

	fs::file_time_type GetWriteTime(const fs::path& path)
	{
		std::error_code ec;
		const auto t = fs::last_write_time(path, ec);
		return ec ? fs::file_time_type{} : t;
	}

	std::string PathForLog(const fs::path& path)
	{
		const auto u8 = path.filename().u8string();
		return std::string(u8.begin(), u8.end());
	}

	// 記録と同じ条件でコンパイルし直す。成功したバイトコードは CachedD3DCompileFromFile がキャッシュへ書くので、
	// 直後の再構築はキャッシュから読むだけになる。
	ValidationResult ValidateRecord(const CompileRecord& record)
	{
		std::vector<D3D_SHADER_MACRO> macros;
		macros.reserve(record.defines.size() + 1);
		for (const auto& d : record.defines) macros.push_back({ d.first.c_str(), d.second.c_str() });
		macros.push_back({ nullptr, nullptr });

		Microsoft::WRL::ComPtr<ID3DBlob> code;
		Microsoft::WRL::ComPtr<ID3DBlob> errors;
		const HRESULT hr = CachedD3DCompileFromFile(
			record.source.c_str(),
			record.defines.empty() ? nullptr : macros.data(),
			D3D_COMPILE_STANDARD_FILE_INCLUDE,
			record.entry.c_str(),
			record.target.c_str(),
			record.flags1,
			record.flags2,
			code.GetAddressOf(),
			errors.GetAddressOf());

		ValidationResult result;
		if (SUCCEEDED(hr) && code) return result;

		result.ok = false;
		result.errors = PathForLog(record.source) + " (" + record.entry + ", " + record.target + ")\n";
		if (errors && errors->GetBufferSize() > 0)
		{
			result.errors.append(static_cast<const char*>(errors->GetBufferPointer()), errors->GetBufferSize());
			while (!result.errors.empty() && (result.errors.back() == '\0' || result.errors.back() == '\n')) result.errors.pop_back();
		}
		else
		{
			char buf[64]{};
			std::snprintf(buf, sizeof(buf), "D3DCompileFromFile failed (hr=0x%08X)", static_cast<unsigned>(hr));
			result.errors += buf;
		}
		return result;
	}
}

struct ShaderHotReload::Impl
{
	// ---- 記録（どのスレッドからも書かれる）----
	mutable std::mutex recordMutex;
	std::unordered_map<std::string, CompileRecord> records; // key: MakeRecordKey
	std::unordered_map<std::string, TrackedFile> files;     // key: NarrowPathKey
	std::unordered_set<std::string> pendingFolders;         // まだ監視ハンドルを作っていないフォルダ

	// ---- 再構築関数 ----
	mutable std::mutex registryMutex;
	std::vector<ReloadEntry> reloaders;
	std::atomic<uint64_t> nextId{ 1 };

	// ---- 以下はメインスレッド（Update）だけが触る ----
	std::unordered_map<std::string, HANDLE> folderHandles;  // key: フォルダの NarrowPathKey
	State state = State::Idle;
	Clock::time_point lastPoll{};
	Clock::time_point lastSignal{};
	Clock::time_point validationStart{};
	std::vector<std::future<ValidationResult>> validations;
	std::vector<std::string> changedNames;   // ログ用
	bool changedWhileValidating = false;
	bool rebuildAfterValidation = false;      // 検証が通ったら再構築する
	std::atomic<bool> forceReload{ false };
	std::atomic<bool> enabled{ true };

	// ---- 状態表示 ----
	mutable std::mutex statusMutex;
	uint32_t reloadCount = 0;
	double lastReloadMs = 0.0;
	std::string lastMessage;
	std::string lastErrors;

	void AddFileLocked(const fs::path& path, bool watchOnly)
	{
		const std::string key = EngineShaderBytecodeCache::NarrowPathKey(path);
		if (key.empty()) return;
		auto it = files.find(key);
		if (it == files.end())
		{
			std::error_code ec;
			fs::path absolute = fs::absolute(path, ec);
			if (ec) absolute = path;
			absolute = absolute.lexically_normal();
			files.emplace(key, TrackedFile{ absolute, GetWriteTime(absolute), watchOnly });
			const std::string folderKey = EngineShaderBytecodeCache::NarrowPathKey(absolute.parent_path());
			pendingFolders.insert(folderKey);
		}
		else if (!watchOnly)
		{
			// FXC からも使われるなら検証できる。
			it->second.watchOnly = false;
		}
	}

	void SetStatus(std::string message, std::string errors)
	{
		std::lock_guard<std::mutex> lock(statusMutex);
		lastMessage = std::move(message);
		lastErrors = std::move(errors);
	}

	// 新しく記録されたフォルダの監視を始める。
	void OpenPendingFolders()
	{
		std::vector<std::string> folders;
		{
			std::lock_guard<std::mutex> lock(recordMutex);
			if (pendingFolders.empty()) return;
			folders.assign(pendingFolders.begin(), pendingFolders.end());
			pendingFolders.clear();
		}
		for (const std::string& folderKey : folders)
		{
			if (folderHandles.count(folderKey)) continue;
			const fs::path folder(std::u8string(folderKey.begin(), folderKey.end()));
			// サブフォルダまでは見ない。記録したファイルのあるフォルダだけを、それぞれ見張る。
			const HANDLE h = ::FindFirstChangeNotificationW(folder.c_str(), FALSE,
				FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_SIZE);
			if (h == INVALID_HANDLE_VALUE)
			{
				Debug::Logger::Instance().Warn(kLogCategory, "Cannot watch folder: %s (err=%lu)", folderKey.c_str(), ::GetLastError());
				folderHandles.emplace(folderKey, INVALID_HANDLE_VALUE); // 何度も試さない
				continue;
			}
			folderHandles.emplace(folderKey, h);
		}
	}

	bool PollFolderHandles()
	{
		bool signaled = false;
		for (auto& [key, h] : folderHandles)
		{
			if (h == INVALID_HANDLE_VALUE) continue;
			if (::WaitForSingleObject(h, 0) == WAIT_OBJECT_0)
			{
				signaled = true;
				::FindNextChangeNotification(h);
			}
		}
		return signaled;
	}

	void CloseFolderHandles()
	{
		for (auto& [key, h] : folderHandles)
		{
			if (h != INVALID_HANDLE_VALUE) ::FindCloseChangeNotification(h);
		}
		folderHandles.clear();
	}

	// 更新時刻が変わったファイルを探し、それを使うコンパイルの検証を始める。
	void StartFromChangedFiles()
	{
		std::vector<CompileRecord> toValidate;
		bool watchOnlyChanged = false;
		changedNames.clear();
		{
			std::lock_guard<std::mutex> lock(recordMutex);
			std::unordered_set<std::string> changedKeys;
			for (auto& [key, file] : files)
			{
				const auto now = GetWriteTime(file.path);
				if (now == file.writeTime) continue;
				file.writeTime = now;
				changedKeys.insert(key);
				changedNames.push_back(PathForLog(file.path));
				if (file.watchOnly) watchOnlyChanged = true;
			}
			if (changedKeys.empty())
			{
				// フォルダ内の .cpp などが保存されただけ。
				state = State::Idle;
				return;
			}
			for (const auto& [key, record] : records)
			{
				const bool affected = std::any_of(record.dependencyKeys.begin(), record.dependencyKeys.end(),
					[&](const std::string& dep) { return changedKeys.count(dep) != 0; });
				if (affected) toValidate.push_back(record);
			}
		}

		std::string joined;
		for (const auto& n : changedNames) { if (!joined.empty()) joined += ", "; joined += n; }
		Debug::Logger::Instance().Info(kLogCategory, "Shader file changed: %s (%u compile(s) to validate)",
			joined.c_str(), (unsigned)toValidate.size());

		if (toValidate.empty())
		{
			if (watchOnlyChanged)
			{
				// DXC のシェーダーだけが変わった。検証できないので、そのまま作り直す。
				Rebuild(joined);
			}
			state = State::Idle;
			return;
		}

		validations.clear();
		for (CompileRecord& record : toValidate)
		{
			validations.push_back(JobSystem::Instance().RunBackgroundTask("ShaderHotReloadValidate", BackgroundPriority::High,
				[record = std::move(record)]() { return ValidateRecord(record); }));
		}
		validationStart = Clock::now();
		changedWhileValidating = false;
		rebuildAfterValidation = true;
		state = State::Validating;
		SetStatus("Validating " + std::to_string(validations.size()) + " shader compile(s): " + joined, std::string());
	}

	void FinishValidationIfReady()
	{
		for (auto& f : validations)
		{
			if (f.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
		}

		std::string errors;
		uint32_t failed = 0;
		for (auto& f : validations)
		{
			ValidationResult r;
			try { r = f.get(); }
			catch (const std::exception& e) { r.ok = false; r.errors = std::string("validation job failed: ") + e.what(); }
			if (r.ok) continue;
			++failed;
			if (!errors.empty()) errors += "\n\n";
			errors += r.errors;
		}
		const uint32_t total = static_cast<uint32_t>(validations.size());
		validations.clear();

		std::string joined;
		for (const auto& n : changedNames) { if (!joined.empty()) joined += ", "; joined += n; }

		if (failed > 0)
		{
			// 古いパイプラインのまま描画を続ける。直して保存し直せば、また検証から始まる。
			Debug::Logger::Instance().Warn(kLogCategory, "Shader compile failed (%u of %u). Keeping the previous pipelines.\n%s",
				failed, total, errors.c_str());
			SetStatus("Compile failed (" + std::to_string(failed) + "/" + std::to_string(total) + "): " + joined
				+ " - keeping previous pipelines", errors);
		}
		else if (rebuildAfterValidation)
		{
			Rebuild(joined);
		}

		state = changedWhileValidating ? State::Debouncing : State::Idle;
	}

	// 全員の再構築関数を呼ぶ。メインスレッド・フレーム外で呼ぶこと。
	void Rebuild(const std::string& reason)
	{
		std::vector<ReloadEntry> entries;
		{
			std::lock_guard<std::mutex> lock(registryMutex);
			entries = reloaders;
		}

		const auto t0 = Clock::now();
		// 古いパイプラインを GPU がまだ使っているかもしれないので、捨てる前に待つ。
		Dx12Device::Instance().WaitForGpu();

		std::string failedNames;
		for (const ReloadEntry& e : entries)
		{
			bool ok = false;
			try { ok = e.reload && e.reload(); }
			catch (...) { ok = false; }
			if (!ok)
			{
				if (!failedNames.empty()) failedNames += ", ";
				failedNames += e.name ? e.name : "(unnamed)";
			}
		}
		const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();

		{
			std::lock_guard<std::mutex> lock(statusMutex);
			++reloadCount;
			lastReloadMs = ms;
		}

		if (failedNames.empty())
		{
			Debug::Logger::Instance().Info(kLogCategory, "Reloaded %u pipeline group(s) in %.1f ms (%s)",
				(unsigned)entries.size(), ms, reason.c_str());
			SetStatus("Reloaded " + std::to_string(entries.size()) + " pipeline group(s): " + reason, std::string());
		}
		else
		{
			Debug::Logger::Instance().Warn(kLogCategory, "Pipeline rebuild failed for: %s (%s)", failedNames.c_str(), reason.c_str());
			SetStatus("Rebuild failed for: " + failedNames, "Pipeline creation failed for: " + failedNames
				+ "\nShader signature may not match the root signature / input layout.");
		}
	}
};

// ---------------------------------------------------------------------------
// ShaderReloadHandle

ShaderReloadHandle::~ShaderReloadHandle()
{
	Reset();
}

ShaderReloadHandle::ShaderReloadHandle(ShaderReloadHandle&& other) noexcept
	: m_id(other.m_id)
{
	other.m_id = 0;
}

ShaderReloadHandle& ShaderReloadHandle::operator=(ShaderReloadHandle&& other) noexcept
{
	if (this != &other)
	{
		Reset();
		m_id = other.m_id;
		other.m_id = 0;
	}
	return *this;
}

void ShaderReloadHandle::Reset()
{
	if (m_id == 0) return;
	ShaderHotReload::Instance().Unregister(m_id);
	m_id = 0;
}

// ---------------------------------------------------------------------------
// ShaderHotReload

ShaderHotReload& ShaderHotReload::Instance()
{
	static ShaderHotReload instance;
	return instance;
}

ShaderHotReload::ShaderHotReload()
	: m_impl(new Impl())
{
}

ShaderHotReload::~ShaderHotReload()
{
	// 静的破棄の順番は決められないので、ここではハンドルを閉じるだけにする（ジョブは JobSystem 側で止まる）。
	if (m_impl) m_impl->CloseFolderHandles();
	delete m_impl;
	m_impl = nullptr;
}

void ShaderHotReload::RecordFileCompile(const std::filesystem::path& source,
	const D3D_SHADER_MACRO* defines,
	const char* entry,
	const char* target,
	unsigned int flags1,
	unsigned int flags2)
{
	if (!m_impl || source.empty() || !entry || !target) return;

	CompileRecord record;
	std::error_code ec;
	record.source = fs::absolute(source, ec);
	if (ec) record.source = source;
	record.source = record.source.lexically_normal();
	record.entry = entry;
	record.target = target;
	record.flags1 = flags1;
	record.flags2 = flags2;
	if (defines)
	{
		for (const D3D_SHADER_MACRO* m = defines; m->Name; ++m)
			record.defines.emplace_back(m->Name, m->Definition ? m->Definition : "");
	}

	// include 先も依存として覚える（.hlsli だけを直した時にも反応させるため）。
	std::unordered_set<std::string> visited;
	std::vector<fs::path> deps;
	EngineShaderBytecodeCache::CollectDependencyFiles(record.source, visited, deps);
	if (deps.empty()) deps.push_back(record.source);
	for (const auto& dep : deps) record.dependencyKeys.push_back(EngineShaderBytecodeCache::NarrowPathKey(dep));

	const std::string key = MakeRecordKey(record.source, defines, entry, target, flags1, flags2);

	std::lock_guard<std::mutex> lock(m_impl->recordMutex);
	for (const auto& dep : deps) m_impl->AddFileLocked(dep, false);
	// 同じ条件のコンパイルは上書きする（検証時の再記録で、include の追加・削除が反映される）。
	m_impl->records[key] = std::move(record);
}

void ShaderHotReload::RecordWatchOnly(const std::filesystem::path& source)
{
	if (!m_impl || source.empty()) return;

	std::unordered_set<std::string> visited;
	std::vector<fs::path> deps;
	EngineShaderBytecodeCache::CollectDependencyFiles(source, visited, deps);
	if (deps.empty()) deps.push_back(source);

	std::lock_guard<std::mutex> lock(m_impl->recordMutex);
	for (const auto& dep : deps) m_impl->AddFileLocked(dep, true);
}

ShaderReloadHandle ShaderHotReload::Register(const char* name, std::function<bool()> reload)
{
	if (!m_impl || !reload) return ShaderReloadHandle();
	const uint64_t id = m_impl->nextId.fetch_add(1);
	std::lock_guard<std::mutex> lock(m_impl->registryMutex);
	m_impl->reloaders.push_back(ReloadEntry{ id, name, std::move(reload) });
	return ShaderReloadHandle(id);
}

void ShaderHotReload::Unregister(uint64_t id)
{
	if (!m_impl) return;
	std::lock_guard<std::mutex> lock(m_impl->registryMutex);
	auto& v = m_impl->reloaders;
	v.erase(std::remove_if(v.begin(), v.end(), [id](const ReloadEntry& e) { return e.id == id; }), v.end());
}

void ShaderHotReload::Update()
{
	if (!m_impl) return;
	Impl& s = *m_impl;

	if (s.forceReload.exchange(false) && s.state == State::Idle)
	{
		s.Rebuild("manual reload");
	}

	if (!s.enabled.load()) return;

	const auto now = Clock::now();
	if (now - s.lastPoll < kPollInterval) return;
	s.lastPoll = now;

	s.OpenPendingFolders();
	if (s.PollFolderHandles())
	{
		s.lastSignal = now;
		if (s.state == State::Idle) s.state = State::Debouncing;
		else if (s.state == State::Validating) s.changedWhileValidating = true;
	}

	switch (s.state)
	{
	case State::Debouncing:
		if (now - s.lastSignal >= kDebounceDelay) s.StartFromChangedFiles();
		break;
	case State::Validating:
		s.FinishValidationIfReady();
		break;
	case State::Idle:
	default:
		break;
	}
}

void ShaderHotReload::RequestReloadAll()
{
	if (m_impl) m_impl->forceReload.store(true);
}

void ShaderHotReload::SetEnabled(bool enabled)
{
	if (!m_impl) return;
	m_impl->enabled.store(enabled);
	if (enabled)
	{
		// 無効の間に変わったファイルを拾い直す。
		m_impl->lastSignal = Clock::now();
		if (m_impl->state == State::Idle) m_impl->state = State::Debouncing;
	}
}

bool ShaderHotReload::IsEnabled() const
{
	return m_impl && m_impl->enabled.load();
}

ShaderHotReload::Status ShaderHotReload::GetStatus() const
{
	Status st;
	if (!m_impl) return st;
	st.state = m_impl->state;
	st.enabled = m_impl->enabled.load();
	{
		std::lock_guard<std::mutex> lock(m_impl->recordMutex);
		st.compileRecords = static_cast<uint32_t>(m_impl->records.size());
		st.watchedFiles = static_cast<uint32_t>(m_impl->files.size());
	}
	st.watchedFolders = static_cast<uint32_t>(m_impl->folderHandles.size());
	{
		std::lock_guard<std::mutex> lock(m_impl->registryMutex);
		st.reloaders = static_cast<uint32_t>(m_impl->reloaders.size());
	}
	{
		std::lock_guard<std::mutex> lock(m_impl->statusMutex);
		st.reloadCount = m_impl->reloadCount;
		st.lastReloadMs = m_impl->lastReloadMs;
		st.lastMessage = m_impl->lastMessage;
		st.lastErrors = m_impl->lastErrors;
	}
	return st;
}

void ShaderHotReload::Shutdown()
{
	if (!m_impl) return;
	// 検証ジョブは JobSystem::StopBackground で止まる。結果は捨てる。
	m_impl->validations.clear();
	m_impl->state = State::Idle;
	m_impl->CloseFolderHandles();
}

void PrewarmShaderBytecodeAsync(
	std::string source,
	std::string sourceName,
	std::string entry,
	std::string target,
	unsigned int flags1,
	unsigned int flags2)
{
	if (source.empty() || entry.empty() || target.empty()) return;
	// #include を含むものは CachedD3DCompile がキャッシュを使わないので、先にやっても意味がない。
	if (source.find("#include") != std::string::npos) return;
	JobSystem& jobs = JobSystem::Instance();
	if (!jobs.IsRunning() || jobs.IsBackgroundStopRequested()) return;

	// 文字列は全部このラムダが持つ（呼び出し側のプラグインDLLがアンロードされても安全）。
	(void)jobs.RunBackground("ShaderPrewarm", BackgroundPriority::Low,
		[source = std::move(source), sourceName = std::move(sourceName), entry = std::move(entry),
		 target = std::move(target), flags1, flags2]()
		{
			Microsoft::WRL::ComPtr<ID3DBlob> code;
			Microsoft::WRL::ComPtr<ID3DBlob> errors;
			const HRESULT hr = CachedD3DCompile(
				source.data(), source.size(),
				sourceName.empty() ? nullptr : sourceName.c_str(),
				nullptr,
				D3D_COMPILE_STANDARD_FILE_INCLUDE,
				entry.c_str(), target.c_str(),
				flags1, flags2,
				code.GetAddressOf(), errors.GetAddressOf());
			if (FAILED(hr))
			{
				Debug::Logger::Instance().Info(kLogCategory, "Shader prewarm failed: %s (%s)",
					sourceName.c_str(), entry.c_str());
			}
		});
}
