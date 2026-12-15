#pragma once

#include "Framework/Core/EngineCoreAPI.h"

// ゲーム専用のマウスカーソル。
//
// OS のカーソルを隠し、Asset/Texture/UI/Cursor/cursor_arrow.png を ImGui の最前面へ描く
// （シーン遷移の暗転よりも手前）。どのシーン・メニューでも同じ見た目になる。
//
// 表示する条件:
//   - 各システムが SetSystemCursorVisible でカーソルを出したがっている
//   - パッドで操作していない
//   - マウスがゲーム画面の上にある（エディタ表示中は Play 中の Game ウィンドウの上だけ）
// 消える時（パッドに持ち替えた / 視点操作でカーソルを固定した 等）は、その場で小さくなって
// 光の輪と粒になって消える演出を出す。ゲーム画面の外へ出た時は、OS のカーソルへ黙って戻す。
namespace SoftwareCursor
{
	// 毎フレーム1回、入力の更新（C_MouseInput::Update）の後に呼ぶ。画像の読み込みなど。
	ENGINECORE_API void Update();

	// ImGui のフレームの中（NewFrame と Render の間）で、最後に呼ぶ。
	ENGINECORE_API void DrawImGui();

	// 専用カーソルを使うか（false なら OS のカーソルのまま）。既定は true。
	ENGINECORE_API void SetEnabled(bool enabled);
	ENGINECORE_API bool IsEnabled();
}
