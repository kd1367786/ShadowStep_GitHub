#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

// ステージのまわりの宇宙に漂うもの（立体）。空のシェーダーで描く天体より手前にあり、
// カメラが動くと手前ほど速く流れる（視差）ので、背景に奥行きと動きが出る。
//
//   岩塊の帯   : ステージを遠巻きに、ゆっくり公転しながら自転する岩。いくつかは紫や水色に光る結晶付き
//   浮島       : さらに遠くに浮かぶ、上が草色の小島。ゆっくり上下する
//   流れる破片 : 小さな岩の群れが、ステージの横をまっすぐ横切っていく
//
// 時間操作に合わせて動く（停止で止まり、早送りで速く、巻き戻しで逆に流れる）。
// モデルは Docs/tools/make_space_rocks.py で作る。ステージの Play 中だけ出し、Edit へ戻ると消す。
namespace ECS
{
class sys_SpaceDrift final : public ECS::ISystem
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
using sys_SpaceDrift = ECS::sys_SpaceDrift;

void Register_sys_SpaceDrift(HotReload::HostContext& host, HotReload::SceneContext& scene);
