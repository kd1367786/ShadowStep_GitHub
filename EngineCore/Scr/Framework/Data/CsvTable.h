#pragma once

#include "Framework/Core/EngineCoreAPI.h"

#include <cstddef>
#include <string>
#include <vector>

namespace GameData
{
	class ENGINECORE_API CsvTable
	{
	public:
		using Row = std::vector<std::string>;

		CsvTable() = default;

		bool LoadFromFile(const std::string& pathUtf8);
		bool SaveToFile(const std::string& pathUtf8) const;

		void Clear(bool recordUndo = true);
		bool Empty() const;

		const std::string& GetPath() const;
		void SetPath(std::string pathUtf8);

		bool IsDirty() const;
		void SetDirty(bool dirty);

		size_t RowCount() const;
		size_t ColumnCount() const;
		size_t ColumnCount(size_t row) const;

		void EnsureSize(size_t rowCount, size_t columnCount);
		void ReplaceRows(std::vector<Row> rows, bool markDirty = true);
		void ClearRange(size_t firstRow, size_t firstColumn, size_t lastRow, size_t lastColumn, bool recordUndo = true);
		void DeleteRows(size_t firstRow, size_t lastRow, bool recordUndo = true);
		void DeleteColumns(size_t firstColumn, size_t lastColumn, bool recordUndo = true);
		void AddRow(bool recordUndo = true);
		void AddColumn(const std::string& headerName = std::string(), bool recordUndo = true);

		const std::string& GetCell(size_t row, size_t column) const;
		std::string GetCellCopy(size_t row, size_t column, const std::string& fallback = std::string()) const;
		int GetInt(size_t row, size_t column, int fallback = 0) const;
		float GetFloat(size_t row, size_t column, float fallback = 0.0f) const;
		bool GetBool(size_t row, size_t column, bool fallback = false) const;

		void SetCell(size_t row, size_t column, const std::string& value, bool recordUndo = true);
		void SetCellNoHistory(size_t row, size_t column, const std::string& value);
		void RecordCellEditUndo(size_t row, size_t column, const std::string& beforeValue, const std::string& afterValue);

		bool CanUndo() const;
		bool CanRedo() const;
		bool Undo();
		bool Redo();
		size_t UndoCount() const;
		size_t RedoCount() const;
		void ClearHistory();
		bool SetCellA1(const std::string& cellName, const std::string& value);
		std::string GetCellA1(const std::string& cellName, const std::string& fallback = std::string()) const;

		bool FindColumnIndex(const std::string& columnName, size_t& outColumn) const;
		bool FindRowByKey(const std::string& keyColumnName, const std::string& keyValue, size_t& outRow) const;
		size_t GetOrAddRowByKey(const std::string& keyColumnName, const std::string& keyValue);

		bool SetByKey(const std::string& keyColumnName, const std::string& keyValue, const std::string& columnName, const std::string& value);
		std::string GetByKey(const std::string& keyColumnName, const std::string& keyValue, const std::string& columnName, const std::string& fallback = std::string()) const;
		int GetIntByKey(const std::string& keyColumnName, const std::string& keyValue, const std::string& columnName, int fallback = 0) const;
		float GetFloatByKey(const std::string& keyColumnName, const std::string& keyValue, const std::string& columnName, float fallback = 0.0f) const;
		bool GetBoolByKey(const std::string& keyColumnName, const std::string& keyValue, const std::string& columnName, bool fallback = false) const;

		bool AddNumberByKey(const std::string& keyColumnName, const std::string& keyValue, const std::string& columnName, double addValue);
		bool MaxNumberByKey(const std::string& keyColumnName, const std::string& keyValue, const std::string& columnName, double candidateValue);

		std::vector<Row>& Rows();
		const std::vector<Row>& Rows() const;

		static bool ParseA1Cell(const std::string& cellName, size_t& outRow, size_t& outColumn);

	private:
		struct HistoryEntry
		{
			std::vector<Row> rows;
			std::string label;
		};

		size_t GetOrAddColumn(const std::string& columnName);
		void PushUndoSnapshot(const std::string& label);
		void PushUndoSnapshotRows(std::vector<Row> rows, const std::string& label);
		void TrimHistory();

	private:
		std::string m_path;
		std::vector<Row> m_rows;
		bool m_dirty = false;
		std::vector<HistoryEntry> m_undoStack;
		std::vector<HistoryEntry> m_redoStack;
		size_t m_maxHistory = 128;
	};
}
