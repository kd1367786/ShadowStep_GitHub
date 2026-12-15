#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
class sys_Goal final : public ECS::ISystem
{
public:
	ECS::SystemPhaseMask GetPhaseMask() const override;
	// 時間操作（巻き戻し・つまみUIの停止）中もゴールの接触判定を続ける。
	// 以前は巻き戻し中に sys_Goal 自体がスキップされ、ゴールに触れてもクリアにならなかった。
	bool RunsDuringTimePause() const override { return true; }
	bool RunsDuringTimeRewind() const override { return true; }
	void PostUpdate(ECS::World& world, float dt) override;
	void ExportToEditor(ECS::World& world) override;
};
} // namespace ECS

// 旧コードとの互換名。HotReload の登録キーと公開APIを維持します。
using sys_Goal = ECS::sys_Goal;

void Register_sys_Goal(HotReload::HostContext& host, HotReload::SceneContext& scene);
