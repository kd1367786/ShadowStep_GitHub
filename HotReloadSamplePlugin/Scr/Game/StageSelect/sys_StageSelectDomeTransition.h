#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Scr/Game/StageSelect/cmp_StageSelectDomeTransition.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
class sys_StageSelectDomeTransition final : public ECS::ISystem
{
public:
	ECS::SystemPhaseMask GetPhaseMask() const override
	{
		// TransformHierarchySystem(order 0)より前にドームのlocal TRSを書き換える。
		// ExportToEditorは覆いとステージビュー画面の描画に使う。
		return ECS::PhaseBit(ECS::SystemPhase::Update) | ECS::PhaseBit(ECS::SystemPhase::ExportToEditor);
	}

	// 遷移演出はゲーム内時間の外側で進める。
	// 時間を遅くしている最中や巻き戻し中に決定しても、拡大とロード画面は実時間で流れる。
	bool RunsDuringTimePause() const override { return true; }
	bool RunsDuringTimeRewind() const override { return true; }

	void Update(ECS::World& world, float dt) override;
	void ExportToEditor(ECS::World& world) override;
};
} // namespace ECS

// 旧コードとの互換名。HotReload の登録キーと公開APIを維持します。
using sys_StageSelectDomeTransition = ECS::sys_StageSelectDomeTransition;

// 決定演出の絵を張る（Sprite2D）。背景・水晶・HUDより上に重ねたいので、描く順番の遅い別Systemにしてある。
namespace ECS
{
class sys_StageSelectDomeTakeover final : public ECS::ISystem
{
public:
	ECS::SystemPhaseMask GetPhaseMask() const override { return ECS::PhaseBit(ECS::SystemPhase::Sprite2D); }
	bool RunsDuringTimePause() const override { return true; }
	bool RunsDuringTimeRewind() const override { return true; }
	void DrawSprite2D(ECS::World& world) override;
};
} // namespace ECS

// 旧コードとの互換名。HotReload の登録キーと公開APIを維持します。
using sys_StageSelectDomeTakeover = ECS::sys_StageSelectDomeTakeover;

void Register_sys_StageSelectDomeTransition(HotReload::HostContext& host, HotReload::SceneContext& scene);
