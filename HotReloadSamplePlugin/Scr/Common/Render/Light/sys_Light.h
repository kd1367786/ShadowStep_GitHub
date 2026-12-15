#pragma once

#include <vector>

#include "Scr/Common/Render/Light/LightRenderProviderRegistry.h"
#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
class sys_Light final : public ECS::ISystem
{
public:
	// 時間操作中も描画ライトとRuntime判定値を更新し続ける。
	// Player systemもPause/Rewind中に動くため、ここを止めるとZoneの人数カウンタが累積する。
	bool RunsDuringTimePause() const override { return true; }
	bool RunsDuringTimeRewind() const override { return true; }

	ECS::SystemPhaseMask GetPhaseMask() const override
	{
		return ECS::PhaseBit(ECS::SystemPhase::Update)
			| ECS::PhaseBit(ECS::SystemPhase::PreDraw)
			| ECS::PhaseBit(ECS::SystemPhase::EditorPreview);
	}

	void Update(ECS::World& world, float dt) override;
	void PreDraw(ECS::World& world) override;
	void EditorPreview(ECS::World& world, float dt) override;

private:
	void ApplyLights(ECS::World& world, bool editorPreview, bool resetRuntimeCounters);
	void UploadAdditionalLights(std::vector<ECS::LightRender::LightSubmission>& additional);
	void UploadVisualZones(std::vector<ECS::LightRender::ZoneSubmission>& visualZones);

	// ApplyLightsは毎フレーム走る。ここで使う一時配列は確保し直さず使い回す。
	std::vector<ECS::LightRender::LightSubmission> m_additionalScratch;
	std::vector<ECS::LightRender::ZoneSubmission> m_visualZoneScratch;
	std::vector<PointLight> m_uploadScratch;
	std::vector<LocalEnvironmentZone> m_visualUploadScratch;
};
} // namespace ECS

// 既存の System 参照と HotReload の登録キーを維持するための互換名。
using sys_Light = ECS::sys_Light;

void Register_sys_Light(HotReload::HostContext& host, HotReload::SceneContext& scene);
