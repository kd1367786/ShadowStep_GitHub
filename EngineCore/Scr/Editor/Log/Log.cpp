#include "Log.h"

namespace
{
	bool ContainsIcaseAscii(const std::string& hay, const char* needle)
	{
		if (!needle || needle[0] == '\0') return true;
		std::string n(needle);

		auto lower_ascii = [](unsigned char c) -> unsigned char {
			if (c >= 'A' && c <= 'Z') return (unsigned char)(c - 'A' + 'a');
			return c;
			};

		for (auto& ch : n) ch = (char)lower_ascii((unsigned char)ch);

		if (n.size() > hay.size()) return false;

		for (size_t i = 0; i + n.size() <= hay.size(); ++i)
		{
			bool ok = true;
			for (size_t j = 0; j < n.size(); ++j)
			{
				unsigned char hc = (unsigned char)hay[i + j];
				unsigned char nc = (unsigned char)n[j];
				if (lower_ascii(hc) != nc) { ok = false; break; }
			}
			if (ok) return true;
		}
		return false;
	}

	ImVec4 LevelColor(Debug::LogLevel level)
	{
		switch (level)
		{
		case Debug::LogLevel::Trace: return ImVec4(0.65f, 0.65f, 0.65f, 1.0f);
		case Debug::LogLevel::Info:  return ImVec4(0.90f, 0.90f, 0.90f, 1.0f);
		case Debug::LogLevel::Warn:  return ImVec4(1.00f, 0.85f, 0.40f, 1.0f);
		case Debug::LogLevel::Error: return ImVec4(1.00f, 0.45f, 0.45f, 1.0f);
		default: return ImVec4(1, 1, 1, 1);
		}
	}
}

void LogEditor::Init()
{
	Debug::Logger::Instance().Info("Editor", "Log window ready");
}

bool LogEditor::PassLevel(Debug::LogLevel level) const
{
	switch (level)
	{
	case Debug::LogLevel::Trace: return m_showTrace;
	case Debug::LogLevel::Info:  return m_showInfo;
	case Debug::LogLevel::Warn:  return m_showWarn;
	case Debug::LogLevel::Error: return m_showError;
	default: return true;
	}
}

void LogEditor::DrawUI()
{

	ImGui::SetNextWindowSize(ImVec2(700, 400), ImGuiCond_FirstUseEver);
	if (!ImGui::Begin("ログ###Log"))
	{
		ImGui::End();
		return;
	}

	ImGui::SetNextItemWidth(180);
	ImGui::InputText("メッセージ###Msg", m_filterMsg, sizeof(m_filterMsg));
	ImGui::SameLine();
	ImGui::SetNextItemWidth(100);
	ImGui::InputText("分類###Cat", m_filterCat, sizeof(m_filterCat));
	ImGui::SameLine();
	if (ImGui::Button("すべて消去###Clear All"))
	{
		Debug::Logger::Instance().Clear();
		m_snapshot.clear();
		m_snapshotLastId = 0;
	}

	ImGui::Separator();

	auto view = Debug::Logger::Instance().Lock();
	const auto& entries = *view.entries;

	std::vector<const Debug::LogEntry*> visible;
	visible.reserve(entries.size());
	for (const auto& e : entries)
	{
		if (!ContainsIcaseAscii(e.message, m_filterMsg)) continue;
		if (!ContainsIcaseAscii(e.category, m_filterCat)) continue;
		visible.push_back(&e);
	}

	ImGuiTableFlags flags =
		ImGuiTableFlags_RowBg |
		ImGuiTableFlags_BordersInnerV |
		ImGuiTableFlags_BordersOuter |
		ImGuiTableFlags_ScrollY;

	//ImVec2 tableSize(0.0f, 0.0f); // 高さも0.0fに
	ImVec2 tableSize(0.0f, ImGui::GetContentRegionAvail().y);
	if (ImGui::BeginTable("LogTable", 3, flags, tableSize))
	{
		ImGui::TableSetupColumn("T", ImGuiTableColumnFlags_WidthFixed, 60.0f);
		ImGui::TableSetupColumn("L", ImGuiTableColumnFlags_WidthFixed, 40.0f);
		ImGui::TableSetupColumn("メッセージ###Msg", ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableHeadersRow();

		// ImGuiListClipperは使わない
		for (size_t row = 0; row < visible.size(); ++row)
		{
			const auto* e = visible[row];
			ImGui::TableNextRow();

			ImGui::TableSetColumnIndex(0);
			ImGui::Text("%.2f", e->timeSec);

			ImGui::TableSetColumnIndex(1);
			ImGui::PushStyleColor(ImGuiCol_Text, LevelColor(e->level));
			char levelChar = Debug::GetLogLevelName(e->level)[0];
			ImGui::TextUnformatted(&levelChar, &levelChar + 1);
			ImGui::PopStyleColor();

			ImGui::TableSetColumnIndex(2);
			ImGui::PushTextWrapPos(0.0f);
			if (!e->category.empty())
			{
				std::string msg = "[" + e->category + "] " + e->message;
				ImGui::TextWrapped("%s", msg.c_str());
			}
			else
			{
				ImGui::TextWrapped("%s", e->message.c_str());
			}
			ImGui::PopTextWrapPos();
		}
		ImGui::EndTable();
	}

	ImGui::End();
}
