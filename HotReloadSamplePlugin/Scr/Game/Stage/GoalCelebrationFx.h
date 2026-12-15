#pragma once

#include <DirectXMath.h>

// ゴール演出のパーティクル窓口。実体は sys_GimmickFx.cpp（同じ2D粒子の絵柄で描く）。
// 呼んだフレームの sys_GimmickFx::PreDraw でまとめて発生させる。
namespace GoalCelebrationFx
{
	// ゴールに触れた瞬間。胸の高さで白金に弾ける。
	void RequestImpact(const DirectX::XMFLOAT3& at);
	// ジャンプ中の軌跡。毎フレーム呼んでよい（内部で間引く）。
	void RequestTrail(const DirectX::XMFLOAT3& at);
	// 着地。足元に輪と砂ぼこり、胸の高さに後光の柱。
	void RequestLanding(const DirectX::XMFLOAT3& ground, const DirectX::XMFLOAT3& chest);
	// 紙吹雪と光の噴水を出し続けるか。center は足元。
	void SetShower(bool active, const DirectX::XMFLOAT3& center);
	// 締めのきらめき。feet は足元。
	void RequestFinale(const DirectX::XMFLOAT3& feet);
	// 残っている依頼と噴水を止める（シーン切替・演出の中断時）。
	void Clear();
}
