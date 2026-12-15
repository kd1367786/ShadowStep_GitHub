#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
class sys_SolarCell final : public ECS::ISystem
{
public:
	ECS::SystemPhaseMask GetPhaseMask() const override
	{
		// ExportToEditorはEdit中の判定点ギズモ描画に使う。
		return ECS::PhaseBit(ECS::SystemPhase::Update) | ECS::PhaseBit(ECS::SystemPhase::ExportToEditor);
	}

	void Update(ECS::World& world, float dt) override;
	void ExportToEditor(ECS::World& world) override;
};
} // namespace ECS

// 既存の System 参照と HotReload の登録キーを維持するための互換名。
using sys_SolarCell = ECS::sys_SolarCell;

void Register_sys_SolarCell(HotReload::HostContext& host, HotReload::SceneContext& scene);
