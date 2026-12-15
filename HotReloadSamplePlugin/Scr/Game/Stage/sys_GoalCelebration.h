#pragma once

#include <string>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

// ゴール演出（カメラワーク・プレイヤーの跳躍と決めポーズ・パーティクル・STAGE CLEAR の文字）。
//
// NodeGraph の「Presentation.GoalCelebration」ノードが Start() し、ノードは duration 秒待ってから
// 後続（クリア記録 → ステージ選択へ戻る）へ進む。演出本体はこの System が毎フレーム進める。
//
// 時間の流れ（既定 3.8 秒）:
//   0.00  衝撃   : 白金の閃光と光の破裂、カメラが一瞬寄る（FOV パンチ）
//   0.14  跳躍   : ゴールの手前へ弧を描いて跳ぶ。軌跡にきらめき
//   0.86  着地   : 足元に輪と砂ぼこり、後光の柱、StageClear モーション、カメラの方を向く
//   1.00  文字   : 「STAGE CLEAR」が一文字ずつ押印されるように現れ、光が走る
//   ～終わり     : カメラは回り込みながら低い位置から寄っていき、紙吹雪と光の噴水が続く
//
// 着地の後は、喜びの小ジャンプを 2 回（左右へ 1 回転ずつ）、体を揺らし、奥の空に花火が上がり、体のまわりを光が螺旋に昇る。
//
// 続けて「棺桶に入る」（ゴールが棺桶の時だけ。既定 1.6 秒。ステージ遷移までのつなぎ。以下は 1.45 秒の時の時刻）:
//   +0.00  ふた : カメラの反対側を蝶番にしてふたが跳ね上がって弾み、中から光の柱と紫の魂が立ちのぼる。文字は消える
//   +0.18  跳ぶ : 屈んでから 2 回転しながら棺桶の上へ跳び、
//   +0.60  入る : きりもみで回りながら細く伸び、縮みながら中へ飛び込む
//   +0.84  閉じ : ふたが勢いよく閉まって一度跳ね返り、衝撃波・花火・紙吹雪。そのまま遷移へ
// ふたの動きは Asset/Model/MyGame/オブジェクト/棺桶/Coffin_LidOpen.gltf（Docs/tools/make_coffin_lid_open.py で作る）。
namespace GoalCelebration
{
	struct Params
	{
		float durationSeconds = 3.8f;
		// クリア演出の後、棺桶のふたが開いてプレイヤーが入る。ふたのアニメーションを取り込めない時は省く。
		bool enterCoffin = true;
		float coffinSeconds = 1.6f;
		// 最低限これだけは回り込む角度（度）。回り込みの向きは「ゴールを背にしたプレイヤーの斜め前」へ向かう側。
		float orbitDegrees = 70.0f;
		// 以下の距離・高さは「プレイヤーの身長 = 1」の単位。キャラの大きさが違うステージでも同じ構図になる。
		// 終わりのカメラ距離と、胸からのカメラ高さ（負なら胸より下 = 見上げる構図）。
		float endDistance = 2.3f;
		float endEyeHeight = -0.12f;
		// 跳躍の高さ。
		float hopHeight = 0.7f;
		// ゴール中心からどれだけ手前に着地するか（メートル）。
		float landDistance = 1.35f;
		bool showBanner = true;
		std::string title = "STAGE CLEAR";
		std::string fontPath = "Asset/Font/Kaisei_Opti/KaiseiOpti-Bold.ttf";
	};

	// player は必須。goal / camera は見つからなければ無効 Entity でよい（その部分の演出を省く）。
	bool Start(ECS::World& world, ECS::Entity player, ECS::Entity goal, ECS::Entity camera, const Params& params);
	bool IsActive();
	// 棺桶に入る場面（とその少し前から、入り終えて止めている間）か。
	// この間は体の位置・形をこの演出が決めるので、見た目だけの浮遊・揺れ（sys_MovementFeel）を止める。
	// 止めないと、浮かせた高さ・漂い・傾きが棺桶の中の体に足されて、体が棺桶からはみ出していた。
	bool HoldsPlayerBody();
	// Start した演出の全体の長さ（棺桶に入る時間を含む）。NodeGraph はこの秒数だけ待ってから遷移する。
	float TotalSeconds();
	void Stop();
}

namespace ECS
{
class sys_GoalCelebration final : public ECS::ISystem
{
public:
	ECS::SystemPhaseMask GetPhaseMask() const override
	{
		return ECS::PhaseBit(ECS::SystemPhase::Update) | ECS::PhaseBit(ECS::SystemPhase::Sprite2D);
	}

	// クリア演出中は時間操作の停止・巻き戻しの影響を受けずに進める。
	bool RunsDuringTimePause() const override { return true; }
	bool RunsDuringTimeRewind() const override { return true; }

	void Update(ECS::World& world, float dt) override;
	// 文字の手前のきらめき。
	void DrawSprite2D(ECS::World& world) override;
};
} // namespace ECS

// 旧コードとの互換名。HotReload の登録キーと公開APIを維持します。
using sys_GoalCelebration = ECS::sys_GoalCelebration;

// 「STAGE CLEAR」の後ろの暗い帯と金の線。文字（sys_RenderString2D）より先に描くため別の System にしている。
namespace ECS
{
class sys_GoalCelebrationBackdrop final : public ECS::ISystem
{
public:
	ECS::SystemPhaseMask GetPhaseMask() const override { return ECS::PhaseBit(ECS::SystemPhase::Sprite2D); }
	void DrawSprite2D(ECS::World& world) override;
};
} // namespace ECS

// 旧コードとの互換名。HotReload の登録キーと公開APIを維持します。
using sys_GoalCelebrationBackdrop = ECS::sys_GoalCelebrationBackdrop;


void Register_sys_GoalCelebration(HotReload::HostContext& host, HotReload::SceneContext& scene);
