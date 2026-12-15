#pragma once

#include <SimpleMath.h>

namespace ECS { struct cmp_PlayerCamera; }

// プレイヤーカメラの追従点（足元の位置）を決める。3Dアクションの定番の付き方（マリオのカメラが手本）。
//
//   横（XZ）: 動いた距離に合わせて付く点（m_followMoveLagDistance だけ遅れる）へ、
//              短いばね（m_followSettleTime）で寄る。動き出しは少し遅れ、止まる時は短く減速して止まる。
//              置いていかれる距離に上限あり。
//   縦（Y）  : 接地中は足元の高さへ寄せる。
//              ジャンプ中は踏み切った地面の高さに留まり、着地して少し間を置いてから新しい高さへ合わせる。
//              ただし上へ跳びすぎた / 下へ落ちた時は、範囲を超えた分だけ素早く付いていく。
//
// 止まった後にカメラが長く流れ続けることがなく、ジャンプのたびに画面が上下に揺れることもない。
// 結果は TpsCameraRuntime::UpdateOneTpsCamera の targetPositionOverride として渡す。
// ファイル名に cmp_ / sys_ を付けていないのは、HotReload の登録一覧の自動生成に拾わせないため。
namespace PlayerCameraFollow
{
	// 次の Update で、プレイヤーの位置へ即座に合わせ直す。
	void Reset(ECS::cmp_PlayerCamera& camera);

	// このフレームの追従点を返す。playerFeet はプレイヤーの足元（Transform の位置）。
	DirectX::SimpleMath::Vector3 Update(ECS::cmp_PlayerCamera& camera,
		const DirectX::SimpleMath::Vector3& playerFeet, bool grounded, float dt);
}
