#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
	// cmp_OffsetMover の Transform を進める。
	//
	// cmp_MovingWall と同じく PreUpdate で動かす。同じフレームの sys_Player より
	// 先に位置を確定させ、押し出し判定が1フレーム古い床を見に行かないようにするため。
	// Kinematic Body への反映は sys_PhysicsCollider の PostUpdate 同期に任せる。
	class sys_OffsetMover final : public ISystem
	{
	public:
		SystemPhaseMask GetPhaseMask() const override
		{
			// PreUpdate: Play中の移動。
			// EditorPreview: Play終了後に開始位置へ戻す。
			// ExportToEditor: 開始位置 → 移動先の線（移動先マーカーを表示）。
			return PhaseBit(SystemPhase::PreUpdate) | PhaseBit(SystemPhase::EditorPreview) |
				PhaseBit(SystemPhase::ExportToEditor);
		}

		void PreUpdate(World& world, float dt) override;
		void EditorPreview(World& world, float dt) override;
		void ExportToEditor(World& world) override;
	};
}

void Register_sys_OffsetMover(HotReload::HostContext& host, HotReload::SceneContext& scene);
