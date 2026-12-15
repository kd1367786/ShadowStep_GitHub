#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Scr/Common/Physics/cmp_Collider.h"
#include "Scr/Common/Physics/cmp_Collider2D.h"
#include "Scr/Common/Physics/cmp_ContactColorChange.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Render/cmp_SpriteRenderer.h"
#include "Scr/Common/Physics/sys_PhysicsCollider.h"
#include "Scr/Common/Physics/sys_Collider2D.h"

namespace ECS
{
	// sys_PhysicsCollider が報告したトリガー接触に応じて色反応を適用する。
	class sys_ContactColorChange final : public ISystem
	{
	public:
		SystemPhaseMask GetPhaseMask() const override
		{
			return PhaseBit(SystemPhase::PostUpdate);
		}

		void PostUpdate(World& world, float /*dt*/) override
		{
			auto* physicsSys = world.GetSystem<sys_PhysicsCollider>();
			auto* collider2DSys = world.GetSystem<sys_Collider2D>();

			world.View<cmp_ContactColorChange>(
				[&](Entity e, cmp_ContactColorChange& cc)
				{
					bool touching = false;
					int overlapCount = 0;

					if (cc.enabled)
					{
						const cmp_Collider* col3D = world.Get<cmp_Collider>(e);
						if (physicsSys && col3D && col3D->enabled)
						{
							overlapCount += physicsSys->CountOverlappingEntitiesFast(e, cc.targetTypeMask);
						}

						const cmp_Collider2D* col2D = world.Get<cmp_Collider2D>(e);
						if (collider2DSys && col2D && col2D->enabled)
						{
							overlapCount += collider2DSys->CountOverlappingEntitiesFast(world, e, cc.targetTypeMask);
						}

						touching = (overlapCount > 0);
					}

					cc.isTouchingNow = touching;
					cc.overlapCount = overlapCount;

					ApplyColors(world, e, cc, touching);
				});
		}

	private:
		static void ApplyColors(World& world, Entity e, const cmp_ContactColorChange& cc, bool touching)
		{
			if (!cc.enabled)
			{
				if (cc.restoreNormalColorWhenNotTouching)
				{
					if (cc.applyToModelRenderer)
					{
						if (auto* mr = world.Get<cmp_ModelRenderer>(e)) mr->color = cc.normalColor;
					}
					if (cc.applyToSpriteRenderer)
					{
						if (auto* sr = world.Get<cmp_SpriteRenderer>(e)) sr->color = cc.normalColor;
					}
				}
				return;
			}

			if (!touching && !cc.restoreNormalColorWhenNotTouching)
			{
				return;
			}

			const DirectX::XMFLOAT4& c = touching ? cc.touchColor : cc.normalColor;

			if (cc.applyToModelRenderer)
			{
				if (auto* mr = world.Get<cmp_ModelRenderer>(e))
				{
					mr->color = c;
				}
			}

			if (cc.applyToSpriteRenderer)
			{
				if (auto* sr = world.Get<cmp_SpriteRenderer>(e))
				{
					sr->color = c;
				}
			}
		}
	};
}
