#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Framework/Shader/ShaderPhase.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
	// cmp_DeviceLink を進めるシステム。
	//
	// Update       : 日向スイッチ（cmp_SolarCell）の切り替わりを見て、つなぎ先の
	//                cmp_OffsetMover へ Move To End / Move To Start を出す。
	//                installer order を sys_SolarCell(1006) より後ろにして、
	//                同じフレームで切り替わった状態を読む。
	// Draw         : 装置とつなぎ先の間の線を Unlit パスで描く。色の切り替わり・粒の流れ・
	//                つなぎ先のオーラの倍率もここで1フレーム1回だけ進める。
	//                時間操作で世界が止まっても、線とオーラは流れ続けてほしいので
	//                実時間（FpsCounter）で進める。
	// EditorPreview: Play を止めたら、次の Play で開始時の状態からやり直せるよう戻す。
	class sys_DeviceLink final : public ISystem
	{
	public:
		SystemPhaseMask GetPhaseMask() const override
		{
			return PhaseBit(SystemPhase::Update) |
				PhaseBit(SystemPhase::Draw) |
				PhaseBit(SystemPhase::EditorPreview);
		}

		void Update(World& world, float dt) override;
		void Draw(World& world) override;
		void EditorPreview(World& world, float dt) override;
		DrawPhase3D CollectActiveDrawPhases(World& world) override;

	private:
		// 見た目を進めた最後のフレーム。Unlit パスが1フレームに複数回来ても、
		// 粒の流れる速さが倍にならないようにする。
		int m_lastVisualFrame = -1;
	};
}

void Register_sys_DeviceLink(HotReload::HostContext& host, HotReload::SceneContext& scene);
