#include "Pch.h"
#include "Scr/Common/Ui/sys_UiGroup.h"

#include "Scr/Common/Physics/cmp_Collider2D.h"
#include "Scr/Common/Physics/cmp_CollisionNode2D.h"
#include "Scr/Common/Render/cmp_SpriteRenderer.h"
#include "Scr/Common/Render/cmp_StringRender.h"
#include "Scr/Common/Ui/cmp_HoverScale2D.h"
#include "Scr/Common/Ui/cmp_ScrollView2D.h"
#include "Scr/Common/Ui/cmp_SettingCheckBox2D.h"
#include "Scr/Common/Ui/cmp_SettingList2D.h"
#include "Scr/Common/Ui/cmp_SettingSlider2D.h"
#include "Scr/Common/Ui/cmp_SettingWidget2D.h"
#include "Scr/Common/Ui/cmp_UiTween2D.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"

namespace
{
	static bool UiGroup_StartsWith(const std::string& text, const std::string& prefix)
	{
		return !prefix.empty()
			&& text.size() >= prefix.size()
			&& text.compare(0, prefix.size(), prefix) == 0;
	}

	static std::string UiGroup_DefaultSwitchPrefix(const std::string& groupName)
	{
		const size_t dot = groupName.find_last_of('.');
		if (dot == std::string::npos) return std::string();
		return groupName.substr(0, dot + 1);
	}

	static ECS::SystemPhaseMask UiGroup_ResolveEntityUpdateMask(const ECS::cmp_UiGroupMember& member)
	{
		constexpr ECS::SystemPhaseMask kMask =
			ECS::PhaseBit(ECS::SystemPhase::PreUpdate) |
			ECS::PhaseBit(ECS::SystemPhase::Update) |
			ECS::PhaseBit(ECS::SystemPhase::PostUpdate);
		return static_cast<ECS::SystemPhaseMask>(member.entityUpdatePhaseMask) & kMask;
	}

	static void UiGroup_ApplyEntityUpdate(ECS::Entity e, const ECS::cmp_UiGroupMember& member, ECS::SystemPhaseMask phases)
	{
		if (!member.affectEntityUpdateControl || !e.IsValid()) return;
		phases &=
			ECS::PhaseBit(ECS::SystemPhase::PreUpdate) |
			ECS::PhaseBit(ECS::SystemPhase::Update) |
			ECS::PhaseBit(ECS::SystemPhase::PostUpdate);
		if (phases == ECS::SystemPhaseMask_None) phases = UiGroup_ResolveEntityUpdateMask(member);
		if (phases == ECS::SystemPhaseMask_None) return;

		if (member.active)
		{
			SceneManager::Instance().RuntimeResumeEntity(e, phases);
		}
		else
		{
			SceneManager::Instance().RuntimeStopEntity(e, phases);
		}
	}

	static void UiGroup_ApplyEntityUpdate(ECS::Entity e, const ECS::cmp_UiGroupMember& member)
	{
		UiGroup_ApplyEntityUpdate(e, member, UiGroup_ResolveEntityUpdateMask(member));
	}

	static void UiGroup_SetVisibleState(ECS::cmp_UiGroupMember& member, bool visible)
	{
		member.visible = visible;
		if (member.syncCurrentStateToStartState) member.startVisible = visible;
	}

	static void UiGroup_SetInteractableState(ECS::cmp_UiGroupMember& member, bool interactable)
	{
		member.interactable = interactable;
		if (member.syncCurrentStateToStartState) member.startInteractable = interactable;
	}

	static void UiGroup_SetActiveState(ECS::cmp_UiGroupMember& member, bool active)
	{
		member.active = active;
		if (member.syncCurrentStateToStartState) member.startActive = active;
	}

	static bool UiGroup_IsDescendantOf(ECS::World& world, ECS::Entity e, ECS::Entity ancestor, int maxDepth = 64)
	{
		if (!e.IsValid() || !ancestor.IsValid() || !world.IsAlive(e) || !world.IsAlive(ancestor)) return false;
		if (e == ancestor) return true;

		ECS::Entity cur = e;
		for (int depth = 0; depth <= maxDepth; ++depth)
		{
			const auto* tr = world.Get<ECS::TransformComponent>(cur);
			if (!tr || !tr->hasParent || !tr->parent.IsValid()) return false;
			if (tr->parent == ancestor) return true;
			if (!world.IsAlive(tr->parent)) return false;
			cur = tr->parent;
		}
		return false;
	}

	template<class Fn>
	static void UiGroup_ForEachAffectedEntity(ECS::World& world, ECS::Entity root, const ECS::cmp_UiGroupMember& member, Fn&& fn)
	{
		fn(root);
		if (!member.affectDescendantEntities) return;

		std::vector<ECS::Entity> descendants;
		descendants.reserve(32);
		world.View<ECS::TransformComponent>([&](ECS::Entity candidate, ECS::TransformComponent&)
			{
				if (candidate == root) return;
				if (UiGroup_IsDescendantOf(world, candidate, root)) descendants.push_back(candidate);
			});

		for (ECS::Entity child : descendants)
		{
			fn(child);
		}
	}

	static void UiGroup_ApplySingleEntity(ECS::World& world, ECS::Entity e, const ECS::cmp_UiGroupMember& member, bool applyEntityUpdate, ECS::SystemPhaseMask overrideEntityPhases)
	{
		const bool show = member.visible;
		const bool canInteract = member.visible && member.interactable;

		if (applyEntityUpdate)
		{
			UiGroup_ApplyEntityUpdate(e, member, overrideEntityPhases);
		}

		if (member.affectSpriteRenderer)
		{
			if (auto* sprite = world.Get<ECS::cmp_SpriteRenderer>(e))
			{
				sprite->enabled = show;
			}
		}

		if (member.affectStringRender)
		{
			if (auto* text = world.Get<ECS::cmp_StringRender>(e))
			{
				text->enabled = show;
				if (show)
				{
					text->SetDisplayAlpha(1.0f);
				}
				else
				{
					text->fadeActive = false;
				}
			}
		}

		if (member.affectCollisionNode2D)
		{
			if (auto* collision = world.Get<ECS::cmp_CollisionNode2D>(e))
			{
				collision->enabled = canInteract;
			}
		}

		if (member.affectCollider2D)
		{
			if (auto* collider = world.Get<ECS::cmp_Collider2D>(e))
			{
				collider->enabled = canInteract;
			}
		}

		if (member.affectUiTween2D)
		{
			if (auto* tween = world.Get<ECS::cmp_UiTween2D>(e))
			{
				tween->enabled = show;
				if (!show)
				{
					tween->RequestHoverOut(true);
					tween->hoverPulseTime = 0.0f;
				}
			}
		}

		if (member.affectHoverScale2D)
		{
			if (auto* hover = world.Get<ECS::cmp_HoverScale2D>(e))
			{
				hover->enabled = show;
				if (!show)
				{
					hover->hasLastAppliedScale = false;
				}
			}
		}

		if (member.affectSettingWidget2D)
		{
			if (auto* widget = world.Get<ECS::cmp_SettingWidget2D>(e))
			{
				widget->runtimeGroupVisible = show;
				widget->runtimeGroupInteractable = canInteract;
				if (!canInteract) widget->runtimeDragging = false;
			}
		}

		if (member.affectSettingCheckBox2D)
		{
			if (auto* checkbox = world.Get<ECS::cmp_SettingCheckBox2D>(e))
			{
				checkbox->runtimeGroupVisible = show;
				checkbox->runtimeGroupInteractable = canInteract;
			}
		}

		if (member.affectSettingSlider2D)
		{
			if (auto* slider = world.Get<ECS::cmp_SettingSlider2D>(e))
			{
				slider->runtimeGroupVisible = show;
				slider->runtimeGroupInteractable = canInteract;
				if (!canInteract) slider->runtimeDragging = false;
			}
		}

		if (member.affectSettingList2D)
		{
			if (auto* list = world.Get<ECS::cmp_SettingList2D>(e))
			{
				list->runtimeGroupVisible = show;
				list->runtimeGroupInteractable = canInteract;
				if (!canInteract) list->runtimeDropdownOpen = false;
			}
		}

		if (member.affectScrollView2D)
		{
			if (auto* scroll = world.Get<ECS::cmp_ScrollView2D>(e))
			{
				scroll->runtimeGroupVisible = show;
				scroll->runtimeGroupInteractable = canInteract;
			}
		}
	}

	static void UiGroup_Apply(ECS::World& world, ECS::Entity e, ECS::cmp_UiGroupMember& member, bool applyEntityUpdate = false, ECS::SystemPhaseMask overrideEntityPhases = ECS::SystemPhaseMask_None)
	{
		UiGroup_ForEachAffectedEntity(world, e, member,
			[&](ECS::Entity target)
			{
				UiGroup_ApplySingleEntity(world, target, member, applyEntityUpdate, overrideEntityPhases);
			});

		member.runtimeStatus = std::string("Group=") + member.groupName
			+ (member.visible ? " / 表示" : " / 非表示")
			+ (member.interactable ? " / クリック可" : " / クリック不可")
			+ (member.active ? " / 動作" : " / 停止")
			+ (member.affectDescendantEntities ? " / 子Entity含む" : " / 単体のみ");
	}

}

void ECS::sys_UiGroup::PostUpdate(World& world, float dt)
{
	(void)dt;

	// Sceneロード後に初期表示状態を一度だけ反映する。
	// NodeGraphからの切り替えはUtility関数側で即時反映する。
	world.ViewAll<cmp_UiGroupMember>([&](Entity e, cmp_UiGroupMember& member)
		{
			if (!member.enabled) return;
			if (!member.applyStartStateOnSceneStart || member.runtimeStartApplied) return;

			member.visible = member.startVisible;
			member.interactable = member.startInteractable;
			member.active = member.startActive;
			UiGroup_Apply(world, e, member, true);
			member.runtimeStartApplied = true;
		});
}

ECS::UiGroup::ApplyResult ECS::UiGroup::SetVisible(World& world, const std::string& groupName, bool visible)
{
	ApplyResult result{};
	if (groupName.empty()) return result;

	world.ViewAll<cmp_UiGroupMember>([&](Entity e, cmp_UiGroupMember& member)
		{
			if (!member.enabled || member.groupName != groupName) return;
			++result.matched;
			if (member.visible != visible) ++result.changed;
			UiGroup_SetVisibleState(member, visible);
			UiGroup_Apply(world, e, member);
		});
	return result;
}

ECS::UiGroup::ApplyResult ECS::UiGroup::SetAllVisible(World& world, bool visible)
{
	ApplyResult result{};
	world.ViewAll<cmp_UiGroupMember>([&](Entity e, cmp_UiGroupMember& member)
		{
			if (!member.enabled) return;
			++result.matched;
			if (member.visible != visible) ++result.changed;
			UiGroup_SetVisibleState(member, visible);
			UiGroup_Apply(world, e, member);
		});
	return result;
}

ECS::UiGroup::ApplyResult ECS::UiGroup::ToggleVisible(World& world, const std::string& groupName)
{
	const bool nextVisible = !IsVisible(world, groupName);
	return SetVisible(world, groupName, nextVisible);
}

ECS::UiGroup::ApplyResult ECS::UiGroup::SetInteractable(World& world, const std::string& groupName, bool interactable)
{
	ApplyResult result{};
	if (groupName.empty()) return result;

	world.ViewAll<cmp_UiGroupMember>([&](Entity e, cmp_UiGroupMember& member)
		{
			if (!member.enabled || member.groupName != groupName) return;
			++result.matched;
			if (member.interactable != interactable) ++result.changed;
			UiGroup_SetInteractableState(member, interactable);
			UiGroup_Apply(world, e, member);
		});
	return result;
}

ECS::UiGroup::ApplyResult ECS::UiGroup::SetActive(World& world, const std::string& groupName, bool active, SystemPhaseMask phases)
{
	ApplyResult result{};
	if (groupName.empty()) return result;

	world.ViewAll<cmp_UiGroupMember>([&](Entity e, cmp_UiGroupMember& member)
		{
			if (!member.enabled || member.groupName != groupName) return;
			++result.matched;
			if (member.active != active) ++result.changed;
			UiGroup_SetActiveState(member, active);
			UiGroup_Apply(world, e, member, true, phases);
		});
	return result;
}

ECS::UiGroup::ApplyResult ECS::UiGroup::SetAllActive(World& world, bool active, SystemPhaseMask phases)
{
	ApplyResult result{};
	world.ViewAll<cmp_UiGroupMember>([&](Entity e, cmp_UiGroupMember& member)
		{
			if (!member.enabled) return;
			++result.matched;
			if (member.active != active) ++result.changed;
			UiGroup_SetActiveState(member, active);
			UiGroup_Apply(world, e, member, true, phases);
		});
	return result;
}

ECS::UiGroup::ApplyResult ECS::UiGroup::HidePrefix(World& world, const std::string& groupPrefix)
{
	ApplyResult result{};
	if (groupPrefix.empty()) return result;

	world.ViewAll<cmp_UiGroupMember>([&](Entity e, cmp_UiGroupMember& member)
		{
			if (!member.enabled || !UiGroup_StartsWith(member.groupName, groupPrefix)) return;
			++result.matched;
			if (member.visible) ++result.changed;
			UiGroup_SetVisibleState(member, false);
			UiGroup_Apply(world, e, member);
		});
	return result;
}

ECS::UiGroup::ApplyResult ECS::UiGroup::SwitchVisible(World& world, const std::string& activeGroupName, const std::string& groupPrefix)
{
	ApplyResult result{};
	if (activeGroupName.empty()) return result;

	const std::string prefix = groupPrefix.empty() ? UiGroup_DefaultSwitchPrefix(activeGroupName) : groupPrefix;
	if (prefix.empty())
	{
		return SetVisible(world, activeGroupName, true);
	}

	world.ViewAll<cmp_UiGroupMember>([&](Entity e, cmp_UiGroupMember& member)
		{
			if (!member.enabled || !UiGroup_StartsWith(member.groupName, prefix)) return;
			++result.matched;
			const bool nextVisible = member.groupName == activeGroupName;
			if (member.visible != nextVisible) ++result.changed;
			UiGroup_SetVisibleState(member, nextVisible);
			UiGroup_Apply(world, e, member);
		});
	return result;
}

ECS::UiGroup::ApplyResult ECS::UiGroup::SwitchVisibleAll(World& world, const std::string& activeGroupName)
{
	ApplyResult result{};
	if (activeGroupName.empty()) return result;

	world.ViewAll<cmp_UiGroupMember>([&](Entity e, cmp_UiGroupMember& member)
		{
			if (!member.enabled) return;
			++result.matched;
			const bool nextVisible = member.groupName == activeGroupName;
			if (member.visible != nextVisible) ++result.changed;
			UiGroup_SetVisibleState(member, nextVisible);
			UiGroup_Apply(world, e, member);
		});
	return result;
}

bool ECS::UiGroup::IsVisible(World& world, const std::string& groupName)
{
	if (groupName.empty()) return false;

	bool visible = false;
	world.ViewAll<cmp_UiGroupMember>([&](Entity, cmp_UiGroupMember& member)
		{
			if (!member.enabled || member.groupName != groupName) return;
			visible = visible || member.visible;
		});
	return visible;
}

bool ECS::UiGroup::IsActive(World& world, const std::string& groupName)
{
	if (groupName.empty()) return false;

	bool active = false;
	world.ViewAll<cmp_UiGroupMember>([&](Entity, cmp_UiGroupMember& member)
		{
			if (!member.enabled || member.groupName != groupName) return;
			active = active || member.active;
		});
	return active;
}

int ECS::UiGroup::CountMembers(World& world, const std::string& groupName)
{
	int count = 0;
	if (groupName.empty()) return count;

	world.ViewAll<cmp_UiGroupMember>([&](Entity, cmp_UiGroupMember& member)
		{
			if (!member.enabled || member.groupName != groupName) return;
			++count;
		});
	return count;
}

int ECS::UiGroup::CountAllMembers(World& world)
{
	int count = 0;
	world.ViewAll<cmp_UiGroupMember>([&](Entity, cmp_UiGroupMember& member)
		{
			if (!member.enabled) return;
			++count;
		});
	return count;
}

std::vector<std::string> ECS::UiGroup::CollectGroupNames(World& world)
{
	std::unordered_set<std::string> unique;
	world.ViewAll<cmp_UiGroupMember>([&](Entity, cmp_UiGroupMember& member)
		{
			if (!member.enabled || member.groupName.empty()) return;
			unique.insert(member.groupName);
		});

	std::vector<std::string> names(unique.begin(), unique.end());
	std::sort(names.begin(), names.end());
	return names;
}

namespace HRGen_sys_UiGroup
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_UiGroup);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_UiGroup>();
	}

	static void Cmd_Rebuild(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		if (host.RebuildScenePipelines) host.RebuildScenePipelines(scene);
		if (host.Log)
		{
			const std::string message = HotReload::MakeCommandLabel(kTypeKey, ": rebuild requested");
			host.Log(message.c_str());
		}
	}
}

void Register_sys_UiGroup(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		// 初期表示をHover/Tweenより前に反映させる。
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_UiGroup, 304, &HRGen_sys_UiGroup::InstallFeature);
	}


	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_UiGroup, &HRGen_sys_UiGroup::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_UiGroup::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_UiGroup::kTypeKey);
		host.Log(message.c_str());
	}
}
