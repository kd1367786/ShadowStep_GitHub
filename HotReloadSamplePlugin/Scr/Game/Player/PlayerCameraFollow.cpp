#include "Pch.h"
#include "Scr/Game/Player/PlayerCameraFollow.h"

#include "Scr/Game/Player/cmp_PlayerCamera.h"

namespace
{
	namespace Math = DirectX::SimpleMath;

	// これより一度に離れたらワープ（リスポーン・シーン遷移の配置）とみなし、遅れずに合わせ直す。
	constexpr float kTeleportDistance = 6.0f;
	// 範囲を超えて付いていく時でも、これ以上は離さない余裕（m）。
	// ばねの遅れで、速く落ちるプレイヤーが画面の外へ出ないようにする。
	constexpr float kHardVerticalSlack = 0.6f;
	// これより短い接地の途切れは、着地の間（landing delay）を数え直さない（秒）。
	constexpr float kGroundedFlickerTolerance = 0.08f;

	float ClampFinite(float v, float fallback, float lo, float hi)
	{
		if (!std::isfinite(v)) v = fallback;
		return std::clamp(v, lo, hi);
	}

	// 臨界減衰のばね（行き過ぎずに目標へ寄る）。smoothTime はおおよそ目標へ届くまでの秒数。
	// フレームレートが変わっても同じ寄り方になる。
	float SmoothDamp(float current, float target, float& velocity, float smoothTime, float dt)
	{
		if (smoothTime <= 1.0e-4f || dt <= 0.0f)
		{
			if (dt > 0.0f) velocity = 0.0f;
			return smoothTime <= 1.0e-4f ? target : current;
		}
		const float omega = 2.0f / smoothTime;
		const float x = omega * dt;
		const float decay = 1.0f / (1.0f + x + 0.48f * x * x + 0.235f * x * x * x);
		const float change = current - target;
		const float temp = (velocity + omega * change) * dt;
		velocity = (velocity - omega * temp) * decay;
		const float result = target + (change + temp) * decay;
		return std::isfinite(result) ? result : target;
	}

	void SanitizeSettings(ECS::cmp_PlayerCamera& c)
	{
		c.m_followMoveLagDistance = ClampFinite(c.m_followMoveLagDistance, 0.60f, 0.0f, 2.0f);
		c.m_followSettleTime = ClampFinite(c.m_followSettleTime, 0.15f, 0.0f, 0.6f);
		c.m_followMaxHorizontalLag = ClampFinite(c.m_followMaxHorizontalLag, 2.20f, 0.0f, 6.0f);
		c.m_followLandingDelay = ClampFinite(c.m_followLandingDelay, 0.10f, 0.0f, 1.0f);
		c.m_followLandingSmoothTime = ClampFinite(c.m_followLandingSmoothTime, 0.45f, 0.0f, 2.0f);
		c.m_followAirUpMargin = ClampFinite(c.m_followAirUpMargin, 2.20f, 0.0f, 10.0f);
		c.m_followAirDownMargin = ClampFinite(c.m_followAirDownMargin, 0.80f, 0.0f, 10.0f);
		c.m_followOutOfRangeSmoothTime = ClampFinite(c.m_followOutOfRangeSmoothTime, 0.12f, 0.0f, 1.0f);
	}

	void SnapTo(ECS::cmp_PlayerCamera& c, const Math::Vector3& feet)
	{
		c.m_runtimeFollowAnchor = feet;
		c.m_runtimeFollowVelocity = Math::Vector3::Zero;
		c.m_runtimeFollowPrevFeet = feet;
		c.m_runtimeFollowLeash = feet;
		c.m_runtimeFollowGroundY = feet.y;
		c.m_runtimeFollowGroundedSeconds = 0.0f;
		c.m_runtimeFollowAirSeconds = 0.0f;
		c.m_runtimeFollowValid = true;
	}

	// 接地中の「高さを合わせる目標」を更新する。
	// 着地してすぐは前の地面の高さのまま少し待つ。着地の瞬間に視点が動き出すと、
	// 着地の手応え（体がつぶれて弾む）とカメラの動きが重なって見づらいため。
	// 坂を歩くなど接地し続けている間は、待たずに足元の高さへ付いていく。
	void UpdateGroundHeight(ECS::cmp_PlayerCamera& c, float playerY, bool grounded, float dt)
	{
		if (!grounded)
		{
			// 動く床・現れる床の上では、接地が1〜数フレームだけ途切れることがある。
			// そのたびに数え直すと、乗っている間ずっと「着地したばかり」のままになり、
			// 高さの目標が前の地面に取り残されて視点が揺れる。短い途切れは接地が続いているとみなす。
			c.m_runtimeFollowAirSeconds += dt;
			if (c.m_runtimeFollowAirSeconds > kGroundedFlickerTolerance) c.m_runtimeFollowGroundedSeconds = 0.0f;
			return;
		}
		c.m_runtimeFollowAirSeconds = 0.0f;
		c.m_runtimeFollowGroundedSeconds += dt;
		if (c.m_runtimeFollowGroundedSeconds >= c.m_followLandingDelay) c.m_runtimeFollowGroundY = playerY;
	}

	// 縦の目標と、その寄せ方（秒）を決める。
	void ResolveVerticalTarget(const ECS::cmp_PlayerCamera& c, float playerY, bool grounded,
		float& outTargetY, float& outSmoothTime)
	{
		// 接地中は地面の高さ（着地直後は前の地面の高さ）へ、ゆっくり合わせる。
		// 空中は踏み切った地面の高さに留まる。ジャンプの上下では視点を動かさない。
		outTargetY = c.m_runtimeFollowGroundY;
		outSmoothTime = c.m_followLandingSmoothTime;
		if (grounded) return;

		// 高く上がりすぎた（バネ・上昇する足場など）: 範囲を超えた分だけ上へ付いていく。
		const float upLimit = c.m_runtimeFollowGroundY + c.m_followAirUpMargin;
		if (playerY > upLimit)
		{
			outTargetY = playerY - c.m_followAirUpMargin;
			outSmoothTime = c.m_followOutOfRangeSmoothTime;
		}
		// 踏み切った高さより下へ落ちた（段差を降りる・穴に落ちる）: 下へ付いていく。
		const float downLimit = c.m_runtimeFollowGroundY - c.m_followAirDownMargin;
		if (playerY < downLimit)
		{
			outTargetY = playerY + c.m_followAirDownMargin;
			outSmoothTime = c.m_followOutOfRangeSmoothTime;
		}
	}

	// 横の追従。プレイヤーが「動いた距離」だけを使い、時間では動かさない。
	//   追従点がその場に留まると、プレイヤーが動いた分だけずれが増える。
	//   同時に、動いた距離 d に応じてずれを exp(-d / L) 倍に縮める。
	//   走り続けるとずれは L（m_followMoveLagDistance）に落ち着き、カメラはプレイヤーと同じ速さで動く。
	//   プレイヤーが減速すればカメラも同じだけ減速し、止まれば同時に止まる。
	//   この点（leash）は止まれば同時に止まる。カメラはこの点へ短いばねで寄る（Update 側）。
	//   以前の「止まった後に約1秒かけて中心へ戻るばね」は、カメラだけが長く動き続けて違和感があったためやめた。
	void UpdateHorizontal(const ECS::cmp_PlayerCamera& c, const Math::Vector3& feet, const Math::Vector3& prevFeet,
		float& inOutAnchorX, float& inOutAnchorZ)
	{
		const float L = c.m_followMoveLagDistance;
		if (L <= 1.0e-4f)
		{
			inOutAnchorX = feet.x;
			inOutAnchorZ = feet.z;
			return;
		}
		const float moveX = feet.x - prevFeet.x;
		const float moveZ = feet.z - prevFeet.z;
		const float moved = std::sqrt(moveX * moveX + moveZ * moveZ);
		float offsetX = inOutAnchorX - feet.x;
		float offsetZ = inOutAnchorZ - feet.z;
		if (moved > 1.0e-6f)
		{
			const float keep = std::exp(-moved / L);
			offsetX *= keep;
			offsetZ *= keep;
		}
		inOutAnchorX = feet.x + offsetX;
		inOutAnchorZ = feet.z + offsetZ;
	}
}

namespace PlayerCameraFollow
{
	void Reset(ECS::cmp_PlayerCamera& camera)
	{
		camera.m_runtimeFollowValid = false;
		camera.m_runtimeFollowVelocity = Math::Vector3::Zero;
	}

	Math::Vector3 Update(ECS::cmp_PlayerCamera& c, const Math::Vector3& feet, bool grounded, float dt)
	{
		SanitizeSettings(c);
		c.m_runtimeFollowGrounded = grounded;
		if (!std::isfinite(dt) || dt < 0.0f) dt = 0.0f;
		dt = (std::min)(dt, 0.1f);

		if (!c.m_runtimeFollowValid || (feet - c.m_runtimeFollowAnchor).Length() > kTeleportDistance)
		{
			SnapTo(c, feet);
			return feet;
		}

		// ---- 縦 ----
		UpdateGroundHeight(c, feet.y, grounded, dt);
		float targetY = feet.y;
		float smoothY = c.m_followLandingSmoothTime;
		ResolveVerticalTarget(c, feet.y, grounded, targetY, smoothY);
		float anchorY = SmoothDamp(c.m_runtimeFollowAnchor.y, targetY, c.m_runtimeFollowVelocity.y, smoothY, dt);
		// ばねの遅れでプレイヤーが画面の外へ出ないよう、離れられる幅は必ず守る。
		const float maxAbove = c.m_followAirDownMargin + kHardVerticalSlack; // 追従点がプレイヤーより上にいられる量
		const float maxBelow = c.m_followAirUpMargin + kHardVerticalSlack;   // 追従点がプレイヤーより下にいられる量
		anchorY = std::clamp(anchorY, feet.y - maxBelow, feet.y + maxAbove);

		// ---- 横 ----
		// ① 動いた距離に合わせて付く点。
		UpdateHorizontal(c, feet, c.m_runtimeFollowPrevFeet, c.m_runtimeFollowLeash.x, c.m_runtimeFollowLeash.z);
		// ② カメラはその点へ短いばねで寄る。動き出しの遅れが増え、止まった時は短く減速して止まる。
		float anchorX = SmoothDamp(c.m_runtimeFollowAnchor.x, c.m_runtimeFollowLeash.x, c.m_runtimeFollowVelocity.x, c.m_followSettleTime, dt);
		float anchorZ = SmoothDamp(c.m_runtimeFollowAnchor.z, c.m_runtimeFollowLeash.z, c.m_runtimeFollowVelocity.z, c.m_followSettleTime, dt);
		const float lagX = anchorX - feet.x;
		const float lagZ = anchorZ - feet.z;
		const float lag = std::sqrt(lagX * lagX + lagZ * lagZ);
		if (lag > c.m_followMaxHorizontalLag && lag > 1.0e-5f)
		{
			// 置いていかれすぎない。上限の円の縁まで引き寄せる。
			const float k = c.m_followMaxHorizontalLag / lag;
			anchorX = feet.x + lagX * k;
			anchorZ = feet.z + lagZ * k;
		}

		c.m_runtimeFollowAnchor = Math::Vector3(anchorX, anchorY, anchorZ);
		c.m_runtimeFollowPrevFeet = feet;
		return c.m_runtimeFollowAnchor;
	}
}
