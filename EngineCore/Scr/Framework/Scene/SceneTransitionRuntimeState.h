#pragma once

#include "Framework/Core/EngineCoreAPI.h"

// シーン遷移演出用の共有状態。
// tra_*.json / lod_*.json 内の ECS / Object / Node が、現在の遷移フェーズや進行度を参照するために使う。
// 描画・更新の主導権は SceneManager 側に置き、演出側はこの値を読むだけにする。
enum class SceneTransitionRuntimePhase
{
	None = 0,
	FadeOut = 1,
	Loading = 2,
	Switching = 3,
	FadeIn = 4,
};

struct ENGINECORE_API SceneTransitionRuntimeSnapshot
{
	SceneTransitionRuntimePhase phase = SceneTransitionRuntimePhase::None;
	bool active = false;

	// 0.0 -> 1.0 のフェーズ内進行度。
	// FadeOut は 0->1、FadeIn も 0->1。
	float phaseT = 0.0f;

	// 画面を覆う量。従来の暗転alpha相当。
	// FadeOut/Loading/Switching は 1 に近く、FadeIn は 1->0。
	float coverAlpha = 0.0f;

	// ロード進行度 0.0 -> 1.0。
	float loadingProgress = 0.0f;

	// true の場合、tra/lod は独立ステージとして描かれ、本編Sceneは背面に描かれない。
	bool isolatedStage = false;

	// 現在 active なJSONが flw / tra / lod のどれかの目安。
	bool usingFlowScene = false;
	bool usingTransitionScene = false;
	bool usingLoadingScene = false;

	// true の場合、SceneTransition.FadeOutAdvance / LoadingAdvance ノードが来るまで
	// 次フェーズへ進まない。演出側が「今切り替える」を決めるための状態。
	bool awaitingFadeOutSignal = false;
	bool awaitingLoadingSignal = false;

	// true の場合、SceneTransition.Finish ノードなどから SignalTransitionFinish() が来るまで
	// 遷移演出Worldを破棄しない。ロード後に新Sceneへ抜ける演出を途中で消さないための状態。
	bool awaitingFinishSignal = false;

	// true の場合、FadeIn に入ったが新Sceneの準備（地形・草の配置など）がまだ終わらず、
	// 幕を閉じたまま待っている。ロード画面はこの間も「NOW LOADING」を出し続ける。
	bool fadeInHolding = false;
};

class ENGINECORE_API SceneTransitionRuntimeState
{
public:
	static SceneTransitionRuntimeSnapshot Get();
	static bool IsActive();

	// SceneManager専用。
	static void Set(const SceneTransitionRuntimeSnapshot& snapshot);
	static void Clear();
};
