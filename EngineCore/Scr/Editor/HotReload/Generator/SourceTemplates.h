#pragma once

// 生成ソースの .h / .cpp / .json テンプレート。
// 中身は Generator/Templates/*.tmpl に置き、ここでは読み込みとプレースホルダー置換だけを行う。
// 使えるプレースホルダーは Templates/README.md を参照。

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "Editor/HotReload/Generator/SourceGenerator.h"

namespace HotReloadTools
{
	// { "NAME", "obj_Foo" } のように、{{NAME}} を置き換える値の組。
	using SourceTemplateVars = std::vector<std::pair<std::string, std::string>>;

	// Templates フォルダ内のファイルを探す（カレントディレクトリ / exe フォルダとその親を順に探す）。
	// 見つからなければ空のパスを返す。
	std::filesystem::path ResolveSourceTemplatePath(const char* templateFileName);

	// テンプレートを読み込み、{{KEY}} を vars の値で置き換える。
	// 値が空のプレースホルダーだけが書かれた行は、行ごと消す。
	bool RenderSourceTemplate(const char* templateFileName,
		const SourceTemplateVars& vars,
		std::string& outText,
		std::string& outError);

	// 種類ごとのヘッダー / cpp を作る。C++ を生成しない種類では false を返す。
	bool MakeHeaderFromTemplate(GeneratedTemplateKind kind,
		const std::string& name,
		std::string& outText,
		std::string& outError);

	bool MakeCppFromTemplate(GeneratedTemplateKind kind,
		const std::string& name,
		const std::string& factoryKey,
		const std::string& category,
		bool autoSpawn,
		std::string& outText,
		std::string& outError);

	// Transition / Loading 用の空 Scene JSON。
	bool MakeSceneJsonFromTemplate(std::string& outText, std::string& outError);
}
