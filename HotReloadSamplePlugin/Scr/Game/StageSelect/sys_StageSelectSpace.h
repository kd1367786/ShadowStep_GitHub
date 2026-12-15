#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

// ステージセレクト（水晶ドーム）の後ろの宇宙を、選んでいるステージに合わせて変え、ゆっくり動かす。
// 置き物（台座の島・浮き岩・遠くの島・島の光）は Docs/tools/build_stageselect_space.py が並べる。ここは動きと色だけ。
//
//   色      : Data/StageSelect/StageSpaceThemes.json の、選んでいるステージの色へ寄せる
//             （星雲 = StandardShader::SetSpaceSkyOverride、島の光 = 「宇宙_島の光」の cmp_Light）
//   遠くの島: ステージごとに並び（高さ・向き）が組み変わる。ゆっくり島のまわりを回る
//   浮き岩  : 回りながら漂う。ステージを動かすと、動かした向きへ宇宙全体がすっと流れる
//   漂う光  : 蛍・泡・火の粉（ステージごと）。ペルソナ背景より下に描くので、白い帯の窓と、決定して背景が開いた時に見える
//   流れ星  : ステージごとの頻度で、遠くの空を横切る
//
// cmp_StageSelectCarousel（ワールド切り替えあり）がある World の Play 中だけ動く。
// Edit へ戻る・別のシーンへ移ると、動かした物を元の位置へ戻し、空の色の差し替えをやめる。
namespace ECS
{
class sys_StageSelectSpace final : public ECS::ISystem
{
public:
	ECS::SystemPhaseMask GetPhaseMask() const override
	{
		return ECS::PhaseBit(ECS::SystemPhase::Update)
			| ECS::PhaseBit(ECS::SystemPhase::EditorPreview)
			| ECS::PhaseBit(ECS::SystemPhase::Sprite2D);
	}
	bool RunsDuringTimePause() const override { return true; }
	bool RunsDuringTimeRewind() const override { return true; }

	void Update(ECS::World& world, float dt) override;
	void EditorPreview(ECS::World& world, float dt) override;
	void DrawSprite2D(ECS::World& world) override;
};
} // namespace ECS

// 旧コードとの互換名。HotReload の登録キーと公開APIを維持します。
using sys_StageSelectSpace = ECS::sys_StageSelectSpace;

void Register_sys_StageSelectSpace(HotReload::HostContext& host, HotReload::SceneContext& scene);
