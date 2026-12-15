#pragma once

#include <memory>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

// プレイヤーの表情を決めて、顔パーツへ当てる System。
//
// 表情の優先順（上ほど強い）:
//   ゲームオーバー(ぐるぐる目) > クリア(笑顔) > NodeGraph の「Player Face」指定
//   > 苦しい(日向で消えかけ・夜の闇) > 焦り(日向・影の端・夜が近い)
//   > ちょっとした反応（鍵を拾った=わくわく / 鍵を使った・チェックポイント=笑顔 / 壁にぶつかった=ぎゅっ / 影に戻った=ほっこり）
//   > 着地(><)
//   > ジャンプの上り(わくわく) / 長い落下(びっくり) / 滑空(ほっこり) > 放置(ほっこり) > 通常（まばたき）
//
// cmp_Player に cmp_PlayerFace が無ければ既定値で付ける（シーンの編集は不要）。
// 当て方は cmp_PlayerFace.h を参照（顔パーツの Material の UV offset をアトラスのセルへずらすだけ）。
//
// ゲームオーバー中・リトライの幕の間はゲームの Update 系が止まるので、毎フレーム必ず走る PreDraw で動かす。
namespace ECS
{
class sys_PlayerFace final : public ECS::ISystem
{
public:
	sys_PlayerFace();
	~sys_PlayerFace() override;

	ECS::SystemPhaseMask GetPhaseMask() const override
	{
		return ECS::PhaseBit(ECS::SystemPhase::PreDraw);
	}

	void PreDraw(ECS::World& world) override;

private:
	class Impl;
	std::unique_ptr<Impl> m_impl;
};
} // namespace ECS

using sys_PlayerFace = ECS::sys_PlayerFace;

void Register_sys_PlayerFace(HotReload::HostContext& host, HotReload::SceneContext& scene);
