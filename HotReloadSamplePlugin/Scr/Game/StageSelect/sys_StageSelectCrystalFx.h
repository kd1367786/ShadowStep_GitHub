#pragma once

#include <memory>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

// ドームの水晶玉（Editor / Play 共通）。
// 水晶パーツの真上へ専用シェーダー（HRShader::StageCrystalShader）の水晶玉を重ね、
// 中にステージビュー画像を正面から歪まずに映す。背景（sys_PersonaBackdrop = 505）の後、
// 鎖と錠前（sys_StageSelectLockFx = 507）の前に描く。
namespace ECS
{
class sys_StageSelectCrystalFx final : public ECS::ISystem
{
public:
	sys_StageSelectCrystalFx();
	~sys_StageSelectCrystalFx() override;

	ECS::SystemPhaseMask GetPhaseMask() const override { return ECS::PhaseBit(ECS::SystemPhase::Sprite2D); }
	void DrawSprite2D(ECS::World& world) override;

private:
	class RuntimeState;
	std::unique_ptr<RuntimeState> m_state;
};
} // namespace ECS

// 旧コードとの互換名。HotReload の登録キーと公開APIを維持します。
using sys_StageSelectCrystalFx = ECS::sys_StageSelectCrystalFx;
