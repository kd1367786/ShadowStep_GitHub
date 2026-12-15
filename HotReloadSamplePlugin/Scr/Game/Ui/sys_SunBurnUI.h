#pragma once

#include <memory>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"
#include "Scr/Game/Ui/cmp_SunBurnUI.h"

namespace ECS
{
	class sys_SunBurnUI final : public ISystem
	{
	public:
		sys_SunBurnUI();
		~sys_SunBurnUI() override;

		bool RunsDuringTimePause() const override { return true; }
		bool RunsDuringTimeRewind() const override { return true; }

		SystemPhaseMask GetPhaseMask() const override
		{
			return PhaseBit(SystemPhase::PostUpdate) | PhaseBit(SystemPhase::Sprite2D);
		}

		void PostUpdate(World& world, float dt) override;
		void DrawSprite2D(World& world) override;

	private:
		class RuntimeShaderHolder;
		std::unique_ptr<RuntimeShaderHolder> m_runtimeShader;
	};
}


void Register_sys_SunBurnUI(HotReload::HostContext& host, HotReload::SceneContext& scene);
