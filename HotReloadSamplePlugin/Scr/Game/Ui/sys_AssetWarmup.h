#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

// 素材の先読み。初めて使う瞬間の読み込みで固まらないよう、画面が落ち着いている間に少しずつ読んでおく。
// ・アプリ全体で1回: メニュー/演出の画像、メニューの音、画面に出る文字（フォントの画像へ先に焼く）
// ・シーンごと: そのシーンの効果音（cmp_SoundEmitter）とエフェクト（cmp_EffectEmitter）
namespace ECS
{
class sys_AssetWarmup final : public ECS::ISystem
{
public:
	ECS::SystemPhaseMask GetPhaseMask() const override { return ECS::PhaseBit(ECS::SystemPhase::Update); }
	bool RunsDuringTimePause() const override { return true; }
	bool RunsDuringTimeRewind() const override { return true; }

	void Update(ECS::World& world, float dt) override;
};
} // namespace ECS

// 既存の System 参照と HotReload の登録キーを維持するための互換名。
using sys_AssetWarmup = ECS::sys_AssetWarmup;
