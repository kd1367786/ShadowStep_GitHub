#pragma once

#include "Framework/Core/EngineCoreAPI.h"
#include "Framework/Data/CsvTable.h"

#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace GameData
{
	class ENGINECORE_API CsvDatabase
	{
	public:
		static CsvDatabase& Instance();

		CsvTable& GetOrLoad(const std::string& pathUtf8);
		CsvTable& GetOrCreate(const std::string& pathUtf8);
		CsvTable* FindLoaded(const std::string& pathUtf8);
		const CsvTable* FindLoaded(const std::string& pathUtf8) const;

		bool Load(const std::string& pathUtf8);
		bool Save(const std::string& pathUtf8);
		void Unload(const std::string& pathUtf8);
		void Clear();

		bool SaveAllDirty();
		std::vector<std::string> ListLoadedPaths() const;

		bool SetCell(const std::string& pathUtf8, size_t row, size_t column, const std::string& value);
		std::string GetCell(const std::string& pathUtf8, size_t row, size_t column, const std::string& fallback = std::string());
		bool SetCellA1(const std::string& pathUtf8, const std::string& cellName, const std::string& value);
		std::string GetCellA1(const std::string& pathUtf8, const std::string& cellName, const std::string& fallback = std::string());

		bool SetByKey(const std::string& pathUtf8, const std::string& keyColumnName, const std::string& keyValue, const std::string& columnName, const std::string& value);
		std::string GetByKey(const std::string& pathUtf8, const std::string& keyColumnName, const std::string& keyValue, const std::string& columnName, const std::string& fallback = std::string());
		int GetIntByKey(const std::string& pathUtf8, const std::string& keyColumnName, const std::string& keyValue, const std::string& columnName, int fallback = 0);
		float GetFloatByKey(const std::string& pathUtf8, const std::string& keyColumnName, const std::string& keyValue, const std::string& columnName, float fallback = 0.0f);
		bool GetBoolByKey(const std::string& pathUtf8, const std::string& keyColumnName, const std::string& keyValue, const std::string& columnName, bool fallback = false);

		bool AddNumberByKey(const std::string& pathUtf8, const std::string& keyColumnName, const std::string& keyValue, const std::string& columnName, double addValue);
		bool MaxNumberByKey(const std::string& pathUtf8, const std::string& keyColumnName, const std::string& keyValue, const std::string& columnName, double candidateValue);

		static std::string GetDefaultDirectory();
		static void SetDefaultDirectory(const std::string& folderUtf8);
		static std::string NormalizeDirectory(const std::string& folderUtf8);
		static std::string NormalizePath(const std::string& pathUtf8);
		static std::string BuildPathInDefaultDirectory(const std::string& fileNameUtf8);

	private:
		CsvDatabase() = default;

	private:
		mutable std::mutex m_mutex;
		std::unordered_map<std::string, CsvTable> m_tables;
	};
}
