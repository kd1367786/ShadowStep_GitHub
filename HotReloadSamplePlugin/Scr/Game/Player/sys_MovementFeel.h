#pragma once

#include <memory>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/Shader/ShaderPhase.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
	// 動いた時のプレイヤーの見た目の手応え。
	//
	// 跳ぶと縦に伸び、着地するとつぶれて弾み、走る向き・曲がる内側へ体を傾ける。
	// ゴーストなので、ふだんは足元から少し浮いてふわふわ上下し、ゆらゆら揺れる。滑空中は平たく広がる。
	// cmp_ModelRenderer の見た目専用の形（m_runtimeVisualPose）へ書くので、
	// Transform・当たり判定・カメラには影響しない。
	class sys_MovementFeel final : public ISystem
	{
	public:
		sys_MovementFeel();
		~sys_MovementFeel() override;

		SystemPhaseMask GetPhaseMask() const override
		{
			return PhaseBit(SystemPhase::PreDraw) |
				PhaseBit(SystemPhase::ExportToEditor);
		}

		void PreDraw(World& world) override;
		void ExportToEditor(World& world) override;

	private:
		class Impl;
		std::unique_ptr<Impl> m_impl;
	};
}

void Register_sys_MovementFeel(HotReload::HostContext& host, HotReload::SceneContext& scene);
