#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
class sys_PlainFogController final : public ECS::ISystem
{
public:
	ECS::SystemPhaseMask GetPhaseMask() const override
	{
		// Edit中はScene::Updateが止まるため、PreUpdate / EditorPreviewにも参加して
		// コンポーネントの霧設定をエディタモードのGameビューへ反映する。
		return ECS::PhaseBit(ECS::SystemPhase::PreUpdate)
			| ECS::PhaseBit(ECS::SystemPhase::Update)
			| ECS::PhaseBit(ECS::SystemPhase::EditorPreview);
	}

	void PreUpdate(ECS::World& world, float dt) override;
	void Update(ECS::World& world, float dt) override;
	void EditorPreview(ECS::World& world, float dt) override;

private:
	void ApplyControllers(ECS::World& world, float dt, bool editorPreview);
};
} // namespace ECS

// 既存の System 参照と HotReload の登録キーを維持するための互換名。
using sys_PlainFogController = ECS::sys_PlainFogController;

void Register_sys_PlainFogController(HotReload::HostContext& host, HotReload::SceneContext& scene);
