#include "Pch.h"
#include "Scr/Game/Player/sys_MovementFeel.h"
#include "Framework/Core/ExceptionDiagnostics.h"
#include "Scr/Game/Shared/GameUpdateLimits.h"

#include "Scr/Game/Player/cmp_Player.h"
#include "Scr/Game/Stage/sys_GoalCelebration.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"

namespace
{
	using DirectX::XMFLOAT3;

	// ばねは細かく刻んで解く。フレームレートが落ちても弾み方が変わらないように。
	constexpr float kSpringStep = 1.0f / 240.0f;
	constexpr float kTeleportDistance = 3.0f;
	constexpr float kDegToRad = 3.14159265f / 180.0f;
	// 空中では上下のふわふわをこの割合に抑える（跳んだ弧を邪魔しない程度に残す）。
	constexpr float kAirBobScale = 0.7f;
	// 走る速さのこの割合を下回ったら「止まっている」とみなし始める。
	constexpr float kStillRunRatio = 0.25f;

	struct Settings
	{
		bool enabled = true;
		float squash = 1.0f;              // 伸び縮みの強さ
		float leanDegrees = 9.0f;         // 走った向きへの傾きの最大
		float turnLean = 1.0f;            // 曲がる時・止まる時に傾く強さ
		// ---- ゴーストの浮遊 ----
		// 足が地面に着いて見えると浮遊感が出ないので、はっきり浮かせて大きくゆっくり上下させる。
		bool hover = true;
		float hoverHeight = 0.22f;        // 足元から体を浮かせる高さ（m）。見た目だけ
		float bobAmplitude = 0.09f;       // ふわふわ上下する幅（m）
		float bobHz = 0.42f;              // ふわふわの速さ
		float swayDegrees = 4.0f;         // ゆらゆら揺れる角度
		// 体の遅れ。動き出すと体が少し置いていかれ、止まると行き過ぎてから戻る。
		// 重さの無いものが空気の中を動いているように見せる。
		float driftSeconds = 0.06f;       // 速さに対する遅れ（秒）。遅れる距離 = 速さ × これ
		float driftMax = 0.22f;           // 遅れる距離の上限（m）
		// 静止時の浮遊。止まると上下が大きくなり、その場をゆっくり8の字に漂い、
		// 上下に合わせて体がわずかに伸び縮みする（息をしているように）。動き出すと消える。
		float idleBobBoost = 1.8f;        // 静止時の上下の幅の倍率
		float idleWanderRadius = 0.07f;   // その場で漂う半径（m）
		float idleWanderHz = 0.16f;       // 漂う速さ
		float idleBreath = 0.04f;         // 上下に合わせた伸び縮み（割合）
	};

	Settings& GetSettings()
	{
		static Settings settings;
		return settings;
	}

	float Saturate(float v)
	{
		return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f;
	}

	float Length(const XMFLOAT3& a) { return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z); }

	bool ShouldRunGameSimulationSafe()
	{
		try
		{
			return EditorRuntimeState::ShouldRunGameSimulation();
		}
		catch (...)
		{
			return false;
		}
	}

	float RealDeltaSeconds()
	{
		float dt = 1.0f / 60.0f;
		try { dt = static_cast<float>(FpsCounter::Instance().GetDeltaSeconds()); }
		catch (...)
		{
			static std::atomic_flag s_exceptionReported = ATOMIC_FLAG_INIT;
			Debug::LogCaughtExceptionOnceNoThrow(s_exceptionReported, "sys_MovementFeel", "フレーム計測値の取得（既定値を使用）");
		}
		if (!std::isfinite(dt) || dt < 0.0f) dt = 0.0f;
		return (std::min)(dt, GameUpdateLimits::kMaxDeltaSeconds);
	}

	// 目標へ引き寄せるばね。stiffness が大きいほど速く、damping が小さいほど弾む。
	struct Spring
	{
		float value = 0.0f;
		float velocity = 0.0f;

		void Step(float target, float stiffness, float damping, float dt)
		{
			float remaining = dt;
			while (remaining > 1.0e-6f)
			{
				const float h = (std::min)(remaining, kSpringStep);
				velocity += ((target - value) * stiffness - velocity * damping) * h;
				value += velocity * h;
				remaining -= h;
			}
			if (!std::isfinite(value) || !std::isfinite(velocity)) { value = 0.0f; velocity = 0.0f; }
		}

		void Reset() { value = 0.0f; velocity = 0.0f; }
	};

	// ワールドの軸 axis（単位ベクトル）まわりに angle 回す行列（行ベクトル用）。
	Math::Matrix AxisRotationRowMajor(const XMFLOAT3& k, float angle)
	{
		const float c = std::cos(angle);
		const float s = std::sin(angle);
		const float t = 1.0f - c;
		// 列ベクトルのロドリゲスの式を転置したもの: c*I - s*K + t*k*k^T
		Math::Matrix m = Math::Matrix::Identity;
		m._11 = c + t * k.x * k.x;       m._12 = s * k.z + t * k.x * k.y;  m._13 = -s * k.y + t * k.x * k.z;
		m._21 = -s * k.z + t * k.y * k.x; m._22 = c + t * k.y * k.y;      m._23 = s * k.x + t * k.y * k.z;
		m._31 = s * k.y + t * k.z * k.x;  m._32 = -s * k.x + t * k.z * k.y; m._33 = c + t * k.z * k.z;
		return m;
	}
}

// =====================================================================
// Impl
// =====================================================================
class ECS::sys_MovementFeel::Impl
{
public:
	bool wasActive = false;

	// ---- プレイヤー ----
	bool hasPrevPlayer = false;
	ECS::Entity playerEntity{};
	XMFLOAT3 playerPos{};
	XMFLOAT3 velocity{};
	XMFLOAT3 accel{};
	bool grounded = true;
	float airTime = 0.0f;
	float fallSpeed = 0.0f;
	float moveSpeed = 5.0f;

	// ---- 見た目のばね ----
	Spring stretch;     // 縦の伸び（+で伸びる、-でつぶれる）
	Spring leanX;       // 傾き（ワールドX方向へ、ラジアン）
	Spring leanZ;
	// ---- 浮遊 ----
	float hoverTime = 0.0f;   // ふわふわの時計
	Spring hoverLift;         // 浮かせる高さ（着地で一瞬沈み、ふわっと戻る）
	Spring driftX;            // 体の遅れ（ワールドX、m）
	Spring driftZ;
	Spring glide;             // 滑空の度合い（0..1）
	Spring stillness;         // 止まっている度合い（0..1）。止まってから少しずつ上がる
	bool gliding = false;
	Math::Matrix pose = Math::Matrix::Identity;

	void ResetPlayerPose(ECS::World& world)
	{
		world.View<cmp_Player>([&](ECS::Entity e, cmp_Player&)
			{
				if (auto* renderer = world.Get<cmp_ModelRenderer>(e))
				{
					renderer->m_runtimeVisualPoseActive = false;
					renderer->m_runtimeVisualPose = Math::Matrix::Identity;
					renderer->m_runtimeVisualPrevPose = Math::Matrix::Identity;
				}
			});
	}

	void Clear()
	{
		hasPrevPlayer = false;
		velocity = XMFLOAT3(0.0f, 0.0f, 0.0f);
		accel = XMFLOAT3(0.0f, 0.0f, 0.0f);
		grounded = true;
		airTime = 0.0f;
		fallSpeed = 0.0f;
		stretch.Reset();
		leanX.Reset();
		leanZ.Reset();
		hoverTime = 0.0f;
		hoverLift.Reset();
		driftX.Reset();
		driftZ.Reset();
		glide.Reset();
		stillness.Reset();
		gliding = false;
		pose = Math::Matrix::Identity;
	}

	void Update(ECS::World& world, float dt)
	{
		const Settings& cfg = GetSettings();

		bool found = false;
		bool playerGrounded = true;
		bool gameOver = false;
		world.View<cmp_Player>([&](ECS::Entity e, cmp_Player& player)
			{
				if (found) return;
				found = true;
				playerEntity = e;
				playerGrounded = player.m_grounded;
				gameOver = player.m_gameOver;
				gliding = player.m_runtimeGliding;
				if (std::isfinite(player.m_moveSpeed) && player.m_moveSpeed > 0.5f) moveSpeed = player.m_moveSpeed;
			});
		if (!found)
		{
			hasPrevPlayer = false;
			return;
		}

		// ゴール演出で棺桶に入る間は、体の位置と形を演出が決める。浮遊・漂い・揺れは足さない（ゲームオーバーと同じ扱い）。
		// 足したままだと、浮かせた高さや漂いのぶん体がずれて、棺桶からはみ出していた。
		const bool heldByGoal = GoalCelebration::HoldsPlayerBody();
		if (heldByGoal)
		{
			// 棺桶の場面は、入った瞬間の浮きの高さを体の位置へ取り込んで始める（GoalCelebration の coffinStartLift）。
			// なのでここでは同じフレームで浮き・揺れ・傾きを一度に外す。少しずつ沈ませると、
			// 取り込んだ分と二重に掛かったり、体がガクッと下がって見えたりする。
			for (Spring* spring : { &hoverLift, &driftX, &driftZ, &leanX, &leanZ, &stretch, &glide, &stillness })
			{
				spring->value = 0.0f;
				spring->velocity = 0.0f;
			}
			if (auto* renderer = world.Get<cmp_ModelRenderer>(playerEntity))
			{
				renderer->m_runtimeVisualPoseActive = false;
				renderer->m_runtimeVisualPose = Math::Matrix::Identity;
				renderer->m_runtimeVisualPrevPose = Math::Matrix::Identity;
			}
			pose = Math::Matrix::Identity;
			hasPrevPlayer = false;
			return;
		}

		const auto* tr = world.Get<ECS::TransformComponent>(playerEntity);
		if (!tr) return;
		const Math::Vector3 p = tr->world.Translation();
		const XMFLOAT3 pos(p.x, p.y, p.z);

		// ---- 速さ・加速度 ----
		bool teleported = !hasPrevPlayer;
		if (hasPrevPlayer && dt > 1.0e-5f)
		{
			const XMFLOAT3 delta(pos.x - playerPos.x, pos.y - playerPos.y, pos.z - playerPos.z);
			if (Length(delta) > kTeleportDistance)
			{
				teleported = true;
			}
			else
			{
				const XMFLOAT3 raw(delta.x / dt, delta.y / dt, delta.z / dt);
				const float a = (std::min)(1.0f, dt * 20.0f);
				const XMFLOAT3 next(
					velocity.x + (raw.x - velocity.x) * a,
					velocity.y + (raw.y - velocity.y) * a,
					velocity.z + (raw.z - velocity.z) * a);
				const XMFLOAT3 rawAccel((next.x - velocity.x) / dt, 0.0f, (next.z - velocity.z) / dt);
				const float b = (std::min)(1.0f, dt * 10.0f);
				accel.x += (rawAccel.x - accel.x) * b;
				accel.z += (rawAccel.z - accel.z) * b;
				velocity = next;
			}
		}
		if (teleported)
		{
			velocity = XMFLOAT3(0.0f, 0.0f, 0.0f);
			accel = XMFLOAT3(0.0f, 0.0f, 0.0f);
			airTime = 0.0f;
			fallSpeed = 0.0f;
		}
		playerPos = pos;
		hasPrevPlayer = true;

		const bool wasGrounded = grounded;
		grounded = playerGrounded || gameOver;
		if (!grounded)
		{
			airTime += dt;
			fallSpeed = (std::max)(fallSpeed, -velocity.y);
		}

		const float hSpeed = std::sqrt(velocity.x * velocity.x + velocity.z * velocity.z);
		const float run = Saturate(hSpeed / (std::max)(moveSpeed, 0.5f));

		// ---- 跳んだ / 着地した ----
		const bool jumped = !teleported && !gameOver && wasGrounded && !grounded && velocity.y > 1.0f;
		const bool landed = !teleported && !gameOver && !wasGrounded && grounded && airTime > 0.15f;
		const float impact = landed ? Saturate(fallSpeed / 12.0f) : 0.0f;
		if (grounded)
		{
			airTime = 0.0f;
			fallSpeed = 0.0f;
		}

		UpdatePlayerPose(world, dt, cfg, run, jumped, landed, impact, gameOver);
	}

	// ゴーストの浮遊の高さ。ふだんは足元から少し浮いて、ゆっくり上下する。
	// 着地すると一瞬沈んで、ふわっと元の高さへ戻る。空中では上下を小さくする（跳んだ弧を邪魔しない）。
	float BobPhase(const Settings& cfg) const
	{
		return hoverTime * (std::max)(cfg.bobHz, 0.0f) * DirectX::XM_2PI;
	}

	// 止まっている度合い。地上でほぼ動いていない時に、ゆっくり 1 へ近づく（動くとすぐ下がる）。
	float ResolveStillness(float dt, float run, bool gameOver)
	{
		const bool still = grounded && !gameOver && run < kStillRunRatio;
		const float target = still ? 1.0f - run / kStillRunRatio : 0.0f;
		// 止まる時は約0.6秒かけて、動き出す時は素早く。
		if (target > stillness.value) stillness.Step(target, 10.0f, 6.5f, dt);
		else stillness.Step(target, 80.0f, 18.0f, dt);
		return Saturate(stillness.value);
	}

	float ResolveHoverOffset(const Settings& cfg, float dt, bool landed, float impact, bool gameOver, float still01)
	{
		if (!cfg.hover || gameOver)
		{
			hoverLift.Step(0.0f, 60.0f, 14.0f, dt);
			return hoverLift.value;
		}
		hoverTime += dt;
		if (landed) hoverLift.velocity -= (0.6f + impact * 1.6f);
		hoverLift.Step((std::max)(cfg.hoverHeight, 0.0f), 70.0f, 7.0f, dt);

		const float idleBoost = 1.0f + ((std::max)(cfg.idleBobBoost, 1.0f) - 1.0f) * still01;
		const float bobScale = (grounded ? 1.0f : kAirBobScale) * idleBoost;
		const float bob = std::sin(BobPhase(cfg)) * (std::max)(cfg.bobAmplitude, 0.0f) * bobScale;
		return hoverLift.value + bob;
	}

	// 体の遅れ。動いている向きと逆へ体をずらし、弱めのばねで戻す。
	// 止まった瞬間は、ばねが行き過ぎて体が少し前へ流れてから戻る（ふわっと止まる）。
	XMFLOAT3 ResolveDriftOffset(const Settings& cfg, float dt, bool gameOver)
	{
		float targetX = 0.0f;
		float targetZ = 0.0f;
		if (cfg.hover && !gameOver)
		{
			const float seconds = (std::max)(cfg.driftSeconds, 0.0f);
			const float maxDrift = (std::max)(cfg.driftMax, 0.0f);
			targetX = -velocity.x * seconds;
			targetZ = -velocity.z * seconds;
			const float len = std::sqrt(targetX * targetX + targetZ * targetZ);
			if (len > maxDrift && len > 1.0e-5f)
			{
				targetX *= maxDrift / len;
				targetZ *= maxDrift / len;
			}
		}
		driftX.Step(targetX, 45.0f, 7.5f, dt);
		driftZ.Step(targetZ, 45.0f, 7.5f, dt);
		return XMFLOAT3(driftX.value, 0.0f, driftZ.value);
	}

	// 静止時にその場をゆっくり8の字に漂う（XとZを違う速さで揺らすリサージュ曲線）。
	XMFLOAT3 ResolveIdleWander(const Settings& cfg, bool gameOver, float still01) const
	{
		if (!cfg.hover || gameOver || still01 <= 0.0f) return XMFLOAT3(0.0f, 0.0f, 0.0f);
		const float radius = (std::max)(cfg.idleWanderRadius, 0.0f) * still01;
		const float phase = hoverTime * (std::max)(cfg.idleWanderHz, 0.0f) * DirectX::XM_2PI;
		return XMFLOAT3(std::sin(phase) * radius, 0.0f, std::sin(phase * 2.0f + 0.6f) * radius * 0.6f);
	}

	// 上下に合わせた伸び縮み。上がっている間は少し伸び、下がっている間は少し縮む。
	float ResolveIdleBreath(const Settings& cfg, bool gameOver, float still01) const
	{
		if (!cfg.hover || gameOver) return 0.0f;
		return std::cos(BobPhase(cfg)) * (std::max)(cfg.idleBreath, 0.0f) * still01;
	}

	// ゆらゆら揺れる。前後と左右を別の速さで揺らし、止まっている時も生きているように見せる。
	// 滑空中は揺れを大きく速くして、風に乗っている感じを出す。
	// 静止時は少し大きく揺らす。
	Math::Matrix ResolveSwayRotation(const Settings& cfg, bool gameOver, float glide01, float still01) const
	{
		if (!cfg.hover || gameOver) return Math::Matrix::Identity;
		const float amp = (std::max)(cfg.swayDegrees, 0.0f) * kDegToRad * (1.0f + glide01 * 1.5f + still01 * 0.5f);
		const float speed = 1.0f + glide01 * 0.8f;
		const float roll = std::sin(hoverTime * 0.83f * DirectX::XM_2PI * speed * 0.5f) * amp;
		const float pitch = std::sin(hoverTime * 0.61f * DirectX::XM_2PI * speed * 0.5f + 1.7f) * amp * 0.7f;
		return Math::Matrix::CreateRotationZ(roll) * Math::Matrix::CreateRotationX(pitch);
	}

	// 跳ぶと伸び、着地でつぶれて弾む。走る向き・曲がる内側へ傾く。
	void UpdatePlayerPose(ECS::World& world, float dt, const Settings& cfg, float run,
		bool jumped, bool landed, float impact, bool gameOver)
	{
		auto* renderer = world.Get<cmp_ModelRenderer>(playerEntity);
		if (!renderer) return;

		const float squash = (std::max)(cfg.squash, 0.0f);
		if (jumped) stretch.velocity += 3.2f * squash;
		if (landed) stretch.velocity -= (2.2f + impact * 6.5f) * squash;

		// 空中では上昇・落下の速さに合わせて少し伸びる。地上では元の形へ。
		float stretchTarget = 0.0f;
		if (!grounded && !gameOver) stretchTarget = std::clamp(std::fabs(velocity.y) * 0.012f, 0.0f, 0.10f) * squash;
		stretch.Step(stretchTarget, 260.0f, 11.0f, dt);
		stretch.value = std::clamp(stretch.value, -0.38f, 0.38f);

		// 傾き: 走る向きへ前のめり + 加速度の向き（曲がる内側・止まる時は後ろ）。
		float targetX = 0.0f;
		float targetZ = 0.0f;
		if (!gameOver)
		{
			const float maxLean = (std::max)(cfg.leanDegrees, 0.0f) * kDegToRad;
			const float hSpeed = std::sqrt(velocity.x * velocity.x + velocity.z * velocity.z);
			if (hSpeed > 1.0e-3f)
			{
				targetX = velocity.x / hSpeed * run * maxLean * 0.55f;
				targetZ = velocity.z / hSpeed * run * maxLean * 0.55f;
			}
			const float accelScale = 0.012f * (std::max)(cfg.turnLean, 0.0f);
			targetX += accel.x * accelScale;
			targetZ += accel.z * accelScale;
			const float len = std::sqrt(targetX * targetX + targetZ * targetZ);
			if (len > maxLean && len > 1.0e-5f)
			{
				targetX *= maxLean / len;
				targetZ *= maxLean / len;
			}
			// 空中は傾きを半分に。
			if (!grounded) { targetX *= 0.5f; targetZ *= 0.5f; }
		}
		leanX.Step(targetX, 120.0f, 14.0f, dt);
		leanZ.Step(targetZ, 120.0f, 14.0f, dt);

		// 滑空中は少し横へ広がって平たくなる（布が風をはらむように）。
		glide.Step(gliding && !gameOver ? 1.0f : 0.0f, 90.0f, 16.0f, dt);
		const float glide01 = Saturate(glide.value);

		const float still01 = ResolveStillness(dt, run, gameOver);

		// 体積を保つように、縦に伸びたら横は細く。
		const float stretchTotal = stretch.value + ResolveIdleBreath(cfg, gameOver, still01);
		const float sy = (1.0f + stretchTotal) * (1.0f - 0.07f * glide01);
		const float sxz = (1.0f / std::sqrt((std::max)(1.0f + stretchTotal, 0.2f))) * (1.0f + 0.09f * glide01);
		Math::Matrix next = Math::Matrix::CreateScale(sxz, sy, sxz);
		next = next * ResolveSwayRotation(cfg, gameOver, glide01, still01);
		const float leanAngle = std::sqrt(leanX.value * leanX.value + leanZ.value * leanZ.value);
		if (leanAngle > 1.0e-5f)
		{
			// 傾ける向き d へ、上を倒す軸は cross(上, d) = (dz, 0, -dx)。
			const float dx = leanX.value / leanAngle;
			const float dz = leanZ.value / leanAngle;
			next = next * AxisRotationRowMajor(XMFLOAT3(dz, 0.0f, -dx), leanAngle);
		}
		// 最後に体を浮かせ、動きに少し遅れさせ、静止時は漂わせる（足元を軸に回した後で動かす）。
		const XMFLOAT3 drift = ResolveDriftOffset(cfg, dt, gameOver);
		const XMFLOAT3 wander = ResolveIdleWander(cfg, gameOver, still01);
		const float lift = ResolveHoverOffset(cfg, dt, landed, impact, gameOver, still01);
		next = next * Math::Matrix::CreateTranslation(drift.x + wander.x, lift, drift.z + wander.z);

		renderer->m_runtimeVisualPrevPose = renderer->m_runtimeVisualPoseActive ? pose : next;
		pose = next;
		renderer->m_runtimeVisualPose = pose;
		renderer->m_runtimeVisualPoseActive = true;
	}
};

// =====================================================================
// sys_MovementFeel
// =====================================================================
ECS::sys_MovementFeel::sys_MovementFeel()
	: m_impl(std::make_unique<Impl>())
{
}

ECS::sys_MovementFeel::~sys_MovementFeel() = default;

void ECS::sys_MovementFeel::PreDraw(World& world)
{
	const bool running = ShouldRunGameSimulationSafe() && !world.IsInitializationPass();
	if (!running || !GetSettings().enabled)
	{
		// Edit中は何もしない。Playを止めた瞬間にカメラとプレイヤーの形を元へ戻す。
		if (m_impl->wasActive)
		{
			m_impl->ResetPlayerPose(world);
			m_impl->Clear();
		}
		m_impl->wasActive = false;
		return;
	}

	if (!m_impl->wasActive) m_impl->Clear();
	m_impl->wasActive = true;

	// F3 の Editor Play Pause 中と、ポーズメニュー中は止める（形もそのまま保つ）。
	const bool paused = GamePauseState::IsEditorPlayPaused() || GamePauseState::IsStopPaused();
	const float dt = paused ? 0.0f : RealDeltaSeconds();
	if (dt <= 0.0f) return;
	m_impl->Update(world, dt);
}

void ECS::sys_MovementFeel::ExportToEditor(World& world)
{
	if (!ImGui::GetCurrentContext()) return;
	try
	{
		if (!EditorRuntimeState::IsEditorUiFrameVisible()) return;
	}
	catch (...)
	{
		return;
	}

	// sys_GameFeel / sys_GimmickFx と同じ「Gameplay Debug Keys」へ追記する。
	if (!ImGui::Begin("ゲームプレイ・デバッグキー###Gameplay Debug Keys"))
	{
		ImGui::End();
		return;
	}

	if (ImGui::CollapsingHeader("Movement Feel（動いた時の手応え）"))
	{
		Settings& cfg = GetSettings();
		ImGui::PushID("MovementFeel");
		if (ImGui::Checkbox("有効", &cfg.enabled) && !cfg.enabled)
		{
			m_impl->ResetPlayerPose(world);
			m_impl->Clear();
		}

		ImGui::DragFloat("伸び縮み", &cfg.squash, 0.01f, 0.0f, 3.0f, "x%.2f");
		ImGui::DragFloat("走る向きへの傾き", &cfg.leanDegrees, 0.1f, 0.0f, 30.0f, "%.1f 度");
		ImGui::DragFloat("曲がる・止まる時の傾き", &cfg.turnLean, 0.01f, 0.0f, 3.0f, "x%.2f");
		ImGui::Checkbox("ゴーストの浮遊（ふわふわ・ゆらゆら）", &cfg.hover);
		if (cfg.hover)
		{
			ImGui::DragFloat("浮かせる高さ", &cfg.hoverHeight, 0.002f, 0.0f, 0.5f, "%.3f m");
			ImGui::DragFloat("上下の幅", &cfg.bobAmplitude, 0.001f, 0.0f, 0.3f, "%.3f m");
			ImGui::DragFloat("上下の速さ", &cfg.bobHz, 0.01f, 0.0f, 3.0f, "%.2f Hz");
			ImGui::DragFloat("揺れの角度", &cfg.swayDegrees, 0.05f, 0.0f, 15.0f, "%.1f 度");
			ImGui::DragFloat("体の遅れ", &cfg.driftSeconds, 0.002f, 0.0f, 0.3f, "%.3f 秒");
			ImGui::DragFloat("遅れる距離の上限", &cfg.driftMax, 0.005f, 0.0f, 1.0f, "%.2f m");
			ImGui::SeparatorText("止まっている時");
			ImGui::DragFloat("上下の幅の倍率", &cfg.idleBobBoost, 0.01f, 1.0f, 4.0f, "x%.2f");
			ImGui::DragFloat("その場で漂う半径", &cfg.idleWanderRadius, 0.002f, 0.0f, 0.3f, "%.3f m");
			ImGui::DragFloat("漂う速さ", &cfg.idleWanderHz, 0.005f, 0.0f, 1.0f, "%.2f Hz");
			ImGui::DragFloat("息をするような伸び縮み", &cfg.idleBreath, 0.002f, 0.0f, 0.15f, "%.3f");
			ImGui::Text("止まっている度合い %.2f", Saturate(m_impl->stillness.value));
		}

		ImGui::Text("伸び %+.2f / 傾き %.1f 度", m_impl->stretch.value,
			std::sqrt(m_impl->leanX.value * m_impl->leanX.value + m_impl->leanZ.value * m_impl->leanZ.value) / kDegToRad);
		ImGui::TextDisabled("見た目だけ変わります（当たり判定・カメラには影響しません）。設定は保存されません。");
		ImGui::PopID();
	}

	ImGui::End();
}

namespace HRGen_sys_MovementFeel
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_MovementFeel);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_MovementFeel>();
	}

	static void Cmd_Rebuild(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		if (host.RebuildScenePipelines) host.RebuildScenePipelines(scene);
		if (host.Log)
		{
			const std::string message = HotReload::MakeCommandLabel(kTypeKey, ": rebuild requested");
			host.Log(message.c_str());
		}
	}
}

void Register_sys_MovementFeel(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		// プレイヤーが動いた後、描画より前に見た目の形を決める。
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_MovementFeel, 990, &HRGen_sys_MovementFeel::InstallFeature);
	}

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_MovementFeel, &HRGen_sys_MovementFeel::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_MovementFeel::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_MovementFeel::kTypeKey);
		host.Log(message.c_str());
	}
	(void)scene;
}
