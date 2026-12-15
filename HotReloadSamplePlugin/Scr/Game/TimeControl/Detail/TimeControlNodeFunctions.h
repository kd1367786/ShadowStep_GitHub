#pragma once

// ノードグラフに公開する時間操作ノード（モード切替・ゲージ・能力の解放）。

#include "Scr/Game/TimeControl/Detail/TimeControlCommon.h"

namespace TimeControlRuntime
{

	void RegisterTimeNodes(uint64_t ownerId);


	void RegisterTimeSignals(uint64_t ownerId);

}
