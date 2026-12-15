#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <DirectXMath.h>

#include "Framework/Core/AssetsDX12.h"
#include "Framework/Core/StringUtil.h"
#include "Framework/Platform/Win32FileDialog.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/ECSWorld.h"

namespace ECS
{
	// 設定画面用リスト。
	// 複数候補から1つ選ぶ / 複数ONにする、の両方に対応する。
	// 各項目は画像を持てるため、文字入りの選択肢画像を使えばゲーム画面上でも見た目を作れる。
	struct cmp_SettingList2D : public IComponent
	{
		struct Item
		{
			std::string name = "Option";      // NodeGraph変数や内部識別に使う名前。
			std::string displayText;          // 画面に描画する文字。空なら name を描画する。
			std::string texturePath;
			std::shared_ptr<Texture> texture{};
			bool loadFailed = false;
			bool selected = false;

			const std::string& Text() const
			{
				return displayText.empty() ? name : displayText;
			}
		};

		enum class DisplayMode : int
		{
			ListBox = 0,   // 常に項目を並べて表示する旧リスト。
			Dropdown = 1,  // ImGuiのComboのように、1欄を押すと候補を開く。
		};

		bool enabled = true;

		// Runtime only. UI Groupからの実効表示/入力状態。保存しない。
		bool runtimeGroupVisible = true;
		bool runtimeGroupInteractable = true;

		bool IsRuntimeVisible() const
		{
			return enabled && runtimeGroupVisible;
		}

		bool IsRuntimeInteractable() const
		{
			return enabled && runtimeGroupVisible && runtimeGroupInteractable;
		}
		int layer = 130;

		DirectX::XMFLOAT2 size{ 360.0f, 240.0f };
		float paddingX = 12.0f;
		float paddingY = 12.0f;
		float itemHeight = 48.0f;
		float itemSpacing = 6.0f;

		int displayMode = static_cast<int>(DisplayMode::Dropdown);
		int dropdownMaxVisibleItems = 6;
		bool dropdownCloseWhenSelectSingle = true;
		bool dropdownCloseWhenClickOutside = true;
		std::string emptySelectionText = "None";
		bool dropdownClampToGameView = true;
		bool dropdownAutoFlipUp = true;
		float dropdownViewportMargin = 8.0f;

		bool drawHeaderText = true;
		bool drawItemText = true;
		float textFontSize = 22.0f;
		DirectX::XMFLOAT2 textOffset{ 16.0f, 0.0f };
		DirectX::XMFLOAT4 textColor{ 1.0f, 1.0f, 1.0f, 1.0f };
		DirectX::XMFLOAT4 selectedTextColor{ 1.0f, 1.0f, 1.0f, 1.0f };
		std::string fontPath;
		bool editorLastFontLoadFailed = false;
		DirectX::XMFLOAT2 markSize{ 28.0f, 28.0f };
		DirectX::XMFLOAT2 markOffset{ -144.0f, 0.0f };

		DirectX::XMFLOAT4 frameColor{ 1.0f, 1.0f, 1.0f, 1.0f };
		DirectX::XMFLOAT4 itemColor{ 1.0f, 1.0f, 1.0f, 1.0f };
		DirectX::XMFLOAT4 selectedItemColor{ 1.0f, 1.0f, 1.0f, 1.0f };
		DirectX::XMFLOAT4 markColor{ 1.0f, 1.0f, 1.0f, 1.0f };

		std::string frameTexturePath;              // 旧互換 / ListBox全体枠 / Dropdown fallback。
		std::string headerTexturePath;             // Dropdownの1欄専用。
		std::string dropdownFrameTexturePath;      // Dropdown展開部分の背景枠専用。
		std::string itemTexturePath;               // 展開候補1行の通常枠。
		std::string selectedItemTexturePath;       // 展開候補1行の選択中枠。
		std::string markTexturePath;
		std::shared_ptr<Texture> frameTexture{};
		std::shared_ptr<Texture> headerTexture{};
		std::shared_ptr<Texture> dropdownFrameTexture{};
		std::shared_ptr<Texture> itemTexture{};
		std::shared_ptr<Texture> selectedItemTexture{};
		std::shared_ptr<Texture> markTexture{};
		bool editorLastFrameLoadFailed = false;
		bool editorLastHeaderLoadFailed = false;
		bool editorLastDropdownFrameLoadFailed = false;
		bool editorLastItemLoadFailed = false;
		bool editorLastSelectedItemLoadFailed = false;
		bool editorLastMarkLoadFailed = false;

		std::vector<Item> items;

		// false: ラジオボタンのように1つだけ選択。
		// true : チェックリストのように複数選択。
		bool multiSelect = false;
		bool allowDeselect = false;
		int selectedIndex = 0;
		int scrollOffsetIndex = 0;
		bool mouseWheelScroll = true;
		bool touchpadTwoFingerScroll = true;
		bool scrollOpenDropdownWithoutItemHover = true; // Dropdown展開中は候補行に正確に乗っていなくてもスクロールを拾う。
		float smoothScrollAccumulator = 0.0f; // Runtime only. タッチパッドの小さいスクロール量を蓄積する。
		int runtimeLastScrollFrame = -1; // Runtime only. Update/Draw の二重適用を防ぐ。
		bool requireMouseInsideGameView = true;

		bool autoCollision2D = true;
		std::string collisionCueName = "SettingList";
		bool debugCollision2D = true;

		// 空ならNodeGraph変数へは反映しない。
		// Single: intValue=selectedIndex, floatValue=selectedIndex, boolValue=選択あり, stringValue=選択名。
		// Multi : intValue=選択bit mask(最大31項目), floatValue=選択数, boolValue=選択あり, stringValue=選択名CSV。
		std::string variableName;
		bool applyToAllNodeGraphs = true;
		bool createVariableIfMissing = true;
		bool writeVariableEveryFrame = true;
		bool createPerItemVariables = false;
		std::string perItemVariablePrefix;

		// Runtime only. 保存しない。
		bool runtimeHover = false;
		bool runtimePressed = false;
		bool runtimeClicked = false;
		bool runtimeChanged = false;
		bool runtimeDropdownOpen = false;
		bool runtimeDropdownOpenUp = false;
		int runtimeDropdownVisibleItems = 0;
		bool runtimeHoverHeader = false;
		int runtimeHoverIndex = -1;
		int runtimeClickedIndex = -1;
		int runtimePointerBlockFrames = 0; // Runtime only. Dropdownの同一クリックが背面UIへ流れないよう短時間入力を保持する。
		int runtimeSelectionCount = 0;
		std::string runtimeSelectedNames;
		std::string runtimeStatus = "List待機中";

		static std::string NormalizeSlashes(std::string s)
		{
			return StringUtil::NormalizeSlashesCopy(s);
		}

		static bool IsSupportedTexturePath(const std::string& p)
		{
			std::string s = StringUtil::ToLowerAsciiCopy(NormalizeSlashes(p));
			const size_t dot = s.find_last_of('.');
			if (dot == std::string::npos) return false;
			const std::string ext = s.substr(dot);
			return (ext == ".png" || ext == ".jpg" || ext == ".jpeg" ||
				ext == ".bmp" || ext == ".tga" || ext == ".dds" ||
				ext == ".tif" || ext == ".tiff");
		}

		static bool PickTexture(std::string& filepath)
		{
			return Win32FileDialog::OpenTextureFileDialog(nullptr, filepath);
		}

		static bool IsSupportedFontPath(const std::string& p)
		{
			const std::string s = StringUtil::ToLowerAsciiCopy(NormalizeSlashes(p));
			const size_t dot = s.find_last_of('.');
			if (dot == std::string::npos) return false;
			const std::string ext = s.substr(dot);
			return ext == ".ttf" || ext == ".ttc" || ext == ".otf";
		}

		static bool PickFont(std::string& filepath)
		{
			return Win32FileDialog::OpenSingleFileDialog(
				nullptr,
				filepath,
				std::filesystem::path("Asset") / "Font",
				L"Font (*.ttf;*.ttc;*.otf)\0*.ttf;*.ttc;*.otf\0All Files (*.*)\0*.*\0",
				L"ttf",
				L"リスト用フォントを選択");
		}

		bool LoadTexturePath(std::string& path, std::shared_ptr<Texture>& outTexture, bool& outFailed)
		{
			try
			{
				const std::string normalized = NormalizeSlashes(path);
				if (normalized.empty())
				{
					outTexture.reset();
					outFailed = false;
					path.clear();
					return true;
				}
				if (!IsSupportedTexturePath(normalized))
				{
					outFailed = true;
					return false;
				}

				auto tex = AssetsDX12::Instance().LoadTexture(Win32PathUtils::Utf8ToFsPath(normalized));
				if (!tex)
				{
					outFailed = true;
					return false;
				}

				path = normalized;
				outTexture = tex;
				outFailed = false;
				return true;
			}
			catch (...)
			{
				outFailed = true;
				return false;
			}
		}

		bool IsDropdownMode() const
		{
			return displayMode == static_cast<int>(DisplayMode::Dropdown);
		}

		float HeaderHeight() const
		{
			return std::max(1.0f, itemHeight);
		}

		int DropdownVisibleItems() const
		{
			const int count = static_cast<int>(items.size());
			if (count <= 0) return 0;
			const int requested = std::clamp(dropdownMaxVisibleItems, 1, count);
			if (runtimeDropdownVisibleItems > 0)
			{
				return std::clamp(runtimeDropdownVisibleItems, 1, requested);
			}
			return requested;
		}

		float DropdownPopupHeight() const
		{
			const int visible = DropdownVisibleItems();
			if (visible <= 0) return 0.0f;
			return paddingY * 2.0f + static_cast<float>(visible) * itemHeight + static_cast<float>(std::max(0, visible - 1)) * itemSpacing;
		}

		void GetLocalInteractiveBounds(float& left, float& right, float& top, float& bottom) const
		{
			left = -std::max(1.0f, size.x) * 0.5f;
			right = std::max(1.0f, size.x) * 0.5f;
			if (IsDropdownMode())
			{
				const float headerH = HeaderHeight();
				top = headerH * 0.5f;
				bottom = -headerH * 0.5f;
				if (runtimeDropdownOpen)
				{
					const float popupWithGap = std::max(0.0f, itemSpacing + DropdownPopupHeight());
					if (runtimeDropdownOpenUp) top += popupWithGap;
					else bottom -= popupWithGap;
				}
			}
			else
			{
				top = std::max(1.0f, size.y) * 0.5f;
				bottom = -std::max(1.0f, size.y) * 0.5f;
			}
		}

		std::string DisplaySelectedText() const
		{
			std::string s = SelectedDisplayTextCsv();
			return s.empty() ? emptySelectionText : s;
		}

		bool IsItemSelected(int index) const
		{
			if (index < 0 || index >= static_cast<int>(items.size())) return false;
			if (multiSelect) return items[static_cast<size_t>(index)].selected;
			return selectedIndex == index;
		}

		int SelectionCount() const
		{
			if (!multiSelect) return selectedIndex >= 0 && selectedIndex < static_cast<int>(items.size()) ? 1 : 0;
			int count = 0;
			for (const auto& item : items) if (item.selected) ++count;
			return count;
		}

		std::string SelectedNamesCsv() const
		{
			std::string out;
			auto append = [&](const std::string& s)
			{
				if (!out.empty()) out += ",";
				out += s;
			};

			if (multiSelect)
			{
				for (const auto& item : items) if (item.selected) append(item.name);
			}
			else if (selectedIndex >= 0 && selectedIndex < static_cast<int>(items.size()))
			{
				append(items[static_cast<size_t>(selectedIndex)].name);
			}
			return out;
		}

		std::string SelectedDisplayTextCsv() const
		{
			std::string out;
			auto append = [&](const std::string& s)
			{
				if (!out.empty()) out += ",";
				out += s;
			};

			if (multiSelect)
			{
				for (const auto& item : items) if (item.selected) append(item.Text());
			}
			else if (selectedIndex >= 0 && selectedIndex < static_cast<int>(items.size()))
			{
				append(items[static_cast<size_t>(selectedIndex)].Text());
			}
			return out;
		}

		int SelectedMask() const
		{
			int mask = 0;
			const int n = std::min<int>(static_cast<int>(items.size()), 31);
			if (multiSelect)
			{
				for (int i = 0; i < n; ++i)
				{
					if (items[static_cast<size_t>(i)].selected) mask |= (1 << i);
				}
			}
			else if (selectedIndex >= 0 && selectedIndex < n)
			{
				mask = (1 << selectedIndex);
			}
			return mask;
		}

		void SelectIndex(int index)
		{
			if (index < 0 || index >= static_cast<int>(items.size()))
			{
				if (allowDeselect) selectedIndex = -1;
				NormalizeSelection();
				return;
			}

			if (multiSelect)
			{
				items[static_cast<size_t>(index)].selected = !items[static_cast<size_t>(index)].selected;
				selectedIndex = FindFirstSelectedIndex();
			}
			else
			{
				if (allowDeselect && selectedIndex == index) selectedIndex = -1;
				else selectedIndex = index;
			}
			NormalizeSelection();
		}

		void NormalizeSelection()
		{
			if (items.empty())
			{
				selectedIndex = -1;
				scrollOffsetIndex = 0;
				return;
			}

			if (multiSelect)
			{
				selectedIndex = FindFirstSelectedIndex();
			}
			else
			{
				if (selectedIndex < 0 || selectedIndex >= static_cast<int>(items.size()))
				{
					selectedIndex = allowDeselect ? -1 : 0;
				}
				for (int i = 0; i < static_cast<int>(items.size()); ++i)
				{
					items[static_cast<size_t>(i)].selected = (i == selectedIndex);
				}
			}

			const int maxOffset = MaxScrollOffset();
			scrollOffsetIndex = std::clamp(scrollOffsetIndex, 0, maxOffset);
		}

		int MaxVisibleItems() const
		{
			if (IsDropdownMode()) return std::max(1, DropdownVisibleItems());
			const float usableH = std::max(1.0f, size.y - paddingY * 2.0f);
			const float step = std::max(1.0f, itemHeight + itemSpacing);
			return std::max(1, static_cast<int>(std::floor((usableH + itemSpacing) / step)));
		}

		int MaxScrollOffset() const
		{
			return std::max(0, static_cast<int>(items.size()) - MaxVisibleItems());
		}

		void SaveData(Json& json) const override;

		void LoadData(const Json& json) override;

		void ClearRuntime()
		{
			runtimeGroupVisible = true;
			runtimeGroupInteractable = true;
			runtimeHover = false;
			runtimePressed = false;
			runtimeClicked = false;
			runtimeChanged = false;
			runtimeDropdownOpen = false;
			runtimeDropdownOpenUp = false;
			runtimeDropdownVisibleItems = 0;
			smoothScrollAccumulator = 0.0f;
			runtimeLastScrollFrame = -1;
			runtimeHoverHeader = false;
			runtimeHoverIndex = -1;
			runtimeClickedIndex = -1;
			runtimePointerBlockFrames = 0;
			runtimeSelectionCount = SelectionCount();
			runtimeSelectedNames = SelectedNamesCsv();
			runtimeStatus = enabled ? "List待機中" : "List無効";
		}

		void ExposeToEditor() override;
		// ExposeToEditor の区画。
		void EditorList_Layout();
		void EditorList_Look();
		void EditorList_Items();
		void EditorList_Binding();
		void ApplyDefaultDropdownLook();
		template <class Visitor>
		void ForEachTextureSlot(Visitor&& visit);

	private:
		int FindFirstSelectedIndex() const
		{
			for (int i = 0; i < static_cast<int>(items.size()); ++i)
			{
				if (items[static_cast<size_t>(i)].selected) return i;
			}
			return -1;
		}

		void ClearRuntimeDerivedOnly()
		{
			runtimeSelectionCount = SelectionCount();
			runtimeSelectedNames = SelectedNamesCsv();
		}

		void EnsureDefaultItems(bool force)
		{
			if (!force && !items.empty()) return;
			items.clear();
			AddDefaultItems();
		}

		void AddDefaultItems()
		{
			Item a; a.name = "Low"; a.selected = true;
			Item b; b.name = "Medium";
			Item c; c.name = "High";
			items.push_back(std::move(a));
			items.push_back(std::move(b));
			items.push_back(std::move(c));
			selectedIndex = 0;
			NormalizeSelection();
		}

		void Sanitize()
		{
			size.x = std::max(1.0f, std::isfinite(size.x) ? size.x : 1.0f);
			size.y = std::max(1.0f, std::isfinite(size.y) ? size.y : 1.0f);
			paddingX = std::max(0.0f, std::isfinite(paddingX) ? paddingX : 0.0f);
			paddingY = std::max(0.0f, std::isfinite(paddingY) ? paddingY : 0.0f);
			itemHeight = std::max(1.0f, std::isfinite(itemHeight) ? itemHeight : 1.0f);
			itemSpacing = std::max(0.0f, std::isfinite(itemSpacing) ? itemSpacing : 0.0f);
			displayMode = std::clamp(displayMode, 0, 1);
			dropdownMaxVisibleItems = std::clamp(dropdownMaxVisibleItems, 1, 128);
			dropdownViewportMargin = std::max(0.0f, std::isfinite(dropdownViewportMargin) ? dropdownViewportMargin : 0.0f);
			runtimeDropdownVisibleItems = std::clamp(runtimeDropdownVisibleItems, 0, dropdownMaxVisibleItems);
			textFontSize = std::max(1.0f, std::isfinite(textFontSize) ? textFontSize : 1.0f);
			textOffset.x = std::isfinite(textOffset.x) ? textOffset.x : 0.0f;
			textOffset.y = std::isfinite(textOffset.y) ? textOffset.y : 0.0f;
			fontPath = NormalizeSlashes(fontPath);
			if (!fontPath.empty() && !IsSupportedFontPath(fontPath)) editorLastFontLoadFailed = true;
			if (emptySelectionText.empty()) emptySelectionText = "None";
			markSize.x = std::max(0.0f, std::isfinite(markSize.x) ? markSize.x : 0.0f);
			markSize.y = std::max(0.0f, std::isfinite(markSize.y) ? markSize.y : 0.0f);
			if (collisionCueName.empty()) collisionCueName = "SettingList";
			if (perItemVariablePrefix.empty() && !variableName.empty()) perItemVariablePrefix = variableName + "_";
			for (auto& item : items)
			{
				if (item.name.empty()) item.name = "Option";
				// displayText は空なら name を使うため、空のままでも正常。
			}
		}

		static void LoadVec2(const Json& json, const char* key, DirectX::XMFLOAT2& out)
		{
			if (json.contains(key) && json[key].is_array() && json[key].size() >= 2)
			{
				out.x = json[key][0].get<float>();
				out.y = json[key][1].get<float>();
			}
		}

		static void LoadVec4(const Json& json, const char* key, DirectX::XMFLOAT4& out)
		{
			if (json.contains(key) && json[key].is_array() && json[key].size() >= 4)
			{
				out.x = json[key][0].get<float>();
				out.y = json[key][1].get<float>();
				out.z = json[key][2].get<float>();
				out.w = json[key][3].get<float>();
			}
		}

		void DrawFontPicker(const char* label, std::string& path, bool& failed);


		void DrawTexturePicker(const char* label, std::string& path, std::shared_ptr<Texture>& texture, bool& failed);


		void ApplyFrameTextureSize()
		{
			if (!frameTexture) return;
			uint32_t w = 0;
			uint32_t h = 0;
			frameTexture->GetSize(w, h);
			if (w > 0 && h > 0)
			{
				size = { static_cast<float>(w), static_cast<float>(h) };
			}
		}
	};
}

