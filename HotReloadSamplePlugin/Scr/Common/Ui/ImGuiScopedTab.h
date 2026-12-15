#pragma once

#include <imgui.h>

// Inspectorのタブ用RAII。
//
// ImGuiのBeginTabBar/BeginTabItemは、trueを返した時だけEnd~を呼ぶ必要がある。
// 長いExposeToEditorはファイル選択やモデル再読込の直後に早期returnすることがあり、
// その度に手でEnd~を書くとどれか1つの抜け道で以降のUIが丸ごと壊れる。
// デストラクタで閉じるようにして、returnの数に関係なく必ず対で呼ばれるようにする。
namespace ECS::EditorUi
{
	struct ScopedTabBar
	{
		bool open = false;

		explicit ScopedTabBar(const char* id) { open = ImGui::BeginTabBar(id); }
		~ScopedTabBar() { if (open) ImGui::EndTabBar(); }

		ScopedTabBar(const ScopedTabBar&) = delete;
		ScopedTabBar& operator=(const ScopedTabBar&) = delete;
	};

	struct ScopedTabItem
	{
		bool open = false;

		explicit ScopedTabItem(const char* label) { open = ImGui::BeginTabItem(label); }
		~ScopedTabItem() { if (open) ImGui::EndTabItem(); }

		ScopedTabItem(const ScopedTabItem&) = delete;
		ScopedTabItem& operator=(const ScopedTabItem&) = delete;
	};
}
