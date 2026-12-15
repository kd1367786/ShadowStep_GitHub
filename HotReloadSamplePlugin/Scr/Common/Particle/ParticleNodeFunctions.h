#pragma once

#include <cstdint>

#include "Framework/HotReload/HotReloadPluginAPI.h"

// NodeGraph の「Particle」ノード。同じ ECS オブジェクトの cmp_CpuParticleEmitter / cmp_GpuParticleEmitter の Cue を呼ぶ。
//
//  Particle.PlayCue  : Cue を出し始める（出し続ける Cue はそのまま出し続ける）
//  Particle.StopCue  : Cue を止める（出ている粒は寿命まで残る）
//  Particle.BurstCue : Cue をまとめて出す（数はノードの「出す数」。0 なら Cue の「まとめて出す数」）
//  Particle.StopAll  : この ECS オブジェクトの Cue をすべて止める
//
// ノードは Cue 名だけを持ち、粒の設定はコンポーネント側で管理する（cmp_EffectEmitter の Effect ノードと同じ考え方）。
namespace ParticleNodeFunctions
{
	void Register(uint64_t ownerId, HotReload::HostContext& host);
}
