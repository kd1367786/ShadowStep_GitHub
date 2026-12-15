#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>

#include "Framework/Runtime/GamePauseState.h"

// 「いま演出が画面を覆っているか」を、エフェクトやワールドに貼り付いたUIへ伝える窓口。
//
// 開始演出・リトライの幕・ポーズ・ゲームオーバーの文字は、Sprite2D の描画順では
// エフェクト（光の粒・ギミックのエフェクト・2Dの連番エフェクト）や木の時計、日なたの縁より先に描かれる。
// 描画順を入れ替えると、メニューの文字（sys_RenderString2D）との前後が崩れるので、
// 代わりに演出の間だけ、それらを薄くして消す。
//
// 開始演出とゲームオーバーは sys_GameHud が毎フレーム書く（どちらも sys_GameMenu.cpp の中で分かる）。
// ポーズとリトライの停止は GamePauseState::IsStopPaused() で見る。
namespace PresentationRuntime
{
	struct State
	{
		const void* world = nullptr;  // 書き込んだWorld。別のシーンの古い値を使わないために照合する
		bool introCovering = false;   // 開始演出・リトライの幕が出ている
		bool gameOver = false;        // ゲームオーバーの演出中
		// 開始演出・リトライの幕（sys_StageIntro が毎フレーム直接書く）。
		// sys_GameHud の知らせは新しいシーンで最初に動くまで届かないので、読み込み直した直後に
		// 幕の上へ日なたの縁などが一瞬で出ていた。幕を出している本人からも知らせる。
		const void* introWorld = nullptr;
		bool introActive = false;

		float alpha = 1.0f;           // なめらかにした表示の割合
		float timeScale = 1.0f;       // なめらかにした粒の時間の進み（ゲームを止めている間は 0 へ）
		bool evaluated = false;
		std::chrono::steady_clock::time_point lastEval{};
	};

	inline State& MutableState()
	{
		static State state;
		return state;
	}

	inline void Publish(const void* world, bool introCovering, bool gameOver)
	{
		State& s = MutableState();
		s.world = world;
		s.introCovering = introCovering;
		s.gameOver = gameOver;
	}

	// ゲームオーバーの最後の暗転の濃さ（sys_GameHud が描く時に書く。0..1）。
	// HUD より後に描く画面の演出（GameFeel の縁・閃光、日なたの縁）も、これに合わせて消す。
	// 以前は HUD が真っ黒にした上へ GameFeel の暗い赤の縁が残り、「暗い赤のまま止まった画面」から
	// 読み込みで本編を隠した瞬間に急に真っ黒へ切り替わっていた。
	struct ScreenBlackState { const void* world = nullptr; float value = 0.0f; };
	inline ScreenBlackState& MutableScreenBlack()
	{
		static ScreenBlackState state;
		return state;
	}
	inline void PublishScreenBlack(const void* world, float value)
	{
		ScreenBlackState& s = MutableScreenBlack();
		s.world = world;
		s.value = std::clamp(std::isfinite(value) ? value : 0.0f, 0.0f, 1.0f);
	}
	// world で描いている演出に掛ける残りの割合（1 = そのまま、0 = 暗転に隠れて見えない）。
	inline float ScreenBlackKeep(const void* world)
	{
		const ScreenBlackState& s = MutableScreenBlack();
		return (world != nullptr && s.world == world) ? 1.0f - s.value : 1.0f;
	}

	// タイトルの「始まりの黒」（sys_TitleMenu が毎フレーム書く。0..1）。
	// 2D の黒い板を半透明で重ねると、トーンマップ前のリニア HDR に掛け算することになり、
	// 強く光る草の照り返しだけが黒の中に先に浮いて見えていた。
	// sys_TitleDiorama がこれを 3D の暗転（SceneGradeOverride.fade: 画面の明るさに合わせて暗くする）として掛け、
	// 掛けている間（IsTitleIntroSceneFadeActive）は sys_TitleMenu は黒い板を描かない。
	struct TitleIntroBlackState { const void* world = nullptr; float value = 0.0f; const void* sceneFadeWorld = nullptr; };
	inline TitleIntroBlackState& MutableTitleIntroBlack()
	{
		static TitleIntroBlackState state;
		return state;
	}
	inline void PublishTitleIntroBlack(const void* world, float value)
	{
		TitleIntroBlackState& s = MutableTitleIntroBlack();
		s.world = world;
		s.value = std::clamp(std::isfinite(value) ? value : 0.0f, 0.0f, 1.0f);
	}
	inline float TitleIntroBlack(const void* world)
	{
		const TitleIntroBlackState& s = MutableTitleIntroBlack();
		return (world != nullptr && s.world == world) ? s.value : 0.0f;
	}
	// sys_TitleDiorama が world の 3D に「始まりの黒」を掛けているか（nullptr で取り下げ）。
	inline void PublishTitleIntroSceneFade(const void* world)
	{
		MutableTitleIntroBlack().sceneFadeWorld = world;
	}
	inline bool IsTitleIntroSceneFadeActive(const void* world)
	{
		return world != nullptr && MutableTitleIntroBlack().sceneFadeWorld == world;
	}

	inline void PublishIntroCovering(const void* world, bool covering)
	{
		State& s = MutableState();
		s.introWorld = world;
		s.introActive = covering;
	}

	// 演出が画面を覆っているか（なめらかにする前の値）。
	inline bool IsCovering(const void* world)
	{
		const State& s = MutableState();
		const bool published = world != nullptr && s.world == world && (s.introCovering || s.gameOver);
		const bool intro = world != nullptr && s.introWorld == world && s.introActive;
		return published || intro || GamePauseState::IsStopPaused();
	}

	// 表示の割合と時間の進みを、実時間でなめらかに追う。同じフレームに何度呼んでも同じ値になる。
	//
	// 以前は、ゲームを止めた瞬間（リトライの幕・ポーズ）に粒が dt = 0 でぴたりと止まり、
	// その止まった絵が 0.2 秒ほどで消えていた（静止 → いきなり消える）。
	// 再開時も、止まった姿のまま現れてから急に動き出していた。
	// いまは、
	//  - 消える: 粒は動き続けたまま薄れ、薄れきる頃にゆっくり止まる。
	//  - 現れる: 先に動き出し、動きが戻ってくるのに合わせて濃くなる。
	inline void Evaluate(const void* world)
	{
		State& s = MutableState();
		const auto now = std::chrono::steady_clock::now();
		float dt = s.evaluated ? std::chrono::duration<float>(now - s.lastEval).count() : 1.0f;
		if (!std::isfinite(dt) || dt < 0.0f) dt = 0.0f;
		dt = (std::min)(dt, 0.1f);
		s.lastEval = now;
		s.evaluated = true;

		const bool covering = IsCovering(world);
		// 消える時は約0.6秒、戻る時は約1秒かけて変える。
		const float rate = covering ? 5.0f : 3.0f;
		const float target = covering ? 0.0f : 1.0f;
		s.alpha += (target - s.alpha) * (1.0f - std::exp(-rate * dt));
		if (std::fabs(target - s.alpha) < 0.002f) s.alpha = target;

		// 時間の進みはゲームを止めている間だけ 0 へ寄せる（ゲームオーバーの文字が出ている間など、
		// ゲームが動いている演出中は止めない）。止まる時は薄れるより遅く、動き出す時は濃くなるより速く。
		const bool stopped = GamePauseState::IsStopPaused();
		const float timeRate = stopped ? 1.8f : 5.0f;
		const float timeTarget = stopped ? 0.0f : 1.0f;
		s.timeScale += (timeTarget - s.timeScale) * (1.0f - std::exp(-timeRate * dt));
		if (std::fabs(timeTarget - s.timeScale) < 0.002f) s.timeScale = timeTarget;
	}

	// エフェクト・ワールドのUIへ掛ける表示の割合（1 = いつも通り、0 = 消す）。
	inline float GameplayFxAlpha(const void* world)
	{
		Evaluate(world);
		return std::clamp(MutableState().alpha, 0.0f, 1.0f);
	}

	// 粒の時間の進み（1 = いつも通り、0 = 止める）。粒の dt へ掛ける。
	inline float GameplayFxTimeScale(const void* world)
	{
		Evaluate(world);
		return std::clamp(MutableState().timeScale, 0.0f, 1.0f);
	}
}
