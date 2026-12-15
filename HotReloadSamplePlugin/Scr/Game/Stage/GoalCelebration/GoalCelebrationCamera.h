#pragma once

// 演出カメラ：体の大きさ・遮蔽判定・ショット計画と画角合わせ。

#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationCommon.h"

namespace GoalCelebrationRuntime
{
	void ResolveBody(ECS::World& world, ECS::Entity player, float& outFeetOffset, float& outHeight);


	// モデルの境界をワールドへ移した箱。無ければ false。
	bool ResolveModelBox(ECS::World& world, ECS::Entity e, Vec3& outMin, Vec3& outMax);


	// 回転を含んだモデルの箱。軸に沿った箱（ResolveModelBox）は、斜めに置いた棺では
	// 実際より大きな正方形になり、着地点・視線・光の輪がステージごとにばらばらになっていた。
	struct GoalObb
	{
		Math::Matrix world{};
		Math::Matrix inv{};
		Vec3 lmin{};
		Vec3 lmax{};
		Vec3 halfWorld{};   // 各軸の実寸の半分（x = 幅, y = 高さ, z = 長さ）
		Vec3 baseCenter{};  // 底面の中心（ワールド）
		float yaw = 0.0f;   // 棺の長い向き（+Z）の方位
	};


	bool ResolveModelObb(ECS::World& world, ECS::Entity e, GoalObb& out);


	// 水平の半直線 origin + dir*t が箱の外へ出る t（origin が外なら 0）。
	float ExitDistanceXZ(const Vec3& origin, const Vec3& dir, const Vec3& bmin, const Vec3& bmax);


	// at の真下の地面の高さを探す。空中でゴールに触れても、着地は地面の上にする。
	bool FindGroundY(const Vec3& at, float up, float down, float& outY);


	Vec3 CameraEyeAt(const Runtime& s, float u, float t);


	// カメラ自体が壁・床・天井にめり込まないよう、見る点から目の位置へ球を飛ばし、当たる手前で止める。
	// 回り込みの途中や、持ち上げ・寄せの追従が遅れたフレームに、カメラが壁の中へ入って
	// 壁の裏側や床下を映し、プレイヤーが見切れていた。最後に必ずこれを通す。
	//
	// 動くギミックには当てない。動く壁が視線を横切るたびに、当たる・当たらないがフレームごとに入れ替わり、
	// カメラが寄ったり戻ったりして小刻みに揺れていた。当たった物が動く物なら、それを無視して先を調べ直す。
	Vec3 ClampEyeToClear(const Runtime& s, const Vec3& look, const Vec3& eye);


	// 点がゴールの箱の真上・中にあるか（回転を含む）。
	bool InsideGoalXZ(const Runtime& s, const Vec3& p);


	// 補間の途中でカメラが棺に入りそうな時は、棺の上へ逃がす。
	Vec3 KeepEyeOutOfGoal(const Runtime& s, Vec3 eye);


	// カメラがプレイヤーの体（feet から上へ身長ぶん）に近すぎる時は、体の外へ押し出す。
	// ゲームカメラが体のすぐそばにあった時、回り込みの始めに体へめり込んでいた。
	// awayHint は真上・真下にいる時に押し出す向き（行き先の方向など）。
	Vec3 KeepEyeAwayFromBody(const Runtime& s, const Vec3& feet, const Vec3& eye, const Vec3& awayHint);


	// 着地点のまわりにある、当たり判定の無い飾りのモデルの箱を集める。
	// 地面・大きな壁（当たり判定がある）・ゴール・プレイヤー・演出の粒は除く。
	void CollectDecorBoxes(ECS::World& world, Runtime& s);


	// 着地したプレイヤーの胸と頭の両方が見える位置か。
	bool SeesLandedPlayer(const Runtime& s, const Vec3& eye);


	// ---------------- 固定ショット ----------------
	// 画面の縦の範囲（NDC、上が +1）。上下の黒帯と「STAGE CLEAR」の帯を避ける。
	constexpr float kPoseBandLo = -0.16f; // 帯の上端より上

	constexpr float kPoseBandHi = 0.74f;  // 上の黒帯より下

	constexpr float kCoffinBandLo = -0.70f;

	constexpr float kCoffinBandHi = 0.72f;


	// eye から、点がすべて画面の縦 [lo, hi]・横 ±0.86 に入る、いちばん狭い画角と見る点を求める。
	// 点の真ん中を帯の真ん中へ置くよう、視線を上下へ傾ける。
	float FitShot(const Vec3& eye, const Vec3& centroid, const Vec3* pts, int n, float lo, float hi, Vec3& outLook);


	// 回り込むように補間する（見る点のまわりの方位・水平距離・高さを別々に補間）。
	// まっすぐ結ぶと、ゲームカメラの位置から構図の位置へ移る途中で壁や地面を通りやすい。
	Vec3 OrbitLerp(const Vec3& from, const Vec3& to, const Vec3& pivot, float u);


	// 決めた点がすべて見え、壁や地面にめり込まない位置を、好みの向き・高さ・距離の近くから探す。
	// needsGoalClear[i] が true の点は、ゴールの箱に隠れても「見えない」とする（プレイヤーの体）。
	void ChooseShot(const Runtime& s, const Vec3* pts, const bool* needsGoalClear, int n,
		float prefAz, float prefElevDeg, float baseDist, float lo, float hi,
		Vec3& outEye, Vec3& outLook, float& outFov);

}
