#include "Editor/HotReload/Generator/SourceGenerator.h"

#include "Editor/HotReload/HotReloadEditorCommon.h"
#include "Editor/HotReload/HotReloadEditorSettings.h"
#include "Editor/HotReload/Build/PluginBuildRunner.h"
#include "Editor/HotReload/HotReloadOperationQueue.h"
#include "Editor/HotReload/VisualStudio/VsProjectFile.h"
#include "Editor/HotReload/Generator/GeneratorPaths.h"
#include "Editor/HotReload/Generator/SourceTemplates.h"
#include "Editor/HotReload/Generator/ManagedSources.h"
#include "Editor/HotReload/VisualStudio/VsDteAutomation.h"
#include "Editor/HotReload/ShellOpen.h"
#include "Framework/Core/ProjectSettingsBridge.h"

namespace HotReloadTools
{
	bool WriteUtf8TextFileIfChanged(const std::filesystem::path& path, std::string_view textBody)
	{
		// ソース・シェーダー・設定ファイルは UTF-8 BOM なしで統一する。
		// 既存内容と同一なら書き込まない。毎回タイムスタンプを更新すると、
		// Visual Studio 側の次回ビルドで不要な再コンパイル・再リンクが発生するため。
		const auto* newData = textBody.data();
		const size_t newSize = static_cast<size_t>(textBody.size());

		std::ifstream ifs(path, std::ios::binary);
		if (ifs)
		{
			ifs.seekg(0, std::ios::end);
			const std::streamoff endPos = ifs.tellg();
			if (endPos >= 0 && static_cast<size_t>(endPos) == newSize)
			{
				ifs.seekg(0, std::ios::beg);
				std::string oldText(newSize, '\0');
				if (newSize == 0 || ifs.read(oldText.data(), static_cast<std::streamsize>(newSize)))
				{
					if (newSize == 0 || std::memcmp(oldText.data(), newData, newSize) == 0)
					{
						return false;
					}
				}
			}
		}

		std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
		if (!ofs) return false;
		if (newSize > 0)
		{
			ofs.write(newData, static_cast<std::streamsize>(newSize));
		}
		return true;
	}

	void WriteUtf8TextFile(const std::filesystem::path& path, std::string_view textBody)
	{
		(void)WriteUtf8TextFileIfChanged(path, textBody);
	}

	namespace
	{
	bool EnsureSceneIdEnumValue(const std::filesystem::path& sceneIdPath, const std::string& sceneName, std::string& outMessage)
	{
		if (sceneName.rfind("scn_", 0) != 0)
		{
			outMessage = HR_U8("SceneId は scn_ 接頭辞付きScene名だけを登録します。");
			return false;
		}

		std::ifstream ifs(sceneIdPath, std::ios::binary);
		if (!ifs)
		{
			outMessage = std::string(HR_U8("ProjectSceneIds.inl を開けません: ")) + WideToUtf8(sceneIdPath.wstring());
			return false;
		}
		std::string text((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());

		const std::string exact = sceneName + ",";
		if (text.find(exact) != std::string::npos)
		{
			outMessage = std::string(HR_U8("SceneId 登録済み: ")) + sceneName;
			return true;
		}

		// インデント幅に依存しないよう、マーカー本文で探してから行頭へ戻して挿入する。
		const std::string line = "\t" + sceneName + ",\n";
		const std::string marker = "// [HotReloadGeneratedSceneIds]";
		size_t insertPos = text.find(marker);
		if (insertPos != std::string::npos)
		{
			const size_t lineStart = text.rfind('\n', insertPos);
			insertPos = (lineStart == std::string::npos) ? 0 : lineStart + 1;
		}
		else
		{
			insertPos = text.rfind("};");
			if (insertPos == std::string::npos)
			{
				outMessage = HR_U8("ProjectSceneIds.inl にマーカー行 // [HotReloadGeneratedSceneIds] がありません。");
				return false;
			}
		}

		text.insert(insertPos, line);
		if (!WriteUtf8TextFileIfChanged(sceneIdPath, text))
		{
			outMessage = std::string(HR_U8("SceneId 追加は不要でした: ")) + sceneName;
			return true;
		}

		outMessage = std::string(HR_U8("SceneId を追加: SceneId::")) + sceneName;
		return true;
	}
	}

	bool RemoveSceneIdEnumValue(const std::filesystem::path& sceneIdPath, const std::string& sceneName, std::string& outMessage)
	{
		if (sceneName.rfind("scn_", 0) != 0)
		{
			outMessage = HR_U8("SceneId 削除は scn_ 接頭辞付きScene名だけを対象にします。");
			return true;
		}

		std::ifstream ifs(sceneIdPath, std::ios::binary);
		if (!ifs)
		{
			outMessage = std::string(HR_U8("ProjectSceneIds.inl を開けません: ")) + WideToUtf8(sceneIdPath.wstring());
			return false;
		}
		std::string text((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());

		std::istringstream iss(text);
		std::string rebuilt;
		std::string line;
		bool removed = false;
		while (std::getline(iss, line))
		{
			std::string trimmed = TrimCopy(line);
			if (!trimmed.empty() && trimmed.back() == ',')
			{
				trimmed.pop_back();
				trimmed = TrimCopy(trimmed);
			}

			if (trimmed == sceneName)
			{
				removed = true;
				continue;
			}

			rebuilt += line;
			rebuilt += '\n';
		}

		if (!removed)
		{
			outMessage = std::string(HR_U8("SceneId は既にありません: SceneId::")) + sceneName;
			return true;
		}

		(void)WriteUtf8TextFileIfChanged(sceneIdPath, rebuilt);
		outMessage = std::string(HR_U8("SceneId を削除: SceneId::")) + sceneName;
		return true;
	}
	std::string TrimCopy(std::string s)
	{
		auto isSpace = [](unsigned char c) { return std::isspace(c) != 0; };
		const auto first = std::find_if_not(s.begin(), s.end(), [&](char c)
			{
				return isSpace(static_cast<unsigned char>(c));
			});
		const auto last = std::find_if_not(s.rbegin(), s.rend(), [&](char c)
			{
				return isSpace(static_cast<unsigned char>(c));
			}).base();

		if (first >= last)
		{
			return {};
		}
		return std::string(first, last);
	}
	namespace
	{

	bool IsAsciiIdentifierStart(char c)
	{
		return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
	}

	bool IsAsciiIdentifierBody(char c)
	{
		return IsAsciiIdentifierStart(c) || (c >= '0' && c <= '9');
	}

	std::string SanitizeIdentifierLike(std::string name)
	{
		name = TrimCopy(name);
		if (name.empty()) return {};

		for (char& c : name)
		{
			if (!IsAsciiIdentifierBody(c)) c = '_';
		}
		if (!IsAsciiIdentifierStart(name[0]))
		{
			name.insert(name.begin(), '_');
		}
		return name;
	}

	std::string RemoveGeneratedNamePrefix(std::string name)
	{
		name = SanitizeIdentifierLike(std::move(name));
		if (name.rfind("obj_", 0) == 0) return name.substr(4);
		if (name.rfind("cmp_", 0) == 0) return name.substr(4);
		if (name.rfind("sys_", 0) == 0) return name.substr(4);
		if (name.rfind("ecs_", 0) == 0) return name.substr(4);
		if (name.rfind("scn_", 0) == 0) return name.substr(4);
		return name;
	}
	}

	const char* GetGeneratedNamePrefixByKindIndex(int kindIndex)
	{
		switch (kindIndex)
		{
		case 0:
		case 1:
			return "obj_";
		case 2:
			return "ecs_";
		case 3:
			return "cmp_";
		case 4:
			return "sys_";
		case 5:
			return "scn_";
		case 6:
			return "tra_";
		case 7:
			return "lod_";
		default:
			return "obj_";
		}
	}
	std::string GetGeneratedDefaultNameByKindIndex(int kindIndex)
	{
		switch (kindIndex)
		{
		case 0: return "obj_PluginNewObject";
		case 1: return "obj_PluginCommand";
		case 2: return "ecs_PluginInstaller";
		case 3: return "cmp_PluginComponent";
		case 4: return "sys_PluginSystem";
		case 5: return "scn_PluginScene";
		case 6: return "tra_PluginTransition";
		case 7: return "lod_PluginLoading";
		default: return "obj_PluginNewObject";
		}
	}
	std::string SanitizeGeneratedNameForKind(std::string name, int kindIndex)
	{
		std::string core = RemoveGeneratedNamePrefix(std::move(name));
		if (core.empty())
		{
			const std::string def = GetGeneratedDefaultNameByKindIndex(kindIndex);
			core = RemoveGeneratedNamePrefix(def);
		}
		return std::string(GetGeneratedNamePrefixByKindIndex(kindIndex)) + core;
	}
	void UpdateGeneratedNameBufferForKindChange(std::array<char, 128>& buffer, int prevKindIndex, int nextKindIndex)
	{
		if (prevKindIndex == nextKindIndex) return;

		std::string current = buffer.data();
		current = TrimCopy(current);
		if (current.empty())
		{
			const std::string nextName = GetGeneratedDefaultNameByKindIndex(nextKindIndex);
			std::snprintf(buffer.data(), buffer.size(), "%s", nextName.c_str());
			return;
		}

		const std::string prevDefault = GetGeneratedDefaultNameByKindIndex(prevKindIndex);
		const std::string currentSanitized = SanitizeGeneratedNameForKind(current, prevKindIndex);
		std::string nextName;
		if (currentSanitized == prevDefault)
		{
			nextName = GetGeneratedDefaultNameByKindIndex(nextKindIndex);
		}
		else
		{
			nextName = SanitizeGeneratedNameForKind(currentSanitized, nextKindIndex);
		}
		std::snprintf(buffer.data(), buffer.size(), "%s", nextName.c_str());
	}
	std::filesystem::path SanitizeGeneratedRelativeSubdir(const char* requestedUtf8)
	{
		namespace fs = std::filesystem;
		std::string raw = TrimCopy(requestedUtf8 ? requestedUtf8 : "");
		if (raw.empty())
			return {};

		for (char& c : raw)
		{
			if (c == '\\') c = '/';
		}
		const size_t firstNonSeparator = raw.find_first_not_of('/');
		if (firstNonSeparator == std::string::npos)
		{
			return {};
		}
		if (firstNonSeparator > 0)
		{
			raw.erase(0, firstNonSeparator);
		}

		fs::path rel(raw);
		fs::path out;
		for (const auto& part : rel)
		{
			std::string p = part.string();
			if (p.empty() || p == "." || p == "..")
				continue;

			for (char& c : p)
			{
				if (!IsAsciiIdentifierBody(c) && c != '-') c = '_';
			}
			if (!p.empty())
				out /= p;
		}
		return out;
	}
	std::filesystem::path ResolveHotReloadSolutionDirFromDllPath(const std::wstring& dllPathW)
	{
		namespace fs = std::filesystem;

		auto normalizePath = [](fs::path p) -> fs::path
			{
				std::error_code ec;
				p = fs::weakly_canonical(p, ec);
				if (!ec) return p;
				ec.clear();
				return p.lexically_normal();
			};

		auto findProjectRoot = [](fs::path start) -> fs::path
			{
				std::error_code ec;
				if (start.empty()) return {};
				start = start.lexically_normal();

				// ファイルパスが渡された場合は、その親ディレクトリから探索する。
				if (fs::exists(start, ec) && !ec && fs::is_regular_file(start, ec))
				{
					start = start.parent_path();
				}
				else if (start.has_extension())
				{
					start = start.parent_path();
				}

				for (fs::path cur = start; !cur.empty(); )
				{
					ec.clear();
					const bool hasScr = fs::exists(cur / "Scr", ec);
					ec.clear();
					const bool hasPlugin = fs::exists(cur / PROJECT_PLUGIN_NAME, ec);
					if (hasScr && hasPlugin)
						return cur;

					fs::path parent = cur.parent_path();
					if (parent == cur) break;
					cur = parent;
				}
				return {};
			};

		std::error_code ec;
		const fs::path cwd = fs::current_path(ec);
		const fs::path exeDir = fs::path(GetExePathW()).parent_path();

		std::vector<fs::path> candidates;
		if (!dllPathW.empty())
		{
			fs::path dllPath(dllPathW);
			if (dllPath.is_absolute())
			{
				candidates.push_back(dllPath);
			}
			else
			{
				if (!cwd.empty()) candidates.push_back(cwd / dllPath);
				if (!exeDir.empty()) candidates.push_back(exeDir / dllPath);
				// よくあるケース: アプリが <Solution>/x64/Debug から実行され、DLL パスも x64/Debug 配下になる。
				if (!exeDir.empty())
				{
					fs::path p = exeDir;
					if (p.has_parent_path()) p = p.parent_path();
					if (p.has_parent_path()) p = p.parent_path();
					candidates.push_back(p / dllPath);
				}
			}
		}
		if (!cwd.empty()) candidates.push_back(cwd);
		if (!exeDir.empty()) candidates.push_back(exeDir);

		for (auto& c : candidates)
		{
			c = normalizePath(c);
			if (auto root = findProjectRoot(c); !root.empty())
				return root;
		}

		// 旧構成向けのフォールバック（ベストエフォート）。
		if (!dllPathW.empty())
		{
			fs::path p(dllPathW);
			if (p.is_relative() && !cwd.empty())
				p = cwd / p;
			p = normalizePath(p);
			if (p.has_parent_path()) p = p.parent_path();
			if (p.has_parent_path()) p = p.parent_path();
			if (p.has_parent_path()) p = p.parent_path();
			return p;
		}
		return {};
	}
	LastGeneratedPathsState& LastGeneratedPaths()
	{
		static LastGeneratedPathsState s;
		return s;
	}
	namespace
	{




	bool LoadUtf8TextFile_NoThrow(const std::filesystem::path& path, std::string& out)
	{
		std::ifstream ifs(path, std::ios::binary);
		if (!ifs) return false;
		std::string s((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
		if (s.size() >= 3 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF)
			s.erase(0, 3);
		out = std::move(s);
		return true;
	}

	std::string MakeLegacyGenNamespaceFromStem(const std::string& stem)
	{
		std::string ns = "HRGen_" + stem;
		for (char& c : ns)
		{
			if (!IsAsciiIdentifierBody(c)) c = '_';
		}
		if (!IsAsciiIdentifierStart(ns[0]))
			ns.insert(ns.begin(), '_');
		return ns;
	}
	}

	void ReplaceAll(std::string& s, const std::string& from, const std::string& to)
	{
		if (from.empty()) return;
		size_t p = 0;
		while ((p = s.find(from, p)) != std::string::npos)
		{
			s.replace(p, from.size(), to);
			p += to.size();
		}
	}
	namespace
	{

	bool UpgradeLegacyGeneratedCppIfNeeded(const std::filesystem::path& cppPath)
	{
		std::string body;
		if (!LoadUtf8TextFile_NoThrow(cppPath, body)) return false;
		if (body.find("namespace HRGen_") != std::string::npos) return false;

		std::string norm = body;
		norm.erase(std::remove(norm.begin(), norm.end(), '\r'), norm.end());

		const std::string stem = cppPath.stem().string();
		const std::string ns = MakeLegacyGenNamespaceFromStem(stem);

		bool touched = false;
		// プラグイン GameObject 用の旧テンプレート。
		if (norm.find("static constexpr const char* kFactoryKey") != std::string::npos &&
			norm.find("RegisterGameObjectType(kFactoryKey") != std::string::npos)
		{
			ReplaceAll(norm, "namespace\n{\n", "namespace " + ns + "\n{\n");
			ReplaceAll(norm, "RegisterGameObjectType(kFactoryKey, kCategory", "RegisterGameObjectType(" + ns + "::kFactoryKey, " + ns + "::kCategory");
			ReplaceAll(norm, "&CreateRaw", "&" + ns + "::CreateRaw");
			ReplaceAll(norm, "&DestroyRaw", "&" + ns + "::DestroyRaw");
			ReplaceAll(norm, "std::string(\"Spawn \") + kFactoryKey", "std::string(\"Spawn \") + " + ns + "::kFactoryKey");
			ReplaceAll(norm, ", &Cmd_Spawn", ", &" + ns + "::Cmd_Spawn");
			ReplaceAll(norm, "TrySpawn(host, scene, kFactoryKey, true)", ns + "::TrySpawn(host, scene, " + ns + "::kFactoryKey, true)");
			touched = true;
		}
		// コマンド専用の旧テンプレート。
		else if (norm.find("static bool g_enabled") != std::string::npos &&
			norm.find("RegisterTickCallback") != std::string::npos)
		{
			ReplaceAll(norm, "namespace\n{\n", "namespace " + ns + "\n{\n");
			ReplaceAll(norm, "&Cmd_Toggle", "&" + ns + "::Cmd_Toggle");
			ReplaceAll(norm, "&Tick", "&" + ns + "::Tick");
			touched = true;
		}
		// ECS インストーラ用の旧テンプレート。
		else if (norm.find("static void InstallFeature") != std::string::npos &&
			norm.find("RegisterEcsInstaller") != std::string::npos)
		{
			ReplaceAll(norm, "namespace\n{\n", "namespace " + ns + "\n{\n");
			ReplaceAll(norm, "&InstallFeature", "&" + ns + "::InstallFeature");
			ReplaceAll(norm, "&Cmd_Rebuild", "&" + ns + "::Cmd_Rebuild");
			touched = true;
		}

		if (!touched) return false;
		WriteUtf8TextFile(cppPath, norm);
		return true;
	}
	}

	namespace
	{
		// Register_<名前> を持つ HotReload 用ソースか (obj_ / ecs_ / cmp_ / sys_ / scn_ / fn_)。
		// fn_（NodeGraph の関数ノード）も Register_<名前> を持つ。以前は対象外で、CSV.Settings（ステージのクリア記録）など
		// fn_ の関数ノードが一つも登録されず、ノードを通っても何も起きなかった。Register_<名前> を定義している時だけ取り込む。
		bool IsRegisterSourceStem(const std::string& stem, const std::filesystem::path& cppPath, bool& outIsFunction)
		{
			outIsFunction = false;
			for (const char* prefix : { "obj_", "ecs_", "cmp_", "sys_", "scn_" })
			{
				if (stem.rfind(prefix, 0) == 0) return true;
			}
			if (stem.rfind("fn_", 0) != 0) return false;
			std::ifstream in(cppPath, std::ios::binary);
			const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
			outIsFunction = text.find("void Register_" + stem + "(") != std::string::npos;
			return outIsFunction;
		}

		// 登録関数を持つ .cpp を、同じ名前 (stem) は1つだけにして集める。
		struct GeneratedRegisterCollector
		{
			struct Entry
			{
				std::string stem;
				std::string relCppInclude; // generatedDir からの相対パス（/ 区切り、.. を含む場合あり）。並びを安定させるためだけに使う。
			};
			std::filesystem::path generatedDir;
			std::vector<Entry> entries;
			std::set<std::string> usedStems;
			size_t skippedDuplicateStem = 0;

			void TryAdd(const std::filesystem::path& cppPath)
			{
				const std::string stem = cppPath.stem().string();
				bool isFunction = false;
				if (!IsRegisterSourceStem(stem, cppPath, isFunction)) return;
				if (!isFunction) (void)UpgradeLegacyGeneratedCppIfNeeded(cppPath);
				if (!usedStems.insert(stem).second)
				{
					++skippedDuplicateStem;
					return;
				}
				std::error_code ec;
				std::filesystem::path rel = std::filesystem::relative(cppPath, generatedDir, ec);
				if (ec) rel = cppPath;
				entries.push_back(Entry{ stem, rel.generic_string() });
			}
		};

		// root 以下の .cpp を集める。走査した .cpp の数を返す。
		size_t CollectRegisterSources(const std::filesystem::path& root, GeneratedRegisterCollector& collector)
		{
			namespace fs = std::filesystem;
			size_t count = 0;
			std::error_code ec;
			if (!fs::exists(root, ec)) return 0;
			for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec))
			{
				std::error_code fileEc;
				if (!it->is_regular_file(fileEc)) continue;
				const fs::path& path = it->path();
				// 生成コンパイルユニット自身を再帰 include しない。
				if (path.extension() != ".cpp" || path.filename() == "GeneratedObjectsCompileUnit.cpp") continue;
				++count;
				collector.TryAdd(path);
			}
			return count;
		}

		// 標準ルート外で、生成器が記録した追加 .cpp を取り込む。
		// コピー元や古い作業フォルダの絶対パスを、このプロジェクトへ混入させない (今の Scr 配下だけ)。
		void CollectExtraRegisterSources(const std::filesystem::path& generatedDir, GeneratedRegisterCollector& collector,
			size_t& outExtraCount, size_t& outExtraMissing)
		{
			namespace fs = std::filesystem;
			std::vector<fs::path> extraPaths;
			std::string err;
			// 一覧が読めなくても致命的ではないため、Generated のみで継続する。
			if (!LoadHotReloadExtraCppList(GetHotReloadExtraCppListPath(generatedDir), extraPaths, err)) return;
			const fs::path pluginScrRoot = NormalizePathFast(generatedDir.parent_path());
			for (const auto& rawPath : extraPaths)
			{
				const fs::path p = NormalizePathFast(rawPath);
				std::error_code ec;
				if (!fs::exists(p, ec))
				{
					++outExtraMissing;
					continue;
				}
				if (p.extension() != ".cpp") continue;
				const fs::path relToScr = fs::relative(p, pluginScrRoot, ec);
				const bool underCurrentScr = !ec && std::none_of(relToScr.begin(), relToScr.end(),
					[](const fs::path& part) { return part.generic_string() == ".."; });
				if (!underCurrentScr)
				{
					++outExtraMissing;
					continue;
				}
				++outExtraCount;
				collector.TryAdd(p);
			}
		}
	}

	bool RebuildGeneratedHotReloadLists(const std::filesystem::path& generatedDir, std::string& outMessage)
	{
		namespace fs = std::filesystem;
		std::error_code ec;
		if (!fs::exists(generatedDir, ec))
		{
			outMessage = HR_U8("Generated フォルダが見つかりません。");
			return false;
		}

		GeneratedRegisterCollector collector{};
		collector.generatedDir = generatedDir;
		// 1) Generated フォルダ（旧挙動）。2) 通常のプラグイン作成ルート (HotReloadExtraCppList.txt の絶対パス依存を避ける)。
		// TryAdd() では obj_ / cmp_ / sys_ / ecs_ / scn_ / fn_ の .cpp だけを対象にし、関係ない実装ファイルは混ぜない。
		CollectRegisterSources(generatedDir, collector);
		const fs::path pluginScrRoot = generatedDir.parent_path();
		size_t standardRootCount = 0;
		for (const char* rootName : { "Common", "Game", "Editor" })
			standardRootCount += CollectRegisterSources(pluginScrRoot / rootName, collector);
		// 3) 生成器が記録した追加 .cpp。
		size_t extraCount = 0;
		size_t extraMissing = 0;
		CollectExtraRegisterSources(generatedDir, collector, extraCount, extraMissing);

		auto& entries = collector.entries;
		std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b)
			{
				if (a.stem != b.stem) return a.stem < b.stem;
				return a.relCppInclude < b.relCppInclude;
			});

		static constexpr const char* kHeader = "// 自動生成ファイル。手動編集しないこと。\n";
		std::string cppIncludes = kHeader;
		std::string decls = kHeader;
		std::string calls = kHeader;
		if (entries.empty())
		{
			cppIncludes += "// （生成対象の obj_*.cpp / ecs_*.cpp / cmp_*.cpp / sys_*.cpp / scn_*.cpp はありません）\n";
			decls += "// （生成対象の宣言はありません）\n";
			calls += "// （生成対象の登録呼び出しはありません）\n";
		}
		// 新しい導入ルール: obj_/cmp_/sys_/scn_ の .cpp 実体は vcxproj 側で個別コンパイルする。
		// GeneratedObjectsCompileUnit.cpp へ .cpp を集約し続けると、MSVC の C1128(セクション数上限)に到達しやすい。
		// ここでは登録関数の宣言/呼び出しだけを生成し、GeneratedCppIncludes.inl は空に近い状態を保つ。
		for (const auto& e : entries)
		{
			decls += "void Register_" + e.stem + "(HotReload::HostContext& host, HotReload::SceneContext& scene);\n";
			calls += "Register_" + e.stem + "(host, scene);\n";
		}

		const bool wroteIncludes = WriteUtf8TextFileIfChanged(generatedDir / "GeneratedCppIncludes.inl", cppIncludes);
		const bool wroteDecls = WriteUtf8TextFileIfChanged(generatedDir / "GeneratedDeclarations.inl", decls);
		const bool wroteCalls = WriteUtf8TextFileIfChanged(generatedDir / "GeneratedRegisterCalls.inl", calls);
		const bool changedFiles = wroteIncludes || wroteDecls || wroteCalls;

		outMessage = std::string(changedFiles
			? HR_U8("Include/Register 一覧を更新しました。count=")
			: HR_U8("Include/Register 一覧は変更なしです。count=")) + std::to_string(entries.size());
		if (standardRootCount > 0) outMessage += "  standardRoots=" + std::to_string(standardRootCount);
		if (extraCount > 0) outMessage += "  extra=" + std::to_string(extraCount);
		if (extraMissing > 0) outMessage += "  missing=" + std::to_string(extraMissing);
		if (collector.skippedDuplicateStem > 0) outMessage += "  dupSkipped=" + std::to_string(collector.skippedDuplicateStem);
		return true;
	}
	namespace
	{

	const char* GeneratedTemplateKindLabel(GeneratedTemplateKind kind)
	{
		switch (kind)
		{
		case GeneratedTemplateKind::PluginGameObject: return HR_U8("obj_* クラス(GameObject + factory/editor登録)");
		case GeneratedTemplateKind::PluginCommandOnly: return HR_U8("obj_* コマンド / Tick(軽量)");
		case GeneratedTemplateKind::EcsInstaller:      return HR_U8("ecs_* インストーラ");
		case GeneratedTemplateKind::EcsComponent:      return HR_U8("cmp_* コンポーネント(factory/editor登録)");
		case GeneratedTemplateKind::EcsSystem:         return HR_U8("sys_* システム(自動インストール)");
		case GeneratedTemplateKind::PluginScene:       return HR_U8("scn_* Scene(DLL登録 + SceneSwitch表示)");
		case GeneratedTemplateKind::TransitionSceneJson:return HR_U8("tra_* 遷移演出Scene(JSON / Entity・ECS・Node)");
		case GeneratedTemplateKind::LoadingSceneJson:   return HR_U8("lod_* ロード演出Scene(JSON / Entity・ECS・Node)");
		default:                                       return HR_U8("不明");
		}
	}
	}

	std::string EscapeForCppStringLiteral(const std::string& s)
	{
		std::string out;
		out.reserve(s.size() + 8);
		for (char c : s)
		{
			switch (c)
			{
			case '\\': out += "\\\\"; break;
			case '"':  out += "\\\""; break;
			case '\n': out += "\\n"; break;
			case '\r': out += "\\r"; break;
			case '\t': out += "\\t"; break;
			default:   out += c; break;
			}
		}
		return out;
	}
	std::string XmlEscapeAttr(const std::string& s)
	{
		std::string out;
		out.reserve(s.size() + 16);
		for (char c : s)
		{
			switch (c)
			{
			case '&': out += "&amp;"; break;
			case '"': out += "&quot;"; break;
			case '<': out += "&lt;"; break;
			case '>': out += "&gt;"; break;
			default: out += c; break;
			}
		}
		return out;
	}
	bool ReadTextFileRaw(const std::filesystem::path& path, std::string& outText, std::string& outError)
	{
		std::ifstream ifs(path, std::ios::binary);
		if (!ifs)
		{
			outError = std::string(HR_U8("ファイルを開けません: ")) + WideToUtf8(path.wstring());
			return false;
		}
		ifs.seekg(0, std::ios::end);
		std::streamoff size = ifs.tellg();
		ifs.seekg(0, std::ios::beg);
		if (size < 0)
		{
			outError = std::string(HR_U8("ファイルサイズ取得に失敗: ")) + WideToUtf8(path.wstring());
			return false;
		}
		outText.resize(static_cast<size_t>(size));
		if (!outText.empty())
		{
			ifs.read(outText.data(), static_cast<std::streamsize>(outText.size()));
			if (!ifs)
			{
				outError = std::string(HR_U8("ファイル読み込みに失敗: ")) + WideToUtf8(path.wstring());
				return false;
			}
		}
		return true;
	}
	namespace
	{
		GeneratedTemplateKind TemplateKindFromIndex(int kindIndex)
		{
			switch (kindIndex)
			{
			case 1: return GeneratedTemplateKind::PluginCommandOnly;
			case 2: return GeneratedTemplateKind::EcsInstaller;
			case 3: return GeneratedTemplateKind::EcsComponent;
			case 4: return GeneratedTemplateKind::EcsSystem;
			case 5: return GeneratedTemplateKind::PluginScene;
			case 6: return GeneratedTemplateKind::TransitionSceneJson;
			case 7: return GeneratedTemplateKind::LoadingSceneJson;
			default: return GeneratedTemplateKind::PluginGameObject;
			}
		}

		// 無ければ書く。書いたら true。
		bool WriteFileIfMissing(const std::filesystem::path& path, const std::string& body)
		{
			std::error_code ec;
			if (std::filesystem::exists(path, ec)) return false;
			WriteUtf8TextFile(path, body);
			return true;
		}

		// Transition / Loading 用の空 Scene JSON。C++ は生成しない。
		bool CreateSceneJsonTemplate(GeneratedTemplateKind kind, const std::string& name, const std::filesystem::path& outDir, std::string& outMessage)
		{
			const auto jsonPath = outDir / (name + ".json");
			std::string jsonBody;
			if (!MakeSceneJsonFromTemplate(jsonBody, outMessage))
			{
				return false;
			}
			const bool createdJson = WriteFileIfMissing(jsonPath, jsonBody);
			outMessage = std::string(createdJson ? HR_U8("作成: ") : HR_U8("成功: "))
				+ name + " (.json) [" + GeneratedTemplateKindLabel(kind) + "]"
				+ std::string(HR_U8(" / 出力=")) + WideToUtf8(jsonPath.wstring())
				+ HR_U8(" / Change Sceneノードの Transition Scene JSON / Loading Scene JSON から選択できます。");
			return true;
		}

		std::filesystem::path FindSolutionFile(const std::filesystem::path& solutionDir)
		{
			namespace fs = std::filesystem;
			std::error_code ec;
			const fs::path defaultSolution = solutionDir / "Project1.sln";
			if (fs::exists(defaultSolution, ec)) return defaultSolution;
			ec.clear();
			for (fs::directory_iterator it(solutionDir, ec), end; !ec && it != end; it.increment(ec))
			{
				if (it->is_regular_file(ec) && it->path().extension() == ".sln") return it->path();
			}
			return defaultSolution;
		}

		// 起動中の VS・vcxproj/filters の両方へ登録し、結果をまとめた文言を返す。
		std::string RegisterGeneratedFilesWithVisualStudio(const std::filesystem::path& solutionDir,
			const std::filesystem::path& pluginProjectDir, const std::filesystem::path& hPath, const std::filesystem::path& cppPath,
			bool addToRunningVisualStudio)
		{
			std::string vsMsg;
			if (addToRunningVisualStudio)
			{
				// ディスク上の .vcxproj を編集する前に、起動中の VS へ先に登録する。
				// 先に XML を編集すると、VS が再読み込みまで変更を認識せず、
				// AddFile が失敗したり、ソリューションを開き直すまで不可視になったりする。
				const std::filesystem::path solutionFile = FindSolutionFile(solutionDir);
				std::string liveHMsg;
				std::string liveCppMsg;
				TryAddFileToRunningVisualStudioProject(solutionFile, PROJECT_PLUGIN_NAME_W, hPath, false, liveHMsg);
				TryAddFileToRunningVisualStudioProject(solutionFile, PROJECT_PLUGIN_NAME_W, cppPath, false, liveCppMsg);
				vsMsg = std::string(HR_U8("VSライブ登録: ")) + liveHMsg + " / " + liveCppMsg + HR_U8(" / ");
			}

			std::string diskRegisterMsg;
			const bool diskRegisterOk = TryRegisterGeneratedFilesInVsProject(pluginProjectDir, hPath, cppPath, diskRegisterMsg);
			std::string syncProjectMsg;
			const bool syncProjectOk = SynchronizePluginProjectFiles(pluginProjectDir, syncProjectMsg);
			vsMsg += diskRegisterOk ? diskRegisterMsg : (std::string(HR_U8("VS登録失敗: ")) + diskRegisterMsg);
			vsMsg += std::string(HR_U8(" / ")) + (syncProjectOk ? syncProjectMsg : (std::string(HR_U8("VS同期失敗: ")) + syncProjectMsg));
			return vsMsg;
		}
	}

	bool CreateGeneratedHotReloadPluginFiles(const std::wstring& dllPathW,
		const char* requestedNameUtf8,
		const char* requestedSubdirUtf8,
		const char* requestedOutputDirUtf8,
		int kindIndex,
		const char* requestedFactoryKeyUtf8,
		const char* requestedCategoryUtf8,
		bool autoSpawn,
		bool addToVsProjectList,
		std::string& outMessage)
	{
		namespace fs = std::filesystem;
		// 安全のため、未ロード/古い入力パスではなく現在読み込み中のDLLだけを基準にする。
		(void)dllPathW;
		// 生成場所は種類別ルート配下に固定する。
		// Scene は ゲームプラグイン/Scr/Scene、ECS は Scr/ECS/...、GameObject は Scr/GameObject 配下だけを許可する。
		// 以前の「任意フォルダ」指定は構成が崩れやすく、Visual Studio 登録・削除・Generated 再構築の対象が曖昧になるため使わない。
		(void)requestedOutputDirUtf8;

		std::wstring activeDllPathW;
		if (!TryGetLoadedHotReloadSourcePath(activeDllPathW, outMessage)) return false;

		const GeneratedTemplateKind kind = TemplateKindFromIndex(kindIndex);
		const std::string name = SanitizeGeneratedNameForKind(requestedNameUtf8 ? requestedNameUtf8 : "", kindIndex);
		if (name.empty())
		{
			outMessage = HR_U8("クラス名/ファイル名が不正です。");
			return false;
		}
		std::string factoryKey = TrimCopy(requestedFactoryKeyUtf8 ? requestedFactoryKeyUtf8 : "");
		if (factoryKey.empty()) factoryKey = name;
		std::string category = TrimCopy(requestedCategoryUtf8 ? requestedCategoryUtf8 : "");
		if (category.empty()) category = "HotReload";

		const auto solutionDir = ResolveHotReloadSolutionDirFromDllPath(activeDllPathW);
		if (solutionDir.empty())
		{
			outMessage = HR_U8("DLL パスから SolutionDir を解決できませんでした。");
			return false;
		}
		const auto pluginProjectDir = ResolveHotReloadPluginProjectDirFromSolutionDir(solutionDir);
		if (pluginProjectDir.empty())
		{
			outMessage = HR_U8("ゲームプラグイン プロジェクトフォルダを解決できませんでした。");
			return false;
		}
		const auto generatedRootDir = pluginProjectDir / "Scr" / "Generated";
		const auto templateBaseRootDir = GetHotReloadTemplateBaseRootDir(activeDllPathW, kindIndex);
		if (templateBaseRootDir.empty())
		{
			outMessage = HR_U8("テンプレート出力ルートを解決できませんでした。");
			return false;
		}
		const auto relSubdir = SanitizeGeneratedRelativeSubdir(requestedSubdirUtf8);
		const fs::path outDir = relSubdir.empty() ? templateBaseRootDir : (templateBaseRootDir / relSubdir);

		fs::path relToTypeRoot;
		if (!TryGetRelativePathIfUnderRoot(outDir, templateBaseRootDir, relToTypeRoot))
		{
			outMessage = std::string(HR_U8("安全のため、生成先は種類別ルート配下だけに制限しました。root="))
				+ WideToUtf8(templateBaseRootDir.wstring())
				+ HR_U8(" / output=")
				+ WideToUtf8(outDir.wstring());
			return false;
		}

		std::error_code ec;
		fs::create_directories(outDir, ec);
		if (ec)
		{
			outMessage = std::string(HR_U8("出力フォルダの作成に失敗しました: ")) + WideToUtf8(outDir.wstring());
			return false;
		}
		fs::create_directories(generatedRootDir, ec);
		fs::create_directories(templateBaseRootDir, ec);

		if (kind == GeneratedTemplateKind::TransitionSceneJson || kind == GeneratedTemplateKind::LoadingSceneJson)
		{
			return CreateSceneJsonTemplate(kind, name, outDir, outMessage);
		}

		const auto hPath = outDir / (name + ".h");
		const auto cppPath = outDir / (name + ".cpp");

		// テンプレート本体は Generator/Templates/*.tmpl。読めなければ何も書かずに失敗する。
		std::string headerBody;
		std::string cppBody;
		std::string templateError;
		if (!MakeHeaderFromTemplate(kind, name, headerBody, templateError) ||
			!MakeCppFromTemplate(kind, name, factoryKey, category, autoSpawn, cppBody, templateError))
		{
			outMessage = templateError;
			return false;
		}
		const bool createdHeader = WriteFileIfMissing(hPath, headerBody);
		const bool createdCpp = WriteFileIfMissing(cppPath, cppBody);

		std::string sceneIdMsg;
		if (kind == GeneratedTemplateKind::PluginScene)
		{
			const fs::path sceneIdPath = solutionDir / "Scr" / "ProjectConfig" / "ProjectSceneIds.inl";
			if (!EnsureSceneIdEnumValue(sceneIdPath, name, sceneIdMsg))
			{
				outMessage = sceneIdMsg;
				return false;
			}
		}

		// 互換用のコンパイルユニットは残す。
		// ただし .cpp 実体は GeneratedCppIncludes.inl に集約せず、vcxproj 側で個別コンパイルする。
		WriteFileIfMissing(generatedRootDir / "GeneratedObjectsCompileUnit.cpp",
			"#include \"Pch.h\"\n"
			"#include \"GeneratedCppIncludes.inl\"\n");

		std::string rebuildMsg;
		if (!RebuildGeneratedHotReloadLists(generatedRootDir, rebuildMsg))
		{
			outMessage = rebuildMsg;
			return false;
		}

		const std::string vsMsg = RegisterGeneratedFilesWithVisualStudio(solutionDir, pluginProjectDir, hPath, cppPath, addToVsProjectList);

		auto& last = LastGeneratedPaths();
		last.generatedRootDir = generatedRootDir;
		last.generatedDir = outDir;
		last.hPath = hPath;
		last.cppPath = cppPath;
		last.name = name;

		outMessage = std::string(createdHeader || createdCpp ? HR_U8("作成: ") : HR_U8("成功: "))
			+ name + " (.h/.cpp) [" + GeneratedTemplateKindLabel(kind) + "] "
			+ rebuildMsg
			+ (sceneIdMsg.empty() ? "" : (" / " + sceneIdMsg))
			+ " / " + vsMsg
			+ std::string(HR_U8(" / 既定ルート=")) + WideToUtf8(templateBaseRootDir.wstring())
			+ std::string(HR_U8(" / 出力=")) + WideToUtf8(outDir.wstring());
		return true;
	}
}
