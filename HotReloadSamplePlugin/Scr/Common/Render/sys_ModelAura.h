#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
	// cmp_ModelAura の時間だけを進めるシステム。
	//
	// 描画そのものは sys_RenderTransform の Unlit パスが行う。
	// ここで位相を1フレーム1回だけ進めることで、通常描画とブルーム抽出で
	// 同じ位相のオーラが出るようにしている。
	class sys_ModelAura final : public ISystem
	{
	public:
		SystemPhaseMask GetPhaseMask() const override
		{
			return PhaseBit(SystemPhase::Update);
		}

		// 時間停止・巻き戻し中でも誘導のオーラは動かし続ける。
		bool RunsDuringTimePause() const override { return true; }
		bool RunsDuringTimeRewind() const override { return true; }

		void Update(World& world, float dt) override;
	};
}

void Register_sys_ModelAura(HotReload::HostContext& host, HotReload::SceneContext& scene);
