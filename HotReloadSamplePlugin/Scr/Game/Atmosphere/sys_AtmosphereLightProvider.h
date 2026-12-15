#pragma once

#include "Framework/HotReload/HotReloadPluginAPI.h"

// 雰囲気づくり用ライト（cmp_DecorLight / プレイヤーのライトアップ）を
// 汎用ライト描画（sys_Light）へ渡す Provider の登録用マーカー。
// 更新システムではなく、sys_Light が毎フレーム登録済み Provider を呼ぶ。
namespace Game
{
struct sys_AtmosphereLightProvider final
{
};
} // namespace Game

using sys_AtmosphereLightProvider = Game::sys_AtmosphereLightProvider;

void Register_sys_AtmosphereLightProvider(HotReload::HostContext& host, HotReload::SceneContext& scene);
