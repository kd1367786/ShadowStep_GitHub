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
	// 設定画面用スライダー。
	// 枠画像/Fill画像/つまみ画像を選び、左クリック・ドラッグで値を変更する。
	struct cmp_SettingSlider2D : public IComponent
	{
		enum class DirectApplyTarget : int
		{
			None = 0,
			TpsCameraSensitivity = 1,
			FpsCameraSensitivity = 2,
			AllLookCameraSensitivity = 3,
			AllCameraFov = 4,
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
		int layer = 120;

		DirectX::XMFLOAT2 size{ 360.0f, 48.0f };
		DirectX::XMFLOAT2 knobSize{ 36.0f, 56.0f };
		float knobOffsetY = 0.0f;
		DirectX::XMFLOAT4 frameColor{ 1.0f, 1.0f, 1.0f, 1.0f };
		DirectX::XMFLOAT4 fillColor{ 1.0f, 1.0f, 1.0f, 1.0f };
		DirectX::XMFLOAT4 knobColor{ 1.0f, 1.0f, 1.0f, 1.0f };

		std::string frameTexturePath;
		std::string fillTexturePath;
		std::string knobTexturePath;
		std::shared_ptr<Texture> frameTexture{};
		std::shared_ptr<Texture> fillTexture{};
		std::shared_ptr<Texture> knobTexture{};
		bool editorLastFrameLoadFailed = false;
		bool editorLastFillLoadFailed = false;
		bool editorLastKnobLoadFailed = false;

		float minValue = 0.0f;
		float maxValue = 1.0f;
		float value = 1.0f;
		int intValue = 1;
		bool useIntegerValue = false;
		int intStep = 1;

		// 枠画像の左右に余白がある場合はここで反応範囲を狭める。
		float sliderLeftPadding = 0.0f;
		float sliderRightPadding = 0.0f;
		bool fillFromLeft = true;
		bool clickToJump = true;
		bool requireMouseInsideGameView = true;

		bool autoCollision2D = true;
		bool useCollision2DAsHitArea = true;
		bool syncCollisionShapeFromVisual = false;
		std::string collisionCueName = "SettingSlider";
		bool debugCollision2D = true;

		// 空ならNodeGraph変数へは反映しない。
		// valueは floatValue、丸め値は intValue、最小より大きいかどうかは boolValue に入る。
		std::string variableName;
		bool applyToAllNodeGraphs = true;
		bool createVariableIfMissing = true;
		bool writeVariableEveryFrame = true;

		// None以外にすると、NodeGraphを挟まずにカメラComponentへ直接値を入れる。
		int directApplyTarget = static_cast<int>(DirectApplyTarget::None);
		bool applyDirectEveryFrame = true;

		// Runtime only. 保存しない。
		bool runtimeHover = false;
		bool runtimePressed = false;
		bool runtimeDragging = false;
		bool runtimeClicked = false;
		bool runtimeChanged = false;
		float runtimeNormalized = 1.0f;
		std::string runtimeStatus = "Slider待機中";

		static DirectApplyTarget ClampDirectApplyTarget(int type)
		{
			return static_cast<DirectApplyTarget>(std::clamp(type, 0, 4));
		}

		float NormalizedValue() const
		{
			const float lo = std::min(minValue, maxValue);
			const float hi = std::max(minValue, maxValue);
			const float range = hi - lo;
			if (range <= 0.000001f || !std::isfinite(range)) return 0.0f;
			return std::clamp((value - lo) / range, 0.0f, 1.0f);
		}

		void SetNormalizedValue(float t)
		{
			t = std::clamp(std::isfinite(t) ? t : 0.0f, 0.0f, 1.0f);
			const float lo = std::min(minValue, maxValue);
			const float hi = std::max(minValue, maxValue);
			value = lo + (hi - lo) * t;
			if (useIntegerValue)
			{
				const int safeStep = std::max(1, intStep);
				int v = static_cast<int>(std::lround(value));
				v = static_cast<int>(std::lround(static_cast<float>(v) / static_cast<float>(safeStep))) * safeStep;
				const int minI = static_cast<int>(std::lround(lo));
				const int maxI = static_cast<int>(std::lround(hi));
				v = std::clamp(v, minI, maxI);
				intValue = v;
				value = static_cast<float>(v);
			}
			else
			{
				intValue = static_cast<int>(std::lround(value));
			}
			runtimeNormalized = NormalizedValue();
		}

		void SetValueClamped(float v)
		{
			const float lo = std::min(minValue, maxValue);
			const float hi = std::max(minValue, maxValue);
			value = std::clamp(std::isfinite(v) ? v : lo, lo, hi);
			if (useIntegerValue)
			{
				SetNormalizedValue(NormalizedValue());
			}
			else
			{
				intValue = static_cast<int>(std::lround(value));
				runtimeNormalized = NormalizedValue();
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
			runtimeNormalized = NormalizedValue();
			runtimeStatus = enabled ? "Slider待機中" : "Slider無効";
		}

		void ExposeToEditor() override;

	private:
		void Sanitize()
		{
			size.x = std::max(1.0f, std::isfinite(size.x) ? size.x : 1.0f);
			size.y = std::max(1.0f, std::isfinite(size.y) ? size.y : 1.0f);
			knobSize.x = std::max(1.0f, std::isfinite(knobSize.x) ? knobSize.x : 1.0f);
			knobSize.y = std::max(1.0f, std::isfinite(knobSize.y) ? knobSize.y : 1.0f);
			if (!std::isfinite(minValue)) minValue = 0.0f;
			if (!std::isfinite(maxValue)) maxValue = minValue + 1.0f;
			if (std::fabs(maxValue - minValue) <= 0.000001f) maxValue = minValue + 1.0f;
			if (!std::isfinite(value)) value = std::min(minValue, maxValue);
			intStep = std::max(1, intStep);
			sliderLeftPadding = std::max(0.0f, std::isfinite(sliderLeftPadding) ? sliderLeftPadding : 0.0f);
			sliderRightPadding = std::max(0.0f, std::isfinite(sliderRightPadding) ? sliderRightPadding : 0.0f);
			if (sliderLeftPadding + sliderRightPadding > size.x - 1.0f)
			{
				const float half = std::max(0.0f, (size.x - 1.0f) * 0.5f);
				sliderLeftPadding = std::min(sliderLeftPadding, half);
				sliderRightPadding = std::min(sliderRightPadding, half);
			}
			directApplyTarget = std::clamp(directApplyTarget, 0, 4);
			if (collisionCueName.empty()) collisionCueName = "SettingSlider";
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

