#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
	// 鍵（cmp_KeyItem）と鎖（cmp_ChainLock）をまとめて進めるシステム。
	//
	// 別々のSystemに分けていない理由は、鎖の解除判定が「どの鍵を誰が持っているか」を
	// 見る必要があるため。1つのUpdateで鍵を先に処理してから鎖を判定すれば、
	// 拾ったフレームのうちに鎖が外れる。
	//
	// 解放ゾーン（cmp_ChainUnlockZone）もここから進める。順番は 鍵 → ゾーン → 鎖。
	// ゾーンの判定と地面の円は ChainUnlockZoneLogic に分けてある。
	//
	// 鎖の箱の描画は Unlit パスで行う。ここも1箇所にまとめてある。
	class sys_KeyChain final : public ISystem
	{
	public:
		SystemPhaseMask GetPhaseMask() const override
		{
			return PhaseBit(SystemPhase::Update) |
				PhaseBit(SystemPhase::Draw) |
				PhaseBit(SystemPhase::EditorPreview);
		}

		// 巻き戻し中もプレイヤーは動くので、持っている鍵だけは追従させる。
		// 拾う・鎖を外すなどの判定は巻き戻し中は止める（Update 側で分ける）。
		bool RunsDuringTimeRewind() const override { return true; }

		void Update(World& world, float dt) override;
		void Draw(World& world) override;
		void EditorPreview(World& world, float dt) override;
		DrawPhase3D CollectActiveDrawPhases(World& world) override;
	};
}

void Register_sys_KeyChain(HotReload::HostContext& host, HotReload::SceneContext& scene);
