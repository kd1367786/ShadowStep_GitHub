#pragma once

namespace ECS
{
	// DoppelGhost固有のステージセレクト移動規則。
	// 汎用cmp_Lightや描画システムには持たせず、GameLightEmitter / ShadowZoneの設定値としてだけ持つ。
	enum class LightingZoneAccessMode : int
	{
		FollowGameplay = 0,
		AlwaysAllow = 1,
		AlwaysBlock = 2,
	};
}
