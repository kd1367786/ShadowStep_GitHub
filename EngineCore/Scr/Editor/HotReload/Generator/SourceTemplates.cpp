#include "Editor/HotReload/Generator/SourceTemplates.h"

#include "Editor/HotReload/HotReloadEditorCommon.h"
#include "Editor/HotReload/Generator/SourceGenerator.h"

namespace HotReloadTools
{
	namespace
	{
		// プロジェクトルートからの相対パス。
		constexpr const char* kTemplateDir = "EngineCore/Scr/Editor/HotReload/Generator/Templates";

		const char* HeaderTemplateFileName(GeneratedTemplateKind kind)
		{
			switch (kind)
			{
			case GeneratedTemplateKind::PluginGameObject: return "PluginGameObject/PluginGameObject.h.tmpl";
			case GeneratedTemplateKind::PluginCommandOnly: return "PluginCommandOnly/PluginCommandOnly.h.tmpl";
			case GeneratedTemplateKind::EcsInstaller: return "EcsInstaller/EcsInstaller.h.tmpl";
			case GeneratedTemplateKind::EcsComponent: return "EcsComponent/EcsComponent.h.tmpl";
			case GeneratedTemplateKind::EcsSystem: return "EcsSystem/EcsSystem.h.tmpl";
			case GeneratedTemplateKind::PluginScene: return "PluginScene/PluginScene.h.tmpl";
			default: return nullptr;
			}
		}

		const char* CppTemplateFileName(GeneratedTemplateKind kind)
		{
			switch (kind)
			{
			case GeneratedTemplateKind::PluginGameObject: return "PluginGameObject/PluginGameObject.cpp.tmpl";
			case GeneratedTemplateKind::PluginCommandOnly: return "PluginCommandOnly/PluginCommandOnly.cpp.tmpl";
			case GeneratedTemplateKind::EcsInstaller: return "EcsInstaller/EcsInstaller.cpp.tmpl";
			case GeneratedTemplateKind::EcsComponent: return "EcsComponent/EcsComponent.cpp.tmpl";
			case GeneratedTemplateKind::EcsSystem: return "EcsSystem/EcsSystem.cpp.tmpl";
			case GeneratedTemplateKind::PluginScene: return "PluginScene/PluginScene.cpp.tmpl";
			default: return nullptr;
			}
		}

		const std::string* FindVar(const SourceTemplateVars& vars, const std::string& key)
		{
			for (const auto& kv : vars)
			{
				if (kv.first == key) return &kv.second;
			}
			return nullptr;
		}

		// 1行分を置換する。値は再展開しない（値の中の {{ }} はそのまま出す）。
		bool ExpandLine(const std::string& line, const SourceTemplateVars& vars,
			std::string& out, bool& outOnlyEmptyPlaceholder, std::string& outError)
		{
			out.clear();
			bool sawPlaceholder = false;
			bool sawOtherText = false;
			size_t pos = 0;
			while (pos < line.size())
			{
				const size_t open = line.find("{{", pos);
				if (open == std::string::npos)
				{
					out.append(line, pos, std::string::npos);
					for (size_t i = pos; i < line.size(); ++i)
					{
						if (line[i] != ' ' && line[i] != '\t' && line[i] != '\r') sawOtherText = true;
					}
					break;
				}
				for (size_t i = pos; i < open; ++i)
				{
					if (line[i] != ' ' && line[i] != '\t') sawOtherText = true;
				}
				out.append(line, pos, open - pos);

				const size_t close = line.find("}}", open + 2);
				if (close == std::string::npos)
				{
					outError = std::string(HR_U8("'}}' が閉じられていません: ")) + line;
					return false;
				}
				const std::string key = line.substr(open + 2, close - open - 2);
				const std::string* value = FindVar(vars, key);
				if (!value)
				{
					outError = std::string(HR_U8("未定義のプレースホルダー: {{")) + key + "}}";
					return false;
				}
				sawPlaceholder = true;
				if (!value->empty()) sawOtherText = true;
				out += *value;
				pos = close + 2;
			}
			outOnlyEmptyPlaceholder = sawPlaceholder && !sawOtherText;
			return true;
		}
	}

	std::filesystem::path ResolveSourceTemplatePath(const char* templateFileName)
	{
		namespace fs = std::filesystem;
		if (!templateFileName || !*templateFileName) return {};

		const fs::path relative = fs::path(kTemplateDir) / templateFileName;
		std::error_code ec;

		std::vector<fs::path> starts;
		const fs::path cwd = fs::current_path(ec);
		if (!ec && !cwd.empty()) starts.push_back(cwd);

		wchar_t exePath[MAX_PATH]{};
		const DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
		if (len > 0 && len < MAX_PATH) starts.push_back(fs::path(exePath).parent_path());

		constexpr int kMaxParentSearchDepth = 8;
		for (fs::path dir : starts)
		{
			for (int i = 0; i < kMaxParentSearchDepth && !dir.empty(); ++i)
			{
				const fs::path candidate = dir / relative;
				if (fs::is_regular_file(candidate, ec)) return candidate;
				const fs::path parent = dir.parent_path();
				if (parent == dir) break;
				dir = parent;
			}
		}
		return {};
	}

	bool RenderSourceTemplate(const char* templateFileName,
		const SourceTemplateVars& vars,
		std::string& outText,
		std::string& outError)
	{
		outText.clear();
		outError.clear();

		const std::filesystem::path path = ResolveSourceTemplatePath(templateFileName);
		if (path.empty())
		{
			outError = std::string(HR_U8("テンプレートが見つかりません: ")) + kTemplateDir + "/" + (templateFileName ? templateFileName : "");
			return false;
		}

		std::string raw;
		if (!ReadTextFileRaw(path, raw, outError)) return false;

		// UTF-8 BOM は出力へ持ち込まない。
		if (raw.size() >= 3 &&
			static_cast<unsigned char>(raw[0]) == 0xEF &&
			static_cast<unsigned char>(raw[1]) == 0xBB &&
			static_cast<unsigned char>(raw[2]) == 0xBF)
		{
			raw.erase(0, 3);
		}
		// 改行は LF に揃える（生成先は WriteUtf8TextFile がそのまま書く）。
		ReplaceAll(raw, "\r\n", "\n");

		outText.reserve(raw.size() + 256);
		std::string expanded;
		size_t pos = 0;
		while (pos < raw.size())
		{
			const size_t nl = raw.find('\n', pos);
			const bool hasNewline = (nl != std::string::npos);
			const std::string line = raw.substr(pos, hasNewline ? nl - pos : std::string::npos);
			pos = hasNewline ? nl + 1 : raw.size();

			bool onlyEmptyPlaceholder = false;
			if (!ExpandLine(line, vars, expanded, onlyEmptyPlaceholder, outError))
			{
				outError = WideToUtf8(path.wstring()) + ": " + outError;
				outText.clear();
				return false;
			}
			if (onlyEmptyPlaceholder) continue;
			outText += expanded;
			if (hasNewline) outText += '\n';
		}
		return true;
	}

	bool MakeHeaderFromTemplate(GeneratedTemplateKind kind,
		const std::string& name,
		std::string& outText,
		std::string& outError)
	{
		const char* file = HeaderTemplateFileName(kind);
		if (!file)
		{
			outError = HR_U8("この種類はヘッダーを生成しません。");
			return false;
		}
		const SourceTemplateVars vars = {
			{ "NAME", name },
			{ "NS", "HRGen_" + name },
		};
		return RenderSourceTemplate(file, vars, outText, outError);
	}

	bool MakeCppFromTemplate(GeneratedTemplateKind kind,
		const std::string& name,
		const std::string& factoryKey,
		const std::string& category,
		bool autoSpawn,
		std::string& outText,
		std::string& outError)
	{
		const char* file = CppTemplateFileName(kind);
		if (!file)
		{
			outError = HR_U8("この種類は cpp を生成しません。");
			return false;
		}

		const std::string ns = "HRGen_" + name;

		// ファクトリキーがクラス名と同じなら型名から作るマクロ、違えば文字列リテラルにする。
		const std::string factoryKeyExpr = (factoryKey == name)
			? ("HOTRELOAD_TYPE_KEY(" + name + ")")
			: ("\"" + EscapeForCppStringLiteral(factoryKey) + "\"");

		// シーンはカテゴリ未指定なら "HotReload" にする（従来どおり）。
		const std::string categoryValue = (kind == GeneratedTemplateKind::PluginScene && category.empty())
			? std::string("HotReload")
			: category;

		const std::string autoSpawnCall = autoSpawn
			? ("(void)" + ns + "::TrySpawn(host, scene, " + ns + "::kFactoryKey, true);")
			: std::string();

		const SourceTemplateVars vars = {
			{ "NAME", name },
			{ "NS", ns },
			{ "FACTORY_KEY_EXPR", factoryKeyExpr },
			{ "CATEGORY", EscapeForCppStringLiteral(categoryValue) },
			{ "AUTO_SPAWN", autoSpawnCall },
			{ "SCENE_FILE", EscapeForCppStringLiteral("Data/Scene/" + name + ".json") },
		};
		return RenderSourceTemplate(file, vars, outText, outError);
	}

	bool MakeSceneJsonFromTemplate(std::string& outText, std::string& outError)
	{
		return RenderSourceTemplate("SceneJson/SceneJson.json.tmpl", {}, outText, outError);
	}
}
