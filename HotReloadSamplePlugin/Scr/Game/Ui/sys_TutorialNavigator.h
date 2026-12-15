#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

#include <memory>

// チュートリアルの案内役（ゴースト）の「頭脳」。
// sys_TutorialHud から TutorialNavigatorCue を受け取り、段階が変わるとしゃべり、やり終えると喜び、
// 進まない時は行き先を指さし、日なたでは慌てる。決めた結果は cmp_Puppet2D（role = "TutorialNavigator"）へ伝え、
// 描画は sys_Puppet2D が行う（シーンに無ければ、実行中だけの Entity を作って付ける）。
namespace ECS
{
class sys_TutorialNavigator final : public ECS::ISystem
{
public:
	sys_TutorialNavigator();
	~sys_TutorialNavigator() override;

	ECS::SystemPhaseMask GetPhaseMask() const override
	{
		return ECS::PhaseBit(ECS::SystemPhase::Update);
	}
	bool RunsDuringTimePause() const override { return true; }
	bool RunsDuringTimeRewind() const override { return true; }

	void Update(ECS::World& world, float dt) override;

private:
	struct Runtime;
	std::unique_ptr<Runtime> m_runtime;
};
} // namespace ECS

using sys_TutorialNavigator = ECS::sys_TutorialNavigator;
