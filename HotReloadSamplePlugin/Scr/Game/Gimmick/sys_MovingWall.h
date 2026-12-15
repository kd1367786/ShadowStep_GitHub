#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Scr/Game/Gimmick/cmp_MovingWall.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

#include <unordered_map>

namespace ECS
{
	// cmp_MovingWall のTransformを進める。
	//
	// Kinematic Body への反映は sys_PhysicsCollider が PostUpdate の
	// SynchronizeOwnerTransforms で行うため、この System は Transform だけを触る。
	// PreUpdate で動かすのは、同じフレームの sys_Player より先に壁の位置を確定させ、
	// 押し出し判定が1フレーム古い壁を見に行かないようにするため。
	class sys_MovingWall final : public ISystem
	{
	public:
		SystemPhaseMask GetPhaseMask() const override
		{
			// PreUpdate: Play中の移動。
			// EditorPreview: Play終了後に開始位置へ戻す。
			// ExportToEditor: 移動経路のプレビュー線。
			return PhaseBit(SystemPhase::PreUpdate) |
				PhaseBit(SystemPhase::EditorPreview) |
				PhaseBit(SystemPhase::ExportToEditor);
		}

		void PreUpdate(World& world, float dt) override;
		void EditorPreview(World& world, float dt) override;
		void ExportToEditor(World& world) override;

	private:
		// 自動計測用。前フレームの進行度（端へ着いた瞬間を拾う）。
		std::unordered_map<uint32_t, float> m_benchPreviousProgress;

	private:
		// Gizmoドラッグ1回分をまとめてUndoへ積むための状態。
		Entity m_destinationGizmoEntity{};
		Json m_destinationGizmoBeforeSnapshot{};
		bool m_destinationGizmoChanged = false;
		// Transform Gizmoを抑制したのが自分かどうか。
		// 他のEditor系Systemの抑制指定を勝手に解除しないために持つ。
		bool m_suppressedTransformGizmo = false;

		// ExportToEditor の補助。
		void ReleaseTransformGizmo();
		void ResetDestinationGizmoDrag();
	};
}


void Register_sys_MovingWall(HotReload::HostContext& host, HotReload::SceneContext& scene);
