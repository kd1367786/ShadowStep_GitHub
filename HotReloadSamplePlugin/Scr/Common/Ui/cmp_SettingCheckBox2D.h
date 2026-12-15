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
	// 設定画面用チェックボックス。
	// 枠画像とチェック画像を指定し、左クリックでboolをON/OFFする。
	struct cmp_SettingCheckBox2D : public IComponent
	{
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
		int layer = 110;

		DirectX::XMFLOAT2 size{ 64.0f, 64.0f };
		DirectX::XMFLOAT2 markSize{ 42.0f, 42.0f };
		DirectX::XMFLOAT2 markOffset{ 0.0f, 0.0f };
		DirectX::XMFLOAT4 frameColor{ 1.0f, 1.0f, 1.0f, 1.0f };
		DirectX::XMFLOAT4 markColor{ 1.0f, 1.0f, 1.0f, 1.0f };

		std::string frameTexturePath;
		std::string markTexturePath;
		std::shared_ptr<Texture> frameTexture{};
		std::shared_ptr<Texture> markTexture{};
		bool editorLastFrameLoadFailed = false;
		bool editorLastMarkLoadFailed = false;

		bool value = false;
		bool toggleOnClick = true;
		bool requireMouseInsideGameView = true;

		bool autoCollision2D = true;
		bool useCollision2DAsHitArea = true;
		bool syncCollisionShapeFromVisual = false;
		std::string collisionCueName = "SettingCheckBox";
		bool debugCollision2D = true;

		// 空ならNodeGraph変数へは反映しない。
		// true/falseは boolValue, 1/0は intValue/floatValue に入る。
		std::string variableName;
		bool applyToAllNodeGraphs = true;
		bool createVariableIfMissing = true;
		bool writeVariableEveryFrame = true;

		// Runtime only. 保存しない。
		bool runtimeHover = false;
		bool runtimePressed = false;
		bool runtimeClicked = false;
		bool runtimeChanged = false;
		std::string runtimeStatus = "CheckBox待機中";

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
			runtimeClicked = false;
			runtimeChanged = false;
			runtimeStatus = enabled ? "CheckBox待機中" : "CheckBox無効";
		}

		void ExposeToEditor() override;

	private:
		void Sanitize()
		{
			size.x = std::max(1.0f, std::isfinite(size.x) ? size.x : 1.0f);
			size.y = std::max(1.0f, std::isfinite(size.y) ? size.y : 1.0f);
			markSize.x = std::max(0.0f, std::isfinite(markSize.x) ? markSize.x : 0.0f);
			markSize.y = std::max(0.0f, std::isfinite(markSize.y) ? markSize.y : 0.0f);
			if (collisionCueName.empty()) collisionCueName = "SettingCheckBox";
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

