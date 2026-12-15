#pragma once

#include <cstdint>
#include <string>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
	// 空間に漂う光の粒（GPUパーティクル）。以前の sys_AmbientMotes の「漂う光」をコンポーネントにしたもの。
	//
	// プレイヤーのまわりの箱の中に光の粒を浮かべる。箱はプレイヤーに付いて動き、
	// 箱から出た粒は反対側へ回り込むので、どこまで歩いても粒が尽きない。
	// プレイヤーが近くを通ると粒は押しのけられ、走った向きへ引きずられて、明るく光る。
	// 時間操作にも反応する（早送りで速く流れ、巻き戻しで逆へ流れ、停止で止まる）。
	//
	// 粒の状態はGPUのバッファに置き、押しのけ・漂い・回り込みは Compute Shader で動かす。
	// 壁や床の裏の粒は、深度バッファで毎フレーム全部調べて隠す（以前は物理エンジンへのレイで少しずつ調べていた）。
	//
	// 付ける場所はプレイヤーの ECS オブジェクト（プレイヤーの位置と速さを使う）。
	// ジャンプ・着地の衝撃波は NodeGraph の Particle.MoteShockwave ノードで出す。
	struct cmp_GpuMoteField final : public IComponent
	{
		bool enabled = true;
		int count = 520;
		float fieldRadius = 16.0f;   // 粒を浮かべる箱の横の半分（m）
		float fieldHeight = 7.0f;    // 箱の縦の半分（m）
		float sizeScale = 1.0f;
		float brightness = 1.0f;
		float interaction = 1.0f;    // プレイヤーが粒を押しのける強さ
		float interactionRadius = 2.8f;
		bool timeReact = true;       // 時間操作で流れを変える
		bool occlusion = true;       // 壁や床の裏の粒を消す
		std::string texturePath = "Asset/Texture/MyGame/Effect/Fx2D_Glow.png";

		// ---- ゲーム側・NodeGraph から呼ぶ ----
		// at を中心に、まわりの粒を外へ弾いて光らせる（ジャンプ・着地の衝撃波）。
		void Shockwave(const DirectX::XMFLOAT3& at, float strength, float radius);

		// ---- Runtime only（保存しない） ----
		struct PendingShock { DirectX::XMFLOAT3 at{}; float strength = 0.0f; float radius = 1.0f; };
		PendingShock pendingShocks[4]{};
		int pendingShockCount = 0;
		int debugMoteCount = 0;
		float debugTimeScale = 1.0f;

		void SaveData(Json& json) const override;
		void LoadData(const Json& json) override;
		void ExposeToEditor() override;
	};
}

using cmp_GpuMoteField = ECS::cmp_GpuMoteField;

void Register_cmp_GpuMoteField(HotReload::HostContext& host, HotReload::SceneContext& scene);
