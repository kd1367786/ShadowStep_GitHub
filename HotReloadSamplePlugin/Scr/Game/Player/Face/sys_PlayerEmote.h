#pragma once

#include <memory>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

// プレイヤーの頭のまわりに出す 2D のエフェクト（汗・怒りマーク・キラキラ・Z・鼻ちょうちん）。
//
// 顔の絵（表情アトラス）には目・眉・口・ほっぺだけを描き、こうした記号は顔の外に 2D で重ねる。
// 絵はステージセレクトのゴーストと同じ PersonaGhostFxShader（縁取り付きの 2D の粒）で描く。
//
// 出す位置は、モデルの顔パーツの「鼻」「こめかみ」の頂点（PlayerFaceAtlas::kNoseUv / kTempleUv）を
// 今のポーズで画面へ写した所。頭が傾いても、カメラが回っても顔について行く。
//
//   焦り       : こめかみから汗がしたたる
//   苦しい     : 両側から汗が速く出る
//   ぷんぷん   : こめかみで怒りマークが脈打つ
//   すやすや   : Z が昇り、鼻から鼻ちょうちん（寝息でふくらみ・しぼみ、ときどきはじける）
//   笑顔になった瞬間（クリア・鍵を使った・チェックポイント）/ 鍵を拾った瞬間: キラキラがはじける
//
// どの表情かは cmp_PlayerFace（sys_PlayerFace が決めた m_current）を見る。
namespace ECS
{
class sys_PlayerEmote final : public ECS::ISystem
{
public:
	sys_PlayerEmote();
	~sys_PlayerEmote() override;

	ECS::SystemPhaseMask GetPhaseMask() const override
	{
		return ECS::PhaseBit(ECS::SystemPhase::Sprite2D);
	}

	void DrawSprite2D(ECS::World& world) override;

private:
	class Impl;
	std::unique_ptr<Impl> m_impl;
};
} // namespace ECS

using sys_PlayerEmote = ECS::sys_PlayerEmote;

void Register_sys_PlayerEmote(HotReload::HostContext& host, HotReload::SceneContext& scene);
