#pragma once

#include <array>
#include <cstdint>

#include <DirectXMath.h>

#include "Scr/Game/Shader/PersonaGhostFxShader/PersonaGhostFxShader.h"

namespace ECS
{
	// ステージセレクトのゴースト（3Dモデル）の「中身」。
	//
	// 入力（カーソル・クリック・パッド・ステージ選択の動き）を受けて気分を決め、
	// 体の動き（跳ね・傾き・伸び縮み・向く方向）と粒（人魂など）を毎フレーム作る。
	// どのモーションを流すかは、sys_PersonaBackdrop が GetMood() とイベントを見て決める。
	// 描画もシーンも知らないので、ここだけ読めばふれあいの動きが分かる。
	//
	// ふれあい（マウスは必ずクリックで触る。重ねるだけでは、目で追う・気づく以外は何も起きない）:
	//   - ゴーストをクリック（押してそのまま離す） / パッドY 短押し: つつく。5回続けると怒る
	//   - ゴーストを押したまま左右にこする / パッドY 長押し: なでる（人魂が出る）。離すとすぐ収まる
	//     こすった軌跡は光って残る。なでるほど喜びが溜まり、1/3・2/3 で小さく喜び、満タンで大喜びする（何度でも）。
	//     喜びの溜まりは画面には出さない（見づらくなるため）。ゴーストの反応だけで伝える
	//   - ゴーストを押したまま周りをぐるぐる回す: 目が回る
	//   - しばらく放っておくと、うとうと → 眠る（Zzz）。触ると飛び起きる
	//   - ステージを切り替えるとそちらを見る。決定すると喜ぶ
	class PersonaGhostBrain
	{
	public:
		enum class Mood : int
		{
			Normal,
			Notice,     // カーソルに気づいた
			Surprised,  // つつかれた
			Grumpy,     // つつかれすぎ
			Petted,     // なでられ中
			Love,       // なつき度が満タンになった瞬間
			Dizzy,      // 目が回った
			Sleepy,
			Sleeping,
			Excited,    // ステージ決定
		};

		// 鳴らしてほしい音。sys 側が見て鳴らす。
		enum SoundEvent : uint32_t
		{
			Sound_None = 0,
			Sound_Poke = 1u << 0,
			Sound_Heart = 1u << 1,
			Sound_Grumpy = 1u << 2,
			Sound_Love = 1u << 3,
			Sound_Wake = 1u << 4,
			Sound_Dizzy = 1u << 5,
			Sound_Stroke = 1u << 6,   // こする手が折り返した（なでる音）
		};

		// モーションを重ねるきっかけ。sys 側が見てモーションを流す。
		enum MotionEvent : uint32_t
		{
			Motion_None = 0,
			Motion_Poke = 1u << 0,    // つつかれた / 飛び起きた（のけぞる）
			Motion_Grumpy = 1u << 1,  // 怒った瞬間
		};

		struct Input
		{
			float dt = 0.0f;
			float time = 0.0f;
			bool interactionEnabled = true;
			// 入力を受けるか（Play中だけ true。エディタのプレビューでは待機の動きだけ）
			bool acceptInput = true;

			// カーソル（画面座標。中心が原点、縦を1、+Yが下）
			bool pointerValid = false;
			DirectX::XMFLOAT2 pointer{ 0.0f, 0.0f };
			bool pointerDown = false;
			bool pointerPressed = false;
			bool pointerReleased = false;
			bool padActive = false;

			// パッド
			bool padPetDown = false;     // Y を押している
			bool padPetPressed = false;
			bool padPetReleased = false;
			DirectX::XMFLOAT2 rightStick{ 0.0f, 0.0f };

			// 何か触られたか（キー・ボタン・カーソル移動）。放置判定に使う。
			bool anyActivity = false;

			// 今描いている本体の位置（当たり判定用）
			DirectX::XMFLOAT2 ghostCenter{ 0.0f, 0.0f };
			float ghostHeight = 0.46f;
			float ghostRotationDegrees = 0.0f;

			// ステージセレクト
			bool kicked = false;
			float kickDirection = 1.0f;
			bool confirmed = false;
			bool transitionRunning = false;
			bool hidden = false;          // 影へ沈んでいる等、見えていない

			// 顔の位置（前のフレームに描いたモデルから求めた、ゴーストの中心からの相対。高さを1、+Yが下）。
			// Z・怒りマーク・汗はこめかみから、鼻ちょうちんは鼻から出す。無ければ決まった位置から出す。
			bool faceAnchorValid = false;
			DirectX::XMFLOAT2 faceNose{ 0.06f, -0.12f };
			DirectX::XMFLOAT2 faceTemple{ 0.24f, -0.27f };
			float faceSide = 1.0f;        // 顔の右（こめかみ）が画面の右なら +1
		};

		using FxParticle = HRShader::PersonaGhostFxShader::Particle;
		using FxTrailPoint = HRShader::PersonaGhostFxShader::TrailPoint;
		static constexpr int kMaxParticles = HRShader::PersonaGhostFxShader::kMaxParticles;
		static constexpr int kMaxTrail = HRShader::PersonaGhostFxShader::kMaxTrail;

		struct Output
		{
			// 本体の位置・傾きへ足す量（画面座標）
			DirectX::XMFLOAT2 offset{ 0.0f, 0.0f };
			float rotationDegrees = 0.0f;
			// 伸び縮み（足元を支点。1で等倍）
			float squashX = 1.0f;
			float squashY = 1.0f;
			// 向く方向 -1..1（+Xで画面右、+Yで下）。ゆっくり寄せてあるので、そのまま使ってよい。
			float angleX = 0.0f;
			float angleY = 0.0f;
			float bobScale = 1.0f;
			float hover = 0.0f;
			// 待機モーションの速さ（眠い時はゆっくり）
			float animationSpeed = 1.0f;
			// なでている手の左右の位置 -1..1（ばねで追うので、少し遅れて揺り戻す）。
			// sys 側はこれで "PetStroke" の再生位置を決め、頭を手に合わせて傾ける。
			float petHand = 0.0f;
			// 手で触れている強さ 0..1（PetStroke を重ねる強さ）
			float petAmount = 0.0f;
			// 喜びの溜まり 0..1（表示はしない。調整・確認用）
			float joy = 0.0f;
			// こすった軌跡（画面座標。古い順）
			std::array<FxTrailPoint, kMaxTrail> trail{};
			int trailCount = 0;
			std::array<FxParticle, kMaxParticles> particles{};
			int particleCount = 0;
			uint32_t sounds = Sound_None;
			uint32_t motions = Motion_None;
			// 鼻ちょうちん（眠っている間）。大きさ 0..1（0で無し）と、はじけている途中なら 0..1（はじけていなければ -1）。
			// 描く位置は sys 側が今の鼻の位置から決める（頭の揺れについて行かせるため）。
			float bubble = 0.0f;
			float bubblePop = -1.0f;
		};

		PersonaGhostBrain();

		void Update(const Input& in, Output& out);
		void Reset();

		Mood GetMood() const { return m_mood; }
		// カーソルが本体に重なっているか / 本体の上で押している最中か（前回の Update の結果）。
		bool IsPointerOver() const { return m_wasHover; }
		bool IsPressingGhost() const { return m_pressOnGhost; }
		// なつき度 0..1。シーンをまたいで残す（同じプロセスの間だけ）。
		static float GetAffection();
		static void SetAffection(float value);

		// エディタの確認用
		void DebugPoke();
		void DebugPet(float seconds);
		void DebugSetMood(Mood mood, float seconds);

	private:
		struct Spring
		{
			float value = 0.0f;
			float velocity = 0.0f;
			void Step(float target, float stiffness, float damping, float dt);
		};

		struct ParticleState
		{
			bool alive = false;
			HRShader::PersonaGhostFxShader::ParticleType type = HRShader::PersonaGhostFxShader::ParticleType::Wisp;
			DirectX::XMFLOAT2 position{ 0.0f, 0.0f };
			DirectX::XMFLOAT2 velocity{ 0.0f, 0.0f };
			float age = 0.0f;
			float life = 1.0f;
			float size = 0.05f;
			float phase = 0.0f;
		};

		float Random01();
		float RandomRange(float lo, float hi) { return lo + (hi - lo) * Random01(); }

		void SetMood(Mood mood, float seconds);
		void Poke(const DirectX::XMFLOAT2& localPoint);
		void Stroke(float amount);
		void StartLove();
		void WakeUp();
		void AddJoy(float amount);
		void AddTrailPoint(const DirectX::XMFLOAT2& screen);
		DirectX::XMFLOAT2 ToParticleSpace(const Input& in, const DirectX::XMFLOAT2& screen) const;
		void Spawn(HRShader::PersonaGhostFxShader::ParticleType type, const DirectX::XMFLOAT2& pos,
			const DirectX::XMFLOAT2& vel, float size, float life);
		void UpdateParticles(float dt);
		void UpdateBubble(float dt);
		DirectX::XMFLOAT2 TempleSpawn(float dx, float dy) const;
		void UpdateMouse(const Input& in, float dt);
		void UpdatePad(const Input& in, float dt);
		void UpdateMoodTimers(const Input& in, float dt);
		DirectX::XMFLOAT2 ToLocal(const Input& in, const DirectX::XMFLOAT2& screen) const;

		uint32_t m_seed = 0x2545F491u;
		Mood m_mood = Mood::Normal;
		float m_moodTime = 0.0f;      // 今の気分になってからの秒
		float m_moodDuration = 0.0f;  // 0 以下で時間切れ無し

		// このフレームに立てた音・モーション
		uint32_t m_sounds = Sound_None;
		uint32_t m_motions = Motion_None;

		// 視線
		DirectX::XMFLOAT2 m_gaze{ 0.45f, 0.05f };   // 今向いている方向（ゆっくり寄せた後）
		float m_lastPointerMoveTime = -100.0f;
		DirectX::XMFLOAT2 m_lastPointer{ 0.0f, 0.0f };
		bool m_hasLastPointer = false;
		float m_glanceTimer = 2.0f;
		DirectX::XMFLOAT2 m_glance{ 0.0f, 0.0f };

		// カーソル
		float m_hover = 0.0f;
		bool m_wasHover = false;
		float m_pointerSideX = 0.0f;   // カーソルが本体のどちら側か（ローカル）
		float m_petSide = 0.0f;        // なでている手の位置（ゆっくり追う）。こすって左右へ振れても、体はばたつかない
		bool m_handActive = false;     // 本体を押したまま動かしている（手で触れている）
		float m_handTarget = 0.0f;     // 手の左右の位置 -1..1
		float m_petAmount = 0.0f;
		float m_strokeSoundCooldown = 0.0f;

		// 喜びの溜まり（なでるほど溜まる。画面には出さない）
		float m_joy = 0.0f;
		int m_joyMilestone = 0;        // 越えた区切りの数（1/3, 2/3）
		float m_joyFullTimer = 0.0f;   // 満タンになってから、空に戻すまで

		// こすった軌跡（画面座標）
		struct TrailState
		{
			DirectX::XMFLOAT2 position{ 0.0f, 0.0f };
			float age = 0.0f;      // 0..1。1で消える
			bool connect = false;  // 1つ前の点と線でつなぐ
		};
		std::array<TrailState, kMaxTrail> m_trail{};
		int m_trailCount = 0;          // 古い順に m_trail[0..count)
		bool m_trailBroken = true;     // 次の点は線をつながない（押し直した・本体から外れた）
		float m_trailEmitTimer = 0.0f;
		float m_sparkleTimer = 0.0f;

		// クリック
		bool m_pressOnGhost = false;   // 本体の上でクリックを押し始めた
		bool m_dragPetted = false;     // この押している間に一度でもなでた（離してもつつかない）
		float m_pressTime = 0.0f;
		float m_pressTravel = 0.0f;    // 押している間に動いた量（本体の高さが1）
		float m_strokeDir = 0.0f;
		float m_strokeTravel = 0.0f;
		float m_spinAccum = 0.0f;      // 押したまま周りを回った角度（ラジアン）
		float m_lastPointerAngle = 0.0f;
		bool m_hasPointerAngle = false;
		float m_padHoldTime = 0.0f;

		// 気分
		float m_pokeHeat = 0.0f;       // つついた回数（時間で冷める）
		float m_petLevel = 0.0f;       // なでられ具合 0..1
		float m_petActive = 0.0f;      // 今まさになでられている残り秒。0 になったら、なでるのはおしまい
		float m_heartTimer = 0.0f;
		float m_idleTime = 0.0f;
		float m_effectTimer = 0.0f;    // Zzz・怒りマーク・汗などを出す間隔
		float m_debugPetTime = 0.0f;

		// 動き（どれも ばね で寄せる。いきなり飛ばない）
		Spring m_squash;   // 0 で等倍。+ で縦に伸びる
		Spring m_hop;      // 上下の跳ね（画面座標）
		Spring m_lean;     // 傾き（度）
		Spring m_hand;     // なでている手を追う頭の位置 -1..1（PetStroke の再生位置）
		float m_kickGlance = 0.0f;
		float m_kickDir = 1.0f;

		std::array<ParticleState, kMaxParticles> m_particles{};

		// 顔の位置（Input の faceTemple / faceSide を覚えたもの）
		DirectX::XMFLOAT2 m_anchorTemple{ 0.24f, -0.27f };
		float m_anchorSide = 1.0f;

		// 鼻ちょうちん（寝息に合わせてふくらみ・しぼみ、何回かに1回はじける）
		HRShader::GhostNoseBubble m_noseBubble;
	};
}
