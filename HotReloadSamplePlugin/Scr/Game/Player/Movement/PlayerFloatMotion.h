#pragma once

#include <SimpleMath.h>

namespace ECS { struct cmp_Player; }

// ゴーストの浮遊感。キャラクターコントローラ（PlayerCharacterController）から呼ばれる。
//
//   縦: ジャンプの頂点付近で重力を弱めて滞空させ、落下は重力を弱めて最高速度へなめらかに近づける。
//       落下中にジャンプボタンを押し続けると、ゆっくり降りる（滑空、秒数に上限あり）。
//       上がる時の重力は変えないので、ジャンプの高さはほぼ従来のまま（頂点の滞空分だけ少し伸びる）。
//   横: 速さに慣性を付ける。目標の速さ（従来と同じ最高速度）へ、地上は素早く・空中はゆったり寄り、
//       手を離した空中ではふわっと流れてから止まる。
//
// 縦の加速度は1フレーム（頂点で割った区間）の中では一定なので、
// コントローラの「区間ごとに放物線を解く」着地判定の仕組みはそのまま使える。
namespace PlayerFloatMotion
{
	// 浮遊感の値を範囲内へ収める。毎フレーム最初に呼ぶ。
	void Sanitize(ECS::cmp_Player& player);

	// 滑空の状態を進める。接地中・上昇中・ボタンを離した時は滑空しない。
	void UpdateGlide(ECS::cmp_Player& player, bool jumpHeld, float dt);

	// 今の縦の速さで使う加速度（m/秒²、下向きが負）。
	float ResolveVerticalAcceleration(const ECS::cmp_Player& player, float verticalVelocity);

	// 区間を進めた後の縦の速さを、落下の最高速度で抑える。
	// 区間の初めにすでに最高速度より速かった時（滑空を始めた瞬間など）は、そこから減速させる途中なので触らない。
	float ClampFallVelocity(const ECS::cmp_Player& player, float startVelocity, float endVelocity);

	// 横の速さを目標へ寄せ、このフレームの速さ（XZ）を返す。
	DirectX::SimpleMath::Vector3 StepHorizontalVelocity(ECS::cmp_Player& player,
		const DirectX::SimpleMath::Vector3& targetVelocity, bool hasInput, bool airborne, float dt);

	// 演出の保持・リスポーンなどで、慣性と滑空を捨てる。
	void ResetMotion(ECS::cmp_Player& player);
}
