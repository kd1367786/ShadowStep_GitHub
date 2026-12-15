#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
class sys_NodeGraphExecutor final : public ECS::ISystem
{
public:
	bool RunsDuringTimePause() const override { return true; }
	bool RunsDuringTimeRewind() const override { return true; }
	void Update(ECS::World& world, float dt) override;
};
} // namespace ECS

// 旧コードとの互換名。HotReload の登録キーと公開APIを維持します。
using sys_NodeGraphExecutor = ECS::sys_NodeGraphExecutor;

// Scene.ReloadCurrentStage の通常OUTを、Scene再生成後の新しいNodeGraphで継続する。
// Reloadノード自体は旧World上で実行されるため、nextIdをその場で流さずここへ退避する。
void QueueNodeGraphCurrentSceneReloadContinuation(
	ECS::World& world,
	ECS::Entity sourceEntity,
	int sourceNodeId,
	int nextNodeId);

void Register_sys_NodeGraphExecutor(HotReload::HostContext& host, HotReload::SceneContext& scene);
