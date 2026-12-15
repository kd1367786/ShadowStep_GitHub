#include "Pch.h"
#include "Scr/Common/Render/Terrain/TerrainCommon.h"

#include "Framework/Core/StringUtil.h"

namespace TerrainCommon
{
	namespace
	{
		// value を rootFolder 配下のプロジェクト相対パスへ正規化する。
		// 範囲外 (空・絶対パス・.. を含む・rootFolder 以外) なら fallbackFolder + fallbackFile を返す。
		std::string NormalizeUnderFolder(const std::string& value, const char* rootFolder, const char* fallbackFolder, const char* fallbackFile)
		{
			std::string path = StringUtil::NormalizeSlashesCopy(value);
			auto isTrimChar = [](char c) { return c == ' ' || c == '\t' || c == '"'; };
			while (!path.empty() && isTrimChar(path.front())) path.erase(path.begin());
			while (!path.empty() && isTrimChar(path.back())) path.pop_back();

			const bool absolute = !path.empty() &&
				(path.front() == '/' || path.front() == '\\' || (path.size() >= 2 && path[1] == ':'));
			bool hasParentTraversal = false;
			size_t start = 0;
			while (start <= path.size())
			{
				const size_t end = path.find('/', start);
				const std::string part = path.substr(start, end == std::string::npos ? std::string::npos : end - start);
				if (part == "..") { hasParentTraversal = true; break; }
				if (end == std::string::npos) break;
				start = end + 1;
			}
			const std::string root(rootFolder);
			const bool underRoot = path == root || path.rfind(root + "/", 0) == 0;
			if (path.empty() || absolute || hasParentTraversal || !underRoot)
				path = std::string(fallbackFolder) + fallbackFile;
			return path;
		}
	}

	std::string NormalizeTerrainAssetPath(const std::string& value, const char* fallbackFile)
	{
		return NormalizeUnderFolder(value, "Asset", "Asset/Terrain/", fallbackFile);
	}

	std::string NormalizeTerrainDataPath(const std::string& value, const char* fallbackFile)
	{
		return NormalizeUnderFolder(value, "Data", "Data/Render/", fallbackFile);
	}
}
