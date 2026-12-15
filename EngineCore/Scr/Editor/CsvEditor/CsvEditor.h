#pragma once

#include "Editor/BaseEditor/BaseEditor.h"
#include "Framework/Data/CsvTable.h"

#include <cstddef>
#include <string>
#include <vector>

class CsvEditor : public BaseEditor
{
public:
	void Init() override;
	void DrawUI() override;

private:
	void DrawFolderArea();
	void DrawFileArea();
	void DrawEditToolbar();
	void DrawTable();
	void DrawShortcuts(GameData::CsvTable& table);

	void RefreshDirectoryFiles();
	void OpenCurrentFile();
	void SaveCurrentFile();
	void RecordCsvEdit(const std::vector<GameData::CsvTable::Row>& beforeRows, const char* label);
	void SyncBuffersFromState();
	void SyncStateFromBuffers();

	std::string BuildCurrentPath() const;
	void SetCurrentPath(const std::string& pathUtf8);

	bool HasSelection() const;
	void ClearSelection();
	void SelectCell(size_t row, size_t column, bool rangeSelect);
	void SelectRows(size_t firstRow, size_t lastRow);
	void SelectColumns(size_t firstColumn, size_t lastColumn);
	void NormalizeSelection(size_t& firstRow, size_t& firstColumn, size_t& lastRow, size_t& lastColumn) const;
	bool IsCellSelected(size_t row, size_t column) const;

private:
	std::string m_currentDirectory = "Data/CSV";
	std::string m_currentFileName = "Default.csv";
	std::string m_currentPath = "Data/CSV/Default.csv";

	char m_directoryBuffer[512] = {};
	char m_fileNameBuffer[256] = {};

	std::vector<std::string> m_directoryFiles;
	int m_selectedDirectoryFileIndex = -1;

	std::string m_status;

	bool m_hasSelection = false;
	size_t m_selectionAnchorRow = 0;
	size_t m_selectionAnchorColumn = 0;
	size_t m_selectionStartRow = 0;
	size_t m_selectionStartColumn = 0;
	size_t m_selectionEndRow = 0;
	size_t m_selectionEndColumn = 0;

	bool m_hasEditingCell = false;
	size_t m_editingRow = 0;
	size_t m_editingColumn = 0;
	std::vector<GameData::CsvTable::Row> m_editingBeforeRows;
};
