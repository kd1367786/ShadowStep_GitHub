#pragma once

#include <string>
#include <vector>

#include "Framework/ECS/ECSWorld.h"
#include "Scr/Common/Ui/cmp_UiGroupMember.h"

namespace ECS
{
	class sys_UiGroup final : public ISystem
	{
	public:
		SystemPhaseMask GetPhaseMask() const override
		{
			return PhaseBit(SystemPhase::PostUpdate);
		}

		void PostUpdate(World& world, float dt) override;
	};

	namespace UiGroup
	{
		struct ApplyResult
		{
			int matched = 0;
			int changed = 0;
		};

		ApplyResult SetVisible(World& world, const std::string& groupName, bool visible);
		ApplyResult SetAllVisible(World& world, bool visible);
		ApplyResult ToggleVisible(World& world, const std::string& groupName);
		ApplyResult SetInteractable(World& world, const std::string& groupName, bool interactable);
		ApplyResult SetActive(World& world, const std::string& groupName, bool active, SystemPhaseMask phases = SystemPhaseMask_None);
		ApplyResult SetAllActive(World& world, bool active, SystemPhaseMask phases = SystemPhaseMask_None);
		ApplyResult HidePrefix(World& world, const std::string& groupPrefix);
		ApplyResult SwitchVisible(World& world, const std::string& activeGroupName, const std::string& groupPrefix);
		ApplyResult SwitchVisibleAll(World& world, const std::string& activeGroupName);
		bool IsVisible(World& world, const std::string& groupName);
		bool IsActive(World& world, const std::string& groupName);
		int CountMembers(World& world, const std::string& groupName);
		int CountAllMembers(World& world);
		std::vector<std::string> CollectGroupNames(World& world);
	}
}

