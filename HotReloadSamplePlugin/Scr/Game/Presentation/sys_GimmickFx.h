#pragma once

#include <memory>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/Shader/ShaderPhase.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
	// ギミックの「その場」に出すエフェクト。2Dの絵柄（光の粒・きらめき・葉・煙）と、
	// ワールドに置く3Dの光（地面の輪・光の柱・螺旋・光跡・光の玉）を組み合わせる。
	//
	// 鍵・鎖・日向装置・合図で動く物・時間で育つ木・時刻で変わる物の状態を PreDraw で見て、
	// 変わった瞬間と、状態が続いている間に粒を出す。シーンに Effect Emitter を置かなくても出る。
	//
	// 粒はギミックのワールド位置（アンカー）に貼り付き、そこから画面の上を2Dで動く。
	// 描くのは木の時計と同じ Sprite2D パスなので、画面の手前に平らな2Dの絵として出る。
	// 画面全体の手応え（揺れ・閃光）は sys_GameFeel が受け持つ。
	//
	// 時間を止めたり巻き戻したりしても演出が固まらないよう、粒は実時間で動かす。
	// Edit 中は何も出さず、Play を止めた時点で全部消す。
	class sys_GimmickFx final : public ISystem
	{
	public:
		sys_GimmickFx();
		~sys_GimmickFx() override;

		SystemPhaseMask GetPhaseMask() const override
		{
			return PhaseBit(SystemPhase::PreDraw) |
				PhaseBit(SystemPhase::Draw) |
				PhaseBit(SystemPhase::Sprite2D) |
				PhaseBit(SystemPhase::ExportToEditor);
		}

		void PreDraw(World& world) override;
		// 3Dの光（地面の輪・光の柱・螺旋・光跡）を Unlit パスで深度テストして描く。2Dの粒と組み合わせて使う。
		DrawPhase3D CollectActiveDrawPhases(World& world) override;
		void Draw(World& world) override;
		void DrawSprite2D(World& world) override;
		void ExportToEditor(World& world) override;

	private:
		class Impl;
		std::unique_ptr<Impl> m_impl;
	};
}

void Register_sys_GimmickFx(HotReload::HostContext& host, HotReload::SceneContext& scene);
