#include "Editor/HotReload/VisualStudio/VsProjectFile.h"

#include "Editor/HotReload/HotReloadEditorCommon.h"
#include "Editor/HotReload/HotReloadEditorSettings.h"
#include "Editor/HotReload/Build/PluginBuildRunner.h"
#include "Editor/HotReload/HotReloadOperationQueue.h"
#include "Editor/HotReload/Generator/SourceGenerator.h"
#include "Editor/HotReload/Generator/GeneratorPaths.h"
#include "Editor/HotReload/Generator/SourceTemplates.h"
#include "Editor/HotReload/Generator/ManagedSources.h"
#include "Editor/HotReload/VisualStudio/VsDteAutomation.h"
#include "Editor/HotReload/ShellOpen.h"
#include "Framework/Core/ProjectSettingsBridge.h"

namespace HotReloadTools
{
	std::filesystem::path GetHotReloadExtraCppListPath(const std::filesystem::path& generatedRootDir)
	{
		return generatedRootDir / "HotReloadExtraCppList.txt";
	}
	std::filesystem::path NormalizePathFast(std::filesystem::path p)
	{
		namespace fs = std::filesystem;
		if (p.empty()) return {};
		std::error_code ec;
		p = fs::absolute(p, ec);
		ec.clear();
		auto c = fs::weakly_canonical(p, ec);
		if (!ec) return c;
		return p.lexically_normal();
	}
	std::wstring ToLowerW(std::wstring s)
	{
		for (auto& ch : s) ch = static_cast<wchar_t>(::towlower(ch));
		return s;
	}
	bool LoadHotReloadExtraCppList(const std::filesystem::path& listPath,
		std::vector<std::filesystem::path>& outPaths,
		std::string& outError)
	{
		outPaths.clear();
		outError.clear();

		namespace fs = std::filesystem;
		std::error_code ec;
		if (!fs::exists(listPath, ec))
			return true;

		std::string txt;
		if (!ReadTextFileRaw(listPath, txt, outError))
			return false;

		size_t i = 0;
		while (i <= txt.size())
		{
			size_t j = txt.find_first_of("\r\n", i);
			if (j == std::string::npos) j = txt.size();
			std::string line = txt.substr(i, j - i);
			i = j + 1;
			if (i < txt.size() && txt[i - 1] == '\r' && txt[i] == '\n') ++i;

			line = TrimCopy(line);
			if (line.empty()) continue;
			if (line[0] == '#') continue;

			fs::path p = fs::path(Utf8ToWide(line.c_str()));
			if (!p.empty())
				outPaths.push_back(p);
		}
		return true;
	}
	bool SaveHotReloadExtraCppList(const std::filesystem::path& listPath,
		const std::vector<std::filesystem::path>& paths,
		std::string& outError)
	{
		outError.clear();
		std::string body;
		for (const auto& p : paths)
		{
			if (p.empty()) continue;
			body += WideToUtf8(NormalizePathFast(p).wstring());
			body += "\n";
		}
		WriteUtf8TextFile(listPath, body);
		return true;
	}
	namespace
	{

	bool AppendHotReloadExtraCpp(const std::filesystem::path& generatedRootDir,
		const std::filesystem::path& cppPath,
		std::string& outMessage)
	{
		outMessage.clear();
		if (generatedRootDir.empty() || cppPath.empty())
		{
			outMessage = HR_U8("ExtraCppList: パスが空です。");
			return false;
		}

		const auto listPath = GetHotReloadExtraCppListPath(generatedRootDir);

		std::vector<std::filesystem::path> paths;
		std::string err;
		if (!LoadHotReloadExtraCppList(listPath, paths, err))
		{
			outMessage = err;
			return false;
		}

		const std::wstring keyNew = ToLowerW(NormalizePathFast(cppPath).wstring());
		bool exists = false;
		for (const auto& p : paths)
		{
			if (ToLowerW(NormalizePathFast(p).wstring()) == keyNew)
			{
				exists = true;
				break;
			}
		}
		if (!exists)
		{
			paths.push_back(NormalizePathFast(cppPath));
			SaveHotReloadExtraCppList(listPath, paths, err);
			outMessage = HR_U8("ExtraCppList: 追加しました。");
		}
		else
		{
			outMessage = HR_U8("ExtraCppList: 既に登録済みです。");
		}
		return true;
	}


	namespace
	{
		// ---- vcxproj / filters の XML をメモリ上で編集する道具 ----
		// ファイル単位の Ensure*Entry と、Scr 全体をまとめて登録する同期処理で共用する。
		// 同期処理は1ファイルごとに読み書きせず、全項目を反映してから1回だけ書く。

		std::string XmlEscapeText(const std::string& s)
		{
			std::string out;
			out.reserve(s.size() + 16);
			for (char c : s)
			{
				switch (c)
				{
				case '&': out += "&amp;"; break;
				case '<': out += "&lt;"; break;
				case '>': out += "&gt;"; break;
				default: out += c; break;
				}
			}
			return out;
		}

		std::string XmlUnescape(std::string s)
		{
			static const std::pair<const char*, const char*> kEntities[] = {
				{ "&quot;", "\"" }, { "&apos;", "'" }, { "&lt;", "<" }, { "&gt;", ">" }, { "&amp;", "&" },
			};
			for (const auto& [from, to] : kEntities)
			{
				const size_t fromLen = std::strlen(from);
				const size_t toLen = std::strlen(to);
				size_t pos = 0;
				while ((pos = s.find(from, pos)) != std::string::npos)
				{
					s.replace(pos, fromLen, to);
					pos += toLen;
				}
			}
			return s;
		}

		std::string ToLowerAscii(std::string s)
		{
			std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return s;
		}

		// 前後の空白・タブと、直後の改行1つも含めて [begin, end) を消す。消した先頭位置を返す。
		size_t EraseXmlLine(std::string& xml, size_t begin, size_t end)
		{
			while (begin > 0 && (xml[begin - 1] == ' ' || xml[begin - 1] == '\t')) --begin;
			if (end < xml.size() && xml[end] == '\r') ++end;
			if (end < xml.size() && xml[end] == '\n') ++end;
			xml.erase(begin, end - begin);
			return begin;
		}

		// <tag ...> から対応する終端 (自己終了なら '>' の次、そうでなければ </tag> の後) までの範囲。
		bool ResolveXmlNodeEnd(const std::string& xml, size_t openPos, size_t tagEnd, const std::string& closeTag, size_t& outEnd)
		{
			if (tagEnd > openPos && xml[tagEnd - 1] == '/')
			{
				outEnd = tagEnd + 1;
				return true;
			}
			const size_t closePos = xml.find(closeTag, tagEnd + 1);
			if (closePos == std::string::npos) return false;
			outEnd = closePos + closeTag.size();
			return true;
		}

		// tagName で Include 属性が includeAttr の項目ノードを探す。
		bool FindIncludeItemNode(const std::string& xml, const std::string& tagName, const std::string& includeAttr,
			size_t& outBegin, size_t& outEnd)
		{
			const std::string openPrefix = "<" + tagName;
			const std::string closeTag = "</" + tagName + ">";
			size_t searchPos = 0;
			while (true)
			{
				const size_t openPos = xml.find(openPrefix, searchPos);
				if (openPos == std::string::npos) return false;
				const size_t tagEnd = xml.find('>', openPos);
				if (tagEnd == std::string::npos) return false;
				const size_t attrPos = xml.find(includeAttr, openPos);
				if (attrPos == std::string::npos || attrPos > tagEnd)
				{
					searchPos = tagEnd + 1;
					continue;
				}
				outBegin = openPos;
				return ResolveXmlNodeEnd(xml, openPos, tagEnd, closeTag, outEnd);
			}
		}

		size_t FindCppTargetsImport(const std::string& xml)
		{
			return xml.find("<Import Project=\"$(VCTargetsPath)\\Microsoft.Cpp.targets\"");
		}

		// Microsoft.Cpp.targets の Import より前 (無ければ </Project> の前) に ItemGroup を足す。
		bool InsertItemGroupBeforeTargets(std::string& xml, const std::string& node)
		{
			size_t insertPos = FindCppTargetsImport(xml);
			if (insertPos == std::string::npos) insertPos = xml.rfind("</Project>");
			if (insertPos == std::string::npos) return false;

			std::string block = "  <ItemGroup>\n" + node;
			if (block.back() != '\n') block += "\n";
			block += "  </ItemGroup>\n";
			xml.insert(insertPos, block);
			return true;
		}

		// targets Import より後ろに置かれた項目は VS で正しく扱われないため、前へ移す。
		bool MoveItemBeforeTargetsIfNeeded(std::string& xml, const std::string& tagName, const std::string& includeAttr)
		{
			const size_t importPos = FindCppTargetsImport(xml);
			if (importPos == std::string::npos) return false;
			size_t nodeBegin = 0;
			size_t nodeEnd = 0;
			if (!FindIncludeItemNode(xml, tagName, includeAttr, nodeBegin, nodeEnd) || nodeBegin < importPos) return false;

			const std::string node = xml.substr(nodeBegin, nodeEnd - nodeBegin);
			EraseXmlLine(xml, nodeBegin, nodeEnd);
			return InsertItemGroupBeforeTargets(xml, node);
		}

		// 旧ルールで付けた ExcludedFromBuild を外し、.cpp を個別コンパイルへ戻す。
		bool StripExcludedFromBuild(std::string& xml, const std::string& includeAttr)
		{
			size_t begin = 0;
			size_t end = 0;
			if (!FindIncludeItemNode(xml, "ClCompile", includeAttr, begin, end)) return false;
			const size_t tagEnd = xml.find('>', begin);
			// 既に通常コンパイル対象の self-closing 項目なので変更不要。
			if (xml[tagEnd - 1] == '/') return false;

			const size_t bodyBegin = tagEnd + 1;
			const size_t bodyEnd = end - std::strlen("</ClCompile>");
			const std::string body = xml.substr(bodyBegin, bodyEnd - bodyBegin);
			std::string filtered;
			bool changed = false;
			size_t lineStart = 0;
			while (lineStart < body.size())
			{
				size_t lineEnd = body.find('\n', lineStart);
				if (lineEnd == std::string::npos) lineEnd = body.size();
				const size_t excludedPos = body.find("<ExcludedFromBuild", lineStart);
				if (excludedPos != std::string::npos && excludedPos < lineEnd)
				{
					changed = true;
				}
				else
				{
					filtered.append(body, lineStart, lineEnd - lineStart);
					if (lineEnd < body.size()) filtered += '\n';
				}
				lineStart = (lineEnd < body.size()) ? lineEnd + 1 : body.size();
			}
			if (changed) xml.replace(bodyBegin, bodyEnd - bodyBegin, filtered);
			return changed;
		}

		bool EnsureProjectItemInXml(std::string& xml, const char* itemTag, const std::string& includePath, std::string& outMessage)
		{
			const std::string tagName = itemTag ? itemTag : "";
			const std::string includeAttr = "Include=\"" + XmlEscapeAttr(includePath) + "\"";

			if (xml.find(includeAttr) != std::string::npos)
			{
				bool changed = MoveItemBeforeTargetsIfNeeded(xml, tagName, includeAttr);
				if (tagName == "ClCompile" && StripExcludedFromBuild(xml, includeAttr)) changed = true;
				outMessage = changed
					? HR_U8("vcxproj: 既存項目を通常領域へ移動し、個別コンパイル設定へ修復しました。")
					: HR_U8("vcxproj: 既に登録済みです。");
				return true;
			}

			if (xml.find("</Project>") == std::string::npos)
			{
				outMessage = HR_U8("vcxproj XML の終端(</Project>)が見つかりません。");
				return false;
			}

			// 新しい導入ルールでは .cpp を GeneratedObjectsCompileUnit.cpp に集約しない。
			// そのため ClCompile も ExcludedFromBuild にせず、通常の個別コンパイル項目として追加する。
			const std::string node = "    <" + tagName + " " + includeAttr + " />\n";
			if (!InsertItemGroupBeforeTargets(xml, node))
			{
				outMessage = HR_U8("vcxproj に ItemGroup を挿入できませんでした。");
				return false;
			}
			outMessage = HR_U8("vcxproj を更新しました。");
			return true;
		}

		// 旧ライブ登録処理で作られた不正な Filter を削除する。
		// VCProject.AddFilter に "Scr\\GameObject" を直接渡すと、VS が "Scr%255cGameObject" として保存する場合がある。
		// この状態だとソリューションエクスプローラーの階層表示が壊れる。
		void RemoveEncodedSeparatorFilterDefs(std::string& xml)
		{
			static constexpr const char* kFilterOpen = "<Filter Include=\"";
			size_t pos = 0;
			while ((pos = xml.find(kFilterOpen, pos)) != std::string::npos)
			{
				const size_t includeStart = pos + std::strlen(kFilterOpen);
				const size_t includeEnd = xml.find('"', includeStart);
				if (includeEnd == std::string::npos) break;
				const std::string lower = ToLowerAscii(xml.substr(includeStart, includeEnd - includeStart));
				const bool bad = lower.find("%5c") != std::string::npos || lower.find("%255c") != std::string::npos ||
					lower.find("%2f") != std::string::npos || lower.find("%252f") != std::string::npos;
				if (!bad)
				{
					pos = includeEnd + 1;
					continue;
				}

				const size_t tagEnd = xml.find('>', includeEnd);
				if (tagEnd == std::string::npos) break;
				const size_t close = xml.find("</Filter>", tagEnd);
				if (close == std::string::npos) break;
				size_t eraseEnd = close + std::strlen("</Filter>");
				while (eraseEnd < xml.size() && (xml[eraseEnd] == '\r' || xml[eraseEnd] == '\n')) ++eraseEnd;
				size_t eraseStart = xml.rfind('\n', pos);
				eraseStart = (eraseStart == std::string::npos) ? pos : (eraseStart + 1);
				xml.erase(eraseStart, eraseEnd - eraseStart);
				pos = eraseStart;
			}
		}

		std::string MakeGuidString()
		{
			GUID g{};
			if (CoCreateGuid(&g) != S_OK) return "{00000000-0000-0000-0000-000000000000}";
			char buf[64] = {};
			std::snprintf(buf, sizeof(buf),
				"{%08lX-%04hX-%04hX-%02hhX%02hhX-%02hhX%02hhX%02hhX%02hhX%02hhX%02hhX}",
				(unsigned long)g.Data1, (unsigned short)g.Data2, (unsigned short)g.Data3,
				(unsigned char)g.Data4[0], (unsigned char)g.Data4[1],
				(unsigned char)g.Data4[2], (unsigned char)g.Data4[3], (unsigned char)g.Data4[4],
				(unsigned char)g.Data4[5], (unsigned char)g.Data4[6], (unsigned char)g.Data4[7]);
			return std::string(buf);
		}

		// Visual Studio の .vcxproj.filters では、明示的な <Filter> 定義が必要になる場合がある。
		// "A\B\C" の場合は "A"、"A\B"、"A\B\C" を順に、先頭の ItemGroup（Filter 定義グループ）へ定義する。
		bool EnsureFilterDefinitions(std::string& xml, const std::string& fullFilterPath)
		{
			const size_t firstItemGroupEnd = xml.find("  </ItemGroup>");
			if (firstItemGroupEnd == std::string::npos) return false;

			std::string prefix;
			std::string insertBlock;
			size_t segBegin = 0;
			while (segBegin <= fullFilterPath.size())
			{
				size_t segEnd = fullFilterPath.find_first_of("\\/", segBegin);
				if (segEnd == std::string::npos) segEnd = fullFilterPath.size();
				if (segEnd > segBegin)
				{
					if (!prefix.empty()) prefix += "\\";
					prefix.append(fullFilterPath, segBegin, segEnd - segBegin);
					const std::string filterDef = "<Filter Include=\"" + XmlEscapeAttr(prefix) + "\"";
					if (xml.find(filterDef) == std::string::npos)
					{
						insertBlock += "    " + filterDef + ">\n";
						insertBlock += "      <UniqueIdentifier>" + MakeGuidString() + "</UniqueIdentifier>\n";
						insertBlock += "    </Filter>\n";
					}
				}
				segBegin = segEnd + 1;
			}
			if (!insertBlock.empty()) xml.insert(firstItemGroupEnd, insertBlock);
			return true;
		}

		bool EnsureFiltersItemInXml(std::string& xml, const char* itemTag, const std::string& includePath,
			const std::string& filterName, std::string& outMessage)
		{
			RemoveEncodedSeparatorFilterDefs(xml);
			// 親階層を含め、先に Filter 定義を用意する。
			if (!EnsureFilterDefinitions(xml, filterName))
			{
				outMessage = "filters XML の先頭 ItemGroup が見つからず、Filter 定義を追加できませんでした。";
				return false;
			}

			const std::string escapedInclude = XmlEscapeAttr(includePath);
			const std::string filterLine = "      <Filter>" + XmlEscapeText(filterName) + "</Filter>\n";
			const size_t includePos = xml.find("Include=\"" + escapedInclude + "\"");
			if (includePos == std::string::npos)
			{
				const size_t projectEnd = xml.rfind("</Project>");
				if (projectEnd == std::string::npos)
				{
					outMessage = "filters XML の終端(</Project>)が見つかりません。";
					return false;
				}
				xml.insert(projectEnd, std::string("  <ItemGroup>\n    <") + itemTag + " Include=\"" + escapedInclude + "\">\n" +
					filterLine + "    </" + itemTag + ">\n  </ItemGroup>\n");
				outMessage = "vcxproj.filters を更新しました。";
				return true;
			}

			// 既に項目がある場合は、実フォルダ構造に合うよう Visual Studio の Filter を修復する。
			// 古い生成項目は <ClCompile Include="Scr\ECS\Component\cmp_X.cpp" /> のような自己終了タグになっている場合がある。
			// この形式では VS 上でプロジェクト直下に表示されるため、<Filter> を持つノード形式へ変換する。
			const std::string openPrefix = std::string("<") + itemTag;
			const std::string closeTag = std::string("</") + itemTag + ">";
			const size_t nodeStart = xml.rfind(openPrefix, includePos);
			const size_t tagEnd = (nodeStart == std::string::npos) ? std::string::npos : xml.find('>', nodeStart);
			if (nodeStart == std::string::npos || tagEnd == std::string::npos)
			{
				outMessage = "filters: 既存項目のXMLノードを解決できませんでした。";
				return false;
			}
			if (tagEnd > nodeStart && xml[tagEnd - 1] == '/')
			{
				xml.replace(nodeStart, tagEnd - nodeStart + 1,
					openPrefix + " Include=\"" + escapedInclude + "\">\n" + filterLine + "    " + closeTag);
				outMessage = "filters: self-closing項目をFilter付きに修復しました。";
				return true;
			}

			const size_t closePos = xml.find(closeTag, tagEnd + 1);
			if (closePos == std::string::npos)
			{
				outMessage = "filters: 既存項目の閉じタグが見つかりません。";
				return false;
			}
			const size_t fpos = xml.find("<Filter>", tagEnd + 1);
			if (fpos == std::string::npos || fpos >= closePos)
			{
				xml.insert(closePos, filterLine);
				outMessage = "filters: 既存項目にFilterを追加しました。";
				return true;
			}
			const size_t fend = xml.find("</Filter>", fpos);
			const size_t contentStart = fpos + std::strlen("<Filter>");
			if (fend != std::string::npos && fend < closePos && xml.compare(contentStart, fend - contentStart, filterName) != 0)
			{
				xml.replace(contentStart, fend - contentStart, XmlEscapeText(filterName));
				outMessage = "filters: 既存の項目のFilterを更新しました。";
				return true;
			}
			outMessage = "filters: 既に登録済みです。";
			return true;
		}

		// ---- Scr 配下の同期 ----

		// ゲームプラグイン プロジェクト内の Scr 以下は、この同期処理が管理する。
		// ECS/Scene/GameObject だけに限定すると、HotReloadShader や ECS/Function、
		// 後から追加した補助ファイルの VS 表示階層が実フォルダとずれる。
		bool IsSyncManagedPath(std::string rel)
		{
			std::replace(rel.begin(), rel.end(), '/', '\\');
			while (!rel.empty() && (rel.front() == '\\' || rel.front() == '.'))
			{
				if (rel.front() == '.')
				{
					if (rel.size() >= 2 && rel[1] == '\\') rel.erase(0, 2);
					else break;
				}
				else
				{
					rel.erase(0, 1);
				}
			}
			rel = ToLowerAscii(std::move(rel));
			return rel == "scr" || rel.rfind("scr\\", 0) == 0;
		}

		std::string ExtractIncludeAttr(const std::string& xml, size_t begin, size_t end)
		{
			const size_t key = xml.find("Include=", begin);
			if (key == std::string::npos || key >= end) return std::string();
			const size_t q1 = xml.find('"', key);
			if (q1 == std::string::npos || q1 >= end) return std::string();
			const size_t q2 = xml.find('"', q1 + 1);
			if (q2 == std::string::npos || q2 >= end) return std::string();
			return XmlUnescape(xml.substr(q1 + 1, q2 - q1 - 1));
		}

		// 管理対象 (Scr 配下) なのにディスクに無いファイルの項目を消す。消した数を返す。
		int RemoveMissingItemNodes(std::string& xml, const char* tagName, const std::filesystem::path& projectDir)
		{
			int removed = 0;
			const std::string openPrefix = std::string("<") + tagName;
			const std::string closeTag = std::string("</") + tagName + ">";
			size_t pos = 0;
			while ((pos = xml.find(openPrefix, pos)) != std::string::npos)
			{
				const size_t tagEnd = xml.find('>', pos);
				if (tagEnd == std::string::npos) break;
				size_t nodeEnd = 0;
				if (!ResolveXmlNodeEnd(xml, pos, tagEnd, closeTag, nodeEnd)) break;

				const std::string includePath = ExtractIncludeAttr(xml, pos, nodeEnd);
				std::error_code ec;
				if (!includePath.empty() && IsSyncManagedPath(includePath) &&
					!std::filesystem::exists(projectDir / std::filesystem::path(includePath), ec))
				{
					pos = EraseXmlLine(xml, pos, nodeEnd);
					++removed;
				}
				else
				{
					pos = nodeEnd;
				}
			}
			return removed;
		}

		int RemoveMissingItems(std::string& xml, const std::filesystem::path& projectDir)
		{
			return RemoveMissingItemNodes(xml, "ClCompile", projectDir) +
				RemoveMissingItemNodes(xml, "ClInclude", projectDir) +
				RemoveMissingItemNodes(xml, "None", projectDir);
		}

		// projectDir からの相対パス (区切りは '\')。projectDir の外なら false。
		bool TryMakeProjectRelative(const std::filesystem::path& path, const std::filesystem::path& projectDir, std::string& out)
		{
			std::error_code ec;
			const std::filesystem::path rel = std::filesystem::relative(path, projectDir, ec);
			if (ec) return false;
			for (const auto& part : rel)
			{
				if (part.generic_string() == "..") return false;
			}
			out = rel.generic_string();
			std::replace(out.begin(), out.end(), '/', '\\');
			return true;
		}

		const char* ItemTagForExtension(const std::filesystem::path& path)
		{
			const std::string ext = ToLowerAscii(path.extension().string());
			if (ext == ".cpp" || ext == ".c" || ext == ".cc" || ext == ".cxx") return "ClCompile";
			if (ext == ".h" || ext == ".hpp" || ext == ".hh" || ext == ".hxx") return "ClInclude";
			if (ext == ".inl" || ext == ".txt" || ext == ".json") return "None";
			return nullptr;
		}
	}

	bool EnsureProjectItemEntry(const std::filesystem::path& projectPath,
		const char* itemTag,
		const std::string& includePath,
		std::string& outMessage)
	{
		std::string xml;
		std::string err;
		if (!ReadTextFileRaw(projectPath, xml, err))
		{
			outMessage = err;
			return false;
		}
		if (!EnsureProjectItemInXml(xml, itemTag, includePath, outMessage)) return false;
		WriteUtf8TextFile(projectPath, xml);
		return true;
	}

	bool EnsureFiltersItemEntry(const std::filesystem::path& filtersPath,
		const char* itemTag,
		const std::string& includePath,
		const std::string& filterName,
		std::string& outMessage)
	{
		std::string xml;
		std::string err;
		if (!ReadTextFileRaw(filtersPath, xml, err))
		{
			outMessage = err;
			return false;
		}
		if (!EnsureFiltersItemInXml(xml, itemTag, includePath, filterName, outMessage)) return false;
		WriteUtf8TextFile(filtersPath, xml);
		return true;
	}

	}

	bool SynchronizePluginProjectFiles(const std::filesystem::path& pluginProjectDir,
		std::string& outMessage)
	{
		namespace fs = std::filesystem;
		std::error_code ec;

		const fs::path projectPath = pluginProjectDir / PROJECT_PLUGIN_NAME ".vcxproj";
		const fs::path filtersPath = pluginProjectDir / PROJECT_PLUGIN_NAME ".vcxproj.filters";
		if (!fs::exists(projectPath, ec))
		{
			outMessage = HR_U8("ゲームプラグイン.vcxproj が見つかりません。");
			return false;
		}

		std::string projectXml;
		std::string err;
		if (!ReadTextFileRaw(projectPath, projectXml, err))
		{
			outMessage = err;
			return false;
		}
		const int removedProject = RemoveMissingItems(projectXml, pluginProjectDir);
		if (projectXml.find("</Project>") == std::string::npos)
		{
			outMessage = HR_U8("vcxproj の </Project> が見つかりません。破損防止のため書き込みません。");
			return false;
		}

		int removedFilters = 0;
		std::string filtersXml;
		const bool hasFiltersFile = fs::exists(filtersPath, ec);
		const bool filtersLoaded = hasFiltersFile && ReadTextFileRaw(filtersPath, filtersXml, err);
		// </Project> が無い壊れた filters には書き込まない。
		const bool filtersWritable = filtersLoaded && filtersXml.find("</Project>") != std::string::npos;
		if (filtersLoaded) removedFilters = RemoveMissingItems(filtersXml, pluginProjectDir);

		// 既にディスク上にある ゲームプラグイン/Scr 配下のソースを修復・登録する。
		// .cpp は個別コンパイルし、GeneratedObjectsCompileUnit.cpp へ集約しない。
		// これにより Visual Studio の階層崩れと C1128(/bigobj要求)の両方を避ける。
		// 全項目をメモリ上の XML へ反映し、最後に1回だけ書き込む。
		int checkedItems = 0;
		const fs::path scrRoot = pluginProjectDir / "Scr";
		if (fs::exists(scrRoot, ec))
		{
			std::string message;
			for (fs::recursive_directory_iterator it(scrRoot, ec), end; !ec && it != end; it.increment(ec))
			{
				const fs::path& file = it->path();
				std::error_code fileEc;
				if (!fs::is_regular_file(file, fileEc)) continue;
				const char* itemTag = ItemTagForExtension(file);
				std::string relPath;
				if (!itemTag || !TryMakeProjectRelative(file, pluginProjectDir, relPath)) continue;

				std::string filterName;
				if (!TryMakeProjectRelative(file.parent_path(), pluginProjectDir, filterName) || filterName.empty())
					filterName = "Scr\\Generated";

				bool ok = EnsureProjectItemInXml(projectXml, itemTag, relPath, message);
				if (hasFiltersFile)
					ok &= filtersLoaded && EnsureFiltersItemInXml(filtersXml, itemTag, relPath, filterName, message);
				if (ok) ++checkedItems;
			}
		}

		WriteUtf8TextFile(projectPath, projectXml);
		if (filtersWritable) WriteUtf8TextFile(filtersPath, filtersXml);

		outMessage = HR_U8("ゲームプラグイン の不足項目除去と Scr 配下のVS登録を同期しました。") +
			std::string(" removedProject=") + std::to_string(removedProject) +
			std::string(" removedFilters=") + std::to_string(removedFilters) +
			std::string(" checkedScr=") + std::to_string(checkedItems);
		return true;
	}
	bool TryRegisterGeneratedFilesInVsProject(const std::filesystem::path& pluginProjectDir,
		const std::filesystem::path& hPath,
		const std::filesystem::path& cppPath,
		std::string& outMessage)
	{
		namespace fs = std::filesystem;
		std::error_code ec;

		const fs::path pluginVcxproj = pluginProjectDir / PROJECT_PLUGIN_NAME ".vcxproj";
		const fs::path pluginFilters = pluginProjectDir / PROJECT_PLUGIN_NAME ".vcxproj.filters";

		auto BuildFilterFromProjectDir = [&](const fs::path& fileDir) -> std::string
			{
				if (pluginProjectDir.empty()) return std::string();
				fs::path rel = fs::relative(fileDir, pluginProjectDir, ec);
				if (ec) { ec.clear(); return std::string(); }
				for (const auto& part : rel)
				{
					const std::string s = part.generic_string();
					if (s == "..") return std::string();
					if (s == ".")  continue;
				}
				std::string relStr = rel.generic_string();
				std::replace(relStr.begin(), relStr.end(), '/', '\\');
				if (relStr.empty() || relStr == ".") return std::string();
				if (relStr.size() >= 2 && relStr.substr(relStr.size() - 2) == "\\.")
					relStr.erase(relStr.size() - 2);
				return relStr;
			};

		std::string filterName = BuildFilterFromProjectDir(hPath.parent_path());
		if (filterName.empty())
		{
			filterName = "Scr\\Generated";
		}

		if (!fs::exists(pluginVcxproj, ec) || !fs::exists(pluginFilters, ec))
		{
			ec.clear();
			outMessage = HR_U8("ゲームプラグイン: vcxproj / filters が見つからないため、VS登録をスキップしました。");
			return false;
		}

		fs::path relH = fs::relative(hPath, pluginProjectDir, ec);
		if (ec) { ec.clear(); relH = hPath.filename(); }
		fs::path relCpp = fs::relative(cppPath, pluginProjectDir, ec);
		if (ec) { ec.clear(); relCpp = cppPath.filename(); }

		std::string relHStr = relH.generic_string();
		std::string relCppStr = relCpp.generic_string();
		std::replace(relHStr.begin(), relHStr.end(), '/', '\\');
		std::replace(relCppStr.begin(), relCppStr.end(), '/', '\\');

		std::string m1, m2, m3, m4;
		bool ok = true;
		ok &= EnsureProjectItemEntry(pluginVcxproj, "ClInclude", relHStr, m1);
		ok &= EnsureProjectItemEntry(pluginVcxproj, "ClCompile", relCppStr, m2);
		ok &= EnsureFiltersItemEntry(pluginFilters, "ClInclude", relHStr, filterName, m3);
		ok &= EnsureFiltersItemEntry(pluginFilters, "ClCompile", relCppStr, filterName, m4);
		outMessage = std::string(PROJECT_PLUGIN_NAME ": ") + m1 + " / " + m2 + " / " + m3 + " / " + m4;
		return ok;
	}
	namespace
	{

	bool TryRegisterPickedFolderFilesInVsProject(const std::filesystem::path& pluginProjectDir,
		const std::filesystem::path& hPath,
		const std::filesystem::path& cppPath,
		std::string& outMessage)
	{
		namespace fs = std::filesystem;
		std::error_code ec;

		const fs::path pluginVcxproj = pluginProjectDir / PROJECT_PLUGIN_NAME ".vcxproj";
		const fs::path pluginFilters = pluginProjectDir / PROJECT_PLUGIN_NAME ".vcxproj.filters";

		auto BuildFilterFromProjectDir = [&](const fs::path& fileDir) -> std::string
			{
				if (pluginProjectDir.empty()) return std::string();
				fs::path rel = fs::relative(fileDir, pluginProjectDir, ec);
				if (ec) { ec.clear(); return std::string(); }
				for (const auto& part : rel)
				{
					const std::string s = part.generic_string();
					if (s == "..") return std::string();
					if (s == ".")  continue;
				}
				std::string relStr = rel.generic_string();
				std::replace(relStr.begin(), relStr.end(), '/', '\\');
				if (relStr.empty() || relStr == ".") return std::string();
				if (relStr.size() >= 2 && relStr.substr(relStr.size() - 2) == "\\.")
					relStr.erase(relStr.size() - 2);
				return relStr;
			};

		std::string filterName = BuildFilterFromProjectDir(hPath.parent_path());
		if (filterName.empty())
		{
			filterName = "HotReload\\External";
		}

		if (!fs::exists(pluginVcxproj, ec) || !fs::exists(pluginFilters, ec))
		{
			ec.clear();
			outMessage = HR_U8("ゲームプラグイン: vcxproj / filters が見つからないため、VS登録をスキップしました。");
			return false;
		}

		fs::path relH = fs::relative(hPath, pluginProjectDir, ec);
		if (ec) { ec.clear(); relH = hPath.filename(); }
		fs::path relCpp = fs::relative(cppPath, pluginProjectDir, ec);
		if (ec) { ec.clear(); relCpp = cppPath.filename(); }

		std::string relHStr = relH.generic_string();
		std::string relCppStr = relCpp.generic_string();
		std::replace(relHStr.begin(), relHStr.end(), '/', '\\');
		std::replace(relCppStr.begin(), relCppStr.end(), '/', '\\');

		std::string m1, m2, m3, m4;
		bool ok = true;
		ok &= EnsureProjectItemEntry(pluginVcxproj, "ClInclude", relHStr, m1);
		ok &= EnsureProjectItemEntry(pluginVcxproj, "ClCompile", relCppStr, m2);
		ok &= EnsureFiltersItemEntry(pluginFilters, "ClInclude", relHStr, filterName, m3);
		ok &= EnsureFiltersItemEntry(pluginFilters, "ClCompile", relCppStr, filterName, m4);
		outMessage = std::string(PROJECT_PLUGIN_NAME ": ") + m1 + " / " + m2 + " / " + m3 + " / " + m4;
		return ok;
	}
	}
}
