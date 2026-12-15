#include "Pch.h"
#include "Framework/Data/CsvDatabase.h"

#include "Framework/Platform/Win32PathUtils.h"

namespace GameData
{
	namespace
	{
		std::mutex& DefaultDirectoryMutex()
		{
			static std::mutex s_mutex;
			return s_mutex;
		}

		std::string& DefaultDirectoryStorage()
		{
			static std::string s_defaultDirectory = "Data/CSV";
			return s_defaultDirectory;
		}

		bool HasDirectoryPart(const std::string& path)
		{
			return path.find('/') != std::string::npos ||
				   path.find('\\') != std::string::npos ||
				   path.find(':') != std::string::npos;
		}

		std::string EnsureCsvExtension(std::string fileName)
		{
			if (fileName.empty()) fileName = "Default.csv";
			const std::filesystem::path p = Win32PathUtils::Utf8ToFsPath(fileName);
			if (!p.has_extension()) fileName += ".csv";
			return fileName;
		}

		std::string JoinPortablePath(const std::string& folder, const std::string& file)
		{
			if (folder.empty()) return file;
			if (folder.back() == '/' || folder.back() == '\\') return Win32PathUtils::NormalizeSlashes(folder + file);
			return Win32PathUtils::NormalizeSlashes(folder + "/" + file);
		}
	}

	CsvDatabase& CsvDatabase::Instance()
	{
		static CsvDatabase s_database;
		return s_database;
	}

	std::string CsvDatabase::GetDefaultDirectory()
	{
		std::lock_guard<std::mutex> lock(DefaultDirectoryMutex());
		return DefaultDirectoryStorage();
	}

	void CsvDatabase::SetDefaultDirectory(const std::string& folderUtf8)
	{
		std::string normalized = NormalizeDirectory(folderUtf8);
		if (normalized.empty()) normalized = "Data/CSV";

		std::lock_guard<std::mutex> lock(DefaultDirectoryMutex());
		DefaultDirectoryStorage() = normalized;
	}

	std::string CsvDatabase::NormalizeDirectory(const std::string& folderUtf8)
	{
		std::string portable = Win32PathUtils::MakePortableProjectPathUtf8NoThrow(folderUtf8.c_str());
		if (portable.empty()) portable = Win32PathUtils::NormalizeSlashes(folderUtf8);
		if (portable.empty()) portable = "Data/CSV";

		while (!portable.empty() && (portable.back() == '/' || portable.back() == '\\'))
		{
			portable.pop_back();
		}
		return portable.empty() ? std::string("Data/CSV") : Win32PathUtils::NormalizeSlashes(portable);
	}

	std::string CsvDatabase::BuildPathInDefaultDirectory(const std::string& fileNameUtf8)
	{
		return NormalizePath(fileNameUtf8);
	}

	std::string CsvDatabase::NormalizePath(const std::string& pathUtf8)
	{
		std::string portable = Win32PathUtils::MakePortableProjectPathUtf8NoThrow(pathUtf8.c_str());
		if (portable.empty()) portable = Win32PathUtils::NormalizeSlashes(pathUtf8);

		if (portable.empty())
		{
			return JoinPortablePath(GetDefaultDirectory(), "Default.csv");
		}

		if (!HasDirectoryPart(portable))
		{
			return JoinPortablePath(GetDefaultDirectory(), EnsureCsvExtension(portable));
		}

		const std::filesystem::path p = Win32PathUtils::Utf8ToFsPath(portable);
		if (!p.has_extension())
		{
			portable += ".csv";
		}
		return Win32PathUtils::NormalizeSlashes(portable);
	}

	CsvTable& CsvDatabase::GetOrLoad(const std::string& pathUtf8)
	{
		const std::string key = NormalizePath(pathUtf8);
		std::lock_guard<std::mutex> lock(m_mutex);
		auto it = m_tables.find(key);
		if (it != m_tables.end()) return it->second;

		CsvTable table;
		table.LoadFromFile(key);
		table.SetPath(key);
		auto [inserted, _] = m_tables.emplace(key, std::move(table));
		return inserted->second;
	}

	CsvTable& CsvDatabase::GetOrCreate(const std::string& pathUtf8)
	{
		const std::string key = NormalizePath(pathUtf8);
		std::lock_guard<std::mutex> lock(m_mutex);
		auto it = m_tables.find(key);
		if (it != m_tables.end()) return it->second;

		CsvTable table;
		table.SetPath(key);
		table.EnsureSize(1, 1);
		table.SetDirty(true);
		auto [inserted, _] = m_tables.emplace(key, std::move(table));
		return inserted->second;
	}

	CsvTable* CsvDatabase::FindLoaded(const std::string& pathUtf8)
	{
		const std::string key = NormalizePath(pathUtf8);
		std::lock_guard<std::mutex> lock(m_mutex);
		auto it = m_tables.find(key);
		return it == m_tables.end() ? nullptr : &it->second;
	}

	const CsvTable* CsvDatabase::FindLoaded(const std::string& pathUtf8) const
	{
		const std::string key = NormalizePath(pathUtf8);
		std::lock_guard<std::mutex> lock(m_mutex);
		auto it = m_tables.find(key);
		return it == m_tables.end() ? nullptr : &it->second;
	}

	bool CsvDatabase::Load(const std::string& pathUtf8)
	{
		const std::string key = NormalizePath(pathUtf8);
		CsvTable table;
		const bool loaded = table.LoadFromFile(key);
		table.SetPath(key);

		std::lock_guard<std::mutex> lock(m_mutex);
		m_tables[key] = std::move(table);
		return loaded;
	}

	bool CsvDatabase::Save(const std::string& pathUtf8)
	{
		const std::string key = NormalizePath(pathUtf8);
		std::lock_guard<std::mutex> lock(m_mutex);
		auto it = m_tables.find(key);
		if (it == m_tables.end()) return false;

		const bool saved = it->second.SaveToFile(key);
		if (saved) it->second.SetDirty(false);
		return saved;
	}

	void CsvDatabase::Unload(const std::string& pathUtf8)
	{
		const std::string key = NormalizePath(pathUtf8);
		std::lock_guard<std::mutex> lock(m_mutex);
		m_tables.erase(key);
	}

	void CsvDatabase::Clear()
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_tables.clear();
	}

	bool CsvDatabase::SaveAllDirty()
	{
		bool allOk = true;
		std::lock_guard<std::mutex> lock(m_mutex);
		for (auto& [path, table] : m_tables)
		{
			if (!table.IsDirty()) continue;
			const bool saved = table.SaveToFile(path);
			if (saved) table.SetDirty(false);
			else allOk = false;
		}
		return allOk;
	}

	std::vector<std::string> CsvDatabase::ListLoadedPaths() const
	{
		std::vector<std::string> paths;
		std::lock_guard<std::mutex> lock(m_mutex);
		paths.reserve(m_tables.size());
		for (const auto& [path, _] : m_tables) paths.push_back(path);
		std::sort(paths.begin(), paths.end());
		return paths;
	}

	bool CsvDatabase::SetCell(const std::string& pathUtf8, size_t row, size_t column, const std::string& value)
	{
		CsvTable& table = GetOrLoad(pathUtf8);
		table.SetCell(row, column, value);
		return true;
	}

	std::string CsvDatabase::GetCell(const std::string& pathUtf8, size_t row, size_t column, const std::string& fallback)
	{
		CsvTable& table = GetOrLoad(pathUtf8);
		return table.GetCellCopy(row, column, fallback);
	}

	bool CsvDatabase::SetCellA1(const std::string& pathUtf8, const std::string& cellName, const std::string& value)
	{
		CsvTable& table = GetOrLoad(pathUtf8);
		return table.SetCellA1(cellName, value);
	}

	std::string CsvDatabase::GetCellA1(const std::string& pathUtf8, const std::string& cellName, const std::string& fallback)
	{
		CsvTable& table = GetOrLoad(pathUtf8);
		return table.GetCellA1(cellName, fallback);
	}

	bool CsvDatabase::SetByKey(const std::string& pathUtf8, const std::string& keyColumnName, const std::string& keyValue, const std::string& columnName, const std::string& value)
	{
		CsvTable& table = GetOrLoad(pathUtf8);
		return table.SetByKey(keyColumnName, keyValue, columnName, value);
	}

	std::string CsvDatabase::GetByKey(const std::string& pathUtf8, const std::string& keyColumnName, const std::string& keyValue, const std::string& columnName, const std::string& fallback)
	{
		CsvTable& table = GetOrLoad(pathUtf8);
		return table.GetByKey(keyColumnName, keyValue, columnName, fallback);
	}

	int CsvDatabase::GetIntByKey(const std::string& pathUtf8, const std::string& keyColumnName, const std::string& keyValue, const std::string& columnName, int fallback)
	{
		CsvTable& table = GetOrLoad(pathUtf8);
		return table.GetIntByKey(keyColumnName, keyValue, columnName, fallback);
	}

	float CsvDatabase::GetFloatByKey(const std::string& pathUtf8, const std::string& keyColumnName, const std::string& keyValue, const std::string& columnName, float fallback)
	{
		CsvTable& table = GetOrLoad(pathUtf8);
		return table.GetFloatByKey(keyColumnName, keyValue, columnName, fallback);
	}

	bool CsvDatabase::GetBoolByKey(const std::string& pathUtf8, const std::string& keyColumnName, const std::string& keyValue, const std::string& columnName, bool fallback)
	{
		CsvTable& table = GetOrLoad(pathUtf8);
		return table.GetBoolByKey(keyColumnName, keyValue, columnName, fallback);
	}

	bool CsvDatabase::AddNumberByKey(const std::string& pathUtf8, const std::string& keyColumnName, const std::string& keyValue, const std::string& columnName, double addValue)
	{
		CsvTable& table = GetOrLoad(pathUtf8);
		return table.AddNumberByKey(keyColumnName, keyValue, columnName, addValue);
	}

	bool CsvDatabase::MaxNumberByKey(const std::string& pathUtf8, const std::string& keyColumnName, const std::string& keyValue, const std::string& columnName, double candidateValue)
	{
		CsvTable& table = GetOrLoad(pathUtf8);
		return table.MaxNumberByKey(keyColumnName, keyValue, columnName, candidateValue);
	}
}
