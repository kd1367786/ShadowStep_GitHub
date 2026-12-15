#pragma once

#include <string>
#include <vector>

#include "Framework/ECS/ECSWorld.h"
#include "Scr/Game/Gimmick/KeyChainShared.h"

// 解放ゾーン（cmp_ChainUnlockZone）の判定と地面の円。
// ゾーンを置いていない鎖には、同じ処理で「自動の解除スポット」（鎖の手前の緑の円）を出す。
//
// sys_KeyChain から 鍵 → ゾーン → 鎖 の順で呼ばれる。System を別に立てないのは、
// 「拾った鍵」「外れた鎖の連動グループ」を同じフレームのうちに受け渡すため。
// ファイル名に cmp_ / sys_ を付けていないのは、HotReload の登録一覧の自動生成に拾わせないため。
namespace ChainUnlockZoneLogic
{
	// ゾーンの対象の鎖を引き直し、各鎖の m_runtimeUnlockZoneCount を数え直す。
	// 対象の鎖と同じ連動グループの鎖もゾーン任せにする（片方だけ近づいて外れないように）。
	// 最後に、ゾーンの無い鎖のうち自動の解除スポットを出す鎖を決める。
	void CountZonesPerChain(ECS::World& world);

	// 円に入ったかを見て、合う鍵があれば鍵を鎖へ飛ばし、少し後で鎖を外す。
	// 外した鎖の連動グループは unlockedGroups へ積む（sys_KeyChain がまとめて外す）。
	void UpdateZones(ECS::World& world, const std::vector<KeyChainShared::PlayerRef>& players,
		std::vector<std::string>& unlockedGroups, float step);

	// 見えているゾーン（自動の解除スポットを含む）を地面の円（RuntimeGroundIndicators::Kind::UnlockZone）として積む。
	void PushGroundIndicators(ECS::World& world);

	// Edit 中: Play で進んだ状態を戻し、円のアニメーションだけ進める。
	void ResetForEdit(ECS::World& world, float step);
}
