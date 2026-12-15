#include "Framework/ECS/ECSAutoRegistry.h"
#include "Framework/ECS/ECSWorld.h"

#include "Framework/ECS/Systems/Move/TransformHierarchySystem.h"
namespace
{
	static void Install_DefaultECS(ECS::World& world)
	{
		world.AddSystem<ECS::TransformHierarchySystem>();
	}
}

ECS_AUTO_INSTALLER("Default", DefaultECS, 0, &Install_DefaultECS);
