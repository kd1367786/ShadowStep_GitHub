#pragma once

// 互換用ヘッダー。
// HotReload登録の共通ヘルパーは HotReloadPluginAPI.h 側に集約している。
// 生成済みコードや古い差し替え版がこのヘッダーをincludeしても、
// MakeCommandLabel などを二重定義しないようにする。
#include "HotReloadPluginAPI.h"
