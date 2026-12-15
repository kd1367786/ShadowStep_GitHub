#pragma once

#include <cstdint>

namespace ECS { class World; }

// チュートリアル（sys_TutorialHud）から案内役（sys_TutorialNavigator）へ渡す、今の様子。
// sys_TutorialHud が毎フレーム書き、sys_TutorialNavigator が読んで、しゃべる・喜ぶ・指さす・慌てるを決める。
struct TutorialNavigatorCue
{
	ECS::World* world = nullptr;
	uint64_t sceneSerial = 0;
	bool active = false;        // チュートリアルのシーンにいる
	bool visible = false;       // 説明を出している（開始演出の後・ポーズ画面でない・エディタ編集中でない）
	int step = 0;               // 今表示している段階
	bool complete = false;      // 「チュートリアル完了！」の段階
	float stepTime = 0.0f;      // 段階に入ってからの秒
	float doneTime = -1.0f;     // 「OK!」からの秒（< 0 でまだ）
	float progress = 0.0f;      // 段階の進み具合 0..1
	int bodyChars = 0;          // 説明文の文字数（しゃべる長さの目安）
	bool hasMarker = false;     // 行き先の印を出している
	float markerX = 0.0f;       // 行き先の印の位置（HUD 座標: 1920x1080 基準・中心原点・+Y が上）
	float markerY = 0.0f;
	float gauge = 0.0f;         // 消滅ゲージ 0..1
	bool inShadow = true;
};

TutorialNavigatorCue& GetTutorialNavigatorCue();
