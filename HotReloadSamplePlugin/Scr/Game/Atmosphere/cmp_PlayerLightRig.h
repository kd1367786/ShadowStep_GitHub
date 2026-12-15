#pragma once

#include <algorithm>
#include <cmath>
#include <string>

#include <DirectXMath.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
	// プレイヤーのライトアップ（撮影の「キーライト」と「リムライト」）。
	//
	// このコンポーネントが無くても、cmp_Player を持つEntityには既定値で自動的に掛かる。
	// 調整したい時・切りたい時だけプレイヤーへ付ける。
	//
	//   キーライト: カメラ側の斜め上から、顔と体の正面を柔らかく照らす。影の中でも姿が沈まない。
	//   リムライト: プレイヤーの向こう側（カメラの反対）から当て、輪郭を細く光らせて背景から浮かせる。
	//
	// 床をできるだけ照らさないよう、範囲の小さい光を体のすぐ近くへ置く。
	// 影は落とさないので、ゲームの日向／影判定（ShadowQuery）には影響しない。
	struct cmp_PlayerLightRig final : public IComponent
	{
		bool enabled = true;
		// プレイヤーTransform原点から見た「体の中心」。
		DirectX::XMFLOAT3 centerOffset{ 0.0f, 0.0f, 0.0f };

		bool keyEnabled = true;
		DirectX::XMFLOAT3 keyColor{ 1.0f, 0.88f, 0.72f };
		float keyIntensity = 3.5f;
		float keyRange = 2.1f;
		float keyDistance = 0.9f;
		float keyHeight = 0.40f;
		// カメラ方向から横へずらす角度。正面からだと平板になるので斜めから当てる。
		float keySideAngleDegrees = 38.0f;

		bool rimEnabled = true;
		DirectX::XMFLOAT3 rimColor{ 0.74f, 0.86f, 1.0f };
		float rimIntensity = 4.5f;
		float rimRange = 1.9f;
		float rimDistance = 0.70f;
		float rimHeight = 0.50f;

		// ゲーム用ライト（既定 50）より下、にぎやかし（既定 0）より上。
		int priority = 40;

		void SaveData(Json& json) const override;
		void LoadData(const Json& json) override;
		void ExposeToEditor() override;

		void Sanitize()
		{
			keyIntensity = ClampFinite(keyIntensity, 3.5f, 0.0f, 100.0f);
			keyRange = ClampFinite(keyRange, 2.1f, 0.05f, 20.0f);
			keyDistance = ClampFinite(keyDistance, 0.9f, 0.0f, 10.0f);
			keyHeight = ClampFinite(keyHeight, 0.40f, -10.0f, 10.0f);
			keySideAngleDegrees = ClampFinite(keySideAngleDegrees, 38.0f, -180.0f, 180.0f);
			rimIntensity = ClampFinite(rimIntensity, 4.5f, 0.0f, 100.0f);
			rimRange = ClampFinite(rimRange, 1.9f, 0.05f, 20.0f);
			rimDistance = ClampFinite(rimDistance, 0.70f, 0.0f, 10.0f);
			rimHeight = ClampFinite(rimHeight, 0.50f, -10.0f, 10.0f);
			priority = std::clamp(priority, -10000, 10000);
		}

	private:
		static float ClampFinite(float value, float fallback, float lo, float hi)
		{
			if (!std::isfinite(value)) value = fallback;
			return std::clamp(value, lo, hi);
		}
	};
}

void Register_cmp_PlayerLightRig(HotReload::HostContext& host, HotReload::SceneContext& scene);
