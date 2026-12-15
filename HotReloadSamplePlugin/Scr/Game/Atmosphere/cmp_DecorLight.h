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
	// にぎやかし用の光源。ランタン・たいまつ・結晶・鬼火などの「雰囲気のための光」。
	//
	// cmp_Light との違い:
	//   - 揺らぎ（炎のちらつき）・脈打ち・ふわふわ漂う動きを自前で持つ。
	//   - 影は絶対に落とさない。ShadowQuery は shadowStrength > 0 のライトだけを
	//     「照らされている」と判定するので、このライトはゲームの日向／影判定に一切影響しない。
	//   - Priority は既定で低く、ゲーム用ライト（cmp_GameLightEmitter）の枠を奪わない。
	//
	// 見た目のモデル（発光する球や灯籠など）は同じEntityに cmp_ModelRenderer を付けて置く。
	// 例: Asset/Model/MyGame/エフェクト/GoalFx/Fx_Orb_Gold.gltf
	struct cmp_DecorLight final : public IComponent
	{
		enum class Preset : int
		{
			Lantern = 0, // 暖色のランタン。穏やかなちらつき。
			Torch,       // たいまつ。強いちらつきと揺れ。
			Crystal,     // 青白い結晶・魔法石。ゆっくり脈打つ。
			Spirit,      // 鬼火。ふわふわ漂いながら淡く光る。
			Custom,      // プリセットを当てず数値をそのまま使う。
			Count
		};

		bool enabled = true;
		int preset = static_cast<int>(Preset::Lantern);

		DirectX::XMFLOAT3 localOffset{ 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT3 color{ 1.0f, 0.62f, 0.30f };
		float intensity = 4.5f;
		float range = 5.0f;

		// 炎のちらつき（0=なし）。不規則な明滅の深さと速さ。
		float flickerDepth = 0.18f;
		float flickerSpeed = 7.0f;
		// ゆっくりした脈打ち（0=なし）。
		float pulseDepth = 0.0f;
		float pulseHz = 0.35f;
		// 光源位置の漂い（m）。たいまつの揺れや鬼火の浮遊。
		float wanderRadius = 0.0f;
		float wanderSpeed = 0.6f;

		// 見た目のモデル（同じEntityの cmp_ModelRenderer）も光と一緒に動かす。
		// Transform本体は動かさず、描画専用の姿勢（m_runtimeVisualPose）だけを書く。
		// 当たり判定・保存位置・子Entityには影響しない。
		// 光源の位置もこの姿勢に追従するので、「光だけ動いて玉は止まっている」状態にならない。
		bool animateModel = true;
		// ふわっと上下する高さ（m）。置いた位置から上側へだけ動く（地面へめり込まない）。
		float modelBobHeight = 0.0f;
		float modelBobHz = 0.45f;
		// ゆっくり回る速さ（度/秒）。
		float modelSpinSpeed = 0.0f;
		// 脈打ちに合わせて膨らむ量（0.1 = ±10%）。脈打ちが無い時は使わない。
		float modelPulseScale = 0.0f;

		// カメラからこの距離より遠いと出さない（ライト枠の節約）。0以下で無制限。
		float maxCameraDistance = 70.0f;
		int priority = 0;

		// Runtime only.
		float runtimeIntensity = 0.0f;
		std::string runtimeStatus = "待機中";
		// Runtime only. このコンポーネントが描画姿勢を書いているか（他の演出の姿勢を勝手に消さないため）。
		bool runtimeOwnsVisualPose = false;

		// 旧データ（モデルの動きの項目が無い）向けに、光の動きから見た目の動きを推定する。
		//   漂う光（鬼火）→ はっきり浮遊・回転・膨らむ
		//   脈打つ光（結晶）→ 控えめに浮遊・回転
		//   それ以外（ランタン等）→ 動かさない
		void ApplyLegacyModelMotionDefaults()
		{
			if (wanderRadius > 1.0e-4f)
			{
				modelBobHeight = 0.16f; modelBobHz = 0.42f;
				modelSpinSpeed = 35.0f; modelPulseScale = 0.10f;
			}
			else if (pulseDepth > 1.0e-4f)
			{
				modelBobHeight = 0.05f; modelBobHz = 0.28f;
				modelSpinSpeed = 18.0f; modelPulseScale = 0.04f;
			}
			else
			{
				modelBobHeight = 0.0f; modelSpinSpeed = 0.0f; modelPulseScale = 0.0f;
			}
		}

		static void PresetValues(Preset p, cmp_DecorLight& out)
		{
			switch (p)
			{
			case Preset::Lantern:
				out.color = { 1.0f, 0.62f, 0.30f };
				out.intensity = 4.5f; out.range = 5.0f;
				out.flickerDepth = 0.14f; out.flickerSpeed = 6.0f;
				out.pulseDepth = 0.0f; out.wanderRadius = 0.0f;
				break;
			case Preset::Torch:
				out.color = { 1.0f, 0.46f, 0.15f };
				out.intensity = 6.5f; out.range = 6.5f;
				out.flickerDepth = 0.32f; out.flickerSpeed = 9.0f;
				out.pulseDepth = 0.0f; out.wanderRadius = 0.05f; out.wanderSpeed = 2.4f;
				break;
			case Preset::Crystal:
				out.color = { 0.42f, 0.72f, 1.0f };
				out.intensity = 3.5f; out.range = 4.5f;
				out.flickerDepth = 0.0f;
				out.pulseDepth = 0.28f; out.pulseHz = 0.30f; out.wanderRadius = 0.0f;
				break;
			case Preset::Spirit:
				out.color = { 0.58f, 1.0f, 0.84f };
				out.intensity = 2.6f; out.range = 3.6f;
				out.flickerDepth = 0.06f; out.flickerSpeed = 3.0f;
				out.pulseDepth = 0.30f; out.pulseHz = 0.45f;
				out.wanderRadius = 0.45f; out.wanderSpeed = 0.55f;
				break;
			default:
				return;
			}
			out.ApplyLegacyModelMotionDefaults();
		}

		void SaveData(Json& json) const override;
		void LoadData(const Json& json) override;
		void ExposeToEditor() override;

		void Sanitize()
		{
			preset = std::clamp(preset, 0, static_cast<int>(Preset::Count) - 1);
			color.x = ClampFinite(color.x, 1.0f, 0.0f, 16.0f);
			color.y = ClampFinite(color.y, 0.62f, 0.0f, 16.0f);
			color.z = ClampFinite(color.z, 0.30f, 0.0f, 16.0f);
			localOffset.x = ClampFinite(localOffset.x, 0.0f, -1000.0f, 1000.0f);
			localOffset.y = ClampFinite(localOffset.y, 0.0f, -1000.0f, 1000.0f);
			localOffset.z = ClampFinite(localOffset.z, 0.0f, -1000.0f, 1000.0f);
			intensity = ClampFinite(intensity, 4.5f, 0.0f, 1000.0f);
			range = ClampFinite(range, 5.0f, 0.05f, 200.0f);
			flickerDepth = ClampFinite(flickerDepth, 0.0f, 0.0f, 1.0f);
			flickerSpeed = ClampFinite(flickerSpeed, 6.0f, 0.0f, 60.0f);
			pulseDepth = ClampFinite(pulseDepth, 0.0f, 0.0f, 1.0f);
			pulseHz = ClampFinite(pulseHz, 0.35f, 0.0f, 20.0f);
			wanderRadius = ClampFinite(wanderRadius, 0.0f, 0.0f, 10.0f);
			wanderSpeed = ClampFinite(wanderSpeed, 0.6f, 0.0f, 20.0f);
			modelBobHeight = ClampFinite(modelBobHeight, 0.0f, 0.0f, 5.0f);
			modelBobHz = ClampFinite(modelBobHz, 0.45f, 0.0f, 10.0f);
			modelSpinSpeed = ClampFinite(modelSpinSpeed, 0.0f, -1440.0f, 1440.0f);
			modelPulseScale = ClampFinite(modelPulseScale, 0.0f, 0.0f, 0.5f);
			maxCameraDistance = ClampFinite(maxCameraDistance, 70.0f, 0.0f, 100000.0f);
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

void Register_cmp_DecorLight(HotReload::HostContext& host, HotReload::SceneContext& scene);
