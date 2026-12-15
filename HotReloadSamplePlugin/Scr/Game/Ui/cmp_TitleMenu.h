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
	// タイトル画面。この Entity を1つ置くと、sys_TitleMenu がロゴ・「ボタンを押してください」・
	// メニュー（はじめる / 設定 / ゲーム終了）を描き、マウス・キーボード・パッドの操作を受け付ける。
	// 見た目は設定画面（cmp_SettingsMenu）と同じ画像フォルダ・フォント・色を使う。
	struct cmp_TitleMenu : public IComponent
	{
		bool enabled = true;

		// ロゴ
		std::string logoTexturePath = "Asset/Puppet2D/TitleLogo/title_logo.png";
		// 動くロゴ（2D Live: cmp_Puppet2D で動かす *.riv / *.puppet.json）。空にすると上の画像をそのまま貼る。読めない時も画像に戻る。
		// シーンに role = "TitleLogo" の cmp_Puppet2D があればそれを使い（エディタで調整できる）、無ければこのパスで作る。
		// 上の画像は、ロゴの縦横比と読めない時の代わりに使う。
		std::string logoPuppetPath = "Asset/Puppet2D/TitleLogo/title_logo.riv";
		float logoWidth = 1180.0f; // 仮想画面（1920×1080）上の幅。高さは画像の比率に合わせる。
		float logoY = 250.0f;

		// 文字・画像
		std::string titleFontPath = "Asset/Font/Kaisei_Opti/KaiseiOpti-Bold.ttf";
		std::string bodyFontPath = "Asset/Font/Kaisei_Opti/KaiseiOpti-Medium.ttf";
		std::string textureFolder = "Asset/Texture/UI/Settings";

		// 色（設定画面と同じ紫）
		DirectX::XMFLOAT4 accentColor{ 0.63f, 0.50f, 1.00f, 1.0f };
		DirectX::XMFLOAT4 highlightColor{ 0.86f, 0.80f, 1.00f, 1.0f };

		// サウンド
		float seVolume = 0.8f;

		// 遷移先
		std::string startSceneKey = "scn_StageSelect";
		std::string startSceneJsonPath = "Data/Scene/scn_StageSelect.json"; // 水晶ドームのステージセレクト
		std::string settingsSceneKey = "scn_Setting";
		std::string flowJsonPath = "Data/SceneTransition/Flow/flw_IrisOutIn.json";

		int textLayer = 900;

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
				Debug::LogCaughtExceptionOnceNoThrow(s_exceptionReported, "cmp_TitleMenu", "設定データの変換（既存値を維持）");
			}
		}
	};
}
