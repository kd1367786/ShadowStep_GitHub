#pragma once

#include <memory>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
class sys_StageSelectCarousel final : public ECS::ISystem
{
public:
	ECS::SystemPhaseMask GetPhaseMask() const override
	{
		// TransformHierarchySystem(order 0)より前のUpdateでTransformを書き換える。
		// EditorPreviewは、Play前でも構図を見ながら調整できるようにするためのもの。
		return ECS::PhaseBit(ECS::SystemPhase::Update)
			| ECS::PhaseBit(ECS::SystemPhase::EditorPreview)
			| ECS::PhaseBit(ECS::SystemPhase::ExportToEditor);
	}

	void Update(ECS::World& world, float dt) override;
	void EditorPreview(ECS::World& world, float dt) override;
	void ExportToEditor(ECS::World& world) override;

private:
	static void Apply(ECS::World& world, float dt, bool editorPreviewPass);
};
} // namespace ECS

// 既存の System 参照と HotReload の登録キーを維持するための互換名。
using sys_StageSelectCarousel = ECS::sys_StageSelectCarousel;
