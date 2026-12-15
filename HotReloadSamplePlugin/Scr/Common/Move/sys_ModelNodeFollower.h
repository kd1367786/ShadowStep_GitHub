#pragma once

#include "Framework/ECS/ECSWorld.h"

namespace ECS
{
	// order 150:
	// Update phase:
	//   TransformHierarchySystem (0) -> sys_ModelAnimator (100) -> Player / movement systems
	// PostUpdate phase:
	//   sys_ModelNodeFollower (150) -> CollisionNode (250) -> sys_EffectEmitter (968)
	// 全Update完了後に最新Transformとアニメーション済みModel nodeを合成し、
	// Physics / Effect / Drawが読むTransform.worldを同一フレームで更新する。
	class sys_ModelNodeFollower final : public ISystem
	{
	public:
		// 自動巻き戻し中も装着モデルやエフェクトを現在のボーンへ追従させる。
		bool RunsDuringTimeRewind() const override { return true; }

		SystemPhaseMask GetPhaseMask() const override
		{
			return PhaseBit(SystemPhase::PostUpdate) | PhaseBit(SystemPhase::EditorPreview);
		}

		void PostUpdate(World& world, float dt) override;
		void EditorPreview(World& world, float dt) override;

		// Inspector から値を変更した直後に、対象Entityだけを即時更新する。
		// F3のEditor Play Pause中はPostUpdateが停止するため、武器などの
		// Model node追従を目視調整する場合はこちらを使用する。
		static bool ApplyEntityNow(World& world, Entity entity);

	private:
		static void Apply(World& world);
	};
}

void Register_sys_ModelNodeFollower(HotReload::HostContext& host, HotReload::SceneContext& scene);
