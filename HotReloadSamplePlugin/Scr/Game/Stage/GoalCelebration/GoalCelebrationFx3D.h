#pragma once

// ゴール演出の3Dエフェクト（発光メッシュの破片・光輪・花火とポイントライト）。

#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationCommon.h"

namespace Fx3D { using namespace GoalCelebrationRuntime; }

namespace Fx3D
{
	enum Shape { kShard = 0, kOrb, kRing, kStreak, kShapeCount };

	enum Tint { kGold = 0, kViolet, kWhite, kTintCount };


	struct Piece
	{
		ECS::Entity entity{};
		int shape = 0;
		int tint = 0;
		bool busy = false;
		bool hidden = false;   // 常駐の粒を一時的に隠す（ゴールが非表示の間など）
		Vec3 pos{};
		Vec3 vel{};
		float gravity = 0.0f;
		float drag = 0.0f;
		float age = 0.0f;
		float life = 1.0f;
		float delay = 0.0f;
		Vec3 size0{ 1.0f, 1.0f, 1.0f };
		Vec3 size1{ 0.0f, 0.0f, 0.0f };
		float growIn = 0.08f;  // 出てくる時に大きくなる秒数
		float holdFrac = 0.3f; // 寿命のこの割合までは size0 のまま、その後 size1 へ
		bool expand = false;   // 輪: 寿命全体で size0 → size1 へ広がる（最後は地面へ沈む）
		Vec3 rot{};            // pitch, yaw, roll
		Vec3 spin{};
		// 中心のまわりを回る
		bool orbit = false;
		ECS::Entity follow{};
		Vec3 center{};
		float radius = 1.0f;
		float angle = 0.0f;
		float angSpeed = 0.0f;
		float height = 0.0f;
		float bobAmp = 0.0f;
		float bobFreq = 0.0f;
		float bobPhase = 0.0f;
	};


	float Rand(float lo, float hi);


	Piece* Spawn(ECS::World& world, int shape, int tint);


	void Flash(ECS::World& world, const Vec3& at, int tint, float peak, float range, float attack, float hold, float decay, float delay = 0.0f);


	// ステージの始めに、全部の形と色のモデルを一つずつ読み込んでおく（ゴールした瞬間に読み込みで止まらないように）。
	void Warmup(ECS::World& world);


	// その場に残って縮んで消える光の玉（跳躍の軌跡）。
	void Pearl(ECS::World& world, const Vec3& at, int tint, float size, float life);


	// 立ちのぼる光の筋。
	void Streak(ECS::World& world, const Vec3& at, int tint, float length, float width, float speed, float life);


	// 中心（または follow の足元）のまわりを回り続ける粒。life を長くすれば常駐する。
	Piece* Orbiter(ECS::World& world, int shape, int tint, ECS::Entity follow, const Vec3& center, float radius, float angle,
		float angSpeed, float height, float bobAmp, float size, float life);


	// ---------------- 毎フレーム ----------------
	void Update(ECS::World& world, float dt);


	// 常駐の粒（ゴールのまわりの結晶など）の表示を切り替え、中心を動かす。
	Piece* At(int index);


	int IndexOf(const Piece* piece);


	// Play をやめた時: 作った Entity をすべて消す（Edit のシーンに残さない）。
	void DestroyAll(ECS::World& world);


	// ================= 演出ごとの組み合わせ =================
	// ゴールに触れた瞬間: 白金の閃光（本物の光）と、四方へ散る光の結晶。
	void Impact(ECS::World& world, const Vec3& chest, float H);


	// 着地: 地面を走る 2 重の光の輪、上へ舞う結晶、足元を照らす光。
	void Landing(ECS::World& world, const Vec3& feet, float H);


	// 喜びの小ジャンプの着地: 小さな光の輪と、数粒の結晶。
	void JoyBounce(ECS::World& world, const Vec3& feet, float H);


	// 奥の空の花火: 光の玉が球状に開いて垂れ、色の光が辺りを照らす。
	void Firework(ECS::World& world, const Vec3& at, int tint, float H);


	// ゴールから空へ立ちのぼる光の柱: 金の柱と白い芯、足元の輪、螺旋を描いて昇る光の玉。
	void Pillar(ECS::World& world, const Vec3& base, float H, float life);


	// 決めポーズの間、体のまわりでときどき瞬く結晶。毎フレーム呼んでよい（timer で間引く）。
	void Twinkle(ECS::World& world, const Vec3& chest, float H, float dt, float& timer);


	// 決めポーズの締め: 足元から冠のように噴き上がる光の玉と、広がる 2 重の輪。
	void Finale(ECS::World& world, const Vec3& feet, float H);


	// 体のまわりを静かに回る光の玉（決めポーズの間の光輪）。
	void Halo(ECS::World& world, ECS::Entity player, float H, float feetOffset, float life);


	// ふたが開いた瞬間: 中から紫の光があふれ（本物の光が棺桶の中を照らし続ける）、結晶が噴き上がる。
	void CoffinOpen(ECS::World& world, const Vec3& top, float radius, float H, float glowSeconds);


	// 開いている間: 口から光の筋がすっと立ちのぼり、紫の魂（光の玉）がゆっくり昇る。
	void CoffinRise(ECS::World& world, const Vec3& top, float radius, float H, float dt, float& streakTimer, float& soulTimer);


	// ふたが閉まった: 地面を走る大きな衝撃の輪、横へ散る結晶、金の閃光、高い所で花火。
	void CoffinClose(ECS::World& world, const Vec3& top, const Vec3& ground, float radius, float H);

}
