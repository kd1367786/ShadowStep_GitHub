#pragma once

#include "Framework/Core/ExceptionDiagnostics.h"

#include <algorithm>
#include <string>

#include <DirectXMath.h>
#include <imgui.h>
#include <imgui_stdlib.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"

namespace ECS
{
	// 設定画面（オプション）。この Entity を1つ置くと、sys_SettingsMenu が画面全体の設定メニューを描き、
	// マウス・キーボード・パッドの操作を受け付ける。項目の中身は UserSettings（EngineCore）。
	// ここでは見た目とサウンド、戻り先だけを調整する。
	struct cmp_SettingsMenu : public IComponent
	{
		bool enabled = true;

		// 文字
		std::string titleFontPath = "Asset/Font/Kaisei_Opti/KaiseiOpti-Bold.ttf";
		std::string bodyFontPath = "Asset/Font/Kaisei_Opti/KaiseiOpti-Medium.ttf";
		// 画像（panel.png / chevron.png / icon_*.png などが入ったフォルダ）
		std::string textureFolder = "Asset/Texture/UI/Settings";

		// 色
		DirectX::XMFLOAT4 accentColor{ 0.63f, 0.50f, 1.00f, 1.0f };   // 紫（タイトルロゴの光）
		DirectX::XMFLOAT4 highlightColor{ 0.86f, 0.80f, 1.00f, 1.0f }; // 薄紫の文字
		DirectX::XMFLOAT4 panelColor{ 0.06f, 0.05f, 0.13f, 0.84f };
		// 背景画像の上に重ねる暗さ（文字を読みやすくする）。
		float backgroundDim = 0.30f;

		// サウンド（システム音として鳴らす）
		float seVolume = 0.8f;

		// 戻る
		std::string returnSceneKey = "scn_Title";
		std::string returnFlowJsonPath = "Data/SceneTransition/Flow/flw_IrisOutIn.json";

		int initialTab = 0;
		int textLayer = 900;

		// 実行時だけ使う（保存しない）。ポーズメニューから開いた時は、ゲーム画面の上に重ねて表示し、
		// 「戻る」でシーンを切り替えずに閉じる（closed を立てて、開いた側が Entity を片付ける）。
		bool overlay = false;
		bool closed = false;

		void SaveData(Json& json) const override;

		void LoadData(const Json& json) override;

		void ExposeToEditor() override;

	private:
		static void LoadColor(const Json& json, const char* key, DirectX::XMFLOAT4& out)
		{
			if (!json.contains(key) || !json[key].is_array() || json[key].size() < 4) return;
			try
			{
				out = { json[key][0].get<float>(), json[key][1].get<float>(), json[key][2].get<float>(), json[key][3].get<float>() };
			}
			catch (...)
			{
				static std::atomic_flag s_exceptionReported = ATOMIC_FLAG_INIT;
				Debug::LogCaughtExceptionOnceNoThrow(s_exceptionReported, "cmp_SettingsMenu", "設定データの変換（既存値を維持）");
			}
		}
	};
}
