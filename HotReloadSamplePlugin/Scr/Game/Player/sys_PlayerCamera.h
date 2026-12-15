#pragma once
#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
class sys_PlayerCamera final : public ECS::ISystem
{
public:
	bool RunsDuringTimeRewind() const override { return true; }

	ECS::SystemPhaseMask GetPhaseMask() const override
	{
		return ECS::PhaseBit(ECS::SystemPhase::PostUpdate) | ECS::PhaseBit(ECS::SystemPhase::EditorPreview);
	}

	// 互換用。実処理はTPSカメラ共通Runtimeを使う。
	void PostUpdate(ECS::World& world, float dt) override;
	void EditorPreview(ECS::World& world, float dt) override;

	// 互換用。描画に使うカメラの最終決定はsys_Cameraが行う。
	void PreDraw(ECS::World& world) override;
};
} // namespace ECS

// 既存の System 参照と HotReload の登録キーを維持するための互換名。
using sys_PlayerCamera = ECS::sys_PlayerCamera;

void Register_sys_PlayerCamera(HotReload::HostContext& host, HotReload::SceneContext& scene);
