#pragma once

#include <chrono>
#include <cstdint>

// ステージ開始演出（sys_StageIntro）からプレイヤーの見た目演出（sys_PlayerDissolve）へ渡す窓口。
//
// 周回カメラ・アイリス・リトライの幕は sys_GameMenu.cpp の中だけで管理されているので、
// 「いまプレイヤーを隠しておく場面か」と「リトライからの開始か」だけをここへ書き出す。
// プレイヤー側は幕の段取りを知らなくても、隠す → 現れる の切り替わりだけ見ればよい。
namespace PlayerPresentationRuntime
{
	struct IntroState
	{
		// 書き込んだWorldとシーン。別のシーンの古い値をプレイヤーへ当てないために照合する。
		const void* world = nullptr;
		uint64_t sceneSerial = 0;
		// ステージ開始演出が動いているか。ステージ以外のシーンやEdit中は false。
		bool active = false;
		// 幕の向こうにいる間はプレイヤーを隠す。false になった瞬間から現れ始める。
		bool hidePlayer = false;
		// ゲームオーバーからの読み込み直し（リトライ）での開始か。
		bool retry = false;
		std::chrono::steady_clock::time_point stamp{};
	};

	inline IntroState& MutableIntroState()
	{
		static IntroState state;
		return state;
	}

	inline void PublishIntro(const void* world, uint64_t sceneSerial, bool active, bool hidePlayer, bool retry)
	{
		IntroState& s = MutableIntroState();
		s.world = world;
		s.sceneSerial = sceneSerial;
		s.active = active;
		s.hidePlayer = active && hidePlayer;
		s.retry = retry;
		s.stamp = std::chrono::steady_clock::now();
	}

	// 指定のWorld・シーンに向けた新しい値だけを返す。古い値や別シーンの値は「演出なし」として扱う。
	inline IntroState ReadIntro(const void* world, uint64_t sceneSerial)
	{
		// sys_StageIntro が止まって書き込みが途絶えた時に、隠したままにならないための猶予。
		constexpr float kStaleSeconds = 0.5f;
		const IntroState& s = MutableIntroState();
		const float age = std::chrono::duration<float>(std::chrono::steady_clock::now() - s.stamp).count();
		if (s.world != world || s.sceneSerial != sceneSerial || age > kStaleSeconds) return IntroState{};
		return s;
	}
}
