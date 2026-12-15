#pragma once
#include <string>
#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

// 置いてあるゴール（棺桶）の見た目。磨いた金属の光沢・紋章の発光・ライトの脈動を毎フレーム付ける。
// プレイヤーが近づくほど強く光る。マテリアルはモデルの複製に書くので、保存データ（Part Override）は変えない。
// Edit へ戻ると元の見た目とライトの明るさへ戻す。
namespace ECS
{
class sys_GoalShine final : public ECS::ISystem
{
public:
	ECS::SystemPhaseMask GetPhaseMask() const override
	{
		return ECS::PhaseBit(ECS::SystemPhase::Update) | ECS::PhaseBit(ECS::SystemPhase::EditorPreview);
	}
	bool RunsDuringTimePause() const override { return true; }
	bool RunsDuringTimeRewind() const override { return true; }

	void Update(ECS::World& world, float dt) override;
	void EditorPreview(ECS::World& world, float dt) override;
};
} // namespace ECS

// 既存の System 参照と HotReload の登録キーを維持するための互換名。
using sys_GoalShine = ECS::sys_GoalShine;
