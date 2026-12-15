#pragma once

// 操作案内に出す Xbox コントローラーのボタンの絵（グリフ）。
//
// 操作案内（KeyHint など）のキー文字列に "@A" のような名前を書くと、キーキャップの代わりに
// ボタンの絵を描く。絵は Asset/Texture/UI/Pad/make_pad_glyphs.py で作る。
// キーボード/マウスとパッドのどちらで案内するかは IsPadUi()（最後に触られた機器）で決める。

#include <cstring>
#include "Framework/Input/Key.h"

namespace PadGlyphs
{
	struct Info
	{
		const char* token;  // 案内に書く名前
		const char* file;   // プロジェクト直下からのパス
		float aspect;       // 幅 / 高さ（画像の縦横比）
	};

	// 並び順は GameMenuUi::Tex / 設定画面の Tex の T_PadA から続く並びと同じにする。
	inline constexpr Info kGlyphs[] = {
		{ "@A", "Asset/Texture/UI/Pad/pad_a.png", 1.0f },
		{ "@B", "Asset/Texture/UI/Pad/pad_b.png", 1.0f },
		{ "@X", "Asset/Texture/UI/Pad/pad_x.png", 1.0f },
		{ "@Y", "Asset/Texture/UI/Pad/pad_y.png", 1.0f },
		{ "@LB", "Asset/Texture/UI/Pad/pad_lb.png", 192.0f / 112.0f },
		{ "@RB", "Asset/Texture/UI/Pad/pad_rb.png", 192.0f / 112.0f },
		{ "@LT", "Asset/Texture/UI/Pad/pad_lt.png", 120.0f / 140.0f },
		{ "@RT", "Asset/Texture/UI/Pad/pad_rt.png", 120.0f / 140.0f },
		{ "@MENU", "Asset/Texture/UI/Pad/pad_menu.png", 1.0f },
		{ "@VIEW", "Asset/Texture/UI/Pad/pad_view.png", 1.0f },
		{ "@DPAD", "Asset/Texture/UI/Pad/pad_dpad.png", 1.0f },
		{ "@DPAD_UD", "Asset/Texture/UI/Pad/pad_dpad_ud.png", 1.0f },
		{ "@DPAD_LR", "Asset/Texture/UI/Pad/pad_dpad_lr.png", 1.0f },
		{ "@LS", "Asset/Texture/UI/Pad/pad_ls.png", 1.0f },
		{ "@RS", "Asset/Texture/UI/Pad/pad_rs.png", 1.0f },
	};
	inline constexpr int kCount = static_cast<int>(sizeof(kGlyphs) / sizeof(kGlyphs[0]));

	// キーキャップの高さに対する、ボタンの絵の高さ（丸い絵は余白があるので少し大きく描く）。
	inline constexpr float kHeightScale = 1.14f;

	// "@..." ならグリフの番号、そうでなければ -1。
	inline int Find(const char* token)
	{
		if (!token || token[0] != '@') return -1;
		for (int i = 0; i < kCount; ++i)
			if (std::strcmp(kGlyphs[i].token, token) == 0) return i;
		return -1;
	}

	// 操作案内をパッドのボタンで出すか（最後にパッドが触られた）。
	inline bool IsPadUi()
	{
		return KEY.IsGamepadActive();
	}

	// キーボード/マウス用とパッド用のどちらかを選ぶ小さな補助。
	template <class T>
	inline const T& Pick(const T& keyboard, const T& pad)
	{
		return IsPadUi() ? pad : keyboard;
	}
}
