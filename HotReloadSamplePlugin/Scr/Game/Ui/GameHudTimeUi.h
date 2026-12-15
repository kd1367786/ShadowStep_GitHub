#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>

// ゲーム中HUD（sys_GameHud）と時間操作（sys_TimeControl）の橋渡し。
//
// ステージでは時間ゲージ・ダイアル・自動操作の表示を sys_GameHud がスプライトで描く
// （他のHUDと同じ見た目・配置にそろえるため）。その間、sys_TimeControl の ImGui 版の表示は
// 二重にならないよう止める。HUD が無い場面（ステージ以外）では従来の ImGui 版が出る。
namespace GameHudTimeUi
{
	inline std::atomic<int64_t>& LastDrawTicks()
	{
		static std::atomic<int64_t> ticks{ 0 };
		return ticks;
	}

	inline int64_t NowTicks()
	{
		return std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::steady_clock::now().time_since_epoch()).count();
	}

	// sys_GameHud が時間操作UIを受け持ったフレームで呼ぶ。
	inline void MarkSpriteHudActive()
	{
		LastDrawTicks().store(NowTicks(), std::memory_order_relaxed);
	}

	// 直近（0.25秒以内）に sys_GameHud が受け持っていれば true。
	inline bool IsSpriteHudActive()
	{
		const int64_t last = LastDrawTicks().load(std::memory_order_relaxed);
		return last != 0 && NowTicks() - last <= 250;
	}
}
