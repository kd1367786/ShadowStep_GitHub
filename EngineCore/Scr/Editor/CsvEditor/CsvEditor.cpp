#include "Pch.h"
#include "Editor/CsvEditor/CsvEditor.h"

#include "Framework/Data/CsvTable.h"
#include "Framework/Core/Logger.h"
#include "Editor/UndoRedo/EditorUndoRedo.h"
#include "Framework/Platform/Win32FileDialog.h"
#include "Framework/Platform/Win32PathUtils.h"

#include <cwchar>

#include "imgui_stdlib.h"

namespace
{
	void CopyStringToBuffer(const std::string& value, char* buffer, size_t bufferSize)
	{
		if (!buffer || bufferSize == 0) return;
		std::snprintf(buffer, bufferSize, "%s", value.c_str());
	}

	bool IsSafeTableSize(size_t rows, size_t columns)
	{
		return rows <= 512 && columns <= 128;
	}

	std::string NormalizeSlash(std::string value)
	{
		return Win32PathUtils::NormalizeSlashes(std::move(value));
	}

	std::string EnsureCsvExtension(std::string fileName)
	{
		fileName = NormalizeSlash(fileName);
		if (fileName.empty()) return "Default.csv";

		std::filesystem::path p = Win32PathUtils::Utf8ToFsPath(fileName);
		if (!p.has_extension()) fileName += ".csv";
		return fileName;
	}

	std::string JoinPortablePath(const std::string& folder, const std::string& fileName)
	{
		if (folder.empty()) return EnsureCsvExtension(fileName);
		std::string out = NormalizeSlash(folder);
		while (!out.empty() && out.back() == '/') out.pop_back();
		return out + "/" + EnsureCsvExtension(fileName);
	}

	std::string FileNameFromPath(const std::string& path)
	{
		const std::string normalized = NormalizeSlash(path);
		const size_t pos = normalized.find_last_of('/');
		if (pos == std::string::npos) return EnsureCsvExtension(normalized);
		return EnsureCsvExtension(normalized.substr(pos + 1));
	}

	std::string DirectoryFromPath(const std::string& path)
	{
		const std::string normalized = NormalizeSlash(path);
		const size_t pos = normalized.find_last_of('/');
		if (pos == std::string::npos) return GameData::CsvDatabase::GetDefaultDirectory();
		return GameData::CsvDatabase::NormalizeDirectory(normalized.substr(0, pos));
	}

	std::filesystem::path ResolvePortablePath(const std::string& portablePath)
	{
		std::string resolved = Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(portablePath.c_str());
		if (resolved.empty()) resolved = portablePath;
		return Win32PathUtils::Utf8ToFsPath(resolved).lexically_normal();
	}

	bool PortableFileExists(const std::string& portablePath)
	{
		try
		{
			std::error_code ec;
			const std::filesystem::path path = ResolvePortablePath(portablePath);
			return std::filesystem::exists(path, ec) && std::filesystem::is_regular_file(path, ec);
		}
		catch (...)
		{
			return false;
		}
	}
}

void CsvEditor::Init()
{
	GameData::CsvDatabase::SetDefaultDirectory(m_currentDirectory);
	SyncBuffersFromState();
	RefreshDirectoryFiles();
}

void CsvEditor::SyncBuffersFromState()
{
	CopyStringToBuffer(m_currentDirectory, m_directoryBuffer, sizeof(m_directoryBuffer));
	CopyStringToBuffer(m_currentFileName, m_fileNameBuffer, sizeof(m_fileNameBuffer));
}

void CsvEditor::SyncStateFromBuffers()
{
	m_currentDirectory = GameData::CsvDatabase::NormalizeDirectory(m_directoryBuffer);
	m_currentFileName = EnsureCsvExtension(m_fileNameBuffer);
	GameData::CsvDatabase::SetDefaultDirectory(m_currentDirectory);
	m_currentPath = BuildCurrentPath();
	SyncBuffersFromState();
}

std::string CsvEditor::BuildCurrentPath() const
{
	return GameData::CsvDatabase::NormalizePath(JoinPortablePath(m_currentDirectory, m_currentFileName));
}

void CsvEditor::SetCurrentPath(const std::string& pathUtf8)
{
	const std::string normalized = GameData::CsvDatabase::NormalizePath(pathUtf8);
	m_currentPath = normalized;
	m_currentDirectory = DirectoryFromPath(normalized);
	m_currentFileName = FileNameFromPath(normalized);
	GameData::CsvDatabase::SetDefaultDirectory(m_currentDirectory);
	SyncBuffersFromState();
	ClearSelection();
	RefreshDirectoryFiles();
}

void CsvEditor::RefreshDirectoryFiles()
{
	m_directoryFiles.clear();
	m_selectedDirectoryFileIndex = -1;

	try
	{
		const std::filesystem::path folder = ResolvePortablePath(m_currentDirectory);
		std::error_code ec;
		std::filesystem::create_directories(folder, ec);
		if (!std::filesystem::exists(folder, ec)) return;

		for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(folder, ec))
		{
			if (ec) break;
			if (!entry.exists(ec) || !entry.is_regular_file(ec)) continue;
			const std::filesystem::path filePath = entry.path();
			const std::wstring ext = filePath.extension().wstring();
			if (_wcsicmp(ext.c_str(), L".csv") != 0) continue;

			const std::string fileName = Win32PathUtils::FsPathToUtf8Generic(filePath.filename());
			m_directoryFiles.push_back(fileName);
		}
	}
	catch (...)
	{
		m_directoryFiles.clear();
	}

	std::sort(m_directoryFiles.begin(), m_directoryFiles.end());
	m_directoryFiles.erase(std::unique(m_directoryFiles.begin(), m_directoryFiles.end()), m_directoryFiles.end());

	for (int i = 0; i < static_cast<int>(m_directoryFiles.size()); ++i)
	{
		if (m_directoryFiles[static_cast<size_t>(i)] == m_currentFileName)
		{
			m_selectedDirectoryFileIndex = i;
			break;
		}
	}
}

void CsvEditor::OpenCurrentFile()
{
	SyncStateFromBuffers();

	if (!PortableFileExists(m_currentPath))
	{
		m_status = "CSV file was not found. Type a file name and press Save Current to create it from the current table.";
		RefreshDirectoryFiles();
		return;
	}

	const bool loaded = GameData::CsvDatabase::Instance().Load(m_currentPath);
	m_status = loaded ? "Loaded CSV." : "CSV load failed.";
	ClearSelection();
	RefreshDirectoryFiles();
	Debug::Logger::Instance().Info("CSV", "%s %s", m_status.c_str(), m_currentPath.c_str());
}

void CsvEditor::SaveCurrentFile()
{
	auto& database = GameData::CsvDatabase::Instance();

	const std::string sourcePath = m_currentPath;
	GameData::CsvTable& sourceTable = database.GetOrCreate(sourcePath);
	std::vector<GameData::CsvTable::Row> rows = sourceTable.Rows();
	const bool sourceExists = PortableFileExists(sourcePath);

	SyncStateFromBuffers();
	const std::string targetPath = m_currentPath;

	GameData::CsvTable& targetTable = database.GetOrCreate(targetPath);
	if (targetPath != sourcePath)
	{
		targetTable.ReplaceRows(rows, true);
		targetTable.ClearHistory();
		if (!sourceExists)
		{
			database.Unload(sourcePath);
		}
	}

	const bool saved = database.Save(targetPath);
	m_status = saved ? "Saved current CSV." : "Save failed.";
	ClearSelection();
	RefreshDirectoryFiles();
	Debug::Logger::Instance().Info("CSV", "%s %s", m_status.c_str(), targetPath.c_str());
}

void CsvEditor::RecordCsvEdit(const std::vector<GameData::CsvTable::Row>& beforeRows, const char* label)
{
	GameData::CsvTable& table = GameData::CsvDatabase::Instance().GetOrCreate(m_currentPath);
	const std::vector<GameData::CsvTable::Row>& afterRows = table.Rows();
	if (beforeRows == afterRows) return;

	table.ClearHistory();
	EditorUndoRedo::Instance().RecordCsvTableEdited(m_currentPath, beforeRows, afterRows, label ? label : "Edit CSV");
}

void CsvEditor::DrawFolderArea()
{
	ImGui::SeparatorText("CSVフォルダー");
	ImGui::TextWrapped("フォルダー選択とファイル選択は独立しています。ファイル一覧には選択フォルダー内の実際の.csvファイルだけを表示します。");

	ImGui::InputText("フォルダー###Folder", m_directoryBuffer, IM_ARRAYSIZE(m_directoryBuffer));
	ImGui::SameLine();
	if (ImGui::Button("フォルダーを適用###Apply Folder"))
	{
		m_currentDirectory = GameData::CsvDatabase::NormalizeDirectory(m_directoryBuffer);
		GameData::CsvDatabase::SetDefaultDirectory(m_currentDirectory);
		m_currentPath = BuildCurrentPath();
		SyncBuffersFromState();
		RefreshDirectoryFiles();
		m_status = "CSV folder changed.";
	}
	ImGui::SameLine();
	if (ImGui::Button("フォルダーを選択###Select Folder"))
	{
		std::string folder = m_currentDirectory;
		if (Win32FileDialog::OpenFolderDialog(::GetActiveWindow(), folder, std::filesystem::path("Data") / "CSV", L"CSVフォルダを選択"))
		{
			m_currentDirectory = GameData::CsvDatabase::NormalizeDirectory(folder);
			GameData::CsvDatabase::SetDefaultDirectory(m_currentDirectory);
			m_currentPath = BuildCurrentPath();
			SyncBuffersFromState();
			RefreshDirectoryFiles();
			m_status = "CSV folder selected.";
		}
	}
	ImGui::SameLine();
	if (ImGui::Button("フォルダーを開く###Open Folder"))
	{
		Win32FileDialog::OpenFolderInExplorer(m_currentDirectory);
	}
}

void CsvEditor::DrawFileArea()
{
	ImGui::SeparatorText("CSVファイル");

	if (ImGui::Button("ファイル一覧を更新###Refresh File List"))
	{
		m_currentDirectory = GameData::CsvDatabase::NormalizeDirectory(m_directoryBuffer);
		GameData::CsvDatabase::SetDefaultDirectory(m_currentDirectory);
		RefreshDirectoryFiles();
	}

	if (!m_directoryFiles.empty())
	{
		const char* preview = (m_selectedDirectoryFileIndex >= 0 && m_selectedDirectoryFileIndex < static_cast<int>(m_directoryFiles.size()))
			? m_directoryFiles[static_cast<size_t>(m_selectedDirectoryFileIndex)].c_str()
			: "Select CSV in folder";

		if (ImGui::BeginCombo("フォルダー内のCSV###CSV in Folder", preview))
		{
			for (int i = 0; i < static_cast<int>(m_directoryFiles.size()); ++i)
			{
				const bool selected = (i == m_selectedDirectoryFileIndex);
				if (ImGui::Selectable(m_directoryFiles[static_cast<size_t>(i)].c_str(), selected))
				{
					m_selectedDirectoryFileIndex = i;
					m_currentFileName = m_directoryFiles[static_cast<size_t>(i)];
					m_currentPath = BuildCurrentPath();
					SyncBuffersFromState();
					OpenCurrentFile();
				}
				if (selected) ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}
	}
	else
	{
		ImGui::TextWrapped("このフォルダーにはCSVファイルがありません。");
	}

	ImGui::InputText("現在のファイル###Current File", m_fileNameBuffer, IM_ARRAYSIZE(m_fileNameBuffer));
	ImGui::SameLine();
	if (ImGui::Button("読み込み・切り替え###Load / Switch"))
	{
		OpenCurrentFile();
	}
	ImGui::SameLine();
	if (ImGui::Button("ファイルを参照###Browse File"))
	{
		std::string path = m_currentPath;
		if (Win32FileDialog::OpenSingleFileDialog(
			::GetActiveWindow(),
			path,
			ResolvePortablePath(m_currentDirectory),
			L"CSV File (*.csv)\0*.csv\0All Files (*.*)\0*.*\0",
			L"csv",
			L"CSVファイルを選択"))
		{
			SetCurrentPath(path);
			OpenCurrentFile();
		}
	}

	ImGui::TextWrapped("CSVを新規作成するには「現在のファイル」に新しい名前を入力し、表を編集してから「現在の内容を保存」を押してください。");
	ImGui::TextWrapped("現在: %s", m_currentPath.c_str());
}

bool CsvEditor::HasSelection() const
{
	return m_hasSelection;
}

void CsvEditor::ClearSelection()
{
	m_hasSelection = false;
	m_selectionAnchorRow = 0;
	m_selectionAnchorColumn = 0;
	m_selectionStartRow = 0;
	m_selectionStartColumn = 0;
	m_selectionEndRow = 0;
	m_selectionEndColumn = 0;
}

void CsvEditor::SelectCell(size_t row, size_t column, bool rangeSelect)
{
	if (!m_hasSelection || !rangeSelect)
	{
		m_hasSelection = true;
		m_selectionAnchorRow = row;
		m_selectionAnchorColumn = column;
		m_selectionStartRow = row;
		m_selectionStartColumn = column;
		m_selectionEndRow = row;
		m_selectionEndColumn = column;
		return;
	}

	m_selectionStartRow = m_selectionAnchorRow;
	m_selectionStartColumn = m_selectionAnchorColumn;
	m_selectionEndRow = row;
	m_selectionEndColumn = column;
}

void CsvEditor::SelectRows(size_t firstRow, size_t lastRow)
{
	m_hasSelection = true;
	m_selectionAnchorRow = firstRow;
	m_selectionAnchorColumn = 0;
	m_selectionStartRow = firstRow;
	m_selectionEndRow = lastRow;
	m_selectionStartColumn = 0;
	m_selectionEndColumn = static_cast<size_t>(-1);
}

void CsvEditor::SelectColumns(size_t firstColumn, size_t lastColumn)
{
	m_hasSelection = true;
	m_selectionAnchorRow = 0;
	m_selectionAnchorColumn = firstColumn;
	m_selectionStartRow = 0;
	m_selectionEndRow = static_cast<size_t>(-1);
	m_selectionStartColumn = firstColumn;
	m_selectionEndColumn = lastColumn;
}

void CsvEditor::NormalizeSelection(size_t& firstRow, size_t& firstColumn, size_t& lastRow, size_t& lastColumn) const
{
	firstRow = std::min(m_selectionStartRow, m_selectionEndRow);
	lastRow = std::max(m_selectionStartRow, m_selectionEndRow);
	firstColumn = std::min(m_selectionStartColumn, m_selectionEndColumn);
	lastColumn = std::max(m_selectionStartColumn, m_selectionEndColumn);
}

bool CsvEditor::IsCellSelected(size_t row, size_t column) const
{
	if (!m_hasSelection) return false;
	size_t firstRow = 0;
	size_t firstColumn = 0;
	size_t lastRow = 0;
	size_t lastColumn = 0;
	NormalizeSelection(firstRow, firstColumn, lastRow, lastColumn);
	return row >= firstRow && row <= lastRow && column >= firstColumn && column <= lastColumn;
}

void CsvEditor::DrawEditToolbar()
{
	GameData::CsvTable& table = GameData::CsvDatabase::Instance().GetOrCreate(m_currentPath);
	EditorUndoRedo& undoRedo = EditorUndoRedo::Instance();

	ImGui::SeparatorText("編集");
	ImGui::Text("行数: %zu / 列数: %zu / 未保存変更: %s",
		table.RowCount(), table.ColumnCount(), table.IsDirty() ? "Yes" : "No");

	ImGui::BeginDisabled(!undoRedo.CanUndo());
	if (ImGui::Button("元に戻す（Ctrl+Z）###Undo  Ctrl+Z")) undoRedo.Undo();
	ImGui::EndDisabled();
	ImGui::SameLine();
	ImGui::BeginDisabled(!undoRedo.CanRedo());
	if (ImGui::Button("やり直し（Ctrl+Y）###Redo  Ctrl+Y")) undoRedo.Redo();
	ImGui::EndDisabled();
	ImGui::SameLine();
	if (ImGui::Button("行を追加###Add Row"))
	{
		const std::vector<GameData::CsvTable::Row> beforeRows = table.Rows();
		table.AddRow(false);
		RecordCsvEdit(beforeRows, "CSV Add Row");
	}
	ImGui::SameLine();
	if (ImGui::Button("列を追加###Add Column"))
	{
		const std::vector<GameData::CsvTable::Row> beforeRows = table.Rows();
		table.AddColumn(std::string(), false);
		RecordCsvEdit(beforeRows, "CSV Add Column");
	}
	ImGui::SameLine();
	if (ImGui::Button("現在のファイルを保存###Save Current"))
	{
		SaveCurrentFile();
	}

	ImGui::TextWrapped("「現在の内容を保存」は現在表示中のCSVのみを保存します。他の読み込み済み・一時テーブルは保存しません。");

	if (HasSelection())
	{
		size_t firstRow = 0;
		size_t firstColumn = 0;
		size_t lastRow = 0;
		size_t lastColumn = 0;
		NormalizeSelection(firstRow, firstColumn, lastRow, lastColumn);
		if (lastRow == static_cast<size_t>(-1)) lastRow = table.RowCount() == 0 ? 0 : table.RowCount() - 1;
		if (lastColumn == static_cast<size_t>(-1)) lastColumn = table.ColumnCount() == 0 ? 0 : table.ColumnCount() - 1;

		ImGui::Text("選択範囲: R%zu:C%zu - R%zu:C%zu", firstRow + 1, firstColumn + 1, lastRow + 1, lastColumn + 1);

		if (ImGui::Button("選択セルを消去（Delete）###Clear Selected Cells  Delete"))
		{
			const std::vector<GameData::CsvTable::Row> beforeRows = table.Rows();
			table.ClearRange(firstRow, firstColumn, lastRow, lastColumn, false);
			RecordCsvEdit(beforeRows, "CSV Clear Cells");
		}
		ImGui::SameLine();
		if (ImGui::Button("選択行を削除###Delete Selected Rows"))
		{
			const std::vector<GameData::CsvTable::Row> beforeRows = table.Rows();
			table.DeleteRows(firstRow, lastRow, false);
			RecordCsvEdit(beforeRows, "CSV Delete Rows");
			ClearSelection();
		}
		ImGui::SameLine();
		if (ImGui::Button("選択列を削除###Delete Selected Columns"))
		{
			const std::vector<GameData::CsvTable::Row> beforeRows = table.Rows();
			table.DeleteColumns(firstColumn, lastColumn, false);
			RecordCsvEdit(beforeRows, "CSV Delete Columns");
			ClearSelection();
		}
		ImGui::SameLine();
		if (ImGui::Button("選択解除###Clear Selection"))
		{
			ClearSelection();
		}
	}
	else
	{
		ImGui::TextWrapped("セルをクリックして選択します。Shiftを押して別のセルをクリックすると矩形範囲を、行番号のクリックで行全体を選択します。");
	}
}

void CsvEditor::DrawShortcuts(GameData::CsvTable& table)
{
	if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) return;
	if (ImGui::IsAnyItemActive()) return;

	if (HasSelection() && ImGui::IsKeyPressed(ImGuiKey_Delete))
	{
		size_t firstRow = 0;
		size_t firstColumn = 0;
		size_t lastRow = 0;
		size_t lastColumn = 0;
		NormalizeSelection(firstRow, firstColumn, lastRow, lastColumn);
		if (lastRow == static_cast<size_t>(-1)) lastRow = table.RowCount() == 0 ? 0 : table.RowCount() - 1;
		if (lastColumn == static_cast<size_t>(-1)) lastColumn = table.ColumnCount() == 0 ? 0 : table.ColumnCount() - 1;

		const std::vector<GameData::CsvTable::Row> beforeRows = table.Rows();
		table.ClearRange(firstRow, firstColumn, lastRow, lastColumn, false);
		RecordCsvEdit(beforeRows, "CSV Clear Cells");
	}
}

void CsvEditor::DrawTable()
{
	GameData::CsvTable& table = GameData::CsvDatabase::Instance().GetOrCreate(m_currentPath);

	size_t rowCount = table.RowCount();
	size_t columnCount = table.ColumnCount();
	if (rowCount == 0 || columnCount == 0)
	{
		table.EnsureSize(1, 1);
		rowCount = table.RowCount();
		columnCount = table.ColumnCount();
	}

	if (!IsSafeTableSize(rowCount, columnCount))
	{
		ImGui::TextWrapped("CSVが大きいため、安全のため先頭512行・128列のみを表示しています。");
		rowCount = std::min<size_t>(rowCount, 512);
		columnCount = std::min<size_t>(columnCount, 128);
	}

	const ImGuiTableFlags flags =
		ImGuiTableFlags_Borders |
		ImGuiTableFlags_RowBg |
		ImGuiTableFlags_Resizable |
		ImGuiTableFlags_ScrollX |
		ImGuiTableFlags_ScrollY;

	if (ImGui::BeginTable("CsvEditorTable", static_cast<int>(columnCount + 1), flags, ImVec2(0, 430)))
	{
		ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 58.0f);
		for (size_t c = 0; c < columnCount; ++c)
		{
			std::string header = table.GetCellCopy(0, c);
			if (header.empty()) header = "C" + std::to_string(c + 1);
			ImGui::TableSetupColumn(header.c_str(), ImGuiTableColumnFlags_WidthFixed, 150.0f);
		}
		ImGui::TableHeadersRow();

		for (size_t r = 0; r < rowCount; ++r)
		{
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);

			ImGui::PushID(static_cast<int>(100000000 + r));
			if (ImGui::SmallButton(std::to_string(r + 1).c_str()))
			{
				if (ImGui::GetIO().KeyShift && HasSelection())
				{
					size_t firstRow = 0;
					size_t firstColumn = 0;
					size_t lastRow = 0;
					size_t lastColumn = 0;
					NormalizeSelection(firstRow, firstColumn, lastRow, lastColumn);
					SelectRows(firstRow, r);
				}
				else
				{
					SelectRows(r, r);
				}
			}
			ImGui::PopID();

			for (size_t c = 0; c < columnCount; ++c)
			{
				ImGui::TableSetColumnIndex(static_cast<int>(c + 1));
				std::string value = table.GetCellCopy(r, c);
				const bool selected = IsCellSelected(r, c);

				ImGui::PushID(static_cast<int>(r * 10000 + c));
				if (selected)
				{
					ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.25f, 0.35f, 0.65f, 0.45f));
					ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0.30f, 0.42f, 0.75f, 0.55f));
					ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0.35f, 0.48f, 0.85f, 0.65f));
				}
				ImGui::SetNextItemWidth(-FLT_MIN);
				if (ImGui::InputText("##cell", &value))
				{
					table.SetCellNoHistory(r, c, value);
				}

				if (ImGui::IsItemActivated())
				{
					m_hasEditingCell = true;
					m_editingRow = r;
					m_editingColumn = c;
					m_editingBeforeRows = table.Rows();
				}
				if (ImGui::IsItemDeactivatedAfterEdit())
				{
					if (m_hasEditingCell && m_editingRow == r && m_editingColumn == c)
					{
						RecordCsvEdit(m_editingBeforeRows, "CSV Edit Cell");
					}
					m_hasEditingCell = false;
					m_editingBeforeRows.clear();
				}
				if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
				{
					SelectCell(r, c, ImGui::GetIO().KeyShift);
				}
				if (selected)
				{
					ImGui::PopStyleColor(3);
				}
				ImGui::PopID();
			}
		}
		ImGui::EndTable();
	}

	DrawShortcuts(table);
}

void CsvEditor::DrawUI()
{
	if (!ImGui::Begin("CSVエディタ###CSV Editor"))
	{
		ImGui::End();
		return;
	}

	ImGui::TextWrapped("CSVはCsvDatabaseを通してEditor・NodeGraph・ECS・GameObject・Sceneから共有されます。");
	DrawFolderArea();
	DrawFileArea();
	DrawEditToolbar();
	DrawTable();

	if (!m_status.empty())
	{
		ImGui::Separator();
		ImGui::TextWrapped("%s", m_status.c_str());
	}

	ImGui::End();
}
