#pragma once
#include "Framework/Core/AppMath.h"

// プレイヤー処理で共有する定数・型エイリアス・入力値の正規化。

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <SimpleMath.h>
#include "framework.h"
#include "Framework/Physics/PhysicsWorld.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Scr/Game/Player/cmp_Player.h"
#include "Scr/Game/Player/cmp_PlayerCamera.h"
#include "Scr/Game/TimeControl/cmp_TimeController.h"

namespace PlayerRuntime
{
	using MathVector3 = DirectX::SimpleMath::Vector3;


	constexpr float kMinShadowRayDistance = 0.1f;

	constexpr float kMinDirectionLengthSq = 1.0e-6f;

	constexpr float kMinControllerDt = 1.0e-5f;

	// Horizontal/controller collision work still uses a conservative dt cap, but vertical jump
	// simulation keeps more of the real elapsed frame time and substeps it below. Discarding every
	// frame above 50 ms made gravity run in slow motion on heavy scenes (the visible gliding bug).
	constexpr float kMaxControllerDt = 1.0f / 20.0f;

	constexpr float kMaxVerticalSimulationDt = 0.12f;

	constexpr float kMinCapsuleRadius = 0.03f;

	constexpr float kMinCapsuleHeight = 0.05f;

	constexpr float kMinMoveLengthSq = 1.0e-8f;

	constexpr float kHitFractionSkin = 0.006f;
	// 歩けない斜面へ落ちて沿って滑る時に、面から離しておく距離（m）。触れたままの掃引で毎回止められないように。
	constexpr float kSteepSlideSeparation = 0.004f;
	// 床・坂に埋まった時に、上の面を探す高さ（体の高さに対する割合）。これより深く埋まった床へは持ち上げない。
	constexpr float kEmbeddedFloorMaxLiftRatio = 0.75f;
	// 足元がこれより深く床の下にある時だけ、埋まっているとみなして持ち上げる（m）。浅い接触は普段の床合わせに任せる。
	constexpr float kEmbeddedFloorMinDepth = 0.03f;

	constexpr float kDepenetrationMinDistance = 0.015f;

	constexpr float kDepenetrationMaxDistance = 0.60f;

	constexpr int kDepenetrationDistanceSteps = 6;

	constexpr float kGroundPenetrationTolerance = 0.08f;

	constexpr float kStepDownSnapPadding = 0.02f;

	constexpr float kAirGroundSnapDistance = 0.035f;

	constexpr float kLandingSettleSnapDistance = 0.045f;

	constexpr float kLedgeForwardProbePadding = 0.05f;

	constexpr float kLedgeLowContactPadding = 0.08f;

	constexpr float kWallBodyBottomPadding = 0.01f;

	constexpr float kWallBodyTopPadding = 0.04f;

	constexpr float kWallBodyStepRatio = 0.28f;

	constexpr float kWallBodyRadiusRatio = 0.38f;

	constexpr float kStepUpTolerance = 0.04f;

	constexpr float kGroundProbeInset = 0.08f;

	constexpr float kGroundProbeForwardScale = 0.85f;

	constexpr float kGroundProbeSideScale = 0.60f;

	constexpr float kGroundProbeIdleScale = 0.45f;

	// 平坦～緩い坂では中央Rayだけで十分な支持が取れる。
	// 道Meshを有効化したGameSceneで毎回5本のRayをBVHへ通さないための早期終了条件。
	constexpr float kGroundProbeFastPathMinNormalY = 0.94f;

	constexpr float kGroundProbeFastPathVerticalTolerance = 0.025f;

	constexpr float kGroundProbeReusePositionEpsilonSq = 1.0e-8f;

	constexpr float kGroundSweepStartPadding = 0.04f;

	constexpr float kGroundSweepEndPadding = 0.08f;

	// Emergency-only continuity guard. Normal jump/fall motion is NOT clamped; the tolerance is
	// intentionally larger than ordinary per-frame movement and only catches an unexpected
	// transform/ground-snap teleport that bypasses the vertical integrator.
	constexpr float kAirborneVerticalContinuityTolerance = 0.12f;

	constexpr float kStepActualRiseEpsilon = 0.02f;

	constexpr float kOverlapAllowedPenetrationMin = 0.080f;

	constexpr float kOverlapAllowedPenetrationSkinRatio = 2.25f;

	constexpr float kHorizontalOverlapAllowedPenetrationMin = 0.050f;

	constexpr float kHorizontalOverlapAllowedPenetrationSkinRatio = 1.35f;

	constexpr float kGroundSideProbeRiseTolerance = 0.055f;

	constexpr float kGroundForwardProbeRiseTolerance = 0.12f;

	constexpr float kSlideRetryFractionSkin = 0.004f;

	constexpr float kWallSweepSkinDistanceMin = 0.010f;

	constexpr float kWallSweepSkinDistanceRatio = 0.55f;

	constexpr float kWallSeparationDistanceMin = 0.006f;

	constexpr float kWallSeparationDistanceRatio = 0.35f;

	constexpr float kWallInitialContactFraction = 0.025f;

	constexpr float kWallInitialContactSeparationScale = 0.20f;

	constexpr float kAirborneWallSeparationScale = 0.35f;

	constexpr float kWallContactGraceTime = 0.12f;

	constexpr float kWallContactClipEpsilon = 0.0005f;

	constexpr float kWallDepenetrationAllowedDistance = 0.004f;

	constexpr float kWallDepenetrationMaxDistance = 0.10f;

	constexpr int kWallDepenetrationMaxIterations = 4;

	constexpr float kWallDepenetrationMinNormalY = -0.35f;

	constexpr float kWallDepenetrationMaxNormalY = 0.68f;

	constexpr float kFullCapsuleWallDepenetrationMaxNormalY = 0.45f;

	constexpr float kLedgeVerticalIgnoreHeightRatio = 0.45f;

	constexpr int kHorizontalMoveMaxIterations = 1;

	constexpr float kCeilingNormalY = -0.20f;

	constexpr float kVerticalSideNormalY = 0.20f;

	constexpr float kSlopeGraceNormalY = 0.28f;

	constexpr float kSlopeGroundFollowPadding = 0.05f;

	constexpr float kTransformWriteEpsilonSq = 1.0e-10f;

	constexpr float kPi = kAppPi;

	constexpr float kTwoPi = DirectX::XM_2PI;

	constexpr float kRotationWriteEpsilon = 1.0e-5f;

	constexpr uint16_t kDefaultShadowCollisionMask =
		static_cast<uint16_t>(Physics::CollisionGroup::Default) |
		static_cast<uint16_t>(Physics::CollisionGroup::Static) |
		static_cast<uint16_t>(Physics::CollisionGroup::Trigger);

	constexpr uint16_t kDefaultCharacterCollisionMask =
		static_cast<uint16_t>(Physics::CollisionGroup::Default) |
		static_cast<uint16_t>(Physics::CollisionGroup::Static) |
		static_cast<uint16_t>(Physics::CollisionGroup::Trigger);

	constexpr uint32_t kDefaultGroundTypeMask =
		static_cast<uint32_t>(Physics::CollisionType::Ground) |
		static_cast<uint32_t>(Physics::CollisionType::Default);

	constexpr uint32_t kDefaultCharacterBlockTypeMask =
		static_cast<uint32_t>(Physics::CollisionType::Default) |
		static_cast<uint32_t>(Physics::CollisionType::Ground) |
		static_cast<uint32_t>(Physics::CollisionType::Bump);


	MathVector3 MakeVector3(const DirectX::XMFLOAT3& value);


	DirectX::XMFLOAT3 MakeFloat3(const MathVector3& value);


	void SanitizeCharacterController(cmp_Player& player);

}
