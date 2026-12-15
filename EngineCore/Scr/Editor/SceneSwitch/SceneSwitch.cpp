#include "SceneSwitch.h"
#include "Framework/Platform/Win32PathUtils.h"

#include <commdlg.h>

#pragma comment(lib, "Comdlg32.lib")

namespace
{
	bool ContainsIgnoreCase(std::string_view text, std::string_view key)
	{
		if (key.empty()) return true;
		if (text.size() < key.size()) return false;

		auto toLower = [](unsigned char c) { return static_cast<char>(std::tolower(c)); };

		for (size_t i = 0; i + key.size() <= text.size(); ++i)
		{
			bool match = true;
			for (size_t k = 0; k < key.size(); ++k)
			{
				if (toLower(static_cast<unsigned char>(text[i + k])) !=
					toLower(static_cast<unsigned char>(key[k])))
				{
					match = false;
					break;
				}
			}
			if (match) return true;
		}

		return false;
	}

	std::string SceneDisplayName(const SceneEntry& entry)
	{
		std::string out;
		if (!entry.category.empty())
		{
			out += "[";
			out += entry.category;
			out += "] ";
		}

		out += entry.label.empty() ? entry.key : entry.label;

		if (entry.ownerId != 0)
		{
			out += "  (DLL)";
		}
		return out;
	}

	std::string CurrentSceneName(SceneId current)
	{
		if (const SceneEntry* entry = SceneFactory::Instance().Find(current))
		{
			return SceneDisplayName(*entry);
		}

		const auto enumName = magic_enum::enum_name(current);
		if (!enumName.empty())
			return std::string(enumName);

		char buf[64]{};
		std::snprintf(buf, sizeof(buf), "Unknown(0x%08X)", static_cast<uint32_t>(current));
		return buf;
	}

	std::string NormalizeSlashesSceneSwitch(std::string value)
	{
		for (char& c : value)
		{
			if (c == '\\') c = '/';
		}
		while (value.find("//") != std::string::npos)
		{
			value.erase(value.find("//"), 1);
		}
		return value;
	}

	bool EndsWithJsonSceneSwitch(std::string_view value)
	{
		if (value.size() < 5) return false;
		const std::string tail(value.substr(value.size() - 5));
		return ContainsIgnoreCase(tail, ".json");
	}

	std::string EnsureJsonExtensionSceneSwitch(std::string value)
	{
		value = NormalizeSlashesSceneSwitch(std::move(value));
		if (!value.empty() && !EndsWithJsonSceneSwitch(value))
		{
			value += ".json";
		}
		return value;
	}

	std::string MakeSafeSceneFileNameSceneSwitch(SceneId current)
	{
		std::string name = CurrentSceneName(current);
		std::string out;
		out.reserve(name.size());
		for (char c : name)
		{
			const unsigned char u = static_cast<unsigned char>(c);
			if (std::isalnum(u) || c == '_' || c == '-') out.push_back(c);
		}
		if (out.empty()) out = "Scene";
		return out + ".json";
	}

	std::string GetNormalSceneSavePathSceneSwitch(SceneId current)
	{
		std::string path = NormalizeSlashesSceneSwitch(SceneManager::Instance().GetCurrentSceneJsonPath());
		if (!path.empty()) return EnsureJsonExtensionSceneSwitch(path);
		return "Data/Scene/" + MakeSafeSceneFileNameSceneSwitch(current);
	}

	std::filesystem::path ProjectRootOrCurrentSceneSwitch()
	{
		std::error_code ec;
		std::filesystem::path root = Win32PathUtils::GetProjectRootPath();
		if (root.empty()) root = std::filesystem::current_path(ec);
		return root;
	}

	std::filesystem::path ResolveInitialSceneDialogPathSceneSwitch(const std::string& selectedPathUtf8, SceneId current)
	{
		namespace fs = std::filesystem;
		std::string baseUtf8 = selectedPathUtf8.empty() ? GetNormalSceneSavePathSceneSwitch(current) : selectedPathUtf8;
		baseUtf8 = EnsureJsonExtensionSceneSwitch(baseUtf8);

		fs::path p = Win32PathUtils::Utf8ToFsPath(baseUtf8);
		if (p.is_relative()) p = ProjectRootOrCurrentSceneSwitch() / p;
		p = p.lexically_normal();

		const fs::path parent = p.parent_path();
		std::error_code ec;
		if (!parent.empty()) fs::create_directories(parent, ec);
		return p;
	}

	// Scene JSON の保存先 (forSave) / 読み込み元を選ぶダイアログ。選んだパスはプロジェクト相対にして pathUtf8 へ返す。
	bool SelectSceneJsonFileDialogSceneSwitch(std::string& pathUtf8, SceneId current, bool forSave)
	{
		namespace fs = std::filesystem;
		const fs::path root = ProjectRootOrCurrentSceneSwitch();
		const fs::path initialPath = ResolveInitialSceneDialogPathSceneSwitch(pathUtf8, current);
		const std::wstring initialDirWide = initialPath.parent_path().wstring();

		wchar_t fileName[MAX_PATH * 4]{};
		wcsncpy_s(fileName, initialPath.filename().wstring().c_str(), _TRUNCATE);

		OPENFILENAMEW ofn{};
		ofn.lStructSize = sizeof(ofn);
		ofn.hwndOwner = ::GetActiveWindow();
		ofn.lpstrInitialDir = initialDirWide.empty() ? nullptr : initialDirWide.c_str();
		ofn.lpstrFile = fileName;
		ofn.nMaxFile = static_cast<DWORD>(sizeof(fileName) / sizeof(fileName[0]));
		ofn.lpstrFilter = L"Scene JSON (*.json)\0*.json\0All Files (*.*)\0*.*\0";
		ofn.lpstrDefExt = L"json";
		ofn.nFilterIndex = 1;
		if (forSave)
		{
			ofn.lpstrTitle = L"Scene JSON の保存先を選択 / 新規作成";
			ofn.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_OVERWRITEPROMPT;
			if (!::GetSaveFileNameW(&ofn)) return false;
		}
		else
		{
			ofn.lpstrTitle = L"Scene JSON の読み込み元を選択";
			ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
			if (!::GetOpenFileNameW(&ofn)) return false;
		}

		const fs::path selected = fs::path(std::wstring(fileName)).lexically_normal();
		std::string portable = Win32PathUtils::MakeRelativeUtf8PathNoThrow(selected, root);
		if (portable.empty()) portable = Win32PathUtils::WideToUtf8Path(selected.wstring());
		if (portable.empty()) return false;

		pathUtf8 = EnsureJsonExtensionSceneSwitch(portable);
		return true;
	}

	bool SceneJsonFileExistsSceneSwitch(const std::string& pathUtf8)
	{
		if (pathUtf8.empty()) return false;
		if (Win32PathUtils::ProjectFileExistsUtf8NoThrow(pathUtf8.c_str())) return true;
		return Win32PathUtils::FileExistsUtf8NoThrow(pathUtf8.c_str());
	}

	// 名前で絞り込める Scene 一覧。選ぶとその Scene へ切り替える。
	void DrawSceneSelectCombo(SceneId current)
	{
		static char s_filter[64] = "";
		ImGui::InputTextWithHint("フィルター###Filter", "type to filter (e.g. scn_)", s_filter, IM_ARRAYSIZE(s_filter));

		const std::string currentName = CurrentSceneName(current);
		const auto& entries = SceneFactory::Instance().List();
		ImGui::TextDisabled("登録シーン数: %d", static_cast<int>(entries.size()));
		if (!ImGui::BeginCombo("シーン###Scene", currentName.c_str())) return;

		const std::string_view key{ s_filter };
		for (const auto& entry : entries)
		{
			const std::string name = SceneDisplayName(entry);
			if (!ContainsIgnoreCase(name + " " + entry.key, key)) continue;
			const bool selected = (entry.id == current);
			if (ImGui::Selectable(name.c_str(), selected)) SceneManager::Instance().ChangeScene(entry.id);
			if (selected) ImGui::SetItemDefaultFocus();
		}
		ImGui::EndCombo();
	}

	// 保存先・読み込み元に選んだ JSON。未選択なら通常の Scene ファイルを使う。
	struct SceneFileSelection
	{
		std::string saveTarget;
		std::string loadTarget;
		std::string status;
	};

	void DrawSceneTargetInfo(const SceneFileSelection& files, const std::string& normalSavePath, const std::string& effectiveLoadPath)
	{
		const bool hasSave = !files.saveTarget.empty();
		const bool hasLoad = !files.loadTarget.empty();
		ImGui::TextWrapped("保存先: %s", hasSave ? files.saveTarget.c_str() : "Normal scene file");
		if (!hasSave) ImGui::TextDisabled("通常保存: %s", normalSavePath.c_str());
		else ImGui::TextDisabled("選択中のJSONへ保存します。読み込み元が未選択の場合は、このJSONを読み込みます。");

		ImGui::TextWrapped("読込先: %s", (hasLoad || hasSave) ? effectiveLoadPath.c_str() : "Normal scene file");
		if (!hasLoad && !hasSave) ImGui::TextDisabled("通常読込: %s", normalSavePath.c_str());
		else if (hasLoad) ImGui::TextDisabled("選択中のJSONからLoadします。");
		else ImGui::TextDisabled("読み込み元が未選択のため、保存先から読み込みます。");
	}

	void DrawSceneSaveLoad(BaseScene& scene, SceneId current)
	{
		static SceneFileSelection s_files;
		const bool hasSelectedSaveTarget = !s_files.saveTarget.empty();
		const bool hasSelectedLoadTarget = !s_files.loadTarget.empty();
		const std::string normalSavePath = GetNormalSceneSavePathSceneSwitch(current);
		// Load Target 未選択なら Save Target、どちらも無ければ通常ファイルから読む。
		const std::string effectiveLoadPath = hasSelectedLoadTarget
			? s_files.loadTarget
			: (hasSelectedSaveTarget ? s_files.saveTarget : normalSavePath);

		ImGui::SeparatorText("シーンの保存・読み込み");
		DrawSceneTargetInfo(s_files, normalSavePath, effectiveLoadPath);

		if (ImGui::Button("保存先を選択...") && SelectSceneJsonFileDialogSceneSwitch(s_files.saveTarget, current, true))
		{
			s_files.status = "Save target: " + s_files.saveTarget;
		}
		ImGui::SameLine();
		if (ImGui::Button("ロード元を選択..."))
		{
			std::string initialLoadTarget = effectiveLoadPath;
			if (SelectSceneJsonFileDialogSceneSwitch(initialLoadTarget, current, false))
			{
				s_files.loadTarget = initialLoadTarget;
				s_files.status = "Load target: " + s_files.loadTarget;
			}
		}
		ImGui::SameLine();
		ImGui::BeginDisabled(!hasSelectedSaveTarget && !hasSelectedLoadTarget);
		if (ImGui::Button("選択をリセット"))
		{
			s_files.saveTarget.clear();
			s_files.loadTarget.clear();
			s_files.status = "Scene file selection reset. Normal scene file will be used.";
		}
		ImGui::EndDisabled();

		if (ImGui::Button("シーンを保存###Save Scene"))
		{
			if (hasSelectedSaveTarget)
			{
				const bool ok = scene.SaveJsonFile(s_files.saveTarget);
				s_files.status = (ok ? "Saved: " : "Save failed: ") + s_files.saveTarget;
			}
			else
			{
				scene.SaveJson();
				s_files.status = "Saved normal scene file: " + normalSavePath;
			}
		}
		ImGui::SameLine();
		const bool sceneLoadBusy = SceneManager::Instance().IsSceneResourceMutationInProgress();
		ImGui::BeginDisabled(sceneLoadBusy);
		if (ImGui::Button("シーンを読み込む###Load Scene"))
		{
			const bool loadFromSelectedFile = hasSelectedLoadTarget || hasSelectedSaveTarget;
			const std::string& loadPath = effectiveLoadPath;
			if (!SceneJsonFileExistsSceneSwitch(loadPath))
			{
				s_files.status = "Load failed. File not found: " + loadPath;
			}
			else
			{
				// Do not rebuild the current World in-place. Use the same asynchronous cache/warmup/
				// incremental component path as a normal Cut scene switch, then atomically swap Worlds.
				SceneManager::Instance().RequestChangeSceneCutWithJson(current, loadPath);
				s_files.saveTarget = loadPath;
				if (loadFromSelectedFile) s_files.loadTarget = loadPath;
				else s_files.loadTarget.clear();
				s_files.status = "Loading asynchronously: " + loadPath;
			}
		}
		ImGui::EndDisabled();
		if (sceneLoadBusy)
		{
			ImGui::SameLine();
			ImGui::TextDisabled("読み込み中...");
		}

		if (!s_files.status.empty()) ImGui::TextWrapped("%s", s_files.status.c_str());
		ImGui::TextDisabled("tra/lodを作る時は、保存先を選択で Data/SceneTransition/Transition または Loading に移動し、tra_名前.json / lod_名前.json として保存してください。未選択なら従来通り通常Scene保存です。");
	}
}

void SceneSwitch::Init()
{
}

void SceneSwitch::DrawUI()
{
	ImGui::Begin("シーン切り替え###Scene Switch");

	const SceneId current = SceneManager::Instance().GetCurrentSceneId();
	DrawSceneSelectCombo(current);

	ImGui::Separator();
	if (BaseScene* scene = SceneManager::Instance().GetCurrentScene())
	{
		if (!scene->GetSceneKey().empty()) ImGui::TextDisabled("キー: %s", scene->GetSceneKey().c_str());
		if (!scene->GetSceneCategory().empty()) ImGui::TextDisabled("カテゴリ: %s", scene->GetSceneCategory().c_str());
		if (scene->GetSceneOwnerId() != 0)
		{
			ImGui::TextDisabled("読み込み元: HotReload DLL / 所有ID=%llu", static_cast<unsigned long long>(scene->GetSceneOwnerId()));
		}
		DrawSceneSaveLoad(*scene, current);
	}

	ImGui::End();
}
