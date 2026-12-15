#include "Pch.h"
#include "sys_PlayerDissolve.h"
#include "Framework/Core/ExceptionDiagnostics.h"
#include "Scr/Game/Shared/GameUpdateLimits.h"
#include "Framework/Core/Easing.h"

#include "Scr/Game/Player/cmp_Player.h"
#include "Scr/Common/Render/cmp_ModelDissolve.h"
#include "Scr/Game/Presentation/GameFeelRuntime.h"
#include "Scr/Game/Player/PlayerPresentationRuntime.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Scr/Game/Presentation/GameSe.h"
#include "Scr/Game/Player/PlayerSignals.h"
#include "Scr/Common/Node/cmp_NodeGraph.h"

namespace
{

	// 現れ始め・崩れ始めに画面の縁をその色で軽く光らせ、体の変化へ目を向けさせる。
	constexpr float kRevealEdgePulseStrength = 0.30f;
	constexpr float kRevealEdgePulseSeconds = 0.90f;
	constexpr float kVanishEdgePulseStrength = 0.38f;
	constexpr float kVanishEdgePulseSeconds = 1.20f;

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
			Debug::LogCaughtExceptionOnceNoThrow(s_exceptionReported, "sys_PlayerDissolve", "フレーム計測値の取得（既定値を使用）");
		}
		if (!std::isfinite(dt) || dt < 0.0f) dt = 0.0f;
		return std::min(dt, GameUpdateLimits::kMaxDeltaSeconds);
	}

	uint64_t KeyOf(ECS::Entity e)
	{
		return (static_cast<uint64_t>(e.index) << 32) | static_cast<uint64_t>(e.generation);
	}

	float Saturate(float v) { return EngineMath::Clamp01(v); }

	// 崩れる時: 縁がそっと現れて、最後のかけらも少し残ってから消える。
	float SmoothStep01(float t)
	{
		return EngineMath::SmoothStep01(t);
	}

	ECS::cmp_ModelDissolve::Look ResolveRevealLook(const ECS::cmp_ModelDissolve& d, bool retry)
	{
		return retry ? d.restoreLook : d.appearLook;
	}

	ECS::cmp_ModelDissolve::Look ResolveGameOverLook(const ECS::cmp_ModelDissolve& d, bool night)
	{
		ECS::cmp_ModelDissolve::Look look = d.vanishLook;
		if (night) look.edgeColor = d.vanishAlternateColor;
		return look;
	}
}

class ECS::sys_PlayerDissolve::Impl
{
public:
	enum class Mode
	{
		// 何もしない（手動の進行度のまま）。
		Visible,
		// 開始演出の幕の向こう。全部消しておく。
		Hidden,
		Revealing,
		Vanishing,
	};

	struct Track
	{
		Mode mode = Mode::Visible;
		float time = 0.0f;
		bool initialized = false;
		bool prevGameOver = false;
		// 現れ方をリトライ用にするか。幕の向こうにいる間に決めておく（幕が開くとIntro側の印が消えるため）。
		bool retry = false;
		bool nightGameOver = false;
		bool vanishPulsed = false;
	};

	std::unordered_map<uint64_t, Track> tracks;
	const void* world = nullptr;
	uint64_t sceneSerial = 0;
	bool wasActive = false;

	void UpdatePlayer(ECS::World& world, ECS::Entity entity, ECS::cmp_ModelDissolve& dissolve, const cmp_Player& player,
		const PlayerPresentationRuntime::IntroState& intro, Track& track, float dt)
	{
		const bool gameOver = player.m_gameOver;
		if (!track.initialized)
		{
			track.initialized = true;
			track.prevGameOver = gameOver;
			// Play開始やシーン読み込みの時点ですでに倒れていたら、崩れ切った姿から始める。
			if (gameOver)
			{
				track.mode = Mode::Vanishing;
				track.time = dissolve.vanishDelaySeconds + dissolve.vanishSeconds;
				track.vanishPulsed = true;
			}
		}

		if (gameOver && !track.prevGameOver)
		{
			track.mode = Mode::Vanishing;
			track.time = 0.0f;
			track.vanishPulsed = false;
			// 倒れた瞬間に鳴らす。崩れ始めまでの間（倒れるモーション）も音でつなぐ。
			// 音はノード（Player State.Over.Enter の受信ノード）が出す。
			// 夜の闇に呑まれたかどうかは倒れた瞬間に決める。崩れている間に夜が明けても色を変えない。
			track.nightGameOver = GamePauseState::IsNightShadowPhaseActive();
		}
		else if (!gameOver && track.prevGameOver)
		{
			// ステージを読み込み直さずに立ち直った（デバッグ無敵など）。巻き戻すように戻す。
			track.mode = Mode::Revealing;
			track.time = 0.0f;
			track.retry = true;
		}
		track.prevGameOver = gameOver;

		if (!gameOver)
		{
			if (intro.hidePlayer)
			{
				track.mode = Mode::Hidden;
				track.time = 0.0f;
				track.retry = intro.retry;
			}
			else if (track.mode == Mode::Hidden)
			{
				// 幕が開いた。ここから現れ始める。
				track.mode = Mode::Revealing;
				track.time = 0.0f;
				GameFeelRuntime::EdgePulse(ResolveRevealLook(dissolve, track.retry).edgeColor,
					kRevealEdgePulseStrength, kRevealEdgePulseSeconds);
				NODEGRAPH_SIGNAL(world, entity, PlayerSignals::PlayerAppear);
				// 音はノード（Player.Appear の受信ノード）が出す。
			}
		}

		switch (track.mode)
		{
		case Mode::Hidden:
			dissolve.SetRuntimeDrive(1.0f, ResolveRevealLook(dissolve, track.retry));
			break;

		case Mode::Revealing:
		{
			track.time += dt;
			const float seconds = track.retry ? dissolve.restoreSeconds : dissolve.appearSeconds;
			const float progress = track.time / std::max(seconds, 1.0e-3f);
			if (progress >= 1.0f)
			{
				track.mode = Mode::Visible;
				dissolve.ClearRuntimeDrive();
				break;
			}
			// 足元から頭へ一定に近い速さで昇らせる。EaseOutCubic だと最初の一瞬で体の大半が現れ、
			// 昇っていく線が見えないまま「ぱっと出る」ように見えていた。
			dissolve.SetRuntimeDrive(1.0f - SmoothStep01(progress), ResolveRevealLook(dissolve, track.retry));
			break;
		}

		case Mode::Vanishing:
		{
			track.time += dt;
			const ECS::cmp_ModelDissolve::Look look = ResolveGameOverLook(dissolve, track.nightGameOver);
			const float progress = (track.time - dissolve.vanishDelaySeconds) / std::max(dissolve.vanishSeconds, 1.0e-3f);
			if (progress > 0.0f && !track.vanishPulsed)
			{
				track.vanishPulsed = true;
				GameFeelRuntime::EdgePulse(look.edgeColor, kVanishEdgePulseStrength, kVanishEdgePulseSeconds);
			}
			// 消え切った後もステージが読み込み直されるまでは消えたままにする。
			dissolve.SetRuntimeDrive(SmoothStep01(progress), look);
			break;
		}

		case Mode::Visible:
		default:
			dissolve.ClearRuntimeDrive();
			break;
		}
	}
};

ECS::sys_PlayerDissolve::sys_PlayerDissolve()
	: m_impl(std::make_unique<Impl>())
{
}

ECS::sys_PlayerDissolve::~sys_PlayerDissolve() = default;

void ECS::sys_PlayerDissolve::PreDraw(ECS::World& world)
{
	if (world.IsInitializationPass()) return;

	// F3 の Editor Play Pause 中は演出も止める。
	const float dt = GamePauseState::IsEditorPlayPaused() ? 0.0f : RealDeltaSeconds();

	// 手動で付けたディゾルブも、縁のノイズを流すために時間だけは進める。
	// 開始演出・ゲームオーバー中はEntity単位の停止が掛かるので、停止マスクを見ない ViewAll で回す。
	world.ViewAll<ECS::cmp_ModelDissolve>([&](ECS::Entity, ECS::cmp_ModelDissolve& d) { d.Tick(dt); });

	Impl& m = *m_impl;
	if (!ShouldRunGameSimulationSafe())
	{
		// Edit中は手動の進行度だけで見せる。Playを止めた瞬間に消えたまま残らないよう戻す。
		if (m.wasActive)
		{
			world.ViewAll<ECS::cmp_ModelDissolve>([](ECS::Entity, ECS::cmp_ModelDissolve& d) { d.ClearRuntimeDrive(); });
			m.tracks.clear();
		}
		m.wasActive = false;
		return;
	}

	const uint64_t serial = SceneManager::Instance().GetSceneChangeSerial();
	if (!m.wasActive || m.world != &world || m.sceneSerial != serial)
	{
		m.tracks.clear();
		m.world = &world;
		m.sceneSerial = serial;
	}
	m.wasActive = true;

	const PlayerPresentationRuntime::IntroState intro = PlayerPresentationRuntime::ReadIntro(&world, serial);

	world.ViewAll<cmp_Player>([&](ECS::Entity e, cmp_Player& player)
		{
			// プレイヤーには必ず演出を出したいので、付け忘れていれば既定値で付ける。
			// cmp_Player とは別の Storage なので、cmp_Player の走査中に足しても走査は崩れない。
			ECS::cmp_ModelDissolve* dissolve = world.Get<ECS::cmp_ModelDissolve>(e);
			if (!dissolve) dissolve = world.Emplace<ECS::cmp_ModelDissolve>(e);
			if (!dissolve) return;

			Impl::Track& track = m.tracks[KeyOf(e)];
			if (!dissolve->enabled || !dissolve->driveFromExternal)
			{
				dissolve->ClearRuntimeDrive();
				track = Impl::Track{};
				return;
			}
			m.UpdatePlayer(world, e, *dissolve, player, intro, track, dt);
		});
}

namespace HRGen_sys_PlayerDissolve
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_PlayerDissolve);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<sys_PlayerDissolve>();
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

void Register_sys_PlayerDissolve(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		// sys_GameFeel(990) より先に縁の脈動を積み、同じフレームのオーバーレイへ乗せる。
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_PlayerDissolve, 985, &HRGen_sys_PlayerDissolve::InstallFeature);
	}

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_PlayerDissolve, &HRGen_sys_PlayerDissolve::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_PlayerDissolve::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_PlayerDissolve::kTypeKey);
		host.Log(message.c_str());
	}
}
