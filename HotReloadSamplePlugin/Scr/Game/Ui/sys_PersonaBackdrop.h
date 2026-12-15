#pragma once

#include <memory>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"
#include "Scr/Game/Ui/cmp_PersonaBackdrop.h"

namespace ECS
{
	class sys_PersonaBackdrop final : public ISystem
	{
	public:
		sys_PersonaBackdrop();
		~sys_PersonaBackdrop() override;

		// 背景はゲーム内時間の停止/巻き戻しに関係なく流し続ける。
		// セレクト画面で時間操作を触った時に、背景だけ止まると壊れて見える。
		bool RunsDuringTimePause() const override { return true; }
		bool RunsDuringTimeRewind() const override { return true; }

		SystemPhaseMask GetPhaseMask() const override
		{
			return PhaseBit(SystemPhase::PostUpdate)
				| PhaseBit(SystemPhase::EditorPreview)
				| PhaseBit(SystemPhase::Sprite2D);
		}

		void PostUpdate(World& world, float dt) override;
		void EditorPreview(World& world, float dt) override;
		void DrawSprite2D(World& world) override;

	private:
		// playPass: PostUpdate から呼ばれた時 true。ふれあいの入力はこの時だけ受ける。
		void Advance(World& world, float dt, bool playPass);
		void AdvanceCutInModel(cmp_PersonaBackdrop& backdrop, float dt, bool playPass, bool kicked, bool confirmed, bool transitionRunning);
		void AdvanceGhostBrain(cmp_PersonaBackdrop& backdrop, float dt, bool playPass, bool kicked, bool confirmed, bool transitionRunning);
		void DrawCutIn(const cmp_PersonaBackdrop& backdrop, float windowHalfHeight, float openEased);

		class RuntimeShaderHolder;
		// ゴーストの気分（なでられ・眠い・目が回った…）に合わせて、顔パーツの表情を切り替える。
		static void UpdateGhostFace(RuntimeShaderHolder& h, bool interact, float dt);
		std::unique_ptr<RuntimeShaderHolder> m_runtimeShader;
	};
}

void Register_sys_PersonaBackdrop(HotReload::HostContext& host, HotReload::SceneContext& scene);
