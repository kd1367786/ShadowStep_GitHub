#pragma once

#include "Scr/Common/Particle/ParticleEmitterCommon.h"

namespace ECS
{
	// CPUパーティクル。粒をCPUで動かし、画像ごとに1回のドローコールでまとめて描く（CpuScreenParticleSystem）。
	// Entity の位置から画面上の粒を出す。設定と使い方は cmp_CpuParticleEmitter / cmp_GpuParticleEmitter で共通
	// （ParticleEmitterCommon.h）。いつ出すかは NodeGraph の Particle.PlayCue / StopCue / BurstCue ノードで決める（PlayCue(name) などを直接呼んでもよい）。
	struct cmp_CpuParticleEmitter final : public ParticleEmitterComponentBase
	{
		void ExposeToEditor() override;
	};
}

using cmp_CpuParticleEmitter = ECS::cmp_CpuParticleEmitter;

void Register_cmp_CpuParticleEmitter(HotReload::HostContext& host, HotReload::SceneContext& scene);
