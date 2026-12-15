#include "Pch.h"

#include <imgui_stdlib.h>

#include "Framework/Platform/Win32FileDialog.h"
#include "Framework/Core/Logger.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Scr/Common/Data/CsvDatabaseHooks.h"

namespace HRGen_fn_CsvDatabase
{
	static constexpr const char* kTypeKey = "fn_CsvDatabase";
	// 新規ノードの既定ファイル。既存ノードは保存された file パラメータを使う。
	static constexpr const char* kDefaultFile = "Data/CSV/Table.csv";

	enum class CsvSettingsAction : int
	{
		WriteSelectedCell = 0,
		ReadSelectedCell = 1,
		WriteByHeaderKey = 2,
		ReadByHeaderKey = 3,
		AddNumberByHeaderKey = 4,
		MaxNumberByHeaderKey = 5,
		IfSelectedCellEquals = 6,
		IfHeaderKeyEquals = 7,
		MarkCleared = 8,
	};

	static std::string GetStringParam(const Debug::NodeGraph::NodeGraphNode* node, const char* key, const char* fallback)
	{
		if (!node) return fallback ? std::string(fallback) : std::string();
		return node->GetParam<std::string>(key, fallback ? std::string(fallback) : std::string());
	}

	static int GetIntParam(const Debug::NodeGraph::NodeGraphNode* node, const char* key, int fallback)
	{
		return node ? node->GetParam<int>(key, fallback) : fallback;
	}

	static float GetFloatParam(const Debug::NodeGraph::NodeGraphNode* node, const char* key, float fallback)
	{
		return node ? node->GetParam<float>(key, fallback) : fallback;
	}

	static bool DrawStringParam(Debug::NodeGraph::NodeGraphNode& node, const char* label, const char* key, const char* fallback)
	{
		std::string value = GetStringParam(&node, key, fallback);
		const bool changed = ImGui::InputText(label, &value);
		if (changed) node.SetParam(key, value);
		return changed;
	}

	static bool DrawFloatParam(Debug::NodeGraph::NodeGraphNode& node, const char* label, const char* key, float fallback)
	{
		float value = GetFloatParam(&node, key, fallback);
		const bool changed = ImGui::DragFloat(label, &value, 1.0f, -99999999.0f, 99999999.0f, "%.3f");
		if (changed) node.SetParam(key, value);
		return changed;
	}

	static std::string MakeColumnName(size_t column)
	{
		std::string letters;
		size_t value = column;
		do
		{
			const char c = static_cast<char>('A' + (value % 26));
			letters.insert(letters.begin(), c);
			if (value < 26) break;
			value = (value / 26) - 1;
		} while (true);
		return letters;
	}

	static std::string MakeA1CellName(size_t row, size_t column)
	{
		return MakeColumnName(column) + std::to_string(row + 1);
	}

	static std::string TrimPreviewText(const std::string& value)
	{
		if (value.empty()) return "(empty)";
		constexpr size_t kMaxPreviewLength = 32;
		if (value.size() <= kMaxPreviewLength) return value;
		return value.substr(0, kMaxPreviewLength - 3) + "...";
	}

	static double ToDoubleSafe(const std::string& value, double fallback)
	{
		try
		{
			size_t pos = 0;
			double v = std::stod(value, &pos);
			return pos > 0 ? v : fallback;
		}
		catch (...)
		{
			return fallback;
		}
	}

	static int ToIntSafe(const std::string& value, int fallback)
	{
		try
		{
			size_t pos = 0;
			int v = std::stoi(value, &pos);
			return pos > 0 ? v : fallback;
		}
		catch (...)
		{
			return fallback;
		}
	}

	static bool ToBoolSafe(std::string value, bool fallback)
	{
		std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		if (value == "1" || value == "true" || value == "on" || value == "yes") return true;
		if (value == "0" || value == "false" || value == "off" || value == "no") return false;
		return fallback;
	}

	static std::string NormalizeCompareText(std::string value)
	{
		while (!value.empty() && (value.back() == '\r' || value.back() == '\n' || value.back() == ' ' || value.back() == '\t'))
		{
			value.pop_back();
		}
		size_t start = 0;
		while (start < value.size() && (value[start] == ' ' || value[start] == '\t'))
		{
			++start;
		}
		if (start > 0) value.erase(0, start);
		return value;
	}

	static bool CompareCsvValue(const std::string& lhsRaw, const std::string& rhsRaw, int compareMode)
	{
		const std::string lhs = NormalizeCompareText(lhsRaw);
		const std::string rhs = NormalizeCompareText(rhsRaw);
		if (compareMode == 1)
		{
			return ToIntSafe(lhs, 0) == ToIntSafe(rhs, 0);
		}
		if (compareMode == 2)
		{
			return std::abs(ToDoubleSafe(lhs, 0.0) - ToDoubleSafe(rhs, 0.0)) <= 0.000001;
		}
		if (compareMode == 3)
		{
			return ToBoolSafe(lhs, false) == ToBoolSafe(rhs, false);
		}
		return lhs == rhs;
	}

	static std::string FormatNumber(double value)
	{
		if (std::isfinite(value) && std::abs(value - std::round(value)) <= 0.0000001)
		{
			return std::to_string(static_cast<long long>(std::llround(value)));
		}
		std::ostringstream oss;
		oss << value;
		return oss.str();
	}

	static std::string ResolveWriteValue(Debug::NodeGraph::FunctionContext& context)
	{
		const auto* node = context.node;
		const int valueMode = GetIntParam(node, "valueMode", 0); // 0 Text, 1 Number, 2 Variable
		if (valueMode == 1)
		{
			return FormatNumber(GetFloatParam(node, "numberValue", 0.0f));
		}
		if (valueMode == 2)
		{
			const std::string variableName = GetStringParam(node, "variableName", "");
			const int variableType = GetIntParam(node, "variableType", 0); // 0 String, 1 Int, 2 Float, 3 Bool
			const auto* variable = context.graph ? context.graph->FindVariable(variableName) : nullptr;
			if (!variable) return std::string();

			switch (variableType)
			{
			case 1: return std::to_string(variable->intValue);
			case 2: return FormatNumber(variable->floatValue);
			case 3: return variable->boolValue ? "1" : "0";
			case 0:
			default: return variable->stringValue;
			}
		}
		return GetStringParam(node, "value", "");
	}

	static double ResolveNumberValue(Debug::NodeGraph::FunctionContext& context)
	{
		const auto* node = context.node;
		const int numberMode = GetIntParam(node, "numberMode", 0); // 0 Literal, 1 IntVariable, 2 FloatVariable
		if (numberMode == 1 || numberMode == 2)
		{
			const std::string variableName = GetStringParam(node, "numberVariableName", "score");
			const auto* variable = context.graph ? context.graph->FindVariable(variableName) : nullptr;
			if (!variable) return 0.0;
			return numberMode == 1 ? static_cast<double>(variable->intValue) : static_cast<double>(variable->floatValue);
		}
		return static_cast<double>(GetFloatParam(node, "numberValue", 0.0f));
	}

	static void StoreToVariable(Debug::NodeGraph::FunctionContext& context, const std::string& value)
	{
		auto* node = context.node;
		if (!node || !context.graph) return;

		const std::string variableName = GetStringParam(node, "outputVariableName", "csvValue");
		if (variableName.empty()) return;

		auto& variable = context.graph->GetOrAddVariable(variableName);
		variable.stringValue = value;
		variable.intValue = ToIntSafe(value, 0);
		variable.floatValue = static_cast<float>(ToDoubleSafe(value, 0.0));
		variable.boolValue = ToBoolSafe(value, false);
	}

	static std::vector<std::string> CollectCsvFiles()
	{
		std::vector<std::string> files;
		std::error_code ec;
		const std::filesystem::path folder("Data/CSV");
		if (!std::filesystem::exists(folder, ec)) return files;

		for (const auto& entry : std::filesystem::directory_iterator(folder, ec))
		{
			if (ec) break;
			if (!entry.is_regular_file(ec)) continue;

			std::filesystem::path path = entry.path();
			std::string ext = path.extension().string();
			std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			if (ext != ".csv") continue;

			files.push_back(path.generic_string());
		}
		std::sort(files.begin(), files.end());
		return files;
	}

	static void DrawFileSettings(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;

		std::string file = GetStringParam(&node, "file", kDefaultFile);
		if (ImGui::InputText("CSV ファイル###CSV file", &file))
		{
			node.SetParam("file", file);
		}

		const std::vector<std::string> csvFiles = CollectCsvFiles();
		if (!csvFiles.empty())
		{
			const std::string preview = GetStringParam(&node, "file", kDefaultFile);
			if (ImGui::BeginCombo("CSV 一覧###CSV list", preview.c_str()))
			{
				for (const std::string& item : csvFiles)
				{
					const bool selected = item == preview;
					if (ImGui::Selectable(item.c_str(), selected))
					{
						node.SetParam("file", item);
						GameData::CsvDatabase::Instance().Load(item);
					}
					if (selected) ImGui::SetItemDefaultFocus();
				}
				ImGui::EndCombo();
			}
		}

		if (ImGui::Button("CSV Fileを選択###Select CSV File"))
		{
			std::string selected = GetStringParam(&node, "file", kDefaultFile);
			if (Win32FileDialog::OpenSingleFileDialog(
				nullptr,
				selected,
				std::filesystem::path("Data/CSV"),
				L"CSV Files (*.csv)\0*.csv\0All Files (*.*)\0*.*\0\0",
				L"csv",
				L"Select CSV File"))
			{
				node.SetParam("file", selected);
				GameData::CsvDatabase::Instance().Load(selected);
			}
		}
	}

	static void DrawValueSource(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		int mode = GetIntParam(&node, "valueMode", 0);
		const char* labels[] = { "テキスト", "数値", "変数" };
		if (ImGui::Combo("値元###Value Source", &mode, labels, IM_ARRAYSIZE(labels))) node.SetParam("valueMode", mode);

		if (mode == 0)
		{
			DrawStringParam(node, "Value", "value", "");
		}
		else if (mode == 1)
		{
			DrawFloatParam(node, "Number", "numberValue", 0.0f);
		}
		else
		{
			DrawStringParam(node, "Variable Name", "variableName", "score");
			int type = GetIntParam(&node, "variableType", 1);
			const char* typeLabels[] = { "文字列", "整数", "小数", "真偽値" };
			if (ImGui::Combo("変数の種類###Variable Type", &type, typeLabels, IM_ARRAYSIZE(typeLabels))) node.SetParam("variableType", type);
		}
	}

	static void DrawNumberSource(Debug::NodeGraph::FunctionContext& context, const char* label)
	{
		if (!context.node) return;
		auto& node = *context.node;
		int mode = GetIntParam(&node, "numberMode", 0);
		const char* labels[] = { "直接値", "整数変数", "小数変数" };
		if (ImGui::Combo("Number 元###Number Source", &mode, labels, IM_ARRAYSIZE(labels))) node.SetParam("numberMode", mode);
		if (mode == 0)
		{
			DrawFloatParam(node, label, "numberValue", 0.0f);
		}
		else
		{
			DrawStringParam(node, "Variable Name", "numberVariableName", "score");
		}
	}

	static void ConfigureCsvSettings(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "CSV Settings";
		node.SetParam("action", static_cast<int>(CsvSettingsAction::WriteSelectedCell));
		node.SetParam("file", kDefaultFile);
		node.SetParam("cell", "B2");
		node.SetParam("row", 1);
		node.SetParam("column", 1);
		node.SetParam("keyColumn", "Key");
		node.SetParam("keyValue", "Row1");
		node.SetParam("columnName", "Clear 0:1");
		node.SetParam("firstClearColumnName", "FirstClear");
		node.SetParam("value", "1");
		node.SetParam("compareValue", "1");
		node.SetParam("compareMode", 0);
		node.SetParam("valueMode", 0);
		node.SetParam("numberValue", 1.0f);
		node.SetParam("numberMode", 0);
		node.SetParam("variableName", "score");
		node.SetParam("numberVariableName", "score");
		node.SetParam("outputVariableName", "csvValue");
		// キー名は旧データ互換のため維持（意味は「ゲーム側の自動解決を使う」）。
		node.SetParam("autoResolveStageProgress", true);
	}

	static void DrawCsvCellPicker(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		const std::string file = GetStringParam(&node, "file", kDefaultFile);

		if (ImGui::Button("更新プレビュー###Refresh Preview"))
		{
			GameData::CsvDatabase::Instance().Load(file);
		}
		ImGui::SameLine();
		ImGui::TextUnformatted("セルをクリックして選択します。");

		GameData::CsvTable& table = GameData::CsvDatabase::Instance().GetOrLoad(file);
		size_t rowCount = table.RowCount();
		size_t columnCount = table.ColumnCount();
		if (rowCount == 0 || columnCount == 0)
		{
			ImGui::TextWrapped("CSVプレビューは空です。CSVファイルを選んでから「プレビュー更新」を押してください。");
			return;
		}

		constexpr size_t kMaxPreviewRows = 128;
		constexpr size_t kMaxPreviewColumns = 32;
		const bool clippedRows = rowCount > kMaxPreviewRows;
		const bool clippedColumns = columnCount > kMaxPreviewColumns;
		rowCount = std::min(rowCount, kMaxPreviewRows);
		columnCount = std::min(columnCount, kMaxPreviewColumns);

		const std::string selectedCell = GetStringParam(&node, "cell", "B2");
		size_t selectedRow = 0;
		size_t selectedColumn = 0;
		const bool hasSelectedCell = GameData::CsvTable::ParseA1Cell(selectedCell, selectedRow, selectedColumn);

		ImGui::Text("選択中: %s", selectedCell.c_str());
		if (hasSelectedCell)
		{
			const std::string currentValue = table.GetCellCopy(selectedRow, selectedColumn);
			ImGui::Text("現在: %s", currentValue.c_str());
			ImGui::SameLine();
			if (ImGui::SmallButton("Current as Valueを使用###Use Current as Value"))
			{
				node.SetParam("valueMode", 0);
				node.SetParam("value", currentValue);
			}
		}

		const ImGuiTableFlags flags =
			ImGuiTableFlags_Borders |
			ImGuiTableFlags_RowBg |
			ImGuiTableFlags_Resizable |
			ImGuiTableFlags_ScrollX |
			ImGuiTableFlags_ScrollY;

		const std::string tableId = "CsvSettingsCellPicker##" + std::to_string(node.id);
		if (ImGui::BeginTable(tableId.c_str(), static_cast<int>(columnCount + 1), flags, ImVec2(0.0f, 260.0f)))
		{
			ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 52.0f);
			for (size_t c = 0; c < columnCount; ++c)
			{
				std::string header = MakeColumnName(c);
				const std::string headerValue = table.GetCellCopy(0, c);
				if (!headerValue.empty()) header += " / " + TrimPreviewText(headerValue);
				ImGui::TableSetupColumn(header.c_str(), ImGuiTableColumnFlags_WidthFixed, 130.0f);
			}
			ImGui::TableHeadersRow();

			for (size_t r = 0; r < rowCount; ++r)
			{
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				ImGui::Text("%zu", r + 1);

				for (size_t c = 0; c < columnCount; ++c)
				{
					ImGui::TableSetColumnIndex(static_cast<int>(c + 1));
					const std::string cellName = MakeA1CellName(r, c);
					const bool selected = hasSelectedCell && selectedRow == r && selectedColumn == c;
					const std::string caption = TrimPreviewText(table.GetCellCopy(r, c));

					ImGui::PushID(static_cast<int>(r * 10000 + c));
					if (ImGui::Selectable(caption.c_str(), selected, 0, ImVec2(120.0f, 0.0f)))
					{
						node.SetParam("cell", cellName);
						node.SetParam("row", static_cast<int>(r));
						node.SetParam("column", static_cast<int>(c));
					}
					if (ImGui::IsItemHovered())
					{
						const std::string fullValue = table.GetCellCopy(r, c);
						ImGui::SetTooltip("%s = %s", cellName.c_str(), fullValue.c_str());
					}
					ImGui::PopID();
				}
			}
			ImGui::EndTable();
		}

		if (clippedRows || clippedColumns)
		{
			ImGui::TextWrapped("安全のためプレビューは先頭128行・32列に制限しています。");
		}
	}

	static void DrawKeyAddress(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		DrawStringParam(node, "Key Column", "keyColumn", "Key");
		DrawStringParam(node, "Key Value", "keyValue", "Row1");
		DrawStringParam(node, "Column", "columnName", "Clear 0:1");
	}

	// ヘッダー列で行を探す系の操作の指定 (キー列・キー値・対象列)。
	struct CsvHeaderKey
	{
		std::string keyColumn;
		std::string keyValue;
		std::string columnName;
	};

	static CsvHeaderKey ReadCsvHeaderKey(const Debug::NodeGraph::NodeGraphNode* node)
	{
		return CsvHeaderKey{
			GetStringParam(node, "keyColumn", "Key"),
			GetStringParam(node, "keyValue", "Row1"),
			GetStringParam(node, "columnName", "Clear 0:1") };
	}

	// 読んだ値を変数へ入れ、比較結果で True / False の出力へ分岐する。
	static void BranchOnCsvValue(Debug::NodeGraph::FunctionContext& context, const std::string& value)
	{
		auto* node = context.node;
		StoreToVariable(context, value);
		const bool matched = CompareCsvValue(value, GetStringParam(node, "compareValue", "1"), GetIntParam(node, "compareMode", 0));
		context.nextOverrideId = matched ? node->nextId : node->falseNextId;
		if (context.nextOverrideId < 0) context.continueExecution = false;
	}

	// 対象行をクリア済みにする（クリア列と「初回クリア」列に 1 を書く）。
	// ゲーム側の自動解決が登録されていて解決できればそちらで書き、できなければノードの指定どおり書く。
	static bool MarkClearedFromNode(Debug::NodeGraph::FunctionContext& context, const std::string& file)
	{
		auto* node = context.node;
		if (node->GetParam<bool>("autoResolveStageProgress", true))
		{
			// 自動解決（現在のシーンから対象CSV/行を推定して書き込む）はゲーム側が CsvDatabaseHooks に登録する。
			// 解決できなかった場合はノードの手動設定で書き込む。
			bool autoOk = false;
			if (CsvDatabaseHooks::TryAutoMarkCleared(context, autoOk)) return autoOk;
			if (CsvDatabaseHooks::HasAutoMarkClearedHandler())
			{
				Debug::Logger::Instance().Warn("CSV",
					"CSV.Settings auto MarkCleared could not resolve the target. Falling back to manual node settings.");
			}
		}

		auto& database = GameData::CsvDatabase::Instance();
		const CsvHeaderKey key = ReadCsvHeaderKey(node);
		const std::string firstClearColumn = GetStringParam(node, "firstClearColumnName", "FirstClear");
		// 既にクリア済みなら何もしない (初回クリアを付け直さない)。
		if (CompareCsvValue(database.GetByKey(file, key.keyColumn, key.keyValue, key.columnName, "0"), "1", 1)) return true;

		const bool firstClearOk = database.SetByKey(file, key.keyColumn, key.keyValue, firstClearColumn, "1");
		const bool clearOk = database.SetByKey(file, key.keyColumn, key.keyValue, key.columnName, "1");
		const bool saveOk = (firstClearOk || clearOk) && database.Save(file);
		const bool ok = firstClearOk && clearOk && saveOk;
		if (!ok) Debug::Logger::Instance().Warn("CSV", "CSV.Settings MarkCleared failed: %s key=%s", file.c_str(), key.keyValue.c_str());
		return ok;
	}

	static bool ExecuteCsvSettingsInternal(Debug::NodeGraph::FunctionContext& context)
	{
		auto* node = context.node;
		if (!node) return false;

		const std::string file = GetStringParam(node, "file", kDefaultFile);
		const int actionValue = GetIntParam(node, "action", static_cast<int>(CsvSettingsAction::WriteSelectedCell));
		const CsvSettingsAction action = static_cast<CsvSettingsAction>(actionValue);
		const bool autoMarkCleared = action == CsvSettingsAction::MarkCleared &&
			node->GetParam<bool>("autoResolveStageProgress", true) &&
			CsvDatabaseHooks::HasAutoMarkClearedHandler();
		auto& database = GameData::CsvDatabase::Instance();
		if (!autoMarkCleared) database.Load(file);

		// 書き込み系は成功したら最後に保存する。
		const auto writeResult = [&](bool ok, const char* actionName)
		{
			if (!ok)
			{
				Debug::Logger::Instance().Warn("CSV", "CSV.Settings %s failed: %s", actionName, file.c_str());
				return false;
			}
			const bool saved = database.Save(file);
			if (!saved) Debug::Logger::Instance().Warn("CSV", "CSV.Settings save failed: %s", file.c_str());
			return saved;
		};

		switch (action)
		{
		case CsvSettingsAction::WriteSelectedCell:
		{
			const std::string cell = GetStringParam(node, "cell", "B2");
			const bool ok = database.SetCellA1(file, cell, ResolveWriteValue(context));
			if (!ok)
			{
				Debug::Logger::Instance().Warn("CSV", "CSV.Settings WriteSelectedCell failed: %s %s", file.c_str(), cell.c_str());
				return false;
			}
			return writeResult(true, "WriteSelectedCell");
		}
		case CsvSettingsAction::ReadSelectedCell:
			StoreToVariable(context, database.GetCellA1(file, GetStringParam(node, "cell", "B2"), std::string()));
			return true;
		case CsvSettingsAction::WriteByHeaderKey:
		{
			const CsvHeaderKey key = ReadCsvHeaderKey(node);
			return writeResult(database.SetByKey(file, key.keyColumn, key.keyValue, key.columnName, ResolveWriteValue(context)), "WriteByHeaderKey");
		}
		case CsvSettingsAction::ReadByHeaderKey:
		{
			const CsvHeaderKey key = ReadCsvHeaderKey(node);
			StoreToVariable(context, database.GetByKey(file, key.keyColumn, key.keyValue, key.columnName, std::string()));
			return true;
		}
		case CsvSettingsAction::AddNumberByHeaderKey:
		{
			const CsvHeaderKey key = ReadCsvHeaderKey(node);
			return writeResult(database.AddNumberByKey(file, key.keyColumn, key.keyValue, key.columnName, ResolveNumberValue(context)), "AddNumberByHeaderKey");
		}
		case CsvSettingsAction::MaxNumberByHeaderKey:
		{
			const CsvHeaderKey key = ReadCsvHeaderKey(node);
			return writeResult(database.MaxNumberByKey(file, key.keyColumn, key.keyValue, key.columnName, ResolveNumberValue(context)), "MaxNumberByHeaderKey");
		}
		case CsvSettingsAction::IfSelectedCellEquals:
			BranchOnCsvValue(context, database.GetCellA1(file, GetStringParam(node, "cell", "B2"), std::string()));
			return true;
		case CsvSettingsAction::IfHeaderKeyEquals:
		{
			const CsvHeaderKey key = ReadCsvHeaderKey(node);
			BranchOnCsvValue(context, database.GetByKey(file, key.keyColumn, key.keyValue, key.columnName, std::string()));
			return true;
		}
		case CsvSettingsAction::MarkCleared:
			return MarkClearedFromNode(context, file);
		default:
			Debug::Logger::Instance().Warn("CSV", "CSV.Settings unknown action: %d", actionValue);
			return false;
		}
	}

	static void DrawCsvSettings(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;

		ImGui::TextWrapped("CSVの読み込み、セル選択、書き換え、保存、条件分岐をこの1つのSettingsノードにまとめています。TRUE/OK OUT と FALSE/FAIL OUT を使えます。");

		DrawFileSettings(context);

		int action = GetIntParam(&node, "action", static_cast<int>(CsvSettingsAction::WriteSelectedCell));
		const char* actionLabels[] =
		{
			"選択セルに書き込む",
			"選択セルを読み込む",
			"列ヘッダーのキーで書き込む",
			"列ヘッダーのキーで読み込む",
			"列ヘッダーのキーで数値を加算",
			"列ヘッダーのキーで最大値を設定",
			"選択セルが一致する場合",
			"列ヘッダーのキーが一致する場合",
			"クリア済みにして初回クリアを予約"
		};
		if (ImGui::Combo("操作###Action", &action, actionLabels, IM_ARRAYSIZE(actionLabels))) node.SetParam("action", action);

		const CsvSettingsAction selectedAction = static_cast<CsvSettingsAction>(action);
		const bool isConditionAction = selectedAction == CsvSettingsAction::IfSelectedCellEquals || selectedAction == CsvSettingsAction::IfHeaderKeyEquals;
		const bool isCellAction = selectedAction == CsvSettingsAction::WriteSelectedCell || selectedAction == CsvSettingsAction::ReadSelectedCell || selectedAction == CsvSettingsAction::IfSelectedCellEquals;
		const bool isReadAction = selectedAction == CsvSettingsAction::ReadSelectedCell || selectedAction == CsvSettingsAction::ReadByHeaderKey;
		const bool isWriteValueAction = selectedAction == CsvSettingsAction::WriteSelectedCell || selectedAction == CsvSettingsAction::WriteByHeaderKey;
		const bool isNumberAction = selectedAction == CsvSettingsAction::AddNumberByHeaderKey || selectedAction == CsvSettingsAction::MaxNumberByHeaderKey;
		const bool isMarkClearedAction = selectedAction == CsvSettingsAction::MarkCleared;
		const bool isKeyAction = !isCellAction;

		if (isCellAction)
		{
			DrawCsvCellPicker(context);
		}
		if (isKeyAction)
		{
			DrawKeyAddress(context);
		}
		if (isWriteValueAction)
		{
			DrawValueSource(context);
		}
		if (isNumberAction)
		{
			DrawNumberSource(context, selectedAction == CsvSettingsAction::AddNumberByHeaderKey ? "Add Value" : "Candidate Value");
		}
		if (isMarkClearedAction)
		{
			bool autoResolve = node.GetParam<bool>("autoResolveStageProgress", true);
			if (ImGui::Checkbox("Auto Resolve (ゲーム側の自動解決を使う)", &autoResolve))
				node.SetParam("autoResolveStageProgress", autoResolve);

			if (autoResolve)
			{
				if (CsvDatabaseHooks::HasAutoMarkClearedHandler())
				{
					CsvDatabaseHooks::DrawAutoResolvedInfo(context);
				}
				else
				{
					ImGui::TextDisabled("自動解決はゲーム側で登録されていません。Manual settings will be used.");
				}
			}

			DrawStringParam(node, "First Clear Column", "firstClearColumnName", "FirstClear");
			ImGui::TextWrapped("Auto ResolveがONなら、ゲーム側で登録された自動解決（対象CSVと行を現在の状況から決める処理）を使います。解決できない場合は下の手動設定を使います。");
		}
		if (isConditionAction)
		{
			DrawStringParam(node, "Compare Value", "compareValue", "1");
			int compareMode = GetIntParam(&node, "compareMode", 0);
			const char* compareLabels[] = { "テキスト", "整数", "小数", "真偽値" };
			if (ImGui::Combo("Compare として###Compare As", &compareMode, compareLabels, IM_ARRAYSIZE(compareLabels))) node.SetParam("compareMode", compareMode);
			DrawStringParam(node, "Output Variable", "outputVariableName", "csvValue");
			ImGui::TextWrapped("実行時にCSVを読み、値が一致したらTRUE/OK OUT、不一致ならFALSE/FAIL OUTへ進みます。");
		}
		if (isReadAction)
		{
			DrawStringParam(node, "Output Variable", "outputVariableName", "csvValue");
			ImGui::TextWrapped("取得値は同じ変数名のstring/int/float/boolへ同時に入ります。");
		}

		if (ImGui::Button("今すぐを適用###Apply Now"))
		{
			const bool ok = ExecuteCsvSettingsInternal(context);
			Debug::Logger::Instance().Info("CSV", ok ? "CSV.Settings succeeded." : "CSV.Settings failed.");
		}
	}

	static void ExecuteCsvSettings(Debug::NodeGraph::FunctionContext& context)
	{
		const bool ok = ExecuteCsvSettingsInternal(context);
		if (!context.node) return;

		const int actionValue = GetIntParam(context.node, "action", static_cast<int>(CsvSettingsAction::WriteSelectedCell));
		const CsvSettingsAction action = static_cast<CsvSettingsAction>(actionValue);
		const bool isConditionAction = action == CsvSettingsAction::IfSelectedCellEquals || action == CsvSettingsAction::IfHeaderKeyEquals;

		// 条件ActionはExecuteCsvSettingsInternal内でTRUE/FALSEへ分岐済み。
		// それ以外のActionはTRUE/OKを成功OUT、FALSE/FAILを失敗OUTとして使えます。
		if (!isConditionAction)
		{
			context.nextOverrideId = ok ? context.node->nextId : context.node->falseNextId;
			if (context.nextOverrideId < 0) context.continueExecution = false;
		}
	}

	static void RegisterFunctions(uint64_t ownerId, HotReload::HostContext& host)
	{
		auto& registry = Debug::NodeGraph::NodeGraphFunctionRegistry::Instance();

		registry.RegisterRaw(
			"CSV.Settings",
			"CSV Settings",
			"CSV",
			"CSVの読み込み、セル一覧選択、書き換え、保存、キー指定操作を1つにまとめたノードです。",
			10,
			ownerId,
			&ConfigureCsvSettings,
			&DrawCsvSettings,
			&ExecuteCsvSettings);

		if (host.Log) host.Log("Registered consolidated CSV Settings NodeGraph node.");
	}

	static void Cmd_Rebuild(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		if (host.RebuildScenePipelines) host.RebuildScenePipelines(scene);
		if (host.Log)
		{
			const std::string message = HotReload::MakeCommandLabel(kTypeKey, ": rebuild requested");
			host.Log(message.c_str());
		}
	}
}

void Register_fn_CsvDatabase(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	HRGen_fn_CsvDatabase::RegisterFunctions(ownerId, host);
	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, fn_CsvDatabase, &HRGen_fn_CsvDatabase::Cmd_Rebuild);
	(void)scene;
}
