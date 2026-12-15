#pragma once

#include <cstdio>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/Input/Mouse.h"
#include "Scr/Common/Input/cmp_MouseCursor.h"
#include "Scr/Common/Node/cmp_NodeGraph.h"
#include "Framework/NodeGraph/NodeGraphSignalRegistry.h"

namespace ECS
{
	// マウス入力ProgramSignalと、カーソル表示/固定のOS制御をまとめるシステム。
	// sys_MouseInputの役割を吸収しているため、sys_MouseInputはプロジェクトから外して削除できる。
	class sys_MouseCursor final : public ISystem
	{
	public:
		bool RunsDuringTimeRewind() const override { return true; }

		SystemPhaseMask GetPhaseMask() const override
		{
			return PhaseBit(SystemPhase::Update) | PhaseBit(SystemPhase::PostUpdate);
		}

		void Update(World& world, float dt) override;
		void PostUpdate(World& world, float dt) override;

	private:
		static void EmitToNodeGraphs(World& world, const char* key, const char* displayName, const char* description)
		{
			if (!key || !*key) return;
			world.View<cmp_NodeGraph>([&](Entity entity, cmp_NodeGraph& graph)
				{
					if (!graph.graph.enabled) return;
					Debug::NodeGraph::EmitProgramSignal(
						world,
						entity,
						key,
						displayName ? displayName : key,
						"Mouse",
						description ? description : "Mouse input event.",
						"cmp_NodeGraph",
						__FILE__,
						__LINE__);
				});
		}

		static void EmitMouseSignals(World& world, MouseButton button, const char* name, const char* display)
		{
			char key[96]{};
			char title[128]{};
			char desc[192]{};

			if (MOUSE.ButtonOne(button))
			{
				std::snprintf(key, sizeof(key), "Mouse.%s.Pressed", name);
				std::snprintf(title, sizeof(title), "Mouse %s Pressed", display);
				std::snprintf(desc, sizeof(desc), "マウス%sボタンが押された瞬間に発火します。", display);
				EmitToNodeGraphs(world, key, title, desc);
			}
			if (MOUSE.ButtonPush(button))
			{
				std::snprintf(key, sizeof(key), "Mouse.%s.Down", name);
				std::snprintf(title, sizeof(title), "Mouse %s Down", display);
				std::snprintf(desc, sizeof(desc), "マウス%sボタンが押されている間発火します。", display);
				EmitToNodeGraphs(world, key, title, desc);
			}
			if (MOUSE.ButtonUp(button))
			{
				std::snprintf(key, sizeof(key), "Mouse.%s.Released", name);
				std::snprintf(title, sizeof(title), "Mouse %s Released", display);
				std::snprintf(desc, sizeof(desc), "マウス%sボタンが離された瞬間に発火します。", display);
				EmitToNodeGraphs(world, key, title, desc);
			}
		}
	};
}


void Register_sys_MouseCursor(HotReload::HostContext& host, HotReload::SceneContext& scene);
