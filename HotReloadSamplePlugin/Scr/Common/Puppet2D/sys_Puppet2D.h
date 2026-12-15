#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

#include <memory>

// cmp_Puppet2D を持つ Entity ごとに、Puppet2D のリグ（PNG パーツ）を読み、
// 待機モーション・表情・視線・口パク・揺れものを進めて、丸い台座（枠）ごと 2D UI の上へ重ねる。
// 時間停止・巻き戻し・ポーズ中も、実時間でなめらかに動かす。
namespace ECS
{
class sys_Puppet2D final : public ECS::ISystem
{
public:
	sys_Puppet2D();
	~sys_Puppet2D() override;

	ECS::SystemPhaseMask GetPhaseMask() const override
	{
		return ECS::PhaseBit(ECS::SystemPhase::Update) | ECS::PhaseBit(ECS::SystemPhase::Sprite2D);
	}
	bool RunsDuringTimePause() const override { return true; }
	bool RunsDuringTimeRewind() const override { return true; }

	void Update(ECS::World& world, float dt) override;
	void DrawSprite2D(ECS::World& world) override;

private:
	struct Runtime;
	std::unique_ptr<Runtime> m_runtime;
};
} // namespace ECS

using sys_Puppet2D = ECS::sys_Puppet2D;

// プラグインを外す時に呼ぶ。GPU を待ってから、Rive（*.riv）の共有の描画を手放す。
void Puppet2D_ShutdownRive();
