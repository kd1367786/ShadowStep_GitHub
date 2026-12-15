#pragma once

#include <memory>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

// ゲーム中の手応え（カメラの揺れ・画面の閃光・縁の脈動・ゴール時の上下帯）を出す System。
//
// 各ギミックの状態が変わった瞬間を PreDraw で見つけて、GameFeelRuntime へ演出を投げる。
// 時間停止・巻き戻し中は Update 系が止まるが、PreDraw は毎フレーム走るので、
// 演出の減衰は実時間で進み、止まった世界の中でも揺れや光が固まらない。
//
// 設定は「Gameplay Debug Keys」ウィンドウの「Game Feel（画面演出）」で変えられる。
namespace ECS
{
class sys_GameFeel final : public ECS::ISystem
{
public:
	sys_GameFeel();
	~sys_GameFeel() override;

	ECS::SystemPhaseMask GetPhaseMask() const override
	{
		return ECS::PhaseBit(ECS::SystemPhase::PreDraw)
			| ECS::PhaseBit(ECS::SystemPhase::Sprite2D)
			| ECS::PhaseBit(ECS::SystemPhase::ExportToEditor);
	}

	void PreDraw(ECS::World& world) override;
	void DrawSprite2D(ECS::World& world) override;
	void ExportToEditor(ECS::World& world) override;

private:
	class Impl;
	std::unique_ptr<Impl> m_impl;
};
} // namespace ECS

// 旧コードとの互換名。HotReload の登録キーと公開APIを維持します。
using sys_GameFeel = ECS::sys_GameFeel;

void Register_sys_GameFeel(HotReload::HostContext& host, HotReload::SceneContext& scene);
