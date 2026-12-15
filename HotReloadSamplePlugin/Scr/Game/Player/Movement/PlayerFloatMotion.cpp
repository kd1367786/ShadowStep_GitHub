#include "Pch.h"
#include "Scr/Game/Player/Movement/PlayerFloatMotion.h"

#include "Scr/Game/Player/cmp_Player.h"

namespace
{
	using Vector3 = DirectX::SimpleMath::Vector3;

	// 滑空を始めた時、それより速く落ちていたら、この強さで滑空の速さまで減速する（1/秒）。
	constexpr float kGlideBrakeRate = 7.0f;
	// 最高速度に近づくにつれて重力を抜いていく幅（最高速度に対する割合）。
	// 0.4 なら、最高速度の6割を超えたあたりから少しずつ加速が鈍る。
	constexpr float kFallSoftBand = 0.4f;

	float ClampFinite(float v, float fallback, float lo, float hi)
	{
		if (!std::isfinite(v)) v = fallback;
		return std::clamp(v, lo, hi);
	}

	float Saturate(float v) { return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f; }

	// 今の落下の最高速度（負の値）。滑空中は滑空の速さ。
	float ActiveFallLimit(const ECS::cmp_Player& player)
	{
		return player.m_runtimeGliding ? player.m_floatGlideFallSpeed : player.m_floatFallSpeedLimit;
	}

	// 1軸を目標へ寄せる。seconds は「おおよそ寄り切るまでの秒数」。0なら即座に合わせる。
	float Approach(float current, float target, float seconds, float dt)
	{
		if (seconds <= 1.0e-4f) return target;
		const float blend = 1.0f - std::exp(-dt * 3.0f / seconds);
		return current + (target - current) * blend;
	}
}

namespace PlayerFloatMotion
{
	void Sanitize(ECS::cmp_Player& p)
	{
		p.m_floatApexVelocityRange = ClampFinite(p.m_floatApexVelocityRange, 2.4f, 0.0f, 8.0f);
		p.m_floatApexGravityScale = ClampFinite(p.m_floatApexGravityScale, 0.32f, 0.05f, 1.0f);
		p.m_floatFallGravityScale = ClampFinite(p.m_floatFallGravityScale, 0.58f, 0.1f, 1.5f);
		p.m_floatFallSpeedLimit = ClampFinite(p.m_floatFallSpeedLimit, -10.0f, -40.0f, -1.0f);
		p.m_floatGlideFallSpeed = ClampFinite(p.m_floatGlideFallSpeed, -2.4f, -10.0f, -0.3f);
		p.m_floatGlideMaxSeconds = ClampFinite(p.m_floatGlideMaxSeconds, 1.2f, 0.0f, 5.0f);
		p.m_floatGroundAccelSeconds = ClampFinite(p.m_floatGroundAccelSeconds, 0.07f, 0.0f, 1.0f);
		p.m_floatGroundDecelSeconds = ClampFinite(p.m_floatGroundDecelSeconds, 0.10f, 0.0f, 1.0f);
		p.m_floatAirAccelSeconds = ClampFinite(p.m_floatAirAccelSeconds, 0.25f, 0.0f, 2.0f);
		p.m_floatAirDecelSeconds = ClampFinite(p.m_floatAirDecelSeconds, 0.95f, 0.0f, 3.0f);
	}

	void UpdateGlide(ECS::cmp_Player& p, bool jumpHeld, float dt)
	{
		if (!p.m_floatEnabled || !p.m_floatGlideEnabled || p.m_grounded)
		{
			p.m_runtimeGliding = false;
			// 着地したら次の滑空のために秒数を戻す。
			if (p.m_grounded) p.m_runtimeGlideSeconds = 0.0f;
			return;
		}

		// 上がっている間は滑空しない（ジャンプの高さを変えないため）。
		const bool canGlide = jumpHeld && p.m_verticalVelocity <= 0.0f &&
			p.m_runtimeGlideSeconds < p.m_floatGlideMaxSeconds;
		p.m_runtimeGliding = canGlide;
		if (canGlide) p.m_runtimeGlideSeconds += (std::max)(dt, 0.0f);
	}

	float ResolveVerticalAcceleration(const ECS::cmp_Player& p, float v)
	{
		const float gravity = p.m_gravity;
		if (!p.m_floatEnabled) return gravity;

		// 頂点付近: 重力を弱めて、ふわっと止まって見せる。
		if (std::fabs(v) < p.m_floatApexVelocityRange && !p.m_runtimeGliding)
		{
			return gravity * p.m_floatApexGravityScale;
		}
		// 上昇中: 従来どおり。ジャンプで届く高さを変えない。
		if (v > 0.0f) return gravity;

		const float limit = ActiveFallLimit(p);
		// 最高速度より速く落ちている（滑空を始めた瞬間など）: 上向きに減速して最高速度へ寄せる。
		if (v < limit) return (limit - v) * kGlideBrakeRate;

		// 落下中: 重力を弱め、最高速度に近づくほど加速を鈍らせる。最高速度でちょうど0になる。
		const float band = (std::max)(std::fabs(limit) * kFallSoftBand, 0.1f);
		const float soft = Saturate((v - limit) / band);
		const float scale = p.m_runtimeGliding ? 0.35f : p.m_floatFallGravityScale;
		return gravity * scale * soft;
	}

	float ClampFallVelocity(const ECS::cmp_Player& p, float startVelocity, float endVelocity)
	{
		if (!p.m_floatEnabled) return endVelocity;
		const float limit = ActiveFallLimit(p);
		// 減速中（最高速度より速かった）は、最高速度を越えて上へ振れないようにだけ抑える。
		if (startVelocity < limit) return (std::min)(endVelocity, limit);
		// 通常の落下は、最高速度より速くしない。
		return (std::max)(endVelocity, limit);
	}

	Vector3 StepHorizontalVelocity(ECS::cmp_Player& p, const Vector3& target, bool hasInput, bool airborne, float dt)
	{
		if (!p.m_floatEnabled || dt <= 0.0f)
		{
			p.m_runtimeHorizontalVelocity = DirectX::XMFLOAT3(target.x, 0.0f, target.z);
			return Vector3(target.x, 0.0f, target.z);
		}

		// 入力がある時は「加速」の秒数で目標へ（向きを変える時もこちら）。
		// 手を離した時は「止まる」秒数で 0 へ。空中は長めなので、ふわっと流れる。
		const float seconds = hasInput
			? (airborne ? p.m_floatAirAccelSeconds : p.m_floatGroundAccelSeconds)
			: (airborne ? p.m_floatAirDecelSeconds : p.m_floatGroundDecelSeconds);

		Vector3 v(p.m_runtimeHorizontalVelocity.x, 0.0f, p.m_runtimeHorizontalVelocity.z);
		v.x = Approach(v.x, target.x, seconds, dt);
		v.z = Approach(v.z, target.z, seconds, dt);
		if (!std::isfinite(v.x) || !std::isfinite(v.z)) v = Vector3::Zero;
		// ほぼ止まったら0にする。微小な速さで床の上をじわじわ滑り続けないように。
		if (!hasInput && v.LengthSquared() < 0.0025f) v = Vector3::Zero;

		p.m_runtimeHorizontalVelocity = DirectX::XMFLOAT3(v.x, 0.0f, v.z);
		return v;
	}

	void ResetMotion(ECS::cmp_Player& p)
	{
		p.m_runtimeHorizontalVelocity = DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f);
		p.m_runtimeGliding = false;
		p.m_runtimeGlideSeconds = 0.0f;
	}
}
