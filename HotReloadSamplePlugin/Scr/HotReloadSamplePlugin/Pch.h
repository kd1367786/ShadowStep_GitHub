#pragma once

// HotReload プラグイン DLL 用の共通 PCH。
// Project1側で書いたオブジェクトコードを貼り付けても崩れないよう、
// 通常のGameObjectファイルと同じinclude前提に揃える。
// 不足includeを手動で追いかける手間を減らすため。

#include "framework.h"
