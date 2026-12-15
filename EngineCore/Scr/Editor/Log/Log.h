#pragma once

// Logger 本体は Framework/Core/Logger.h にある。
// 既存コードが Log.h 経由で Debug::Logger を使っているため、ここで取り込んでおく。
#include "Framework/Core/Logger.h"

#include <cstdint>
#include <vector>

#include "Editor/BaseEditor/BaseEditor.h"

// Logger に蓄積されたログを一覧表示する ImGui ウィンドウ。
class LogEditor : public BaseEditor
{
public:
	void Init() override;
	void DrawUI() override;

private:
	bool PassLevel(Debug::LogLevel level) const;

private:

	bool m_autoScroll = true;
	bool m_pause = false;
	bool m_newestAtBottom = true;

	bool m_showTrace = true;
	bool m_showInfo = true;
	bool m_showWarn = true;
	bool m_showError = true;

	char m_filterMsg[256] = {};
	char m_filterCat[128] = {};

	uint64_t m_selectedId = 0;

	std::vector<Debug::LogEntry> m_snapshot;
	uint64_t m_snapshotLastId = 0;
};
