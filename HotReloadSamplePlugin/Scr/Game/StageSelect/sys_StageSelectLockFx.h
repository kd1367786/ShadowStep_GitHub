#pragma once

#include <memory>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

// 未開放ステージの鎖と錠前（Play中）。
// シーンの「ステージロックUI」配下のスプライトを配置の型にして、縁取り・落ち影・光と、
// 鎖が飛び込む → 錠前が落ちて噛み合う → 解除で弾ける、の動きを付けて描く。
// ドームの上、HUDの板と文字（sys_StageSelectHud = 508 / sys_RenderString2D = 509）の下に描く。
namespace ECS
{
class sys_StageSelectLockFx final : public ECS::ISystem
{
public:
	ECS::SystemPhaseMask GetPhaseMask() const override { return ECS::PhaseBit(ECS::SystemPhase::Sprite2D); }
	void DrawSprite2D(ECS::World& world) override;
};
} // namespace ECS

// 既存の System 参照と HotReload の登録キーを維持するための互換名。
using sys_StageSelectLockFx = ECS::sys_StageSelectLockFx;
