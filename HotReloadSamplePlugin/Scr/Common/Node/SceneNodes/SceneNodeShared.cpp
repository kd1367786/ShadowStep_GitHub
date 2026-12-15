#include "Pch.h"
#include "Scr/Common/Node/SceneNodes/SceneNodeShared.h"
#include "Framework/Core/ExceptionDiagnostics.h"
#include "Framework/Runtime/EditorRuntimeState.h"

NODEGRAPH_DEFINE_SIGNAL_KEY(SceneStartAnySignal, "SceneStage.Start", "シーン開始", "Scene Start", "シーンの開始時に発火します。初回/リトライ共通です。")
NODEGRAPH_DEFINE_SIGNAL_KEY(SceneFirstStartSignal, "SceneStage.FirstStart", "シーン初回開始", "Scene Start", "別のシーンから初回として入った時に発火します。")
NODEGRAPH_DEFINE_SIGNAL_KEY(SceneRetryStartSignal, "SceneStage.RetryStart", "シーンリトライ開始", "Scene Start", "同じシーンJSONをリトライとして再ロードした時に発火します。")

namespace SceneNodes
{
	std::vector<PendingECSObjectLoad>& PendingECSObjectLoadQueue()
	{
		static std::vector<PendingECSObjectLoad> queue;
		return queue;
	}

	SceneStartRuntimeState& SceneStartRuntime()
	{
		static SceneStartRuntimeState state;
		return state;
	}

	bool ShouldRunSceneStartNodeGraph()
	{
		try
		{
			return EditorRuntimeState::ShouldRunGameSimulation();
		}
		catch (...)
		{
			// Editor未使用の通常起動ではゲーム実行として扱う。
			return true;
		}
	}

	std::string TrimSpacesAndQuotes(std::string value)
	{
		auto isTrimChar = [](unsigned char c)
		{
			return std::isspace(c) || c == '"' || c == '\'';
		};

		while (!value.empty() && isTrimChar(static_cast<unsigned char>(value.front())))
		{
			value.erase(value.begin());
		}
		while (!value.empty() && isTrimChar(static_cast<unsigned char>(value.back())))
		{
			value.pop_back();
		}
		return value;
	}

	bool EndsWithIgnoreCase(std::string_view text, std::string_view suffix)
	{
		if (text.size() < suffix.size()) return false;
		const size_t offset = text.size() - suffix.size();
		for (size_t i = 0; i < suffix.size(); ++i)
		{
			const char a = static_cast<char>(std::tolower(static_cast<unsigned char>(text[offset + i])));
			const char b = static_cast<char>(std::tolower(static_cast<unsigned char>(suffix[i])));
			if (a != b) return false;
		}
		return true;
	}

	// NodeGraphNodeのサイズを変えないため、ECSObject.LoadSave専用設定は既存フィールドへ保存する。
	//   message            : Library Folder
	//   sceneKey           : Save JSON Path
	//   sceneUseTransition : ロードRootをこのEntityの位置に置く
	std::string ResolveEcsObjectLibraryFolder(const Debug::NodeGraph::NodeGraphNode& node)
	{
		std::string folder = TrimSpacesAndQuotes(node.message);
		if (folder.empty()) folder = kDefaultEcsObjectLibraryFolder;
		return folder;
	}

	std::string ResolveEcsObjectSavePath(const Debug::NodeGraph::NodeGraphNode& node)
	{
		return TrimSpacesAndQuotes(node.sceneKey);
	}

	std::filesystem::path ResolveProjectRelativeFolderPath(const std::string& folder)
	{
		try
		{
			std::filesystem::path dir = Win32PathUtils::Utf8ToFsPath(TrimSpacesAndQuotes(folder));
			if (!dir.empty() && dir.is_absolute())
			{
				return dir.lexically_normal();
			}

			const std::filesystem::path projectRoot = Win32PathUtils::GetProjectRootPath();
			if (!projectRoot.empty())
			{
				return (projectRoot / dir).lexically_normal();
			}

			return dir.lexically_normal();
		}
		catch (...)
		{
			return Win32PathUtils::Utf8ToFsPath(folder);
		}
	}

	std::string MakePortableProjectPathFromFsPath(const std::filesystem::path& path)
	{
		try
		{
			const std::string absoluteUtf8 = Win32PathUtils::FsPathToUtf8Generic(path.lexically_normal());
			std::string portable = Win32PathUtils::MakePortableProjectPathUtf8NoThrow(absoluteUtf8.c_str());
			if (!portable.empty())
			{
				return Win32PathUtils::NormalizeSlashes(std::move(portable));
			}
			return Win32PathUtils::NormalizeSlashes(absoluteUtf8);
		}
		catch (...)
		{
			return Win32PathUtils::NormalizeSlashes(Win32PathUtils::FsPathToUtf8Generic(path));
		}
	}

	void RefreshEcsObjectJsonFileList(
		const std::string& folder,
		std::vector<std::pair<std::string, std::string>>& outFiles)
	{
		outFiles.clear();

		try
		{
			const std::filesystem::path dir = ResolveProjectRelativeFolderPath(folder);
			std::error_code ec;
			if (!std::filesystem::exists(dir, ec) || ec) return;
			ec.clear();
			if (!std::filesystem::is_directory(dir, ec) || ec) return;

			for (std::filesystem::recursive_directory_iterator it(
				dir, std::filesystem::directory_options::skip_permission_denied, ec), end;
				!ec && it != end; it.increment(ec))
			{
				const auto& entry = *it;
				ec.clear();
				if (!entry.is_regular_file(ec) || ec) continue;

				const std::filesystem::path path = entry.path();
				const std::string fileName = Win32PathUtils::FsPathToUtf8Generic(path.filename());
				if (!EndsWithIgnoreCase(fileName, ".ecsobj.json")) continue;

				std::filesystem::path rel = std::filesystem::relative(path, dir, ec);
				if (ec)
				{
					ec.clear();
					rel = path.filename();
				}
				outFiles.emplace_back(Win32PathUtils::FsPathToUtf8Generic(rel), MakePortableProjectPathFromFsPath(path));
			}

			std::sort(outFiles.begin(), outFiles.end(), [](const auto& a, const auto& b)
			{
				return a.first < b.first;
			});
		}
		catch (...)
		{
			outFiles.clear();
		}
	}

	void RefreshJsonFileList(
		const std::string& folder,
		std::vector<std::pair<std::string, std::string>>& outFiles)
	{
		outFiles.clear();

		try
		{
			const std::filesystem::path dir = ResolveProjectRelativeFolderPath(folder);
			std::error_code ec;
			if (!std::filesystem::exists(dir, ec) || ec) return;
			ec.clear();
			if (!std::filesystem::is_directory(dir, ec) || ec) return;

			for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
			{
				const auto& entry = *it;
				ec.clear();
				if (!entry.is_regular_file(ec) || ec) continue;

				const std::filesystem::path path = entry.path();
				const std::string fileName = Win32PathUtils::FsPathToUtf8Generic(path.filename());
				if (!EndsWithIgnoreCase(fileName, ".json")) continue;

				outFiles.emplace_back(fileName, MakePortableProjectPathFromFsPath(path));
			}

			std::sort(outFiles.begin(), outFiles.end(), [](const auto& a, const auto& b)
			{
				return a.first < b.first;
			});
		}
		catch (...)
		{
			outFiles.clear();
		}
	}

	bool JsonFileExists(const std::string& path)
	{
		if (path.empty()) return false;
		try
		{
			const std::string normalized = TrimSpacesAndQuotes(Win32PathUtils::NormalizeSlashes(path));
			if (!normalized.empty() && Win32PathUtils::ProjectFileExistsUtf8NoThrow(normalized.c_str())) return true;

			std::error_code ec;
			std::filesystem::path fsPath = Win32PathUtils::Utf8ToFsPath(normalized).lexically_normal();
			if (fsPath.is_relative())
			{
				const std::filesystem::path projectRoot = Win32PathUtils::GetProjectRootPath();
				if (!projectRoot.empty())
				{
					fsPath = (projectRoot / fsPath).lexically_normal();
				}
			}
			return std::filesystem::is_regular_file(fsPath, ec) && !ec;
		}
		catch (...)
		{
			return false;
		}
	}

	bool EcsObjectSaveFileExists(const std::string& path)
	{
		return JsonFileExists(path);
	}

	std::string FileNameFromUtf8Path(const std::string& path)
	{
		if (path.empty()) return std::string();
		try
		{
			return Win32PathUtils::FsPathToUtf8Generic(Win32PathUtils::Utf8ToFsPath(path).filename());
		}
		catch (...)
		{
			return path;
		}
	}

	std::string FolderFromUtf8PathOrDefault(const std::string& path, const char* fallbackFolder)
	{
		try
		{
			const std::string trimmed = TrimSpacesAndQuotes(path);
			if (!trimmed.empty())
			{
				const std::filesystem::path parent = Win32PathUtils::Utf8ToFsPath(trimmed).parent_path();
				if (!parent.empty()) return Win32PathUtils::NormalizeSlashes(Win32PathUtils::FsPathToUtf8Generic(parent));
			}
		}
		catch (...) { Debug::LogCaughtExceptionNoThrow("SceneNodes", "ScenePathの親フォルダー解決"); }
		return fallbackFolder ? std::string(fallbackFolder) : std::string();
	}

	std::filesystem::path GetProjectDataSceneFolder()
	{
		try
		{
			const std::filesystem::path projectRoot = Win32PathUtils::GetProjectRootPath();
			if (!projectRoot.empty())
			{
				return (projectRoot / "Data" / "Scene").lexically_normal();
			}
		}
		catch (...) { Debug::LogCaughtExceptionNoThrow("SceneNodes", "Scene保存先の取得"); }
		return std::filesystem::path(kDefaultSceneJsonFolder);
	}

	std::string MakeSceneJsonPathPortable(std::string pathUtf8)
	{
		pathUtf8 = TrimSpacesAndQuotes(Win32PathUtils::NormalizeSlashes(std::move(pathUtf8)));
		if (pathUtf8.empty()) return std::string();

		if (EndsWithIgnoreCase(pathUtf8, ".json") &&
			pathUtf8.find('/') == std::string::npos &&
			pathUtf8.find('\\') == std::string::npos)
		{
			pathUtf8 = std::string(kDefaultSceneJsonFolder) + "/" + pathUtf8;
		}

		try
		{
			std::error_code ec;
			std::filesystem::path fsPath = Win32PathUtils::Utf8ToFsPath(pathUtf8).lexically_normal();
			if (fsPath.is_relative())
			{
				const std::string normalizedLower = [&]()
				{
					std::string lower = Win32PathUtils::NormalizeSlashes(pathUtf8);
					std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c)
					{
						return static_cast<char>(std::tolower(c));
					});
					return lower;
				}();

				const std::filesystem::path projectRoot = Win32PathUtils::GetProjectRootPath();
				const bool looksProjectDataPath = normalizedLower == "data" || normalizedLower.rfind("data/", 0) == 0;
				if (!projectRoot.empty() && looksProjectDataPath)
				{
					fsPath = (projectRoot / fsPath).lexically_normal();
				}
				else
				{
					const std::filesystem::path current = std::filesystem::current_path(ec);
					if (!ec && !current.empty())
					{
						fsPath = (current / fsPath).lexically_normal();
					}
					else if (!projectRoot.empty())
					{
						fsPath = (projectRoot / fsPath).lexically_normal();
					}
				}
			}

			const std::string absoluteUtf8 = Win32PathUtils::FsPathToUtf8Generic(fsPath);
			std::string portable = Win32PathUtils::MakePortableProjectPathUtf8NoThrow(absoluteUtf8.c_str());
			if (!portable.empty())
			{
				return Win32PathUtils::NormalizeSlashes(std::move(portable));
			}
		}
		catch (...) { Debug::LogCaughtExceptionNoThrow("SceneNodes", "Scene参照パスの正規化"); }

		return pathUtf8;
	}

	std::string ResolveEffectiveSceneJsonPath(SceneId id, const std::string& sceneJsonPath)
	{
		std::string path = TrimSpacesAndQuotes(Win32PathUtils::NormalizeSlashes(sceneJsonPath));
		if (path.empty())
		{
			path = SceneManager::Instance().GetDefaultSceneJsonPath(id);
		}
		return TrimSpacesAndQuotes(Win32PathUtils::NormalizeSlashes(path));
	}

	std::string MakeSceneStartRuntimeKey(SceneId id, const std::string& sceneJsonPath)
	{
		std::string path = ResolveEffectiveSceneJsonPath(id, sceneJsonPath);
		std::transform(path.begin(), path.end(), path.begin(), [](unsigned char c)
		{
			return static_cast<char>(std::tolower(c));
		});

		return std::to_string(static_cast<uint32_t>(id)) + "|" + path;
	}

	void MarkNextSceneStartMode(SceneId id, const std::string& sceneJsonPath, SceneStartKind kind)
	{
		SceneStartRuntime().pendingBySceneKey[MakeSceneStartRuntimeKey(id, sceneJsonPath)] = kind;
	}

	void ReserveNextSceneStartMode(SceneId targetId, SceneStartKind kind)
	{
		SceneManager& manager = SceneManager::Instance();
		auto& runtime = SceneStartRuntime();
		runtime.hasNextSceneReservation = true;
		runtime.reservationSourceSceneSerial = manager.GetSceneChangeSerial();
		runtime.reservationTargetSceneId = targetId;
		runtime.reservationKind = kind;
	}

	void MarkChangeSceneStartModeIfNeeded(SceneId targetId, const std::string& sceneJsonPath)
	{
		if (sceneJsonPath.empty()) return;

		SceneManager& manager = SceneManager::Instance();
		const SceneId currentId = manager.GetCurrentSceneId();
		const std::string currentJson = ResolveEffectiveSceneJsonPath(currentId, manager.GetCurrentSceneJsonPath());
		const std::string targetKey = MakeSceneStartRuntimeKey(targetId, sceneJsonPath);
		const std::string currentKey = MakeSceneStartRuntimeKey(currentId, currentJson);

		if (targetKey == currentKey)
		{
			MarkNextSceneStartMode(targetId, sceneJsonPath, SceneStartKind::RetryStart);
			return;
		}

		// 別シーンへの切替は初回開始。古いRetry予約が残っていても上書きする。
		MarkNextSceneStartMode(targetId, sceneJsonPath, SceneStartKind::FirstStart);
	}

	namespace
	{
		SceneStartKind ConsumeCurrentSceneStartModeRaw();
	}

	SceneStartKind ConsumeCurrentSceneStartMode()
	{
		const SceneStartKind kind = ConsumeCurrentSceneStartModeRaw();
		// 同じSceneで2回目以降に消費した結果（手動の再発火ノードなど。予約が無いのでFirstStartになる）で
		// 実際の開始種別を上書きしない。
		auto& runtime = SceneStartRuntime();
		const uint64_t serial = SceneManager::Instance().GetSceneChangeSerial();
		if (runtime.decidedSceneSerial != serial)
		{
			runtime.decidedSceneSerial = serial;
			runtime.decidedKind = kind;
		}
		return kind;
	}

	bool TryGetCurrentSceneStartKind(SceneStartKind& out)
	{
		const auto& runtime = SceneStartRuntime();
		if (runtime.decidedSceneSerial != SceneManager::Instance().GetSceneChangeSerial()) return false;
		out = runtime.decidedKind;
		return true;
	}

	namespace
	{
	SceneStartKind ConsumeCurrentSceneStartModeRaw()
	{
		SceneManager& manager = SceneManager::Instance();
		const SceneId currentId = manager.GetCurrentSceneId();
		auto& runtime = SceneStartRuntime();

		// Reloadノードなどが予約した「次Scene開始種別」を最優先する。
		// SceneIdだけで照合するため、シーンJSONの相対/絶対パス差や slash/case 差で
		// RetryStartがFirstStartへ落ちない。別Sceneへ切り替わった場合は古い予約を破棄する。
		if (runtime.hasNextSceneReservation
			&& manager.GetSceneChangeSerial() != runtime.reservationSourceSceneSerial)
		{
			const bool targetMatched = currentId == runtime.reservationTargetSceneId;
			const SceneStartKind reservedKind = runtime.reservationKind;
			runtime.hasNextSceneReservation = false;
			if (targetMatched)
			{
				// 同じ開始種別を旧JSONパスキーにも予約していた場合は、ここで同時に消費する。
				// unkeyed予約だけ先に消費して古いRetry予約がmapへ残るのを防ぐ。
				const std::string reservedCurrentJson = ResolveEffectiveSceneJsonPath(currentId, manager.GetCurrentSceneJsonPath());
				runtime.pendingBySceneKey.erase(MakeSceneStartRuntimeKey(currentId, reservedCurrentJson));
				return reservedKind;
			}
		}

		const std::string currentJson = ResolveEffectiveSceneJsonPath(currentId, manager.GetCurrentSceneJsonPath());
		const std::string key = MakeSceneStartRuntimeKey(currentId, currentJson);

		auto& pending = runtime.pendingBySceneKey;
		const auto it = pending.find(key);
		if (it != pending.end())
		{
			const SceneStartKind kind = it->second;
			pending.erase(it);
			return kind;
		}

		// 旧Scene.ChangeSceneノードで入った場合も、リトライ予約が無ければ初回開始として扱う。
		return SceneStartKind::FirstStart;
	}
	}

	void EmitSceneStartSignalsToEntity(ECS::World& world, ECS::Entity entity, SceneStartKind kind)
	{
		if (!entity.IsValid() || !world.IsAlive(entity)) return;

		Debug::NodeGraph::EmitProgramSignal(world, entity, SceneStartAnySignal, __FILE__, __LINE__);
		if (kind == SceneStartKind::RetryStart)
		{
			Debug::NodeGraph::EmitProgramSignal(world, entity, SceneRetryStartSignal, __FILE__, __LINE__);
		}
		else
		{
			Debug::NodeGraph::EmitProgramSignal(world, entity, SceneFirstStartSignal, __FILE__, __LINE__);
		}
	}

	std::string MakeSceneJsonDialogPath(const std::string& pathUtf8)
	{
		try
		{
			const std::string portable = MakeSceneJsonPathPortable(pathUtf8);
			if (portable.empty()) return std::string();

			std::string lower = Win32PathUtils::NormalizeSlashes(portable);
			std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c)
			{
				return static_cast<char>(std::tolower(c));
			});

			// 参照ボタンは常にプロジェクトの Data/Scene を起点にする。
			// 以前のノードに別フォルダのパスが残っていても、その場所へ飛ばないようにする。
			if (lower != "data/scene" && lower.rfind("data/scene/", 0) != 0)
			{
				return std::string();
			}

			std::filesystem::path fsPath = Win32PathUtils::Utf8ToFsPath(portable).lexically_normal();
			if (fsPath.is_relative())
			{
				const std::filesystem::path projectRoot = Win32PathUtils::GetProjectRootPath();
				if (!projectRoot.empty())
				{
					fsPath = (projectRoot / fsPath).lexically_normal();
				}
			}
			return Win32PathUtils::FsPathToUtf8Generic(fsPath);
		}
		catch (...)
		{
			return std::string();
		}
	}

	bool OpenSceneJsonFileDialog(std::string& pathUtf8)
	{
		try
		{
			std::error_code ec;
			std::filesystem::create_directories(GetProjectDataSceneFolder(), ec);
		}
		catch (...) { Debug::LogCaughtExceptionNoThrow("SceneNodes", "Scene保存ディレクトリ生成"); }

		std::string pickPath = MakeSceneJsonDialogPath(pathUtf8);
		const bool selected = Win32FileDialog::OpenSingleFileDialog(
			nullptr,
			pickPath,
			GetProjectDataSceneFolder(),
			L"Scene JSON (*.json)\0*.json\0All Files (*.*)\0*.*\0",
			L"json",
			L"Scene JSONを選択");

		if (!selected) return false;

		pathUtf8 = MakeSceneJsonPathPortable(pickPath);
		return !pathUtf8.empty();
	}
}
