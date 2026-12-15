#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
	// ステージ作り用の調査。環境変数 PROJECT1_SHADOW_SURVEY=1 の時だけ動く（ふだんは何もしない）。
	//
	// Play 中、時刻が 0.5 時間進むごとに、ステージを上から 1m 間隔で調べて
	// 「その場所が影か日向か」と「立てる面の高さ」を地図にし、AssetCache/ShadowSurvey/ へ書き出す。
	// 影の判定は sys_Player と同じ高さ（足元 0.25m）から太陽へ物理レイ（Default|Static|Trigger）。
	// 太陽の向きで変わる影の道を、数字で確かめながらステージを組むために使う。
	class sys_ShadowSurvey final : public ISystem
	{
	public:
		bool RunsDuringTimePause() const override { return true; }
		bool RunsDuringTimeRewind() const override { return true; }

		SystemPhaseMask GetPhaseMask() const override { return PhaseBit(SystemPhase::PostUpdate); }
		void PostUpdate(World& world, float dt) override;

	private:
		int m_enabled = -1;          // -1: 未確認
		float m_nextHour = -1.0f;
		int m_samples = 0;
		bool m_heightWritten = false;
		float m_lastHour = -1.0f;
		float m_warmupSeconds = 0.0f;
	};
}

void Register_sys_ShadowSurvey(HotReload::HostContext& host, HotReload::SceneContext& scene);
