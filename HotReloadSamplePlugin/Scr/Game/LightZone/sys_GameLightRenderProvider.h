#pragma once

#include "Framework/HotReload/HotReloadPluginAPI.h"

// Marker type for registering the DoppelGhost-specific light/shadow provider.
// It is not an update system; generic sys_Light invokes the registered provider.
namespace Game
{
struct sys_GameLightRenderProvider final
{
};
} // namespace Game

// 既存のHotReload登録トークンを維持する互換名。
using sys_GameLightRenderProvider = Game::sys_GameLightRenderProvider;

void Register_sys_GameLightRenderProvider(HotReload::HostContext& host, HotReload::SceneContext& scene);
