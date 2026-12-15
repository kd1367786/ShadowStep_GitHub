#include "Pch.h"
#include "sys_GameFeel.h"
#include "Framework/Core/ExceptionDiagnostics.h"
#include "Scr/Game/Shared/GameUpdateLimits.h"
#include "Framework/Core/Easing.h"

#include "Framework/Runtime/UserSettings.h"

#include "Scr/Game/Gimmick/cmp_ChainLock.h"
#include "Scr/Game/Gimmick/cmp_Checkpoint.h"
#include "Scr/Game/Gimmick/cmp_KeyItem.h"
#include "Scr/Game/Gimmick/cmp_OffsetMover.h"
#include "Scr/Game/Player/cmp_Player.h"
#include "Scr/Game/Gimmick/cmp_SolarCell.h"
#include "Scr/Game/TimeControl/cmp_TimeController.h"
#include "Scr/Game/Gimmick/cmp_TreeGrowth.h"
#include "Scr/Game/Presentation/GameFeelRuntime.h"
#include "Scr/Game/Presentation/PresentationRuntime.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Scr/Game/Shared/GameSharedState.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Scr/Game/Shader/GameFeelOverlayShader/GameFeelOverlayShader.h"
#include "Scr/Common/Physics/sys_PhysicsCollider.h"

namespace
{

	// ---- 演出ごとの色 ----
	const DirectX::XMFLOAT3 kGold{ 1.00f, 0.80f, 0.40f };
	const DirectX::XMFLOAT3 kWarm{ 1.00f, 0.72f, 0.32f };
	const DirectX::XMFLOAT3 kGrow{ 0.55f, 1.00f, 0.62f };
	const DirectX::XMFLOAT3 kWither{ 0.72f, 0.46f, 0.20f };
	const DirectX::XMFLOAT3 kCheckpoint{ 0.55f, 0.92f, 1.00f };
	const DirectX::XMFLOAT3 kHurt{ 1.00f, 0.22f, 0.16f };
	const DirectX::XMFLOAT3 kWhite{ 1.00f, 0.98f, 0.94f };
	const DirectX::XMFLOAT3 kGaugeLow{ 1.00f, 0.42f, 0.18f };
	// 時間ゲージの残りがこれを下回ったら、鼓動のように縁を明滅させる。
	constexpr float kGaugeWarnRatio = 0.25f;

	struct Runtime
	{
		bool active = false;
		float time = 0.0f;

		float trauma = 0.0f;
		float rumble = 0.0f;
		float rumbleRequest = 0.0f;

		float flash = 0.0f;
		float flashRate = 0.0f;
		DirectX::XMFLOAT3 flashColor{ 1.0f, 1.0f, 1.0f };

		float edge = 0.0f;
		float edgeRate = 0.0f;
		DirectX::XMFLOAT3 edgeColor{ 1.0f, 1.0f, 1.0f };

		// 実際に画面へ出す閃光・縁の光。flash / edge は「出したい強さ」で、出した瞬間に最大になる。
		// そのまま描くと1フレームで画面が白く・縁が光るので、立ち上がりだけ約0.12秒かけて追う。
		float flashShown = 0.0f;
		float edgeShown = 0.0f;

		float danger = 0.0f;
		float dangerTarget = 0.0f;
		float letterbox = 0.0f;
		float letterboxTarget = 0.0f;

		bool hasListener = false;
		DirectX::XMFLOAT3 listener{ 0.0f, 0.0f, 0.0f };

		// ---- 死亡演出 ----
		bool deathActive = false;
		float deathTime = 0.0f;
		int deathCause = 0;
		DirectX::XMFLOAT3 deathFocus{ 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT3 deathFocusTarget{ 0.0f, 0.0f, 0.0f };
		// 倒れた瞬間のカメラ。ここを起点に寄っていく。
		bool deathCameraCaptured = false;
		DirectX::XMFLOAT3 deathCameraStart{ 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT3 deathCameraStartForward{ 0.0f, 0.0f, 1.0f };
		// 3Dシーンの色を変えたか。戻す時だけ PostProcess へ書く。
		bool sceneGradeApplied = false;
		// 回り込む向き（+1 / -1 / 0）。壁の少ない側を倒れた瞬間に1回だけ選ぶ。
		float deathOrbitSign = 1.0f;
		// 壁に当たらない距離。寄る時はすぐ、離れる時はゆっくり追う。
		float deathClearDistance = -1.0f;
		// 判定レイで無視する、プレイヤー自身の当たり判定。
		void* deathIgnoredUser = nullptr;
	};

	Runtime& State()
	{
		static Runtime state;
		return state;
	}

	float Saturate(float v)
	{
		return EngineMath::Clamp01Finite(v);
	}

	DirectX::XMFLOAT3 LerpColor(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b, float t)
	{
		t = Saturate(t);
		return DirectX::XMFLOAT3(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t);
	}

	// 幾つかの無理数比の正弦を足した、滑らかで周期の見えない揺らぎ。-1..1 程度。
	float SmoothNoise(float t, float seed)
	{
		return std::sin(t * 1.00f + seed) * 0.50f
			+ std::sin(t * 2.13f + seed * 1.7f) * 0.30f
			+ std::sin(t * 3.71f + seed * 2.9f) * 0.20f;
	}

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
			Debug::LogCaughtExceptionOnceNoThrow(s_exceptionReported, "sys_GameFeel", "フレーム計測値の取得（既定値を使用）");
		}
		if (!std::isfinite(dt) || dt < 0.0f) dt = 0.0f;
		return std::min(dt, GameUpdateLimits::kMaxDeltaSeconds);
	}

	float EaseOutCubic01(float t)
	{
		return EngineMath::EaseOutCubic01Finite(t);
	}

	float EaseInOutSine01(float t)
	{
		t = Saturate(t);
		return 0.5f - 0.5f * std::cos(t * DirectX::XM_PI);
	}

	// 倒れた原因ごとの色。日の光は焼けた橙、夜は冷たい青、それ以外は影の紫。
	DirectX::XMFLOAT3 DeathCauseTint(int cause)
	{
		if (cause == 1) return DirectX::XMFLOAT3(1.00f, 0.42f, 0.20f);
		if (cause == 2) return DirectX::XMFLOAT3(0.32f, 0.46f, 1.00f);
		return DirectX::XMFLOAT3(0.70f, 0.34f, 1.00f);
	}

	// 死亡演出の、3Dシーンの色の時間変化。UI には掛からない（PostProcess の Bloom 合成の前段で掛ける）。
	//   0.0s     原因の色が画面いっぱいに差し込む（衝撃）
	//   〜0.8s   色が抜けて白黒へ、明暗が強くなる
	//   〜1.4s   縁から暗く閉じていく
	//   1.2s〜   全体がゆっくり沈む（リトライの暗転へつなぐ）
	PostProcessShader::SceneGradeOverride BuildDeathGrade(float t, int cause)
	{
		PostProcessShader::SceneGradeOverride g{};
		// 設定画面の「画面のフラッシュ」で、色が差し込む強さを弱められるようにする。
		const float flashScale = std::clamp(UserSettings::Get().flashIntensity, 0.0f, 1.0f);
		g.desaturate = 0.92f * EaseOutCubic01(t / 0.8f);
		g.contrast = 0.55f * EaseOutCubic01(t / 0.6f);
		g.vignette = 0.80f * EaseOutCubic01(t / 1.4f);
		g.darken = 0.40f * EaseInOutSine01((t - 1.2f) / 2.0f);
		g.tint = DeathCauseTint(cause);
		// 倒れた瞬間の色の差し込み。以前は 1 フレーム目から 0.85 で出ていて、HUD・GameFeel の閃光と重なり
		// 画面が一瞬で白く飛んでいた（日なたの赤い縁も、その白に塗りつぶされて「急に消えた」ように見えた）。
		// 0.12 秒かけて立ち上げ、強さも抑える。
		const float impactIn = Saturate(t / 0.12f);
		const float impact = 0.28f * flashScale * impactIn * impactIn * (3.0f - 2.0f * impactIn) * (1.0f - Saturate((t - 0.12f) / 0.55f));
		const float settle = 0.28f * Saturate(t / 1.0f);
		g.tintAmount = std::max(impact, settle);
		return g;
	}

	// 寄る先から目標のカメラ位置まで、壁に当たらずに行ける距離。当たらなければ wanted をそのまま返す。
	float DeathCameraClearance(const Math::Vector3& focus, const Math::Vector3& dir, float wanted, void* ignoredUser)
	{
		constexpr float kWallPadding = 0.35f;
		const Math::Vector3 end = focus + dir * (wanted + kWallPadding);
		Physics::RaycastHit hit{};
		const Physics::CollisionGroup mask = Physics::CollisionGroup::Default | Physics::CollisionGroup::Static;
		const bool blocked = Physics::PhysicsWorld::Instance().RaycastIgnoringUserByGroupOnly(
			DirectX::XMFLOAT3(focus.x, focus.y, focus.z),
			DirectX::XMFLOAT3(end.x, end.y, end.z),
			hit, ignoredUser, mask, static_cast<uint32_t>(Physics::CollisionType::All));
		if (!blocked || !hit.hit) return wanted;
		const float hitDistance = (wanted + kWallPadding) * std::clamp(hit.fraction, 0.0f, 1.0f);
		return std::clamp(hitDistance - kWallPadding, 0.6f, wanted);
	}

	uint64_t KeyOf(ECS::Entity e)
	{
		return (static_cast<uint64_t>(e.index) << 32) | static_cast<uint64_t>(e.generation);
	}

	DirectX::XMFLOAT3 WorldPositionOf(ECS::World& world, ECS::Entity e)
	{
		if (const auto* tr = world.Get<ECS::TransformComponent>(e))
		{
			const Math::Vector3 p = tr->world.Translation();
			return DirectX::XMFLOAT3(p.x, p.y, p.z);
		}
		return DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f);
	}
}

// =====================================================================
// GameFeelRuntime
// =====================================================================
namespace GameFeelRuntime
{
	Settings& GetSettings()
	{
		static Settings settings;
		return settings;
	}

	void AddTrauma(float amount)
	{
		Runtime& s = State();
		s.trauma = Saturate(s.trauma + Saturate(amount));
	}

	void SetRumble(float amount)
	{
		Runtime& s = State();
		s.rumbleRequest = std::max(s.rumbleRequest, Saturate(amount));
	}

	void Flash(const DirectX::XMFLOAT3& color, float strength, float seconds)
	{
		Runtime& s = State();
		// 設定画面の「画面のフラッシュ」（光に敏感な人向けに弱められる）。
		strength = Saturate(strength * GetSettings().flashScale * UserSettings::Get().flashIntensity);
		if (strength <= 0.001f) return;
		// 強い方の色へ寄せる。同じフレームに2つ来ても色が濁らない。
		s.flashColor = LerpColor(s.flashColor, color, strength / std::max(s.flash + strength, 1.0e-4f));
		s.flash = std::max(s.flash, strength);
		s.flashRate = std::max(s.flash / std::max(seconds, 0.02f), s.flashRate);
	}

	void EdgePulse(const DirectX::XMFLOAT3& color, float strength, float seconds)
	{
		Runtime& s = State();
		strength = Saturate(strength * GetSettings().edgeScale * UserSettings::Get().flashIntensity);
		if (strength <= 0.001f) return;
		s.edgeColor = LerpColor(s.edgeColor, color, strength / std::max(s.edge + strength, 1.0e-4f));
		s.edge = std::max(s.edge, strength);
		s.edgeRate = s.edge / std::max(seconds, 0.02f);
	}

	void SetDanger(float target01)
	{
		State().dangerTarget = Saturate(target01);
	}

	void SetLetterbox(float target01)
	{
		State().letterboxTarget = Saturate(target01);
	}

	float DistanceFalloff(const DirectX::XMFLOAT3& worldPos)
	{
		const Runtime& s = State();
		DirectX::XMFLOAT3 listener = s.listener;
		if (!s.hasListener)
		{
			const Camera* camera = Camera::GetActiveCamera();
			if (!camera) return 1.0f;
			const auto t = camera->GetCameraMatrix().Translation();
			listener = DirectX::XMFLOAT3(t.x, t.y, t.z);
		}

		const float dx = worldPos.x - listener.x;
		const float dy = worldPos.y - listener.y;
		const float dz = worldPos.z - listener.z;
		const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
		const Settings& cfg = GetSettings();
		const float nearD = std::max(cfg.falloffNear, 0.0f);
		const float farD = std::max(cfg.falloffFar, nearD + 0.01f);
		const float t = Saturate((d - nearD) / (farD - nearD));
		// 近い間はほぼそのまま、遠くで素早く落とす。
		return (1.0f - t) * (1.0f - t);
	}

	Math::Matrix ApplyCameraShake(const Math::Matrix& cameraWorld)
	{
		const Runtime& s = State();
		const Settings& cfg = GetSettings();
		if (!s.active || !cfg.enabled || !cfg.shakeEnabled || cfg.shakeScale <= 0.0f) return cameraWorld;

		const float amount = std::max(s.trauma, s.rumble);
		if (amount <= 1.0e-3f) return cameraWorld;

		// Trauma の2乗で効かせる。小さな揺れは控えめに、大きな揺れだけがはっきり出る。
		// 設定画面の「画面の揺れ」を最後に掛ける（0 なら揺らさない）。
		const float shake = amount * amount * cfg.shakeScale * UserSettings::Get().cameraShake;
		if (shake <= 1.0e-5f) return cameraWorld;
		const float t = s.time * cfg.shakeFrequency;

		const float yaw = DirectX::XMConvertToRadians(cfg.maxYawDegrees) * shake * SmoothNoise(t, 1.3f);
		const float pitch = DirectX::XMConvertToRadians(cfg.maxPitchDegrees) * shake * SmoothNoise(t, 7.9f);
		const float roll = DirectX::XMConvertToRadians(cfg.maxRollDegrees) * shake * SmoothNoise(t * 0.8f, 4.1f);
		const Math::Vector3 offset(
			cfg.maxOffsetMeters * shake * SmoothNoise(t, 11.7f),
			cfg.maxOffsetMeters * shake * SmoothNoise(t, 17.3f),
			0.0f);

		// カメラのローカル空間で揺らす。向きに関係なく画面上の揺れ方が揃う。
		return Math::Matrix::CreateFromYawPitchRoll(yaw, pitch, roll) *
			Math::Matrix::CreateTranslation(offset) *
			cameraWorld;
	}

	void BeginDeathCinematic(const DirectX::XMFLOAT3& focus, int cause)
	{
		Runtime& s = State();
		s.deathActive = true;
		s.deathTime = 0.0f;
		s.deathCause = std::clamp(cause, 0, 2);
		s.deathFocus = focus;
		s.deathFocusTarget = focus;
		s.deathCameraCaptured = false;
		s.deathOrbitSign = 1.0f;
		s.deathClearDistance = -1.0f;
	}

	void UpdateDeathFocus(const DirectX::XMFLOAT3& focus)
	{
		State().deathFocusTarget = focus;
	}

	void EndDeathCinematic()
	{
		Runtime& s = State();
		s.deathActive = false;
		s.deathTime = 0.0f;
		s.deathCameraCaptured = false;
		if (s.sceneGradeApplied)
		{
			ShaderManager::Instance().PostProcess().SetSceneGradeOverride(PostProcessShader::SceneGradeOverride{});
			s.sceneGradeApplied = false;
		}
	}

	bool IsDeathCinematicActive()
	{
		return State().deathActive;
	}

	Math::Matrix ApplyDeathCamera(const Math::Matrix& cameraWorld)
	{
		Runtime& s = State();
		if (!s.active || !s.deathActive || !GetSettings().enabled) return cameraWorld;

		using namespace DirectX;
		const Math::Vector3 originalPos = cameraWorld.Translation();
		Math::Vector3 originalForward(cameraWorld._31, cameraWorld._32, cameraWorld._33);
		if (originalForward.LengthSquared() < 1.0e-6f) originalForward = Math::Vector3(0.0f, 0.0f, 1.0f);
		originalForward.Normalize();

		// 倒れた瞬間のカメラを起点にする。以後プレイヤーのカメラが動いても、演出はそこから始まる。
		if (!s.deathCameraCaptured)
		{
			s.deathCameraCaptured = true;
			s.deathCameraStart = XMFLOAT3(originalPos.x, originalPos.y, originalPos.z);
			s.deathCameraStartForward = XMFLOAT3(originalForward.x, originalForward.y, originalForward.z);
		}

		const Math::Vector3 startPos(s.deathCameraStart.x, s.deathCameraStart.y, s.deathCameraStart.z);
		const Math::Vector3 startForward(s.deathCameraStartForward.x, s.deathCameraStartForward.y, s.deathCameraStartForward.z);
		const Math::Vector3 focus(s.deathFocus.x, s.deathFocus.y, s.deathFocus.z);
		const float t = s.deathTime;

		Math::Vector3 offset = startPos - focus;
		float startDistance = offset.Length();
		if (!std::isfinite(startDistance) || startDistance < 0.5f)
		{
			offset = -startForward * 4.0f;
			startDistance = 4.0f;
		}
		Math::Vector3 dir = offset / startDistance;

		// 寄り: 最初の0.45秒で一気に詰め（衝撃）、その後もゆっくり寄り続ける。
		const float punch = 1.0f - 0.38f * EaseOutCubic01(t / 0.45f);
		const float creep = 1.0f - 0.22f * EaseInOutSine01(t / 3.2f);
		const float distance = std::max(startDistance * punch * creep, 1.8f);

		// 回り込み（水平に約30度）と、見下ろしへ傾ける（約14度）。
		const Math::Vector3 startDir = dir;
		const auto orbitDirection = [&](float sign, float time)
		{
			const float orbit = sign * XMConvertToRadians(30.0f) * EaseInOutSine01(time / 3.4f);
			Math::Vector3 d = Math::Vector3::TransformNormal(startDir, Math::Matrix::CreateRotationY(orbit));
			Math::Vector3 horizontal(d.x, 0.0f, d.z);
			if (horizontal.LengthSquared() > 1.0e-6f)
			{
				horizontal.Normalize();
				const float elevation = std::asin(std::clamp(d.y, -0.95f, 0.95f)) +
					XMConvertToRadians(14.0f) * EaseOutCubic01(time / 2.4f);
				const float clamped = std::clamp(elevation, XMConvertToRadians(-10.0f), XMConvertToRadians(70.0f));
				d = horizontal * std::cos(clamped) + Math::Vector3(0.0f, std::sin(clamped), 0.0f);
			}
			d.Normalize();
			return d;
		};

		// 回り込む向きは、倒れた瞬間に1回だけ決める。壁の少ない側へ回る（どちらも狭ければ回らない）。
		if (s.deathClearDistance < 0.0f)
		{
			const float endDistance = std::max(startDistance * 0.62f * 0.78f, 1.8f);
			float bestClear = -1.0f;
			for (const float sign : { 1.0f, -1.0f, 0.0f })
			{
				const float clear = DeathCameraClearance(focus, orbitDirection(sign, 3.4f), endDistance, s.deathIgnoredUser);
				// 同じくらい空いていれば回る方を選ぶ（0 は最後の候補）。
				if (clear > bestClear + 0.05f)
				{
					bestClear = clear;
					s.deathOrbitSign = sign;
				}
			}
			s.deathClearDistance = distance;
		}

		dir = orbitDirection(s.deathOrbitSign, t);

		// 壁の手前で止める。寄る時はすぐ、壁が無くなって離れる時はゆっくり。
		const float clear = DeathCameraClearance(focus, dir, distance, s.deathIgnoredUser);
		if (clear < s.deathClearDistance) s.deathClearDistance = clear;
		else s.deathClearDistance = std::min(clear, s.deathClearDistance + 1.5f * (1.0f / 60.0f));
		const Math::Vector3 deathPos = focus + dir * std::min(distance, s.deathClearDistance);

		// 元のカメラから0.35秒でなめらかに引き継ぐ（倒れた瞬間に画面が飛ばないように）。
		const float blend = EaseOutCubic01(t / 0.35f);
		const Math::Vector3 originalTarget = startPos + startForward * startDistance;
		const Math::Vector3 eye = startPos + (deathPos - startPos) * blend;
		const Math::Vector3 target = originalTarget + (focus - originalTarget) * blend;

		Math::Vector3 forward = target - eye;
		if (forward.LengthSquared() < 1.0e-6f) return cameraWorld;
		forward.Normalize();

		// 少しだけ傾けて、不安定な見え方にする。
		const float roll = XMConvertToRadians(-7.0f) * EaseInOutSine01(t / 2.6f);
		Math::Vector3 up = Math::Vector3::TransformNormal(
			Math::Vector3(0.0f, 1.0f, 0.0f), Math::Matrix::CreateFromAxisAngle(forward, roll));

		const XMMATRIX view = XMMatrixLookAtLH(
			XMVectorSet(eye.x, eye.y, eye.z, 1.0f),
			XMVectorSet(eye.x + forward.x, eye.y + forward.y, eye.z + forward.z, 1.0f),
			XMVectorSet(up.x, up.y, up.z, 0.0f));
		return Math::Matrix(view).Invert();
	}

	void ResetAll()
	{
		Runtime& s = State();
		const bool active = s.active;
		const bool hadGrade = s.sceneGradeApplied;
		s = Runtime{};
		s.active = active;
		// シーンを跨いで白黒のまま残らないよう、3Dシーンの色も戻す。
		if (hadGrade)
		{
			ShaderManager::Instance().PostProcess().SetSceneGradeOverride(PostProcessShader::SceneGradeOverride{});
		}
	}
}

// =====================================================================
// sys_GameFeel
// =====================================================================
class ECS::sys_GameFeel::Impl
{
public:
	HRShader::GameFeelOverlayShader overlay;

	// 前フレームの状態。変化した瞬間だけ演出を出すために覚えておく。
	struct PlayerPrev { bool gameOver = false; bool goal = false; };
	std::unordered_map<uint64_t, PlayerPrev> players;
	std::unordered_map<uint64_t, int> keys;
	struct ChainPrev { int state = 0; float shake = 0.0f; };
	std::unordered_map<uint64_t, ChainPrev> chains;
	std::unordered_map<uint64_t, bool> solars;
	struct TreePrev { int stage = 0; bool full = false; bool withered = false; };
	std::unordered_map<uint64_t, TreePrev> trees;
	std::unordered_map<uint64_t, uint32_t> checkpoints;
	int prevTimeMode = 0;
	bool prevTimeManipulating = false;
	bool wasActive = false;
	// ゴール演出中か（ObservePlayers が毎フレーム決める）。
	bool goalActive = false;
	float prevGaugeRatio = 1.0f;
	float gaugeBeatTimer = 0.0f;

	void ClearTrackers()
	{
		players.clear();
		keys.clear();
		chains.clear();
		solars.clear();
		trees.clear();
		checkpoints.clear();
		prevTimeMode = 0;
		prevTimeManipulating = false;
		prevGaugeRatio = 1.0f;
		gaugeBeatTimer = 0.0f;
	}

	void Tick(float dt)
	{
		Runtime& s = State();
		const GameFeelRuntime::Settings& cfg = GameFeelRuntime::GetSettings();

		s.time += dt;
		s.trauma = std::max(0.0f, s.trauma - cfg.traumaDecayPerSecond * dt);
		s.rumble = s.rumbleRequest;
		s.rumbleRequest = 0.0f;

		s.flash = std::max(0.0f, s.flash - s.flashRate * dt);
		if (s.flash <= 0.0f) s.flashRate = 0.0f;
		s.edge = std::max(0.0f, s.edge - s.edgeRate * dt);
		if (s.edge <= 0.0f) s.edgeRate = 0.0f;

		{
			// 立ち上がりはなめらかに、引く時は flash / edge の減り方そのまま。
			// 閃光は約0.15秒、縁の光は約0.5秒かけて立ち上げる（縁が1フレームで画面を囲むと、場面が切り替わったように見える）。
			const float flashAttack = 1.0f - std::exp(-13.0f * std::max(dt, 0.0f));
			const float edgeAttack = 1.0f - std::exp(-4.0f * std::max(dt, 0.0f));
			s.flashShown = (s.flash > s.flashShown) ? s.flashShown + (s.flash - s.flashShown) * flashAttack : s.flash;
			s.edgeShown = (s.edge > s.edgeShown) ? s.edgeShown + (s.edge - s.edgeShown) * edgeAttack : s.edge;
		}

		// 暗転は入りを速く、抜けをゆっくり。
		const float dangerSpeed = (s.dangerTarget > s.danger) ? 3.0f : 1.2f;
		s.danger += (s.dangerTarget - s.danger) * (1.0f - std::exp(-dangerSpeed * dt));

		if (s.deathActive)
		{
			s.deathTime += dt;
			// 寄る先はなめらかに追う。落ちていく先へも急に飛ばない。
			const float follow = 1.0f - std::exp(-6.0f * dt);
			s.deathFocus = LerpColor(s.deathFocus, s.deathFocusTarget, follow);
			ShaderManager::Instance().PostProcess().SetSceneGradeOverride(BuildDeathGrade(s.deathTime, s.deathCause));
			s.sceneGradeApplied = true;
		}
		else if (s.sceneGradeApplied)
		{
			ShaderManager::Instance().PostProcess().SetSceneGradeOverride(PostProcessShader::SceneGradeOverride{});
			s.sceneGradeApplied = false;
		}

		const float lbStep = dt / std::max(cfg.letterboxSeconds, 0.02f);
		if (s.letterbox < s.letterboxTarget) s.letterbox = std::min(s.letterboxTarget, s.letterbox + lbStep);
		else s.letterbox = std::max(s.letterboxTarget, s.letterbox - lbStep);
	}

	void ObservePlayers(ECS::World& world)
	{
		Runtime& s = State();
		const GameFeelRuntime::Settings& cfg = GameFeelRuntime::GetSettings();
		s.hasListener = false;
		goalActive = false;

		world.View<cmp_Player>([&](ECS::Entity e, cmp_Player& player)
			{
				if (player.m_goal) goalActive = true;
				if (!s.hasListener)
				{
					s.listener = WorldPositionOf(world, e);
					s.hasListener = true;
				}

				auto [it, inserted] = players.try_emplace(KeyOf(e));
				PlayerPrev& prev = it->second;
				if (!inserted)
				{
					// ゲームオーバー: 大きく揺れて、縁から暗く沈む。
					if (player.m_gameOver && !prev.gameOver)
					{
						// 原因で色を変える。夜の闇 / 日の光 / それ以外（落下など）。
						const int cause = GamePauseState::IsNightShadowPhaseActive() ? 2 : (!player.m_shadow ? 1 : 0);
						DirectX::XMFLOAT3 focus = WorldPositionOf(world, e);
						focus.y += 0.9f;
						GameFeelRuntime::BeginDeathCinematic(focus, cause);
						if (auto* physics = world.GetSystem<ECS::sys_PhysicsCollider>())
						{
							s.deathIgnoredUser = physics->GetColliderUserPointer(e);
						}
						GameFeelRuntime::AddTrauma(0.85f);
						GameFeelRuntime::Flash(LerpColor(kHurt, DeathCauseTint(cause), 0.5f), 0.14f, 0.65f);
						// 暗く沈めるのは3Dシーンの色の変化が受け持つので、オーバーレイの暗転は控えめにする。
						GameFeelRuntime::SetDanger(0.45f);
					}
					// ゴール: 一瞬だけ白く弾けて、シネマ風の帯が降りる。
					// 閃光を強く長くすると、触れた瞬間の絵（光の破裂・跳び上がり）が白い霞に埋もれて見えない。
					if (player.m_goal && !prev.goal)
					{
						GameFeelRuntime::AddTrauma(0.22f);
						GameFeelRuntime::Flash(kWhite, 0.18f, 0.22f);
						GameFeelRuntime::EdgePulse(kGold, 0.28f, 0.90f);
						if (cfg.letterboxOnGoal) GameFeelRuntime::SetLetterbox(1.0f);
					}
				}
				// 倒れている間はカメラの寄る先を追う（落下死なら落ちていく先へ）。
				if (player.m_gameOver && s.deathActive)
				{
					DirectX::XMFLOAT3 focus = WorldPositionOf(world, e);
					focus.y += 0.9f;
					GameFeelRuntime::UpdateDeathFocus(focus);
				}
				// リスポーンなどで状態が戻ったら、暗転と帯と死亡演出も戻す。
				if (!player.m_gameOver && prev.gameOver)
				{
					GameFeelRuntime::SetDanger(0.0f);
					GameFeelRuntime::EndDeathCinematic();
				}
				if (!player.m_goal && prev.goal) GameFeelRuntime::SetLetterbox(0.0f);

				prev.gameOver = player.m_gameOver;
				prev.goal = player.m_goal;
			});
	}

	void ObserveKeysAndChains(ECS::World& world)
	{
		world.View<cmp_KeyItem>([&](ECS::Entity e, cmp_KeyItem& key)
			{
				const int state = static_cast<int>(key.GetState());
				auto [it, inserted] = keys.try_emplace(KeyOf(e), state);
				if (!inserted && state != it->second && key.GetState() == cmp_KeyItem::State::Held)
				{
					// 鍵を拾った: 金色に弾けて、小さく揺れる。
					GameFeelRuntime::AddTrauma(0.16f);
					// 鍵の光（Effect Cue）と重なるので、画面全体の閃光は控えめにする。
					// 強いと拾うたびに画面が金色に塗りつぶされ、何が起きたか見えなかった。
					GameFeelRuntime::Flash(kGold, 0.08f, 0.25f);
					GameFeelRuntime::EdgePulse(kGold, 0.35f, 0.75f);
				}
				it->second = state;
			});

		// 連動グループで何枚も同じフレームに外れても、揺れが積み上がらないよう一番近い1枚分だけ出す。
		float unlockFalloff = -1.0f;
		world.View<cmp_ChainLock>([&](ECS::Entity e, cmp_ChainLock& chain)
			{
				const int state = static_cast<int>(chain.GetState());
				auto [it, inserted] = chains.try_emplace(KeyOf(e), ChainPrev{ state, chain.m_runtimeShakeTimer });
				ChainPrev& prev = it->second;
				if (!inserted)
				{
					const float falloff = GameFeelRuntime::DistanceFalloff(WorldPositionOf(world, e));
					if (prev.state == static_cast<int>(cmp_ChainLock::State::Locked) &&
						state == static_cast<int>(cmp_ChainLock::State::Unlocking))
					{
						unlockFalloff = std::max(unlockFalloff, falloff);
					}
					// 鍵が足りないまま近づいた: 鎖の震えに合わせて、ごく小さく。
					if (chain.m_runtimeShakeTimer > prev.shake + 0.1f)
					{
						GameFeelRuntime::AddTrauma(0.07f * falloff);
					}
				}
				prev.state = state;
				prev.shake = chain.m_runtimeShakeTimer;
			});

		// 鎖が外れた: 重く揺れて、金色に光る。
		if (unlockFalloff > 0.0f)
		{
			GameFeelRuntime::AddTrauma(0.38f * unlockFalloff);
			// 鎖の弾ける光と重なるので、画面全体の閃光は控えめにする（強いと画面が金色に塗りつぶされた）。
			GameFeelRuntime::Flash(kGold, 0.09f * unlockFalloff, 0.30f);
			GameFeelRuntime::EdgePulse(kGold, 0.40f * unlockFalloff, 0.90f);
		}

		// 扉・壁が動いている間は、低く地鳴りさせる。
		// ゴール演出中は鳴らさない。ゴールの間はギミックが止まり「動いている途中」のまま残るため、
		// 地鳴りの揺れが演出の最後まで続いていた。
		if (goalActive) return;
		world.View<cmp_OffsetMover>([&](ECS::Entity e, cmp_OffsetMover& mover)
			{
				if (!mover.IsMoving()) return;
				GameFeelRuntime::SetRumble(0.26f * GameFeelRuntime::DistanceFalloff(WorldPositionOf(world, e)));
			});
	}

	void ObserveGimmicks(ECS::World& world)
	{
		world.View<cmp_SolarCell>([&](ECS::Entity e, cmp_SolarCell& solar)
			{
				if (!solar.runtimeInitialized) return;
				auto [it, inserted] = solars.try_emplace(KeyOf(e), solar.runtimeOn);
				if (!inserted && solar.runtimeOn && !it->second)
				{
					// 日向装置が起動した: 暖かい色で縁が灯る。
					const float falloff = GameFeelRuntime::DistanceFalloff(WorldPositionOf(world, e));
					GameFeelRuntime::AddTrauma(0.08f * falloff);
					GameFeelRuntime::EdgePulse(kWarm, 0.32f * falloff, 0.85f);
				}
				it->second = solar.runtimeOn;
			});

		world.View<ECS::cmp_TreeGrowth>([&](ECS::Entity e, ECS::cmp_TreeGrowth& tree)
			{
				if (!tree.runtimeInitialized) return;
				const bool withered = tree.runtimeWitherT >= 0.0f;
				auto [it, inserted] = trees.try_emplace(KeyOf(e), TreePrev{ tree.runtimeStage, tree.runtimeReachedFull, withered });
				TreePrev& prev = it->second;
				if (!inserted)
				{
					const float falloff = GameFeelRuntime::DistanceFalloff(WorldPositionOf(world, e));
					if (withered && !prev.withered)
					{
						// 枯れた: 茶色く縁が沈み、どすんと小さく揺れる。
						GameFeelRuntime::AddTrauma(0.14f * falloff);
						GameFeelRuntime::EdgePulse(kWither, 0.40f * falloff, 1.0f);
					}
					else if (!withered && prev.withered)
					{
						// 巻き戻して緑の木へ戻った。
						GameFeelRuntime::EdgePulse(kGrow, 0.12f * falloff, 0.80f);
					}
					else if (tree.runtimeReachedFull && !prev.full)
					{
						// 満開: 一番大きな手応え。
						GameFeelRuntime::AddTrauma(0.18f * falloff);
						// この縁と閃光はリニア空間で重なるため、数値より強く見える（0.3 で画面の縁が半分ほど緑に霞んだ）。
						// 木そのものの光の演出が主役なので、画面全体は軽く色づける程度にする。
						GameFeelRuntime::Flash(kGrow, 0.035f * falloff, 0.60f);
						GameFeelRuntime::EdgePulse(kGrow, 0.13f * falloff, 1.1f);
					}
					else if (tree.runtimeStage != prev.stage)
					{
						GameFeelRuntime::AddTrauma(0.09f * falloff);
						GameFeelRuntime::EdgePulse(kGrow, 0.08f * falloff, 0.80f);
					}
				}
				prev.stage = tree.runtimeStage;
				prev.full = tree.runtimeReachedFull;
				prev.withered = withered;
			});

		world.View<cmp_Checkpoint>([&](ECS::Entity e, cmp_Checkpoint& checkpoint)
			{
				auto [it, inserted] = checkpoints.try_emplace(KeyOf(e), checkpoint.m_activationCount);
				if (!inserted && checkpoint.m_activationCount > it->second)
				{
					GameFeelRuntime::Flash(kCheckpoint, 0.12f, 0.40f);
					GameFeelRuntime::EdgePulse(kCheckpoint, 0.42f, 0.95f);
				}
				it->second = checkpoint.m_activationCount;
			});
	}

	void ObserveTimeMode()
	{
		const int mode = static_cast<int>(GamePauseState::GetTimeFlowMode());
		const bool manipulating = GameSharedState::IsTimeManipulationActive();
		// 時間の流れが切り替わった瞬間に、世界が軋むように小さく揺れる。
		// 画面の閃光は TimeWarpOverlay が出すので、ここでは揺れだけを足す。
		if (mode != prevTimeMode)
		{
			GameFeelRuntime::AddTrauma(mode == static_cast<int>(GamePauseState::TimeFlowMode::Normal) ? 0.06f : 0.13f);
		}
		else if (manipulating && !prevTimeManipulating)
		{
			GameFeelRuntime::AddTrauma(0.08f);
		}
		prevTimeMode = mode;
		prevTimeManipulating = manipulating;
	}

	// 時間ゲージが残り少ない間は、鼓動のように縁を明滅させる。残りが減るほど速く強く。
	// 使い切った瞬間は、世界が引き戻されるように一度だけ揺れる。
	void ObserveTimeGauge(ECS::World& world, float dt)
	{
		float ratio = -1.0f;
		world.View<ECS::cmp_TimeController>([&](ECS::Entity, ECS::cmp_TimeController& controller)
			{
				if (ratio >= 0.0f || !controller.enabled || controller.gaugeMax <= 0.0001f) return;
				ratio = std::clamp(controller.runtimeGauge / controller.gaugeMax, 0.0f, 1.0f);
			});
		if (ratio < 0.0f)
		{
			gaugeBeatTimer = 0.0f;
			return;
		}

		const bool manipulating = GameSharedState::IsTimeManipulationActive() ||
			GamePauseState::GetTimeFlowMode() != GamePauseState::TimeFlowMode::Normal;

		if (ratio <= 0.001f && prevGaugeRatio > 0.02f)
		{
			GameFeelRuntime::AddTrauma(0.22f);
			GameFeelRuntime::EdgePulse(kGaugeLow, 0.55f, 0.70f);
		}
		else if (manipulating && ratio > 0.001f && ratio < kGaugeWarnRatio)
		{
			const float urgency = 1.0f - ratio / kGaugeWarnRatio;   // 0..1
			const float period = 0.95f - 0.50f * urgency;
			gaugeBeatTimer -= dt;
			if (gaugeBeatTimer <= 0.0f)
			{
				GameFeelRuntime::EdgePulse(kGaugeLow, 0.16f + 0.26f * urgency, period * 0.55f);
				gaugeBeatTimer = period;
			}
		}
		else
		{
			gaugeBeatTimer = 0.0f;
		}
		prevGaugeRatio = ratio;
	}
};

ECS::sys_GameFeel::sys_GameFeel()
	: m_impl(std::make_unique<Impl>())
{
	GameFeelRuntime::ResetAll();
	State().active = false;
}

ECS::sys_GameFeel::~sys_GameFeel()
{
	// シーンを跨いで揺れや帯が残らないようにする。
	GameFeelRuntime::ResetAll();
	State().active = false;
}

void ECS::sys_GameFeel::PreDraw(ECS::World& world)
{
	Runtime& s = State();
	const bool running = ShouldRunGameSimulationSafe() && !world.IsInitializationPass();

	if (!running)
	{
		// Edit中は何も出さない。Playを止めた瞬間に揺れや暗転が残らないよう全部戻す。
		if (m_impl->wasActive)
		{
			GameFeelRuntime::ResetAll();
			m_impl->ClearTrackers();
		}
		s.active = false;
		m_impl->wasActive = false;
		return;
	}

	if (!m_impl->wasActive)
	{
		// Play開始直後は「今の状態」を覚えるだけにする。初期状態で演出が一斉に出ないように。
		m_impl->ClearTrackers();
		m_impl->prevTimeMode = static_cast<int>(GamePauseState::GetTimeFlowMode());
		m_impl->prevTimeManipulating = GameSharedState::IsTimeManipulationActive();
	}
	s.active = true;
	m_impl->wasActive = true;

	if (!GameFeelRuntime::GetSettings().enabled)
	{
		GameFeelRuntime::ResetAll();
		return;
	}

	// F3 の Editor Play Pause 中は演出も止める。
	const float dt = GamePauseState::IsEditorPlayPaused() ? 0.0f : RealDeltaSeconds();

	m_impl->ObservePlayers(world);
	m_impl->ObserveKeysAndChains(world);
	m_impl->ObserveGimmicks(world);
	m_impl->ObserveTimeMode();
	m_impl->ObserveTimeGauge(world, dt);
	m_impl->Tick(dt);
}

void ECS::sys_GameFeel::DrawSprite2D(ECS::World& world)
{
	// 自動計測の切り分け用。PROJECT1_BENCH_SKIP_2D に "gamefeel" が含まれていれば描かない。
	static const bool s_benchSkip = []() { wchar_t v[256]{}; const DWORD n = ::GetEnvironmentVariableW(L"PROJECT1_BENCH_SKIP_2D", v, 256); return n > 0 && n < 256 && std::wstring(v).find(L"gamefeel") != std::wstring::npos; }();
	if (s_benchSkip) return;
	const Runtime& s = State();
	const GameFeelRuntime::Settings& cfg = GameFeelRuntime::GetSettings();
	if (!s.active || !cfg.enabled || !cfg.overlayEnabled) return;
	// シェーダーは初めて閃光や縁の脈動が出た時に作られるため、その1フレームが数ms〜十数ms止まっていた
	// （ステージ開始でプレイヤーが現れる瞬間など）。何も出ていないうちに先に作っておく。作成済みなら即座に戻る。
	m_impl->overlay.EnsureReady();

	HRShader::GameFeelOverlayShader::Params params{};
	// ゲームオーバーの暗転（HUD）に合わせて、こちらの縁・閃光・暗い赤も一緒に消す。
	const float keep = PresentationRuntime::ScreenBlackKeep(&world);
	params.flash = s.flashShown * keep;
	params.edge = s.edgeShown * keep;
	params.danger = s.danger * keep;
	params.letterbox = s.letterbox;
	params.letterboxHeight = cfg.letterboxHeight;
	params.time = s.time;
	params.flashColor = DirectX::XMFLOAT4(s.flashColor.x, s.flashColor.y, s.flashColor.z, 1.0f);
	params.edgeColor = DirectX::XMFLOAT4(s.edgeColor.x, s.edgeColor.y, s.edgeColor.z, 1.0f);
	params.dangerColor = DirectX::XMFLOAT4(0.10f, 0.0f, 0.02f, 1.0f);
	m_impl->overlay.Draw(params);
}

void ECS::sys_GameFeel::ExportToEditor(ECS::World& world)
{
	(void)world;
	if (!ImGui::GetCurrentContext()) return;
	try
	{
		if (!EditorRuntimeState::IsEditorUiFrameVisible()) return;
	}
	catch (...)
	{
		return;
	}

	// 新しいウィンドウは作らず、既存の Gameplay Debug Keys へ追記する。
	if (!ImGui::Begin("ゲームプレイ・デバッグキー###Gameplay Debug Keys"))
	{
		ImGui::End();
		return;
	}

	if (ImGui::CollapsingHeader("Game Feel（画面演出）"))
	{
		GameFeelRuntime::Settings& cfg = GameFeelRuntime::GetSettings();
		const Runtime& s = State();

		ImGui::PushID("GameFeel");
		ImGui::Checkbox("有効", &cfg.enabled);

		ImGui::SeparatorText("カメラの揺れ");
		ImGui::Checkbox("揺らす", &cfg.shakeEnabled);
		ImGui::DragFloat("強さ", &cfg.shakeScale, 0.01f, 0.0f, 3.0f, "%.2f");
		ImGui::DragFloat("最大ヨー", &cfg.maxYawDegrees, 0.05f, 0.0f, 10.0f, "%.2f 度");
		ImGui::DragFloat("最大ピッチ", &cfg.maxPitchDegrees, 0.05f, 0.0f, 10.0f, "%.2f 度");
		ImGui::DragFloat("最大ロール", &cfg.maxRollDegrees, 0.05f, 0.0f, 10.0f, "%.2f 度");
		ImGui::DragFloat("最大移動", &cfg.maxOffsetMeters, 0.005f, 0.0f, 1.0f, "%.3f m");
		ImGui::DragFloat("周波数", &cfg.shakeFrequency, 0.1f, 1.0f, 60.0f, "%.1f");
		ImGui::DragFloat("収まる速さ", &cfg.traumaDecayPerSecond, 0.05f, 0.1f, 10.0f, "%.2f /秒");

		ImGui::SeparatorText("画面のオーバーレイ");
		ImGui::Checkbox("オーバーレイを出す", &cfg.overlayEnabled);
		ImGui::DragFloat("閃光の強さ", &cfg.flashScale, 0.01f, 0.0f, 2.0f, "%.2f");
		ImGui::DragFloat("縁の光の強さ", &cfg.edgeScale, 0.01f, 0.0f, 2.0f, "%.2f");

		ImGui::SeparatorText("距離で弱める");
		ImGui::DragFloat("そのまま届く距離", &cfg.falloffNear, 0.1f, 0.0f, 200.0f, "%.1f m");
		ImGui::DragFloat("届かなくなる距離", &cfg.falloffFar, 0.1f, 0.1f, 500.0f, "%.1f m");

		ImGui::SeparatorText("ゴール");
		ImGui::Checkbox("上下の帯を出す", &cfg.letterboxOnGoal);
		ImGui::DragFloat("帯の高さ", &cfg.letterboxHeight, 0.005f, 0.0f, 0.35f, "%.3f");
		ImGui::DragFloat("帯が出る秒数", &cfg.letterboxSeconds, 0.01f, 0.02f, 5.0f, "%.2f 秒");

		ImGui::SeparatorText("試す");
		if (ImGui::Button("揺れ")) GameFeelRuntime::AddTrauma(0.5f);
		ImGui::SameLine();
		if (ImGui::Button("被弾")) { GameFeelRuntime::AddTrauma(0.45f); GameFeelRuntime::Flash(kHurt, 0.28f, 0.30f); GameFeelRuntime::EdgePulse(kHurt, 0.55f, 0.65f); }
		ImGui::SameLine();
		if (ImGui::Button("鍵")) { GameFeelRuntime::Flash(kGold, 0.08f, 0.25f); GameFeelRuntime::EdgePulse(kGold, 0.35f, 0.75f); }
		ImGui::SameLine();
		if (ImGui::Button("帯")) GameFeelRuntime::SetLetterbox(s.letterboxTarget > 0.5f ? 0.0f : 1.0f);
		ImGui::SameLine();
		if (ImGui::Button("暗転")) GameFeelRuntime::SetDanger(s.dangerTarget > 0.5f ? 0.0f : 0.85f);

		ImGui::Text("Trauma %.2f / Rumble %.2f / Flash %.2f / Edge %.2f / 危険 %.2f / Letterbox %.2f",
			s.trauma, s.rumble, s.flash, s.edge, s.danger, s.letterbox);
		ImGui::TextDisabled("Play中だけ効きます。設定は保存されません（DLLの再読み込みで既定値へ戻ります）。");
		ImGui::PopID();
	}

	ImGui::End();
}

namespace HRGen_sys_GameFeel
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_GameFeel);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<sys_GameFeel>();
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

void Register_sys_GameFeel(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		// sys_Camera(1000) の PreDraw より先に揺れを進める。
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_GameFeel, 990, &HRGen_sys_GameFeel::InstallFeature);
	}

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_GameFeel, &HRGen_sys_GameFeel::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_GameFeel::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_GameFeel::kTypeKey);
		host.Log(message.c_str());
	}
}
