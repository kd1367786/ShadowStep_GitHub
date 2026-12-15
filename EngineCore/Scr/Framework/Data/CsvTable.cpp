#include "Pch.h"
#include "Framework/Data/CsvTable.h"

#include "Framework/Core/StringUtil.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Security/SecureStorage.h"
#include "Framework/Security/ContentIntegrity.h"

namespace
{
	const std::string kEmptyCell;

	bool NearlyEqual(double a, double b)
	{
		return std::abs(a - b) <= 0.0000001;
	}

	std::string TrimLocal(std::string value)
	{
		const char* ws = " \t\r\n";
		const size_t first = value.find_first_not_of(ws);
		if (first == std::string::npos) return std::string();
		const size_t last = value.find_last_not_of(ws);
		return value.substr(first, last - first + 1);
	}

	bool ParseDoubleLocal(const std::string& value, double& out)
	{
		try
		{
			size_t pos = 0;
			const std::string trimmed = TrimLocal(value);
			if (trimmed.empty()) return false;
			out = std::stod(trimmed, &pos);
			return pos == trimmed.size();
		}
		catch (...)
		{
			return false;
		}
	}

	std::string FormatNumber(double value)
	{
		if (std::isfinite(value) && NearlyEqual(value, std::round(value)))
		{
			return std::to_string(static_cast<long long>(std::llround(value)));
		}

		std::ostringstream oss;
		oss << std::setprecision(10) << value;
		return oss.str();
	}

	std::vector<GameData::CsvTable::Row> ParseCsvText(const std::string& text)
	{
		std::vector<GameData::CsvTable::Row> rows;
		GameData::CsvTable::Row row;
		std::string cell;
		bool inQuotes = false;

		for (size_t i = 0; i < text.size(); ++i)
		{
			const char ch = text[i];

			if (inQuotes)
			{
				if (ch == '"')
				{
					if (i + 1 < text.size() && text[i + 1] == '"')
					{
						cell.push_back('"');
						++i;
					}
					else
					{
						inQuotes = false;
					}
				}
				else
				{
					cell.push_back(ch);
				}
				continue;
			}

			if (ch == '"')
			{
				inQuotes = true;
				continue;
			}

			if (ch == ',')
			{
				row.push_back(cell);
				cell.clear();
				continue;
			}

			if (ch == '\r' || ch == '\n')
			{
				row.push_back(cell);
				cell.clear();
				rows.push_back(row);
				row.clear();
				if (ch == '\r' && i + 1 < text.size() && text[i + 1] == '\n') ++i;
				continue;
			}

			cell.push_back(ch);
		}

		if (!cell.empty() || !row.empty())
		{
			row.push_back(cell);
			rows.push_back(row);
		}

		return rows;
	}

	std::string EscapeCsvCell(const std::string& cell)
	{
		const bool needsQuotes = cell.find_first_of(",\"\r\n") != std::string::npos;
		if (!needsQuotes) return cell;

		std::string out;
		out.reserve(cell.size() + 2);
		out.push_back('"');
		for (char ch : cell)
		{
			if (ch == '"') out += "\"\"";
			else out.push_back(ch);
		}
		out.push_back('"');
		return out;
	}

	std::filesystem::path ResolvePath(const std::string& pathUtf8)
	{
		namespace fs = std::filesystem;

		fs::path path = Win32PathUtils::Utf8ToFsPath(pathUtf8).lexically_normal();
		if (path.is_relative())
		{
			const fs::path projectRoot = Win32PathUtils::GetProjectRootPath();
			if (!projectRoot.empty())
			{
				return (projectRoot / path).lexically_normal();
			}
		}

		std::string resolved = Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(pathUtf8.c_str());
		if (resolved.empty()) resolved = pathUtf8;
		return Win32PathUtils::Utf8ToFsPath(resolved).lexically_normal();
	}
}

namespace GameData
{
	bool CsvTable::LoadFromFile(const std::string& pathUtf8)
	{
		m_path = Win32PathUtils::MakePortableProjectPathUtf8NoThrow(pathUtf8.c_str());
		if (m_path.empty()) m_path = Win32PathUtils::NormalizeSlashes(pathUtf8);

		std::string text;
		// 実行モードでは、セーブ（WorldN_Clear.csv 等）は暗号化セーブから読む。
		// 無い・改ざんされている時は初期データ（リセットデータ）から始める。m_path は論理パスのまま。
		std::string sourcePath = m_path;
		bool loadedSecure = false;
		if (Security::SecureStorage::ShouldUseSecureSave(m_path))
		{
			loadedSecure = Security::SecureStorage::ReadSecure(m_path, text) == Security::SecureReadResult::Ok;
			if (!loadedSecure) sourcePath = Security::SecureStorage::GetDefaultDataPath(m_path);
		}

		if (!loadedSecure)
		{
			std::ifstream file(ResolvePath(sourcePath), std::ios::binary);
			if (!file.is_open())
			{
				m_rows.clear();
				m_dirty = false;
				ClearHistory();
				return false;
			}

			std::ostringstream oss;
			oss << file.rdbuf();
			text = oss.str();

			// プレイヤーの PC: 署名と違う CSV（改ざん・追加されたもの）は読まない。
			if (!Security::ContentIntegrity::VerifyContentBytes(sourcePath, text.data(), text.size()))
			{
				m_rows.clear();
				m_dirty = false;
				ClearHistory();
				return false;
			}
		}

		if (text.size() >= 3 &&
			static_cast<unsigned char>(text[0]) == 0xEF &&
			static_cast<unsigned char>(text[1]) == 0xBB &&
			static_cast<unsigned char>(text[2]) == 0xBF)
		{
			text.erase(0, 3);
		}

		m_rows = ParseCsvText(text);
		m_dirty = false;
		ClearHistory();
		return true;
	}

	bool CsvTable::SaveToFile(const std::string& pathUtf8) const
	{
		std::string portable = Win32PathUtils::MakePortableProjectPathUtf8NoThrow(pathUtf8.c_str());
		if (portable.empty()) portable = Win32PathUtils::NormalizeSlashes(pathUtf8);

		// Excelでも文字化けしにくいようにUTF-8 BOMを付ける。
		std::ostringstream text;
		text.write("\xEF\xBB\xBF", 3);
		for (size_t r = 0; r < m_rows.size(); ++r)
		{
			const Row& row = m_rows[r];
			const size_t columns = row.size();
			for (size_t c = 0; c < columns; ++c)
			{
				if (c > 0) text << ',';
				text << EscapeCsvCell(row[c]);
			}
			if (r + 1 < m_rows.size()) text << "\r\n";
		}

		// 実行モードでは平文CSVへは書かず、暗号化セーブ（Data/Save/Secure/*.sav）へ保存する。
		if (Security::SecureStorage::ShouldUseSecureSave(portable))
		{
			return Security::SecureStorage::WriteSecure(portable, text.str());
		}

		std::filesystem::path path = ResolvePath(portable);
		std::error_code ec;
		if (!path.parent_path().empty())
		{
			std::filesystem::create_directories(path.parent_path(), ec);
		}

		std::ofstream file(path, std::ios::binary | std::ios::trunc);
		if (!file.is_open()) return false;
		const std::string data = text.str();
		file.write(data.data(), static_cast<std::streamsize>(data.size()));
		return static_cast<bool>(file);
	}

	void CsvTable::Clear(bool recordUndo)
	{
		if (m_rows.empty()) return;
		if (recordUndo) PushUndoSnapshot("Clear");
		m_rows.clear();
		m_dirty = true;
	}

	bool CsvTable::Empty() const
	{
		return m_rows.empty();
	}

	const std::string& CsvTable::GetPath() const
	{
		return m_path;
	}

	void CsvTable::SetPath(std::string pathUtf8)
	{
		m_path = Win32PathUtils::MakePortableProjectPathUtf8NoThrow(pathUtf8.c_str());
		if (m_path.empty()) m_path = Win32PathUtils::NormalizeSlashes(pathUtf8);
	}

	bool CsvTable::IsDirty() const
	{
		return m_dirty;
	}

	void CsvTable::SetDirty(bool dirty)
	{
		m_dirty = dirty;
	}

	size_t CsvTable::RowCount() const
	{
		return m_rows.size();
	}

	size_t CsvTable::ColumnCount() const
	{
		size_t maxColumns = 0;
		for (const Row& row : m_rows) maxColumns = std::max(maxColumns, row.size());
		return maxColumns;
	}

	size_t CsvTable::ColumnCount(size_t row) const
	{
		return row < m_rows.size() ? m_rows[row].size() : 0;
	}

	void CsvTable::EnsureSize(size_t rowCount, size_t columnCount)
	{
		if (m_rows.size() < rowCount) m_rows.resize(rowCount);
		for (Row& row : m_rows)
		{
			if (row.size() < columnCount) row.resize(columnCount);
		}
	}

	void CsvTable::ReplaceRows(std::vector<Row> rows, bool markDirty)
	{
		m_rows = std::move(rows);
		m_dirty = markDirty;
	}

	void CsvTable::ClearRange(size_t firstRow, size_t firstColumn, size_t lastRow, size_t lastColumn, bool recordUndo)
	{
		if (m_rows.empty()) return;
		if (firstRow > lastRow) std::swap(firstRow, lastRow);
		if (firstColumn > lastColumn) std::swap(firstColumn, lastColumn);

		if (firstRow >= m_rows.size()) return;
		lastRow = std::min(lastRow, m_rows.size() - 1);

		bool willChange = false;
		for (size_t r = firstRow; r <= lastRow && !willChange; ++r)
		{
			const Row& row = m_rows[r];
			if (firstColumn >= row.size()) continue;

			const size_t rowLastColumn = std::min(lastColumn, row.size() - 1);
			for (size_t c = firstColumn; c <= rowLastColumn; ++c)
			{
				if (!row[c].empty())
				{
					willChange = true;
					break;
				}
			}
		}

		if (!willChange) return;
		if (recordUndo) PushUndoSnapshot("Clear Range");

		for (size_t r = firstRow; r <= lastRow; ++r)
		{
			Row& row = m_rows[r];
			if (firstColumn >= row.size()) continue;

			const size_t rowLastColumn = std::min(lastColumn, row.size() - 1);
			for (size_t c = firstColumn; c <= rowLastColumn; ++c)
			{
				row[c].clear();
			}
		}

		m_dirty = true;
	}

	void CsvTable::DeleteRows(size_t firstRow, size_t lastRow, bool recordUndo)
	{
		if (m_rows.empty()) return;
		if (firstRow > lastRow) std::swap(firstRow, lastRow);
		if (firstRow >= m_rows.size()) return;

		lastRow = std::min(lastRow, m_rows.size() - 1);
		if (recordUndo) PushUndoSnapshot("Delete Rows");

		m_rows.erase(m_rows.begin() + static_cast<std::ptrdiff_t>(firstRow),
			m_rows.begin() + static_cast<std::ptrdiff_t>(lastRow + 1));
		m_dirty = true;
	}

	void CsvTable::DeleteColumns(size_t firstColumn, size_t lastColumn, bool recordUndo)
	{
		if (m_rows.empty()) return;
		if (firstColumn > lastColumn) std::swap(firstColumn, lastColumn);
		if (firstColumn >= ColumnCount()) return;

		bool changed = false;
		if (recordUndo) PushUndoSnapshot("Delete Columns");

		for (Row& row : m_rows)
		{
			if (firstColumn >= row.size()) continue;
			const size_t rowLastColumn = std::min(lastColumn, row.size() - 1);
			row.erase(row.begin() + static_cast<std::ptrdiff_t>(firstColumn),
				row.begin() + static_cast<std::ptrdiff_t>(rowLastColumn + 1));
			changed = true;
		}

		if (changed)
		{
			m_dirty = true;
		}
		else if (recordUndo && !m_undoStack.empty())
		{
			m_undoStack.pop_back();
		}
	}

	void CsvTable::AddRow(bool recordUndo)
	{
		if (recordUndo) PushUndoSnapshot("Add Row");
		Row row;
		row.resize(ColumnCount());
		m_rows.push_back(std::move(row));
		m_dirty = true;
	}

	void CsvTable::AddColumn(const std::string& headerName, bool recordUndo)
	{
		if (recordUndo) PushUndoSnapshot("Add Column");
		const size_t oldColumns = ColumnCount();
		if (m_rows.empty()) m_rows.resize(1);
		for (Row& row : m_rows) row.resize(oldColumns + 1);
		if (!headerName.empty()) m_rows[0][oldColumns] = headerName;
		m_dirty = true;
	}

	const std::string& CsvTable::GetCell(size_t row, size_t column) const
	{
		if (row >= m_rows.size()) return kEmptyCell;
		if (column >= m_rows[row].size()) return kEmptyCell;
		return m_rows[row][column];
	}

	std::string CsvTable::GetCellCopy(size_t row, size_t column, const std::string& fallback) const
	{
		if (row >= m_rows.size()) return fallback;
		if (column >= m_rows[row].size()) return fallback;
		return m_rows[row][column];
	}

	int CsvTable::GetInt(size_t row, size_t column, int fallback) const
	{
		try { return std::stoi(TrimLocal(GetCell(row, column))); }
		catch (...) { return fallback; }
	}

	float CsvTable::GetFloat(size_t row, size_t column, float fallback) const
	{
		try { return std::stof(TrimLocal(GetCell(row, column))); }
		catch (...) { return fallback; }
	}

	bool CsvTable::GetBool(size_t row, size_t column, bool fallback) const
	{
		return StringUtil::ParseBool01(GetCell(row, column), fallback);
	}

	void CsvTable::SetCell(size_t row, size_t column, const std::string& value, bool recordUndo)
	{
		const std::string current = GetCellCopy(row, column, std::string());
		const bool exists = row < m_rows.size() && column < m_rows[row].size();
		if (exists && current == value) return;
		if (recordUndo) PushUndoSnapshot("Set Cell");
		EnsureSize(row + 1, column + 1);
		m_rows[row][column] = value;
		m_dirty = true;
	}

	void CsvTable::SetCellNoHistory(size_t row, size_t column, const std::string& value)
	{
		EnsureSize(row + 1, column + 1);
		if (m_rows[row][column] == value) return;
		m_rows[row][column] = value;
		m_dirty = true;
	}

	void CsvTable::RecordCellEditUndo(size_t row, size_t column, const std::string& beforeValue, const std::string& afterValue)
	{
		if (beforeValue == afterValue) return;

		std::vector<Row> beforeRows = m_rows;
		if (beforeRows.size() <= row) beforeRows.resize(row + 1);
		if (beforeRows[row].size() <= column) beforeRows[row].resize(column + 1);
		beforeRows[row][column] = beforeValue;
		PushUndoSnapshotRows(std::move(beforeRows), "Edit Cell");
		m_dirty = true;
	}

	bool CsvTable::CanUndo() const
	{
		return !m_undoStack.empty();
	}

	bool CsvTable::CanRedo() const
	{
		return !m_redoStack.empty();
	}

	bool CsvTable::Undo()
	{
		if (m_undoStack.empty()) return false;

		HistoryEntry entry = std::move(m_undoStack.back());
		m_undoStack.pop_back();
		m_redoStack.push_back(HistoryEntry{ m_rows, entry.label });
		m_rows = std::move(entry.rows);
		m_dirty = true;
		TrimHistory();
		return true;
	}

	bool CsvTable::Redo()
	{
		if (m_redoStack.empty()) return false;

		HistoryEntry entry = std::move(m_redoStack.back());
		m_redoStack.pop_back();
		m_undoStack.push_back(HistoryEntry{ m_rows, entry.label });
		m_rows = std::move(entry.rows);
		m_dirty = true;
		TrimHistory();
		return true;
	}

	size_t CsvTable::UndoCount() const
	{
		return m_undoStack.size();
	}

	size_t CsvTable::RedoCount() const
	{
		return m_redoStack.size();
	}

	void CsvTable::ClearHistory()
	{
		m_undoStack.clear();
		m_redoStack.clear();
	}

	bool CsvTable::ParseA1Cell(const std::string& cellName, size_t& outRow, size_t& outColumn)
	{
		size_t i = 0;
		size_t column = 0;
		while (i < cellName.size() && std::isalpha(static_cast<unsigned char>(cellName[i])))
		{
			column = column * 26 + static_cast<size_t>(std::toupper(static_cast<unsigned char>(cellName[i])) - 'A' + 1);
			++i;
		}
		if (column == 0 || i >= cellName.size()) return false;

		size_t row = 0;
		while (i < cellName.size() && std::isdigit(static_cast<unsigned char>(cellName[i])))
		{
			row = row * 10 + static_cast<size_t>(cellName[i] - '0');
			++i;
		}
		if (row == 0 || i != cellName.size()) return false;

		outColumn = column - 1;
		outRow = row - 1;
		return true;
	}

	bool CsvTable::SetCellA1(const std::string& cellName, const std::string& value)
	{
		size_t row = 0;
		size_t column = 0;
		if (!ParseA1Cell(cellName, row, column)) return false;
		SetCell(row, column, value);
		return true;
	}

	std::string CsvTable::GetCellA1(const std::string& cellName, const std::string& fallback) const
	{
		size_t row = 0;
		size_t column = 0;
		if (!ParseA1Cell(cellName, row, column)) return fallback;
		return GetCellCopy(row, column, fallback);
	}

	bool CsvTable::FindColumnIndex(const std::string& columnName, size_t& outColumn) const
	{
		if (m_rows.empty()) return false;
		const Row& header = m_rows.front();
		const std::string target = TrimLocal(columnName);
		for (size_t i = 0; i < header.size(); ++i)
		{
			if (TrimLocal(header[i]) == target)
			{
				outColumn = i;
				return true;
			}
		}
		return false;
	}

	size_t CsvTable::GetOrAddColumn(const std::string& columnName)
	{
		size_t column = 0;
		if (FindColumnIndex(columnName, column)) return column;

		const size_t newColumn = ColumnCount();
		if (m_rows.empty()) m_rows.resize(1);
		for (Row& row : m_rows) row.resize(newColumn + 1);
		m_rows[0][newColumn] = columnName;
		m_dirty = true;
		return newColumn;
	}

	bool CsvTable::FindRowByKey(const std::string& keyColumnName, const std::string& keyValue, size_t& outRow) const
	{
		size_t keyColumn = 0;
		if (!FindColumnIndex(keyColumnName, keyColumn)) return false;

		for (size_t r = 1; r < m_rows.size(); ++r)
		{
			if (GetCell(r, keyColumn) == keyValue)
			{
				outRow = r;
				return true;
			}
		}
		return false;
	}

	size_t CsvTable::GetOrAddRowByKey(const std::string& keyColumnName, const std::string& keyValue)
	{
		const size_t keyColumn = GetOrAddColumn(keyColumnName);
		size_t row = 0;
		if (FindRowByKey(keyColumnName, keyValue, row)) return row;

		row = RowCount();
		EnsureSize(row + 1, ColumnCount());
		SetCell(row, keyColumn, keyValue, false);
		m_dirty = true;
		return row;
	}

	bool CsvTable::SetByKey(const std::string& keyColumnName, const std::string& keyValue, const std::string& columnName, const std::string& value)
	{
		if (keyColumnName.empty() || keyValue.empty() || columnName.empty()) return false;

		std::vector<Row> beforeRows = m_rows;
		const size_t row = GetOrAddRowByKey(keyColumnName, keyValue);
		const size_t column = GetOrAddColumn(columnName);
		SetCell(row, column, value, false);
		if (m_rows != beforeRows)
		{
			PushUndoSnapshotRows(std::move(beforeRows), "Set By Key");
		}
		return true;
	}

	std::string CsvTable::GetByKey(const std::string& keyColumnName, const std::string& keyValue, const std::string& columnName, const std::string& fallback) const
	{
		size_t row = 0;
		size_t column = 0;
		if (!FindRowByKey(keyColumnName, keyValue, row)) return fallback;
		if (!FindColumnIndex(columnName, column)) return fallback;
		return GetCellCopy(row, column, fallback);
	}

	int CsvTable::GetIntByKey(const std::string& keyColumnName, const std::string& keyValue, const std::string& columnName, int fallback) const
	{
		try { return std::stoi(TrimLocal(GetByKey(keyColumnName, keyValue, columnName, std::string()))); }
		catch (...) { return fallback; }
	}

	float CsvTable::GetFloatByKey(const std::string& keyColumnName, const std::string& keyValue, const std::string& columnName, float fallback) const
	{
		try { return std::stof(TrimLocal(GetByKey(keyColumnName, keyValue, columnName, std::string()))); }
		catch (...) { return fallback; }
	}

	bool CsvTable::GetBoolByKey(const std::string& keyColumnName, const std::string& keyValue, const std::string& columnName, bool fallback) const
	{
		return StringUtil::ParseBool01(GetByKey(keyColumnName, keyValue, columnName, std::string()), fallback);
	}

	bool CsvTable::AddNumberByKey(const std::string& keyColumnName, const std::string& keyValue, const std::string& columnName, double addValue)
	{
		const std::string currentText = GetByKey(keyColumnName, keyValue, columnName, "0");
		double current = 0.0;
		if (!ParseDoubleLocal(currentText, current)) current = 0.0;
		return SetByKey(keyColumnName, keyValue, columnName, FormatNumber(current + addValue));
	}

	bool CsvTable::MaxNumberByKey(const std::string& keyColumnName, const std::string& keyValue, const std::string& columnName, double candidateValue)
	{
		const std::string currentText = GetByKey(keyColumnName, keyValue, columnName, std::string());
		double current = 0.0;
		const bool hasCurrent = ParseDoubleLocal(currentText, current);
		if (hasCurrent && current >= candidateValue) return true;
		return SetByKey(keyColumnName, keyValue, columnName, FormatNumber(candidateValue));
	}

	void CsvTable::PushUndoSnapshot(const std::string& label)
	{
		PushUndoSnapshotRows(m_rows, label);
	}

	void CsvTable::PushUndoSnapshotRows(std::vector<Row> rows, const std::string& label)
	{
		if (!m_undoStack.empty() && m_undoStack.back().rows == rows)
		{
			return;
		}

		m_undoStack.push_back(HistoryEntry{ std::move(rows), label });
		m_redoStack.clear();
		TrimHistory();
	}

	void CsvTable::TrimHistory()
	{
		while (m_undoStack.size() > m_maxHistory)
		{
			m_undoStack.erase(m_undoStack.begin());
		}
		while (m_redoStack.size() > m_maxHistory)
		{
			m_redoStack.erase(m_redoStack.begin());
		}
	}

	std::vector<CsvTable::Row>& CsvTable::Rows()
	{
		return m_rows;
	}

	const std::vector<CsvTable::Row>& CsvTable::Rows() const
	{
		return m_rows;
	}
}
