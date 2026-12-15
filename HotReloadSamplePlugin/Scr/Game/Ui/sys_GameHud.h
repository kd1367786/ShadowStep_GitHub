#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

// ゲーム中の HUD。Stage で、開始演出が終わって操作できる間だけ出す（ポーズ・クリア演出中は隠す）。
// 左上: ステージ名と、影の中か日なたか・消えるまでのゲージ。右上: 時刻と1日の中の位置（夜の危険で赤くなる）・鍵の数。
// 左中: チェックポイントに着いた知らせ。右下: 操作説明（始まってしばらく出し、その後は「ポーズ」だけ残す）。
namespace ECS
{
class sys_GameHud final : public ECS::ISystem
{
public:
	ECS::SystemPhaseMask GetPhaseMask() const override
	{
		return ECS::PhaseBit(ECS::SystemPhase::Update) | ECS::PhaseBit(ECS::SystemPhase::Sprite2D);
	}
	bool RunsDuringTimePause() const override { return true; }
	bool RunsDuringTimeRewind() const override { return true; }

	void Update(ECS::World& world, float dt) override;
	void DrawSprite2D(ECS::World& world) override;
};
} // namespace ECS

// 既存の System 参照と HotReload の登録キーを維持するための互換名。
using sys_GameHud = ECS::sys_GameHud;
