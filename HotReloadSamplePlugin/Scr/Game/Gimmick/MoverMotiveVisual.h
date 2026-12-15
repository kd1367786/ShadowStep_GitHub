#pragma once

#include <algorithm>
#include <cmath>

#include <imgui.h>

// 動く壁・床（cmp_MovingWall / cmp_OffsetMover）の「なぜ動いているのか」を見せる演出の設定。
//
// 実際に部品（歯車・送風機・風の筋）を出して動かすのは sys_MoverMotiveFx。
// ここは両方のコンポーネントで同じ選択肢・同じ Inspector を使うための共通部分だけを持つ。
// 見た目だけの設定なので、動き・当たり判定・乗っている Player の処理には影響しない。
namespace MoverMotiveVisual
{
	enum class Style : int
	{
		Auto = 0,  // 縦に動く薄い床は風、それ以外（扉・壁・横に動く物）は歯車。
		Gear = 1,  // 歯車。横に動く物は車輪のように転がり、縦に動く物は横の歯車が噛み合って送る。
		Wind = 2,  // 送風機と風の筋。通り道の端（縦なら一番下）に送風機を置き、動きに合わせて風を流す。
		None = 3,  // 出さない。
	};

	inline int SanitizeStyle(int style) noexcept
	{
		return std::clamp(style, 0, 3);
	}

	inline float SanitizeScale(float scale) noexcept
	{
		if (!std::isfinite(scale)) return 1.0f;
		return std::clamp(scale, 0.25f, 4.0f);
	}

	// Inspector の「動く理由の演出」欄。
	inline void DrawInspector(int& style, float& scale)
	{
		ImGui::SeparatorText("動く理由の演出");
		const char* kItems[] = { "自動（縦に動く床は風・他は歯車）", "歯車", "風（送風機）", "出さない" };
		style = SanitizeStyle(style);
		ImGui::Combo("演出###Motive Visual", &style, kItems, IM_ARRAYSIZE(kItems));
		ImGui::SetItemTooltip("Play中だけ、動く理由が見て分かる部品（歯車・送風機と風）を出します。\n"
			"部品は実際の動きに合わせて回り、止まっている間は止まり、巻き戻すと逆に回ります。\n"
			"見た目だけなので、動き・当たり判定には影響しません。");
		if (static_cast<Style>(style) != Style::None)
		{
			ImGui::SliderFloat("部品の大きさ###Motive Visual Scale", &scale, 0.25f, 4.0f, "%.2f 倍");
		}
		scale = SanitizeScale(scale);
	}
}
