#pragma once

#include <DirectXMath.h>

#include "Framework/ECS/ECSWorld.h"

namespace ECS { struct cmp_TimePhasePlatform; }

// 時の足場（cmp_TimePhasePlatform）の中央の矢印を、見る人へ向ける回転。
//
// 天面の矢印（時計の針）のローカル +X を、見る人から見て右へ向ける。
//   早送りモデル: 針はローカル +X → 常に「右向き」
//   巻き戻しモデル: 針はローカル -X → 常に「左向き」
// 回すのは中央の矢印と円（実行時の子 Entity の cmp_ModelRenderer::m_runtimeVisualPose）だけで、
// 床の本体の見た目と当たり判定は置いた向きのまま（sys_TimePhasePlatform を参照）。
//
// ファイル名に cmp_ / sys_ を付けていないのは、HotReload の登録一覧の自動生成に拾わせないため。
namespace TimePhasePlatformFacing
{
	// このフレームの「見る人」の位置。カメラとプレイヤーの両方を持ち、足場ごとの設定で選ぶ。
	struct Viewer
	{
		bool hasCamera = false;
		DirectX::XMFLOAT3 camera{};
		// カメラの右（ワールドの XZ、正規化済み）。この向きの線は画面上で必ず水平になる。
		bool hasCameraRight = false;
		DirectX::XMFLOAT2 cameraRightXZ{};
		bool hasPlayer = false;
		DirectX::XMFLOAT3 player{};
	};

	Viewer CollectViewer(ECS::World& world);

	// 目標の向きを決め、表示中の回転をそこへ寄せる。
	// appearedNow: 足場がこのフレームで現れた。向きを即座に見る人へ合わせる。
	// 乗れる間（m_holdFacingWhileSolid が ON）は向きを止める。
	void Advance(ECS::cmp_TimePhasePlatform& platform, const Math::Matrix& entityWorld, const Viewer& viewer,
		float step, bool appearedNow);

	// 表示中の回転（ワールドの Y 軸回り）。向けない設定なら単位行列。
	Math::Matrix CurrentRotation(const ECS::cmp_TimePhasePlatform& platform);
}
