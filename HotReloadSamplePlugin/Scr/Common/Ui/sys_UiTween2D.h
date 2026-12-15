#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Scr/Common/Ui/cmp_UiTween2D.h"

namespace ECS
{
	class sys_UiTween2D final : public ISystem
	{
	public:
		SystemPhaseMask GetPhaseMask() const override
		{
			return PhaseBit(SystemPhase::PostUpdate);
		}

		void PostUpdate(World& world, float dt) override;
	};
}

