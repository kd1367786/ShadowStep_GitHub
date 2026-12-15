#pragma once

#include "Scr/Common/Particle/ParticleEmitterCommon.h"

namespace ECS
{
	// GPUパーティクル。粒の状態をGPUのバッファに置き、Compute Shaderで動かして描く（GpuScreenParticleSystem）。
	// Entity の位置から画面上の粒を出す。設定と使い方は cmp_CpuParticleEmitter / cmp_GpuParticleEmitter で共通
	// （ParticleEmitterCommon.h）。いつ出すかは NodeGraph の Particle.PlayCue / StopCue / BurstCue ノードで決める（PlayCue(name) などを直接呼んでもよい）。
	struct cmp_GpuParticleEmitter final : public ParticleEmitterComponentBase
	{
		void ExposeToEditor() override;
	};
}

using cmp_GpuParticleEmitter = ECS::cmp_GpuParticleEmitter;

void Register_cmp_GpuParticleEmitter(HotReload::HostContext& host, HotReload::SceneContext& scene);
