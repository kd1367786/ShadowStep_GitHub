#include "Pch.h"
#include "Scr/Game/Integration/GameCommonIntegration.h"

#include "Scr/Common/Effect/EffectParameterHooks.h"
#include "Scr/Common/Render/AnimationPlaybackHooks.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Game/Player/cmp_Player.h"
#include "Scr/Game/Presentation/PresentationRuntime.h"
#include "Scr/Game/TimeControl/cmp_TimeController.h"

// ゲームの演出状態・プレイヤー状態・時間制御を、汎用のエフェクト/アニメーション更新へ登録する。
// （旧: sys_EffectEmitter.cpp / sys_ModelAnimator.h に直書き）
namespace
{
	// 開始演出・ポーズ・ゲームオーバーの間は、演出の上に2Dのエフェクトを出さない。
	float ScreenFxAlpha(ECS::World* world)
	{
		return PresentationRuntime::GameplayFxAlpha(world);
	}

	// 時間制御の自動モード中は、プレイヤーをポーズ倍率なしの実時間で動かす。
	bool UseUnscaledDtForPlayer(ECS::World& world)
	{
		bool automaticPlayerControl = false;
		world.ViewAll<ECS::cmp_TimeController>([&](ECS::Entity, ECS::cmp_TimeController& controller)
			{
				if (controller.enabled && controller.runtimeAutomaticMode != 0)
					automaticPlayerControl = true;
			});
		return automaticPlayerControl;
	}

	// cmp_Player を持つ Entity は、移動/重力の後に見た目の Y 依存処理を評価する。
	// 空中ではふわふわ浮く見た目（ambient）だけ止め、モーションは止めない。
	// ジャンプ中は NodeGraph（Player.State.Jump.Enter → Move Cue）が歩行モーションを流すので、
	// 以前のように空中でモーションを一時停止すると、跳んだ瞬間の姿勢で固まってしまう。
	bool QueryPlayerPlayback(ECS::World& world, ECS::Entity entity, AnimationPlaybackHooks::EntityPlayback& outPlayback)
	{
		const auto* player = world.Get<cmp_Player>(entity);
		if (!player) return false;
		const bool airborne = !player->m_grounded || player->m_jumpGravityProfileActive;
		outPlayback.controlled = true;
		outPlayback.holdAmbientMotion = airborne;
		outPlayback.holdAnimation = false;
		return true;
	}
}

void GameCommonIntegration::Detail::InstallPresentation(uint64_t ownerId)
{
	EffectParameterHooks::RegisterScreenFxAlpha(ownerId, &ScreenFxAlpha);

	AnimationPlaybackHooks::Provider animation{};
	animation.useUnscaledDtForControlled = &UseUnscaledDtForPlayer;
	animation.queryEntity = &QueryPlayerPlayback;
	AnimationPlaybackHooks::RegisterProvider(ownerId, animation);
}
