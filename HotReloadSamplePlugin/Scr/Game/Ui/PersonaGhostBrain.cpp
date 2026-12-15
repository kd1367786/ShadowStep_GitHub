#include "Pch.h"
#include "Scr/Game/Ui/PersonaGhostBrain.h"

#include <algorithm>
#include <cmath>

namespace
{
	using Particle = HRShader::PersonaGhostFxShader::ParticleType;

	constexpr float kPi = 3.14159265f;
	constexpr float kTwoPi = 2.0f * kPi;

	// なつき度はシーンをまたいで覚えておく（ステージから戻ってきても仲良しのまま）。
	float g_affection = 0.0f;

	float Approach(float current, float target, float rate, float dt)
	{
		// 指数的に寄せる。rate は1秒あたりの寄り具合。
		const float k = 1.0f - std::exp(-rate * dt);
		return current + (target - current) * k;
	}

	float Sign(float v) { return v < 0.0f ? -1.0f : 1.0f; }

	float WrapAngle(float a)
	{
		while (a > kPi) a -= kTwoPi;
		while (a < -kPi) a += kTwoPi;
		return a;
	}
}

namespace ECS
{
	void PersonaGhostBrain::Spring::Step(float target, float stiffness, float damping, float dt)
	{
		// 半陰的オイラー。dt は呼ぶ側で 1/120 秒以下に刻む。
		const float accel = (target - value) * stiffness - velocity * damping;
		velocity += accel * dt;
		value += velocity * dt;
		if (!std::isfinite(value) || !std::isfinite(velocity))
		{
			value = target;
			velocity = 0.0f;
		}
	}

	PersonaGhostBrain::PersonaGhostBrain()
	{
		Reset();
	}

	float PersonaGhostBrain::GetAffection() { return g_affection; }
	void PersonaGhostBrain::SetAffection(float value)
	{
		g_affection = std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : 0.0f;
	}

	void PersonaGhostBrain::Reset()
	{
		m_noseBubble.Reset();
		m_mood = Mood::Normal;
		m_moodTime = 0.0f;
		m_moodDuration = 0.0f;
		m_sounds = Sound_None;
		m_motions = Motion_None;
		m_gaze = { 0.45f, 0.05f };
		m_lastPointerMoveTime = -100.0f;
		m_hasLastPointer = false;
		m_glanceTimer = 2.0f;
		m_glance = { 0.0f, 0.0f };
		m_hover = 0.0f;
		m_wasHover = false;
		m_petSide = 0.0f;
		m_pressOnGhost = false;
		m_dragPetted = false;
		m_pressTime = 0.0f;
		m_pressTravel = 0.0f;
		m_strokeDir = 0.0f;
		m_strokeTravel = 0.0f;
		m_spinAccum = 0.0f;
		m_hasPointerAngle = false;
		m_padHoldTime = 0.0f;
		m_pokeHeat = 0.0f;
		m_petLevel = 0.0f;
		m_petActive = 0.0f;
		m_heartTimer = 0.0f;
		m_idleTime = 0.0f;
		m_effectTimer = 0.0f;
		m_debugPetTime = 0.0f;
		m_squash = {};
		m_hop = {};
		m_lean = {};
		m_hand = {};
		m_joy = 0.0f;
		m_joyMilestone = 0;
		m_joyFullTimer = 0.0f;
		m_trailCount = 0;
		m_trailBroken = true;
		m_trailEmitTimer = 0.0f;
		m_sparkleTimer = 0.0f;
		m_handActive = false;
		m_handTarget = 0.0f;
		m_petAmount = 0.0f;
		m_strokeSoundCooldown = 0.0f;
		m_kickGlance = 0.0f;
		for (auto& p : m_particles) p.alive = false;
	}

	float PersonaGhostBrain::Random01()
	{
		// xorshift32。見た目のばらつきにしか使わない。
		m_seed ^= m_seed << 13;
		m_seed ^= m_seed >> 17;
		m_seed ^= m_seed << 5;
		return static_cast<float>(m_seed & 0xFFFFFFu) / static_cast<float>(0xFFFFFFu);
	}

	DirectX::XMFLOAT2 PersonaGhostBrain::ToLocal(const Input& in, const DirectX::XMFLOAT2& screen) const
	{
		const float rot = DirectX::XMConvertToRadians(in.ghostRotationDegrees);
		const float s = std::sin(-rot);
		const float c = std::cos(-rot);
		const float dx = screen.x - in.ghostCenter.x;
		const float dy = screen.y - in.ghostCenter.y;
		const float h = (std::max)(in.ghostHeight, 1.0e-4f);
		return { (dx * c - dy * s) / h, (dx * s + dy * c) / h };
	}

	void PersonaGhostBrain::SetMood(Mood mood, float seconds)
	{
		if (m_mood != mood)
		{
			m_moodTime = 0.0f;
			m_effectTimer = 0.0f;
		}
		m_mood = mood;
		m_moodDuration = seconds;
	}

	// ---------------------------------------------------------------
	// エディタの確認用
	// ---------------------------------------------------------------

	void PersonaGhostBrain::DebugSetMood(Mood mood, float seconds)
	{
		if (mood == Mood::Love) { StartLove(); return; }
		SetMood(mood, seconds);
		if (mood == Mood::Grumpy) m_motions |= Motion_Grumpy;
		if (mood == Mood::Sleeping || mood == Mood::Sleepy) m_idleTime = 30.0f;
	}

	void PersonaGhostBrain::DebugPoke()
	{
		Poke({ RandomRange(-0.12f, 0.12f), RandomRange(-0.25f, -0.05f) });
	}

	void PersonaGhostBrain::DebugPet(float seconds)
	{
		m_debugPetTime = (std::max)(m_debugPetTime, seconds);
	}

	// ---------------------------------------------------------------
	// 反応
	// ---------------------------------------------------------------

	void PersonaGhostBrain::Spawn(Particle type, const DirectX::XMFLOAT2& pos, const DirectX::XMFLOAT2& vel, float size, float life)
	{
		// 空きが無ければ一番進んだものを上書きする。
		ParticleState* slot = nullptr;
		float oldest = -1.0f;
		for (auto& p : m_particles)
		{
			if (!p.alive) { slot = &p; break; }
			const float progress = p.age / (std::max)(p.life, 0.01f);
			if (progress > oldest) { oldest = progress; slot = &p; }
		}
		if (!slot) return;
		slot->alive = true;
		slot->type = type;
		slot->position = pos;
		slot->velocity = vel;
		slot->age = 0.0f;
		slot->life = (std::max)(life, 0.05f);
		slot->size = size;
		slot->phase = RandomRange(0.0f, kTwoPi);
	}

	DirectX::XMFLOAT2 PersonaGhostBrain::TempleSpawn(float dx, float dy) const
	{
		// こめかみから、顔の外側（横）と上へ少しずらした所。
		return { m_anchorTemple.x + dx * m_anchorSide, m_anchorTemple.y + dy };
	}

	void PersonaGhostBrain::UpdateBubble(float dt)
	{
		m_noseBubble.Update(dt, m_mood == Mood::Sleeping);
	}

	void PersonaGhostBrain::WakeUp()
	{
		SetMood(Mood::Surprised, 0.8f);
		m_hop.velocity -= 0.45f;
		Spawn(Particle::Sweat, TempleSpawn(0.03f, -0.03f), { 0.02f * m_anchorSide, 0.10f }, 0.05f, 0.9f);
		m_sounds |= Sound_Wake;
		m_motions |= Motion_Poke;
	}

	void PersonaGhostBrain::StartLove()
	{
		// 喜びが満タン: 大喜び。弾んで、人魂の輪とキラキラを散らす。
		SetMood(Mood::Love, 1.8f);
		m_hop.velocity -= 0.55f;
		m_squash.velocity += 3.0f;
		for (int i = 0; i < 8; ++i)
		{
			const float a = kTwoPi * i / 8.0f;
			Spawn(Particle::Wisp, { 0.0f, -0.05f }, { std::cos(a) * 0.34f, std::sin(a) * 0.34f - 0.05f }, 0.07f, 1.1f);
		}
		for (int i = 0; i < 5; ++i)
		{
			Spawn(Particle::Sparkle, { RandomRange(-0.35f, 0.35f), RandomRange(-0.40f, 0.10f) }, { 0.0f, -0.04f }, RandomRange(0.05f, 0.08f), 0.7f);
		}
		m_sounds |= Sound_Love;
		g_affection = (std::min)(g_affection + 0.25f, 1.0f);
	}

	void PersonaGhostBrain::AddJoy(float amount)
	{
		if (amount <= 0.0f || m_joyFullTimer > 0.0f) return;
		m_joy = (std::min)(m_joy + amount, 1.0f);

		// 1/3・2/3 を越えた: 小さく喜ぶ
		const int milestone = (m_joy >= 2.0f / 3.0f) ? 2 : (m_joy >= 1.0f / 3.0f) ? 1 : 0;
		if (milestone > m_joyMilestone && m_joy < 1.0f)
		{
			m_joyMilestone = milestone;
			m_hop.velocity -= 0.18f;
			m_squash.velocity += 1.5f;
			for (int i = 0; i < 3; ++i)
			{
				const float a = -kPi * 0.5f + (i - 1) * 0.7f;
				Spawn(Particle::Wisp, { 0.0f, -0.20f }, { std::cos(a) * 0.22f, std::sin(a) * 0.22f }, 0.055f, 0.9f);
			}
			m_sounds |= Sound_Heart;
		}
		// 満タン: 大喜び。少し見せてから空に戻して、また遊べるようにする
		if (m_joy >= 1.0f)
		{
			m_joyFullTimer = 0.9f;
			StartLove();
		}
	}

	DirectX::XMFLOAT2 PersonaGhostBrain::ToParticleSpace(const Input& in, const DirectX::XMFLOAT2& screen) const
	{
		// 粒は「本体の中心からの相対、本体の高さを1」（回転なし）で置く
		const float h = (std::max)(in.ghostHeight, 1.0e-4f);
		return { (screen.x - in.ghostCenter.x) / h, (screen.y - in.ghostCenter.y) / h };
	}

	void PersonaGhostBrain::AddTrailPoint(const DirectX::XMFLOAT2& screen)
	{
		if (m_trailCount >= kMaxTrail)
		{
			for (int i = 1; i < m_trailCount; ++i) m_trail[static_cast<size_t>(i - 1)] = m_trail[static_cast<size_t>(i)];
			--m_trailCount;
		}
		TrailState& t = m_trail[static_cast<size_t>(m_trailCount++)];
		t.position = screen;
		t.age = 0.0f;
		t.connect = !m_trailBroken;
		m_trailBroken = false;
	}

	void PersonaGhostBrain::Poke(const DirectX::XMFLOAT2& localPoint)
	{
		m_idleTime = 0.0f;
		// ぷにっと潰れて、つつかれた側と逆へ少し傾く。
		m_squash.velocity -= 4.5f;
		m_lean.velocity -= std::clamp(localPoint.x, -0.4f, 0.4f) * 180.0f;
		m_hop.velocity += 0.12f;
		m_petLevel *= 0.3f;
		m_petActive = 0.0f;
		Spawn(Particle::Sparkle, localPoint, { 0.0f, 0.0f }, 0.07f, 0.32f);

		if (m_mood == Mood::Sleeping || m_mood == Mood::Sleepy)
		{
			WakeUp();
			return;
		}

		m_pokeHeat += 1.0f;
		if (m_mood == Mood::Grumpy)
		{
			// 怒っている間につつくと、もっと長引く
			m_moodDuration = (std::max)(m_moodDuration - m_moodTime, 0.0f) + 1.2f;
			m_moodTime = 0.0f;
			Spawn(Particle::Anger, TempleSpawn(0.04f, -0.04f), { 0.0f, 0.0f }, 0.06f, 0.6f);
			m_sounds |= Sound_Grumpy;
			m_motions |= Motion_Poke;
			return;
		}
		if (m_pokeHeat >= 5.0f)
		{
			SetMood(Mood::Grumpy, 3.2f);
			m_pokeHeat = 3.0f;
			Spawn(Particle::Anger, TempleSpawn(0.04f, -0.04f), { 0.0f, 0.0f }, 0.065f, 0.8f);
			m_sounds |= Sound_Grumpy;
			m_motions |= Motion_Grumpy;
			return;
		}
		SetMood(Mood::Surprised, 0.6f);
		m_sounds |= Sound_Poke;
		m_motions |= Motion_Poke;
	}

	void PersonaGhostBrain::Stroke(float amount)
	{
		if (amount <= 0.0f) return;
		m_idleTime = 0.0f;
		m_petLevel = (std::min)(m_petLevel + amount, 1.0f);
		// なでている間だけ「なでられ中」。手を離すか、こするのをやめると すぐ切れる。
		m_petActive = 0.45f;

		// 寝ている時は起こさない（寝たまま人魂だけ出す）
		if (m_mood == Mood::Sleeping) return;
		if (m_mood == Mood::Sleepy) SetMood(Mood::Normal, 0.0f);

		if (m_mood == Mood::Grumpy)
		{
			// なでると機嫌が早く直る
			m_moodDuration -= amount * 2.5f;
			if (m_petLevel > 0.55f) SetMood(Mood::Petted, 0.0f);
			return;
		}
		if (m_petLevel > 0.25f && (m_mood == Mood::Normal || m_mood == Mood::Notice || m_mood == Mood::Surprised))
		{
			SetMood(Mood::Petted, 0.0f);
		}
	}

	// ---------------------------------------------------------------
	// 入力
	// ---------------------------------------------------------------

	void PersonaGhostBrain::UpdateMouse(const Input& in, float dt)
	{
		const float h = (std::max)(in.ghostHeight, 1.0e-4f);
		const bool usable = in.pointerValid && !in.padActive;

		bool over = false;
		DirectX::XMFLOAT2 local{ 0.0f, 0.0f };
		DirectX::XMFLOAT2 delta{ 0.0f, 0.0f };
		if (usable)
		{
			local = ToLocal(in, in.pointer);
			// 縦長の体（頭〜裾）に合わせた楕円。角の先は外す。
			const float ex = local.x / 0.28f;
			const float ey = (local.y - 0.02f) / 0.45f;
			over = ex * ex + ey * ey < 1.0f;
			m_pointerSideX = local.x;

			if (m_hasLastPointer)
			{
				delta = { in.pointer.x - m_lastPointer.x, in.pointer.y - m_lastPointer.y };
				if (std::fabs(delta.x) + std::fabs(delta.y) > 0.0008f) m_lastPointerMoveTime = in.time;
			}
			m_lastPointer = in.pointer;
			m_hasLastPointer = true;
		}
		else
		{
			m_hasLastPointer = false;
		}

		// 重ねた時は気づくだけ（なでたりはしない）
		m_hover = Approach(m_hover, over ? 1.0f : 0.0f, 10.0f, dt);
		if (over && !m_wasHover && m_mood == Mood::Normal)
		{
			SetMood(Mood::Notice, 0.55f);
			m_hop.velocity -= 0.15f;
		}
		m_wasHover = over;

		// ---- クリック ----
		//   本体の上で押して、ほとんど動かさずに離す          → つつく
		//   本体の上で押したまま、左右にこする（往復するたび） → なでる
		//   本体の上で押したまま、周りをぐるぐる回す          → 目が回る
		if (in.pointerPressed)
		{
			m_pressOnGhost = usable && over;
			m_pressTime = 0.0f;
			m_pressTravel = 0.0f;
			m_dragPetted = false;
			m_strokeDir = 0.0f;
			m_strokeTravel = 0.0f;
			m_spinAccum = 0.0f;
			m_hasPointerAngle = false;
			if (m_pressOnGhost) m_squash.velocity -= 1.5f; // 押した手応え
		}

		// 離した瞬間を取りこぼしても、押していなければ必ず終わらせる
		if (!in.pointerDown && !in.pointerReleased)
		{
			if (m_pressOnGhost) m_petActive = 0.0f;
			m_pressOnGhost = false;
		}

		const bool dragging = m_pressOnGhost && in.pointerDown && usable;
		if (dragging)
		{
			m_pressTime += dt;
			m_pressTravel += (std::fabs(delta.x) + std::fabs(delta.y)) / h;

			// 一度なでたら、押している間は「なでられ中」を続ける（往復の合間で途切れて、
			// モーションが頭から流れ直したりしないように）。離した瞬間に終わる。
			if (m_dragPetted) m_petActive = (std::max)(m_petActive, 0.2f);

			// 手で触れている: 少しでも動かしたら、頭が手について行く（動かさずに離せば「つつく」のまま）
			if (over && m_pressTravel > 0.015f)
			{
				m_handActive = true;
				m_handTarget = std::clamp(local.x / 0.26f, -1.0f, 1.0f);
			}
			else if (!over)
			{
				m_handActive = false;
			}

			// こすった軌跡を残す（本体から外れたら線を切る）
			if (over && m_pressTravel > 0.015f)
			{
				m_trailEmitTimer -= dt;
				const bool movedEnough = m_trailCount == 0 || m_trailBroken
					|| std::fabs(in.pointer.x - m_trail[static_cast<size_t>(m_trailCount - 1)].position.x)
					+ std::fabs(in.pointer.y - m_trail[static_cast<size_t>(m_trailCount - 1)].position.y) > 0.006f;
				if (movedEnough || m_trailEmitTimer <= 0.0f)
				{
					AddTrailPoint(in.pointer);
					m_trailEmitTimer = 1.0f / 40.0f;
				}
				// こすっている間ずっと、少しずつゲージが溜まる（速くこするほど早い）
				AddJoy((std::fabs(delta.x) + std::fabs(delta.y)) / h * 0.06f);
				// 手元に小さなキラキラ
				m_sparkleTimer -= dt;
				if (m_sparkleTimer <= 0.0f && std::fabs(delta.x) + std::fabs(delta.y) > 0.002f)
				{
					const DirectX::XMFLOAT2 sp = ToParticleSpace(in, in.pointer);
					Spawn(Particle::Sparkle, { sp.x + RandomRange(-0.03f, 0.03f), sp.y + RandomRange(-0.03f, 0.03f) },
						{ RandomRange(-0.05f, 0.05f), RandomRange(-0.10f, -0.02f) }, RandomRange(0.025f, 0.04f), 0.4f);
					m_sparkleTimer = 0.07f;
				}
			}
			else
			{
				m_trailBroken = true;
			}

			// なでる: こする向きが変わるたび（ある程度動いていれば）1回なでたことにする
			if (over)
			{
				const float dx = delta.x / h;
				if (std::fabs(dx) > 1.0e-4f)
				{
					const float dir = Sign(dx);
					if (dir != m_strokeDir)
					{
						if (m_strokeDir != 0.0f && m_strokeTravel > 0.04f)
						{
							Stroke(0.24f);
							m_dragPetted = true;
							// 折り返し1回ごとにゲージを足し、手元にキラキラを散らす
							AddJoy(0.06f);
							{
								const DirectX::XMFLOAT2 sp = ToParticleSpace(in, in.pointer);
								for (int k = 0; k < 2; ++k)
									Spawn(Particle::Sparkle, sp, { RandomRange(-0.25f, 0.25f), RandomRange(-0.25f, 0.05f) }, RandomRange(0.035f, 0.055f), 0.45f);
							}
							// 手が折り返すたびに「むにっ」と潰れて、なでる音を鳴らす
							m_squash.velocity -= 1.6f;
							m_hop.velocity += 0.05f;
							if (m_strokeSoundCooldown <= 0.0f)
							{
								m_sounds |= Sound_Stroke;
								m_strokeSoundCooldown = 0.12f;
							}
						}
						m_strokeTravel = 0.0f;
						m_strokeDir = dir;
					}
					m_strokeTravel += std::fabs(dx);
				}
			}

			// ぐるぐる: 押したまま本体の周りを回す
			const float rx = (in.pointer.x - in.ghostCenter.x) / h;
			const float ry = (in.pointer.y - in.ghostCenter.y) / h;
			const float dist = std::sqrt(rx * rx + ry * ry);
			if (dist > 0.15f && dist < 2.4f)
			{
				const float ang = std::atan2(ry, rx);
				if (m_hasPointerAngle) m_spinAccum += WrapAngle(ang - m_lastPointerAngle);
				m_lastPointerAngle = ang;
				m_hasPointerAngle = true;
			}
			else
			{
				m_hasPointerAngle = false;
			}
		}
		else
		{
			m_hasPointerAngle = false;
			m_handActive = false;
			m_trailBroken = true;
		}

		if (in.pointerReleased)
		{
			// 押した所と同じく本体の上で、ほとんど動かさずに離した時だけ「つつく」
			if (m_pressOnGhost && over && !m_dragPetted && m_pressTravel < 0.06f && m_pressTime < 0.5f)
			{
				Poke(local);
			}
			// 手を離したら、なでるのはそこでおしまい
			if (m_pressOnGhost) m_petActive = 0.0f;
			m_pressOnGhost = false;
		}

		// ゆっくり回しただけでは目が回らないように、時間で戻す。
		const float spinDecay = dt * 2.4f;
		m_spinAccum = (std::fabs(m_spinAccum) <= spinDecay) ? 0.0f : m_spinAccum - Sign(m_spinAccum) * spinDecay;
		if (std::fabs(m_spinAccum) > kTwoPi * 2.0f && m_mood != Mood::Dizzy)
		{
			SetMood(Mood::Dizzy, 2.8f);
			m_spinAccum = 0.0f;
			m_petActive = 0.0f;
			m_hop.velocity -= 0.3f;
			m_sounds |= Sound_Dizzy;
		}
	}

	void PersonaGhostBrain::UpdatePad(const Input& in, float dt)
	{
		// Y 短押しでつつく、長押しの間なでる
		if (in.padPetPressed) m_padHoldTime = 0.0f;
		if (in.padPetDown)
		{
			m_padHoldTime += dt;
			if (m_padHoldTime > 0.3f)
			{
				m_petActive = (std::max)(m_petActive, 0.15f);
				Stroke(dt * 1.0f);
				AddJoy(dt * 0.12f);
			}
		}
		if (in.padPetReleased)
		{
			if (m_padHoldTime <= 0.3f) Poke({ RandomRange(-0.06f, 0.06f), -0.22f });
			else m_petActive = 0.0f;
		}
	}

	// ---------------------------------------------------------------
	// 気分
	// ---------------------------------------------------------------

	void PersonaGhostBrain::UpdateMoodTimers(const Input& in, float dt)
	{
		m_moodTime += dt;
		m_pokeHeat = (std::max)(m_pokeHeat - dt * 0.7f, 0.0f);
		m_petActive = (std::max)(m_petActive - dt, 0.0f);
		// なでられている間はゆっくり、手が離れたら早く冷める
		m_petLevel = (std::max)(m_petLevel - dt * (m_petActive > 0.0f ? 0.25f : 2.5f), 0.0f);

		// ---- 気分の時間切れ ----
		if (m_moodDuration > 0.0f && m_moodTime >= m_moodDuration)
		{
			SetMood((m_petActive > 0.0f && m_petLevel > 0.25f) ? Mood::Petted : Mood::Normal, 0.0f);
		}
		if (m_mood == Mood::Petted && m_petActive <= 0.0f)
		{
			SetMood(Mood::Normal, 0.0f);
		}

		// ---- 放っておくと眠る ----
		if (in.acceptInput && in.interactionEnabled)
		{
			const bool active = in.anyActivity || in.kicked || in.confirmed;
			if (active)
			{
				if (m_mood == Mood::Sleeping) WakeUp();
				else if (m_mood == Mood::Sleepy) SetMood(Mood::Normal, 0.0f);
				m_idleTime = 0.0f;
			}
			else
			{
				m_idleTime += dt;
			}
			if (m_mood == Mood::Normal && m_idleTime > 15.0f) SetMood(Mood::Sleepy, 0.0f);
			if (m_mood == Mood::Sleepy && m_idleTime > 24.0f) SetMood(Mood::Sleeping, 0.0f);
		}

		// ---- 気分ごとの粒 ----
		m_effectTimer -= dt;
		if (m_effectTimer <= 0.0f)
		{
			switch (m_mood)
			{
			case Mood::Sleeping:
				Spawn(Particle::Sleep, TempleSpawn(0.05f, -0.05f), { 0.08f * m_anchorSide, -0.06f }, 0.04f, 1.8f);
				m_effectTimer = 1.15f;
				break;
			case Mood::Grumpy:
				Spawn(Particle::Anger, TempleSpawn(0.04f, -0.04f), { 0.0f, 0.0f }, 0.06f, 0.75f);
				m_effectTimer = 1.0f;
				break;
			case Mood::Dizzy:
				Spawn(Particle::Sweat, TempleSpawn(0.03f, -0.02f), { 0.02f * m_anchorSide, 0.10f }, 0.045f, 0.9f);
				m_effectTimer = 1.0f;
				break;
			case Mood::Excited:
				Spawn(Particle::Sparkle, { RandomRange(-0.35f, 0.35f), RandomRange(-0.35f, 0.05f) }, { 0.0f, -0.05f }, RandomRange(0.04f, 0.07f), 0.5f);
				m_effectTimer = 0.12f;
				break;
			default:
				m_effectTimer = 0.2f;
				break;
			}
		}

		// ---- なでられている間だけ人魂 ----
		if (m_petActive > 0.0f && m_petLevel > 0.25f)
		{
			m_heartTimer -= dt;
			if (m_heartTimer <= 0.0f)
			{
				// 体の左右から出して、頭の高さあたりで消える
				const float side = (Random01() < 0.5f) ? -1.0f : 1.0f;
				Spawn(Particle::Wisp, { side * RandomRange(0.24f, 0.34f), RandomRange(-0.10f, 0.08f) },
					{ side * RandomRange(0.02f, 0.06f), -0.24f }, RandomRange(0.05f, 0.07f), 1.2f);
				// ゲージが溜まるほど、たくさん出る
				m_heartTimer = 0.5f - m_joy * 0.25f;
			}
		}
		else
		{
			m_heartTimer = 0.0f;
		}
	}

	void PersonaGhostBrain::UpdateParticles(float dt)
	{
		for (auto& p : m_particles)
		{
			if (!p.alive) continue;
			p.age += dt;
			if (p.age >= p.life) { p.alive = false; continue; }

			switch (p.type)
			{
			case Particle::Wisp:
				// ゆらゆら左右に揺れながら昇る
				p.position.x += std::sin(p.age * 6.0f + p.phase) * 0.10f * dt;
				p.velocity.x *= std::exp(-2.0f * dt);
				p.velocity.y = Approach(p.velocity.y, -0.22f, 2.0f, dt);
				break;
			case Particle::Sparkle:
				p.velocity.x *= std::exp(-4.0f * dt);
				p.velocity.y *= std::exp(-4.0f * dt);
				break;
			case Particle::Sleep:
				p.position.x += std::sin(p.age * 2.5f + p.phase) * 0.04f * dt;
				break;
			case Particle::Sweat:
				p.velocity.y += 0.25f * dt;
				break;
			default:
				break;
			}
			p.position.x += p.velocity.x * dt;
			p.position.y += p.velocity.y * dt;
		}
	}

	// ---------------------------------------------------------------
	// 毎フレーム
	// ---------------------------------------------------------------

	void PersonaGhostBrain::Update(const Input& in, Output& out)
	{
		const float dt = std::isfinite(in.dt) ? std::clamp(in.dt, 0.0f, 0.1f) : 0.0f;
		m_sounds = Sound_None;
		// m_motions はエディタのテストボタンで先に立つことがあるので、出力した後で消す。

		const bool interact = in.acceptInput && in.interactionEnabled && !in.hidden && !in.transitionRunning;
		if (interact)
		{
			UpdateMouse(in, dt);
			UpdatePad(in, dt);
		}
		else
		{
			m_hover = Approach(m_hover, 0.0f, 10.0f, dt);
			m_wasHover = false;
			m_hasLastPointer = false;
			m_hasPointerAngle = false;
			m_pressOnGhost = false;
			m_petActive = 0.0f;
			m_handActive = false;
		}
		m_strokeSoundCooldown = (std::max)(m_strokeSoundCooldown - dt, 0.0f);
		if (m_debugPetTime > 0.0f)
		{
			m_debugPetTime -= dt;
			Stroke(dt * 1.1f);
		}

		// ---- ステージセレクトの動き ----
		if (in.kicked)
		{
			m_kickGlance = 1.0f;
			m_kickDir = in.kickDirection < 0.0f ? -1.0f : 1.0f;
			m_hop.velocity -= 0.2f;
		}
		m_kickGlance = (std::max)(m_kickGlance - dt * 1.6f, 0.0f);
		if (in.confirmed)
		{
			SetMood(Mood::Excited, 2.0f);
			m_petActive = 0.0f;
			m_hop.velocity -= 0.4f;
			for (int i = 0; i < 5; ++i)
			{
				const float a = -kPi * 0.5f + RandomRange(-1.2f, 1.2f);
				Spawn(Particle::Sparkle, { 0.0f, -0.10f }, { std::cos(a) * 0.4f, std::sin(a) * 0.4f }, RandomRange(0.05f, 0.08f), 0.6f);
			}
		}

		if (in.faceAnchorValid)
		{
			m_anchorTemple = in.faceTemple;
			m_anchorSide = (in.faceSide < 0.0f) ? -1.0f : 1.0f;
		}
		UpdateMoodTimers(in, dt);
		UpdateBubble(dt);

		// ---- 何もない時のきょろきょろ ----
		m_glanceTimer -= dt;
		if (m_glanceTimer <= 0.0f)
		{
			const bool lookAway = Random01() < 0.45f;
			m_glance = lookAway ? DirectX::XMFLOAT2{ RandomRange(-1.1f, 0.2f), RandomRange(-0.3f, 0.3f) } : DirectX::XMFLOAT2{ 0.0f, 0.0f };
			m_glanceTimer = lookAway ? RandomRange(0.8f, 1.6f) : RandomRange(2.5f, 5.0f);
		}

		// ---- どこを向くか ----
		const float time = in.time;
		const float h = (std::max)(in.ghostHeight, 1.0e-4f);
		DirectX::XMFLOAT2 gaze{ 0.45f, 0.05f }; // ふだんは選んでいるステージ（画面の中央〜右）を見る
		const bool pointerRecent = in.pointerValid && !in.padActive && (time - m_lastPointerMoveTime) < 4.0f;
		const float stickMag = std::sqrt(in.rightStick.x * in.rightStick.x + in.rightStick.y * in.rightStick.y);
		if (interact && stickMag > 0.3f)
		{
			gaze = { std::clamp(in.rightStick.x, -1.0f, 1.0f), std::clamp(-in.rightStick.y, -1.0f, 1.0f) };
		}
		else if (interact && m_pressOnGhost && m_dragPetted)
		{
			// なでられている間は手（カーソル）を目で追わない。こするたびに左右へ振り向いて、ばたついて見えるため。
			gaze = { m_hand.value * 0.35f, -0.35f };
		}
		else if (interact && pointerRecent)
		{
			const float rx = (in.pointer.x - in.ghostCenter.x) / h;
			const float ry = (in.pointer.y - in.ghostCenter.y) / h + 0.08f;
			gaze = { std::clamp(rx * 1.1f, -1.0f, 1.0f), std::clamp(ry * 1.1f, -1.0f, 1.0f) };
		}
		else
		{
			gaze.x += m_glance.x;
			gaze.y += m_glance.y;
		}
		gaze.x += m_kickDir * 0.7f * m_kickGlance;

		// ---- 気分ごとの体の動き ----
		float rotationTarget = 0.0f;
		float squashTarget = 0.0f;
		float bobScale = 1.0f;
		float animationSpeed = 1.0f;
		switch (m_mood)
		{
		case Mood::Notice:
			gaze.y -= 0.1f;
			break;
		case Mood::Surprised:
			gaze.y -= 0.25f;
			squashTarget = 0.05f;
			break;
		case Mood::Grumpy:
		{
			// ぷいっとそっぽを向き、怒った直後だけ小さく震える
			const float away = (m_pointerSideX >= 0.0f) ? -1.0f : 1.0f;
			gaze = { away * 0.85f, -0.15f };
			if (m_moodTime < 0.6f) squashTarget = 0.025f * std::sin(time * 28.0f);
			break;
		}
		case Mood::Petted:
			// 手のほうへ頭をすり寄せ、気持ちよさそうにゆっくり揺れる
			rotationTarget = (m_handActive ? m_hand.value * 8.0f : m_petSide * 20.0f) + std::sin(time * 2.4f) * 3.0f;
			gaze.y -= 0.1f;
			squashTarget = -0.03f + 0.02f * std::sin(time * 4.0f);
			bobScale = 0.6f;
			// 喜ぶ揺れ（待機を Pet に差し替えたもの）は、ゲージが溜まるほど速くなる
			animationSpeed = 1.0f + 0.5f * m_joy;
			break;
		case Mood::Love:
			// 大喜び: 弾むように伸び縮みして、揺れも速く
			gaze.y -= 0.3f;
			squashTarget = 0.06f * std::sin(time * 12.0f);
			rotationTarget = std::sin(time * 7.0f) * 6.0f;
			animationSpeed = 1.8f;
			break;
		case Mood::Dizzy:
			gaze = { std::sin(time * 5.0f) * 0.7f, std::cos(time * 5.0f) * 0.4f };
			rotationTarget = std::sin(time * 4.5f) * 8.0f;
			break;
		case Mood::Sleepy:
			gaze = { 0.1f, 0.35f };
			bobScale = 0.7f;
			animationSpeed = 0.6f;
			break;
		case Mood::Sleeping:
			gaze = { 0.1f, 0.45f };
			bobScale = 0.45f;
			animationSpeed = 0.3f;
			squashTarget = std::sin(time * 1.6f) * 0.025f; // 寝息
			break;
		case Mood::Excited:
			gaze.y -= 0.2f;
			break;
		case Mood::Normal:
		default:
			break;
		}

		// 手で押さえている間は少し沈み、体も頭と一緒に手の方へ傾く
		if (m_handActive)
		{
			squashTarget -= 0.035f;
			if (m_mood != Mood::Petted) rotationTarget += m_hand.value * 8.0f;
		}

		// 手の位置はゆっくり追う（こする往復で体が左右へばたつかないように）
		m_petSide = Approach(m_petSide, (m_pressOnGhost && m_dragPetted) ? std::clamp(m_pointerSideX, -0.3f, 0.3f) : 0.0f, 2.0f, dt);
		// 向きもゆっくり寄せる。速く振り向くと、回すカメラのせいで断続的に見える
		m_gaze.x = Approach(m_gaze.x, std::clamp(gaze.x, -1.0f, 1.0f), 4.0f, dt);
		m_gaze.y = Approach(m_gaze.y, std::clamp(gaze.y, -1.0f, 1.0f), 4.0f, dt);

		// ---- ばね（細かく刻んで、カクつきと発散を防ぐ）----
		float remaining = dt;
		while (remaining > 1.0e-5f)
		{
			const float step = (std::min)(remaining, 1.0f / 120.0f);
			m_squash.Step(squashTarget, 220.0f, 15.0f, step);
			m_hop.Step(0.0f, 70.0f, 10.0f, step);
			m_lean.Step(std::clamp(rotationTarget, -18.0f, 18.0f), 60.0f, 11.0f, step);
			// 頭は手を少し遅れて追い、止まると少し揺り戻す
			m_hand.Step(m_handActive ? m_handTarget : 0.0f, 90.0f, 10.0f, step);
			remaining -= step;
		}
		// 大きく動きすぎない（傾きすぎて逆さに見えない・画面から飛び出さない）
		m_squash.value = std::clamp(m_squash.value, -0.3f, 0.3f);
		m_hop.value = std::clamp(m_hop.value, -0.12f, 0.12f);
		m_lean.value = std::clamp(m_lean.value, -22.0f, 22.0f);
		m_hand.value = std::clamp(m_hand.value, -1.2f, 1.2f);
		m_petAmount = Approach(m_petAmount, m_handActive ? 1.0f : 0.0f, m_handActive ? 10.0f : 5.0f, dt);

		UpdateParticles(dt);

		// ---- 喜びの溜まり ----
		const bool petting = m_handActive || (m_petActive > 0.0f && m_mood == Mood::Petted);
		if (m_joyFullTimer > 0.0f)
		{
			m_joyFullTimer -= dt;
			if (m_joyFullTimer <= 0.0f)
			{
				// 満タンを見せ終わったら空に戻す（また溜められる）
				m_joy = 0.0f;
				m_joyMilestone = 0;
			}
		}
		else if (!petting)
		{
			// なでるのをやめると、ゆっくり減る
			m_joy = (std::max)(m_joy - dt * 0.05f, 0.0f);
			m_joyMilestone = (m_joy >= 2.0f / 3.0f) ? 2 : (m_joy >= 1.0f / 3.0f) ? 1 : 0;
		}

		// ---- 軌跡は短い時間で消える ----
		{
			int write = 0;
			for (int i = 0; i < m_trailCount; ++i)
			{
				TrailState t = m_trail[static_cast<size_t>(i)];
				t.age += dt / 0.45f;
				if (t.age >= 1.0f) continue;
				m_trail[static_cast<size_t>(write++)] = t;
			}
			if (write > 0) m_trail[0].connect = false; // 先頭はつながない
			m_trailCount = write;
		}

		// ---- 出力 ----
		out.offset = { 0.0f, m_hop.value };
		out.rotationDegrees = m_lean.value;
		out.squashY = 1.0f + m_squash.value;
		out.squashX = 1.0f - m_squash.value * 0.6f;
		out.angleX = m_gaze.x * 0.75f;
		out.angleY = m_gaze.y * 0.6f;
		out.bobScale = bobScale;
		out.hover = m_hover;
		out.animationSpeed = animationSpeed;
		out.petHand = m_hand.value;
		out.petAmount = m_petAmount;
		out.joy = m_joyFullTimer > 0.0f ? 1.0f : m_joy;
		out.trailCount = m_trailCount;
		for (int i = 0; i < m_trailCount; ++i)
		{
			const TrailState& t = m_trail[static_cast<size_t>(i)];
			auto& o = out.trail[static_cast<size_t>(i)];
			o.position = t.position;
			o.age = t.age;
			o.connect = t.connect;
		}
		out.sounds = m_sounds;
		out.motions = m_motions;
		m_motions = Motion_None;
		out.bubble = m_noseBubble.scale;
		out.bubblePop = m_noseBubble.pop;

		out.particleCount = 0;
		for (const auto& p : m_particles)
		{
			if (!p.alive) continue;
			const float t = p.age / p.life;
			float alpha = (std::min)(1.0f, p.age / 0.08f);
			alpha *= (t > 0.65f) ? (1.0f - (t - 0.65f) / 0.35f) : 1.0f;
			float scale = 1.0f;
			switch (p.type)
			{
			case Particle::Sparkle: scale = std::sin(kPi * (std::min)(t * 1.1f, 1.0f)) * 1.2f; break;
			case Particle::Anger: scale = 0.8f + 0.25f * std::fabs(std::sin(p.age * 10.0f)); break;
			case Particle::Sleep: scale = 0.6f + 0.6f * t; break;
			default: scale = (std::min)(1.0f, 0.4f + p.age / 0.15f); break;
			}
			auto& o = out.particles[static_cast<size_t>(out.particleCount++)];
			o.position = p.position;
			o.size = p.size * (std::max)(scale, 0.0f);
			o.type = p.type;
			o.alpha = std::clamp(alpha, 0.0f, 1.0f);
			o.seed = p.phase / kTwoPi;
		}
	}
}
