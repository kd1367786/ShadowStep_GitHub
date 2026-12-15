#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
class sys_PointFogController final : public ECS::ISystem
{
public:
	ECS::SystemPhaseMask GetPhaseMask() const override
	{
		// Edit中でもTransform位置から地点霧を更新できるようにEditorPreviewにも参加する。
		return ECS::PhaseBit(ECS::SystemPhase::PreUpdate)
			| ECS::PhaseBit(ECS::SystemPhase::Update)
			| ECS::PhaseBit(ECS::SystemPhase::PreDraw)
			| ECS::PhaseBit(ECS::SystemPhase::EditorPreview);
	}

	void PreUpdate(ECS::World& world, float dt) override;
	void Update(ECS::World& world, float dt) override;
	void PreDraw(ECS::World& world) override;
	void EditorPreview(ECS::World& world, float dt) override;

private:
	void ApplyControllers(ECS::World& world, float dt, bool editorPreview, bool advanceTransition);
};
} // namespace ECS

// 既存の System 参照と HotReload の登録キーを維持するための互換名。
using sys_PointFogController = ECS::sys_PointFogController;

void Register_sys_PointFogController(HotReload::HostContext& host, HotReload::SceneContext& scene);
