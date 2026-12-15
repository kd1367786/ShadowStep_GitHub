#pragma once

// 複数ライトを考慮した「影の中にいるか」の判定。
//
// 従来は主平行光（太陽）1方向だけへRayを飛ばしていたため、別方向のライトに
// はっきり照らされていても、太陽さえ遮られていればゲーム側は「影の中」と判定していた。
// 描画では複数のライトが影を落とすので、見た目と判定が食い違う。
//
// ここでは影を落とす全ライトを集め、そのすべてから遮蔽されているときだけ影とみなす。
// 1本でも届いているライトがあれば、そこは照らされている場所として扱う。

#include <array>
#include <cmath>

#include <DirectXMath.h>

#include "Framework/Shader/StandardShader/StandardShader.h"

namespace MyGame::ShadowJudge
{
	using MathVector3 = DirectX::SimpleMath::Vector3;

	// 判定に使う1本のライト。
	struct LightRay
	{
		// プレイヤーから光源へ向かう正規化済みの向き。
		MathVector3 towardLight{ 0.0f, 1.0f, 0.0f };
		// Point/Spotは光源までの距離。この先の遮蔽物は影を作らないので数えない。
		// Directionalはコンポーネント設定のRay距離をそのまま使う。
		float maxDistance = 0.0f;
		// 太陽（主平行光）かどうか。Inspector表示や既存の夜間扱いの分岐に使う。
		bool isPrimarySun = false;
	};

	// 判定対象になり得る最大本数。主平行光＋追加ライト。
	inline constexpr int kMaxShadowJudgeRays = kMaxLights + 1;

	using LightRayBuffer = std::array<LightRay, kMaxShadowJudgeRays>;

	inline bool IsFiniteVector(const MathVector3& v)
	{
		return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
	}

	// lightData から判定に使うライトを集める。戻り値は集めた本数。
	//
	// sceneToSun     : 既存の ResolveSceneToSunDirection() の結果。必ず1本目に入る。
	// position       : 判定したいワールド座標。
	// directionalRayDistance : 平行光へ飛ばすRayの長さ。
	// includeAdditionalLights: false なら従来どおり太陽1本だけを返す。
	inline int CollectShadowCastingLights(
		const LightConstantBuffer& lightData,
		const MathVector3& position,
		const MathVector3& sceneToSun,
		float directionalRayDistance,
		bool includeAdditionalLights,
		LightRayBuffer& outRays)
	{
		int count = 0;

		// 太陽は常に判定対象。ここが従来の唯一の判定だった。
		if (IsFiniteVector(sceneToSun))
		{
			LightRay sun{};
			sun.towardLight = sceneToSun;
			sun.maxDistance = directionalRayDistance;
			sun.isPrimarySun = true;
			outRays[static_cast<size_t>(count++)] = sun;
		}

		if (!includeAdditionalLights) return count;

		// lights[0] は主平行光。上で入れた太陽と重複するので飛ばす。
		const int lightCount = std::min(lightData.lightCount, kMaxLights);
		for (int i = 1; i < lightCount && count < kMaxShadowJudgeRays; ++i)
		{
			const PointLight& light = lightData.lights[i];

			// 影を落とさないライトは、そこを照らしていても判定を変えない。
			// 描画で影が出ないライトを判定に入れると、見た目と食い違うため。
			if (!(light.shadowStrength > 0.0f)) continue;
			if (!(light.intensity > 0.0f)) continue;

			if (light.range < 0.0f)
			{
				// 追加の平行光。position は「光が進む向き」なので反転して光源方向にする。
				MathVector3 towardLight(-light.position.x, -light.position.y, -light.position.z);
				if (towardLight.LengthSquared() < 1.0e-8f) continue;
				towardLight.Normalize();
				if (!IsFiniteVector(towardLight)) continue;

				LightRay ray{};
				ray.towardLight = towardLight;
				ray.maxDistance = directionalRayDistance;
				outRays[static_cast<size_t>(count++)] = ray;
				continue;
			}

			// Point / Spot。届いていない場所のライトは判定に含めない。
			const MathVector3 lightPosition(light.position.x, light.position.y, light.position.z);
			MathVector3 toLight = lightPosition - position;
			const float distanceSq = toLight.LengthSquared();
			if (distanceSq < 1.0e-8f) continue;

			const float distance = std::sqrt(distanceSq);
			if (distance >= light.range) continue;

			toLight /= distance;
			if (!IsFiniteVector(toLight)) continue;

			// Spotは円錐の外なら照らしていないので、判定を明るい側へ倒さない。
			if (light.lightType == 1 && light.spotOuterCos > -1.0f)
			{
				MathVector3 spotDirection(light.direction.x, light.direction.y, light.direction.z);
				if (spotDirection.LengthSquared() > 1.0e-8f)
				{
					spotDirection.Normalize();
					// toLight は光源向き。光が進む向きと比べるので反転する。
					const float coneDot = (-toLight).Dot(spotDirection);
					if (coneDot < light.spotOuterCos) continue;
				}
			}

			LightRay ray{};
			ray.towardLight = toLight;
			// 光源より先にある壁は、このライトの影を作らない。
			ray.maxDistance = distance;
			outRays[static_cast<size_t>(count++)] = ray;
		}

		return count;
	}
}
