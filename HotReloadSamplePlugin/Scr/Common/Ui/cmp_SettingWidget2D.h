#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>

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
	// 設定画面用の2D UI部品。
	// 画像を選ぶだけで、描画・当たり判定・NodeGraph変数への反映をまとめて行う。
	struct cmp_SettingWidget2D : public IComponent
	{
		enum class WidgetType : int
		{
			Slider = 0,
			CheckBox = 1,
			Button = 2,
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
		int widgetType = static_cast<int>(WidgetType::Slider);
		int layer = 100;

		DirectX::XMFLOAT2 size{ 360.0f, 48.0f };
		DirectX::XMFLOAT2 markSize{ 32.0f, 32.0f };
		DirectX::XMFLOAT2 markOffset{ 0.0f, 0.0f };
		DirectX::XMFLOAT4 color{ 1.0f, 1.0f, 1.0f, 1.0f };
		DirectX::XMFLOAT4 fillColor{ 1.0f, 1.0f, 1.0f, 1.0f };
		DirectX::XMFLOAT4 markColor{ 1.0f, 1.0f, 1.0f, 1.0f };

		std::string frameTexturePath;
		std::string fillTexturePath;
		std::string markTexturePath;
		std::shared_ptr<Texture> frameTexture{};
		std::shared_ptr<Texture> fillTexture{};
		std::shared_ptr<Texture> markTexture{};
		bool editorLastFrameLoadFailed = false;
		bool editorLastFillLoadFailed = false;
		bool editorLastMarkLoadFailed = false;

		bool autoCollision2D = true;
		std::string collisionCueName = "SettingWidget";
		bool debugCollision2D = true;

		// NodeGraph上の変数名。空なら反映しない。
		// Slider: floatValue / intValue、CheckBox/Button: boolValueへ反映する。
		std::string variableName;
		bool applyToAllNodeGraphs = true;
		bool createVariableIfMissing = true;
		bool writeVariableEveryFrame = true;

		float minValue = 0.0f;
		float maxValue = 1.0f;
		float floatValue = 1.0f;
		int intValue = 1;
		bool boolValue = false;
		bool useIntegerSlider = false;
		int intStep = 1;

		// Sliderの反応範囲。枠の左右に余白がある画像では、ここを調整する。
		float sliderLeftPadding = 0.0f;
		float sliderRightPadding = 0.0f;
		bool sliderFillFromLeft = true;

		// Buttonは押されたフレームだけtrueにするか、クリックでtoggleするかを選べる。
		bool buttonMomentary = true;

		// Runtime only. 保存しない。
		bool runtimeHover = false;
		bool runtimePressed = false;
		bool runtimeDragging = false;
		bool runtimeClicked = false;
		bool runtimeChanged = false;
		std::string runtimeStatus = "SettingWidget待機中";

		static WidgetType ClampWidgetType(int type)
		{
			return static_cast<WidgetType>(std::clamp(type, 0, 2));
		}

		float NormalizedValue() const
		{
			const float lo = std::min(minValue, maxValue);
			const float hi = std::max(minValue, maxValue);
			const float range = hi - lo;
			if (range <= 0.000001f || !std::isfinite(range)) return 0.0f;
			return std::clamp((floatValue - lo) / range, 0.0f, 1.0f);
		}

		void SetNormalizedValue(float t)
		{
			t = std::clamp(t, 0.0f, 1.0f);
			const float lo = std::min(minValue, maxValue);
			const float hi = std::max(minValue, maxValue);
			floatValue = lo + (hi - lo) * t;
			if (useIntegerSlider)
			{
				const int safeStep = std::max(1, intStep);
				int v = static_cast<int>(std::lround(floatValue));
				v = (v / safeStep) * safeStep;
				intValue = v;
				floatValue = static_cast<float>(v);
			}
			else
			{
				intValue = static_cast<int>(std::lround(floatValue));
			}
		}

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

		void SaveData(Json& json) const override;

		void LoadData(const Json& json) override;

		void ClearRuntime()
		{
			runtimeGroupVisible = true;
			runtimeGroupInteractable = true;
			runtimeHover = false;
			runtimePressed = false;
			runtimeDragging = false;
			runtimeClicked = false;
			runtimeChanged = false;
			runtimeStatus = enabled ? "SettingWidget待機中" : "SettingWidget無効";
		}

		void ExposeToEditor() override;

	private:
		void Sanitize()
		{
			widgetType = std::clamp(widgetType, 0, 2);
			size.x = std::max(1.0f, std::isfinite(size.x) ? size.x : 1.0f);
			size.y = std::max(1.0f, std::isfinite(size.y) ? size.y : 1.0f);
			markSize.x = std::max(0.0f, std::isfinite(markSize.x) ? markSize.x : 0.0f);
			markSize.y = std::max(0.0f, std::isfinite(markSize.y) ? markSize.y : 0.0f);
			if (!std::isfinite(minValue)) minValue = 0.0f;
			if (!std::isfinite(maxValue)) maxValue = 1.0f;
			if (!std::isfinite(floatValue)) floatValue = minValue;
			const float lo = std::min(minValue, maxValue);
			const float hi = std::max(minValue, maxValue);
			floatValue = std::clamp(floatValue, lo, hi);
			intStep = std::max(1, intStep);
			if (useIntegerSlider)
			{
				intValue = static_cast<int>(std::lround(floatValue));
				floatValue = static_cast<float>(intValue);
			}
			else
			{
				intValue = static_cast<int>(std::lround(floatValue));
			}
			sliderLeftPadding = std::max(0.0f, sliderLeftPadding);
			sliderRightPadding = std::max(0.0f, sliderRightPadding);
			if (collisionCueName.empty()) collisionCueName = "SettingWidget";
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

