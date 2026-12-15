#pragma once

// ゲーム内の演出・ギミック用の最大更新幅。
// 一時停止・ウィンドウ移動からの復帰時に、極端に大きい dt で補間や物理演出が飛ぶのを防ぐ。
// フレーム時間そのものやエンジンの固定更新幅は変更しない。
namespace GameUpdateLimits
{
	inline constexpr float kMaxDeltaSeconds = 0.10f;
}
