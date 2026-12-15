#pragma once

#include <memory>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

// プレイヤーのステージ開始・ゲームオーバー・リトライを、ディゾルブ（cmp_ModelDissolve）で見せる System。
//
//   ステージ開始 : sys_StageIntro が周回カメラ・アイリスの間は隠し、アイリスが開くと光の中から現れる。
//   ゲームオーバー: 倒れるモーションを少し見せてから、焼けるように崩れて消える（夜の闇なら闇の色）。
//   リトライ    : 巻き戻しの幕が割れ始めると、消えた時と同じ並びを逆にたどって体が戻る。
//
// cmp_Player に cmp_ModelDissolve が無ければ既定値で付ける。見た目と時間はそのInspectorで変えられる。
//
// リトライの幕やゲームオーバー中はゲームの Update 系が止まるので、毎フレーム必ず走る PreDraw で実時間を進める。
// 描画そのものは sys_RenderTransform が cmp_ModelDissolve を見て行う。
namespace ECS
{
class sys_PlayerDissolve final : public ECS::ISystem
{
public:
	sys_PlayerDissolve();
	~sys_PlayerDissolve() override;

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

// 旧コードとの互換名。HotReload の登録キーと公開APIを維持します。
using sys_PlayerDissolve = ECS::sys_PlayerDissolve;

void Register_sys_PlayerDissolve(HotReload::HostContext& host, HotReload::SceneContext& scene);
