#include "Pch.h"
#include "Scr/Game/Presentation/GameFeelRuntime.h"
#include "Scr/Game/Presentation/PresentationRuntime.h"
#include "Scr/Game/Ui/sys_SunBurnUI.h"

#include "Scr/Game/Player/cmp_Player.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Scr/Game/Shared/GameSharedState.h"
#include "Scr/Game/Shader/SunBurnOverlayShader/SunBurnOverlayShader.h"

namespace
{
	static float DangerUI_ClampFinite(float value, float fallback, float minValue, float maxValue)
	{
		if (!std::isfinite(value)) return fallback;
		return std::clamp(value, minValue, maxValue);
	}

	static float DangerUI_SmoothFactor(float speed, float dt)
	{
		if (speed <= 0.0f) return 1.0f;
		return 1.0f - std::exp(-speed * (std::max)(0.0f, dt));
	}

	static cmp_Player* DangerUI_FindPlayer(ECS::World& world, const ECS::cmp_SunBurnUI& ui)
	{
		if (!ui.autoFindPlayer)
		{
			ECS::Entity target{};
			target.index = ui.targetPlayerIndex;
			target.generation = ui.targetPlayerGeneration;
			if (target.IsValid() && world.IsAlive(target))
			{
				return world.Get<cmp_Player>(target);
			}
			return nullptr;
		}

		cmp_Player* found = nullptr;
		world.View<cmp_Player>([&](ECS::Entity, cmp_Player& player)
			{
				if (!found) found = &player;
			});
		return found;
	}

	static bool DangerUI_IsDayHazardActive(const cmp_Player& player, bool usePlayerShadow)
	{
		if (!usePlayerShadow) return true;

		// Night Dangerは最終的にm_shadow=falseを強制するため、夜だけでも
		// 日向扱いになってしまう。夜Danger中に同時発生し得る昼側の危険は、
		// Game Lightの実判定だけを使う。日没切替中の残像はShader側で処理する。
		if (player.m_nightDangerActive)
		{
			return player.m_inDangerZone;
		}

		return !player.m_shadow;
	}

	static void DangerUI_Sanitize(ECS::cmp_SunBurnUI& ui)
	{
		ui.manualPreviewIntensity = DangerUI_ClampFinite(ui.manualPreviewIntensity, 0.0f, 0.0f, 1.0f);
		ui.baseSunIntensity = DangerUI_ClampFinite(ui.baseSunIntensity, 0.28f, 0.0f, 1.0f);
		ui.gaugeIntensityScale = DangerUI_ClampFinite(ui.gaugeIntensityScale, 0.82f, 0.0f, 2.0f);
		ui.minGaugeToShow = DangerUI_ClampFinite(ui.minGaugeToShow, 0.015f, 0.0f, 1.0f);
		ui.nightWarningIntensity = DangerUI_ClampFinite(ui.nightWarningIntensity, 0.30f, 0.0f, 1.0f);
		ui.nightDangerIntensity = DangerUI_ClampFinite(ui.nightDangerIntensity, 0.62f, 0.0f, 1.5f);
		ui.hazardBlendSpeed = DangerUI_ClampFinite(ui.hazardBlendSpeed, 8.0f, 0.0f, 30.0f);
		ui.nightApproachIndicatorOpacity = DangerUI_ClampFinite(ui.nightApproachIndicatorOpacity, 1.0f, 0.0f, 1.0f);
		ui.nightApproachIndicatorScale = DangerUI_ClampFinite(ui.nightApproachIndicatorScale, 1.12f, 0.50f, 2.0f);
		ui.nightApproachIndicatorY = DangerUI_ClampFinite(ui.nightApproachIndicatorY, 0.105f, 0.04f, 0.35f);
		ui.maxIntensity = DangerUI_ClampFinite(ui.maxIntensity, 1.0f, 0.0f, 2.0f);
		ui.intensityPower = DangerUI_ClampFinite(ui.intensityPower, 1.0f, 0.25f, 4.0f);
		ui.fadeInSpeed = DangerUI_ClampFinite(ui.fadeInSpeed, 10.0f, 0.0f, 30.0f);
		ui.fadeOutSpeed = DangerUI_ClampFinite(ui.fadeOutSpeed, 5.0f, 0.0f, 30.0f);
		ui.edgeWidth = DangerUI_ClampFinite(ui.edgeWidth, 0.34f, 0.02f, 0.95f);
		ui.centerClear = DangerUI_ClampFinite(ui.centerClear, 0.34f, 0.0f, 0.95f);
		ui.noiseScale = DangerUI_ClampFinite(ui.noiseScale, 18.0f, 1.0f, 120.0f);
		ui.flickerSpeed = DangerUI_ClampFinite(ui.flickerSpeed, 8.0f, 0.0f, 60.0f);
		ui.crackStrength = DangerUI_ClampFinite(ui.crackStrength, 0.55f, 0.0f, 2.0f);
		ui.heatStrength = DangerUI_ClampFinite(ui.heatStrength, 0.35f, 0.0f, 2.0f);
		ui.pulseStrength = DangerUI_ClampFinite(ui.pulseStrength, 0.18f, 0.0f, 2.0f);
		ui.alphaScale = DangerUI_ClampFinite(ui.alphaScale, 1.0f, 0.0f, 2.0f);
	}


}

namespace ECS
{
	class sys_SunBurnUI::RuntimeShaderHolder
	{
	public:
		HRShader::SunBurnOverlayShader shader;
	};
}

ECS::sys_SunBurnUI::sys_SunBurnUI()
	: m_runtimeShader(std::make_unique<RuntimeShaderHolder>())
{
}

ECS::sys_SunBurnUI::~sys_SunBurnUI() = default;

void ECS::sys_SunBurnUI::PostUpdate(World& world, float dt)
{
	// つまみ式時間操作中はGameplay dtが0になるが、Playerの日向ダメージは
	// 実時間で進む。危険UIも同じ実時間で更新し、停止/巻き戻し中に表示だけ
	// 固まって「ダメージを受けていない」ように見える状態を防ぐ。
	if (GameSharedState::IsTimeManipulationActive())
	{
		dt = std::clamp(DELTA_TIME, 0.0f, 0.1f);
	}
	else if (dt < 0.0f || !std::isfinite(dt))
	{
		dt = 0.0f;
	}

	world.View<cmp_SunBurnUI>([&](Entity, cmp_SunBurnUI& ui)
		{
			DangerUI_Sanitize(ui);
			ui.runtimeTime += dt;
			if (ui.runtimeTime > 100000.0f) ui.runtimeTime = std::fmod(ui.runtimeTime, 1000.0f);

			ui.runtimePlayerFound = false;
			ui.runtimePlayerInSun = false;
			ui.runtimeGauge = 0.0f;
			ui.runtimeEffectiveNightState = 0;
			ui.runtimeNightWarningProgress = 0.0f;
			ui.runtimeNightDangerProgress = 0.0f;

			float target = std::clamp(ui.manualPreviewIntensity, 0.0f, 1.0f);
			float targetNightBlend = (ui.manualPreviewIntensity > 0.001f && ui.manualPreviewNight) ? 1.0f : 0.0f;
			const int manualNightState = (ui.manualPreviewIntensity > 0.001f && ui.manualPreviewNight) ? 1 : 0;
			bool gameOverBlocksHazardUi = false;
			bool playerGameOver = false;
			bool playerNightWarning = false;
			float playerNightWarningProgress = 0.0f;
			bool playerNightDanger = false;

			if (ui.enabled)
			{
				// 日向UIは既存仕様を維持する。夜Warning/DangerはPlayerへ公開された
				// 共通判定を自動で使い、影消失・ダメージ開始と同じフレームへ揃える。
				if (cmp_Player* player = DangerUI_FindPlayer(world, ui))
				{
					ui.runtimePlayerFound = true;
					const bool debugInvincible = GameSharedState::IsDebugPlayerInvincible();
					const bool inSun = !debugInvincible && DangerUI_IsDayHazardActive(*player, ui.usePlayerShadow);
					ui.runtimePlayerInSun = inSun;
					ui.runtimeGauge = std::clamp(player->m_disappearanceGauge, 0.0f, 1.0f);
					playerNightWarning = player->m_nightWarningActive;
					playerNightWarningProgress = std::clamp(player->m_nightWarningProgress, 0.0f, 1.0f);
					playerNightDanger = player->m_nightDangerActive;
					playerGameOver = player->m_gameOver;

					const bool gameOverBlocks = player->m_gameOver && !ui.showWhenGameOver;
					gameOverBlocksHazardUi = gameOverBlocks;
					if (ui.drawSunDamageEdge && inSun && !gameOverBlocks && ui.runtimeNightState < 2)
					{
						const float gauge = ui.useDisappearanceGauge ? ui.runtimeGauge : 0.0f;
						if (!ui.useDisappearanceGauge || gauge >= ui.minGaugeToShow)
						{
							target = (std::max)(target, ui.baseSunIntensity + gauge * ui.gaugeIntensityScale);
						}
						else
						{
							target = (std::max)(target, ui.baseSunIntensity * 0.55f);
						}
						targetNightBlend = 0.0f;
					}
				}

				const int playerNightState = playerNightDanger ? 2 : (playerNightWarning ? 1 : 0);
				const int nodeNightState = ui.nightNodeControlEnabled ? std::clamp(ui.runtimeNightState, 0, 2) : 0;
				const int effectiveNightState = (std::max)(manualNightState, (std::max)(playerNightState, nodeNightState));
				const bool automaticPlayerNightCue = playerNightState > 0;
				if ((manualNightState > 0 || ui.nightNodeControlEnabled || automaticPlayerNightCue)
					&& effectiveNightState > 0 && !gameOverBlocksHazardUi)
				{
					const bool danger = effectiveNightState >= 2;
					const float warningProgress = playerNightWarning
						? playerNightWarningProgress
						: danger ? 1.0f : 0.30f;
					const float gaugeProgress = danger
						? (playerGameOver
							? 1.0f
							: ui.useDisappearanceGauge ? std::clamp(ui.runtimeGauge, 0.0f, 1.0f) : 0.45f)
						: std::clamp(0.05f + warningProgress * 0.22f, 0.0f, 1.0f);

					// Warningは青紫の縁取りで影消失が近いことを通知する。Danger開始フレームで
					// はっきり強くし、その後はPlayerの消失ゲージに合わせて増幅する。
					const float dangerTarget = ui.nightWarningIntensity
						+ (ui.nightDangerIntensity - ui.nightWarningIntensity)
						* std::clamp(0.30f + gaugeProgress * 0.70f, 0.0f, 1.0f);
					const float warningTarget = ui.nightWarningIntensity
						* std::clamp(0.78f + warningProgress * 0.55f, 0.0f, 1.30f);
					target = (std::max)(target, danger ? dangerTarget : warningTarget);
					// Warning中にプレイヤーが日向ダメージを受けている場合、赤い日向焼けを
					// 青い夜Warningで上書きしない。上部の月ゲージだけを追加して両方を伝える。
					const bool useNightEdgeEffect = danger || !ui.runtimePlayerInSun || manualNightState > 0;
					if (useNightEdgeEffect)
					{
						targetNightBlend = 1.0f;
						ui.runtimeGauge = danger
							? std::clamp(0.16f + gaugeProgress * 0.84f, 0.0f, 1.0f)
							: std::clamp(0.06f + warningProgress * 0.16f, 0.0f, 1.0f);
					}
					ui.runtimeEffectiveNightState = effectiveNightState;
					ui.runtimeNightWarningProgress = std::clamp(warningProgress, 0.0f, 1.0f);
					ui.runtimeNightDangerProgress = danger ? std::clamp(gaugeProgress, 0.0f, 1.0f) : 0.0f;
				}
			}
			else
			{
				target = 0.0f;
				targetNightBlend = 0.0f;
			}

			// 倒れた後は焼ける縁を引かせる。死亡演出（3Dシーンの色抜けと原因の色）を濁らせないため。
			if (GameFeelRuntime::IsDeathCinematicActive())
			{
				target = 0.0f;
				targetNightBlend = ui.runtimeNightBlend;
			}

			target = std::clamp(target, 0.0f, ui.maxIntensity);
			if (ui.maxIntensity > 0.0001f)
			{
				target = std::clamp(target / ui.maxIntensity, 0.0f, 1.0f);
				target = std::pow(target, ui.intensityPower) * ui.maxIntensity;
			}

			ui.runtimeTargetIntensity = target;

			const float speed = (target > ui.runtimeIntensity) ? ui.fadeInSpeed : ui.fadeOutSpeed;
			const float intensityT = DangerUI_SmoothFactor(speed, dt);
			ui.runtimeIntensity += (target - ui.runtimeIntensity) * intensityT;
			if (std::fabs(ui.runtimeIntensity - target) <= 0.001f)
			{
				ui.runtimeIntensity = target;
			}
			ui.runtimeIntensity = std::clamp(ui.runtimeIntensity, 0.0f, 2.0f);

			const float blendT = DangerUI_SmoothFactor(ui.hazardBlendSpeed, dt);
			ui.runtimeNightBlend += (targetNightBlend - ui.runtimeNightBlend) * blendT;
			if (std::fabs(ui.runtimeNightBlend - targetNightBlend) <= 0.001f)
			{
				ui.runtimeNightBlend = targetNightBlend;
			}
			ui.runtimeNightBlend = std::clamp(ui.runtimeNightBlend, 0.0f, 1.0f);
		});
}

void ECS::sys_SunBurnUI::DrawSprite2D(World& world)
{
	// 自動計測の切り分け用。PROJECT1_BENCH_SKIP_2D に名前が含まれていれば、この画面効果を描かない。
	static const bool s_benchSkip = []() { wchar_t v[256]{}; const DWORD n = ::GetEnvironmentVariableW(L"PROJECT1_BENCH_SKIP_2D", v, 256); return n > 0 && n < 256 && std::wstring(v).find(L"sunburn") != std::wstring::npos; }();
	if (s_benchSkip) return;
	if (!m_runtimeShader) return;
	// シェーダーは初めて日なたに出た時に作られるため、その1フレームが止まっていた。先に作っておく。
	m_runtimeShader->shader.EnsureReady();
	// 開始演出・ポーズ・ゲームオーバーの間は、演出の上に日なたの縁を出さない。
	const float presentationAlpha = PresentationRuntime::GameplayFxAlpha(&world);

	// 描く濃さは、ここで実時間でなめらかに追う。
	// 濃さの計算（PostUpdate）はゲームの更新を止めると一緒に止まるので、以前は
	//  - 倒れた瞬間に赤い縁がぱっと消える
	//  - 止めていた更新が戻った瞬間・読み込み直した直後に、縁が1フレームで出る
	// ことがあった。どちらの場合も、ここで消える時・出る時とも約1秒かけて変える（縁は薄くても目立つので、出る時も急がない）。
	static auto s_lastDraw = std::chrono::steady_clock::now();
	const auto now = std::chrono::steady_clock::now();
	float drawDt = std::chrono::duration<float>(now - s_lastDraw).count();
	s_lastDraw = now;
	if (!std::isfinite(drawDt) || drawDt < 0.0f) drawDt = 0.0f;
	drawDt = (std::min)(drawDt, 0.1f);
	const bool deathCinematic = GameFeelRuntime::IsDeathCinematicActive();

	world.View<cmp_SunBurnUI>([&](Entity, cmp_SunBurnUI& ui)
		{
			const float target = (ui.enabled && !deathCinematic)
				? (std::max)(0.0f, ui.runtimeIntensity) * presentationAlpha * PresentationRuntime::ScreenBlackKeep(&world)
				: 0.0f;
			const float rate = target > ui.runtimeDrawIntensity ? 2.6f : 2.4f;
			ui.runtimeDrawIntensity += (target - ui.runtimeDrawIntensity) * (1.0f - std::exp(-rate * drawDt));
			if (std::fabs(target - ui.runtimeDrawIntensity) < 0.001f) ui.runtimeDrawIntensity = target;
			if (ui.runtimeDrawIntensity <= 0.001f) return;

			HRShader::SunBurnOverlayShader::Params params{};
			params.intensity = ui.runtimeDrawIntensity;
			params.gauge = ui.runtimeGauge;
			params.time = ui.runtimeTime;
			params.edgeWidth = ui.edgeWidth;
			params.centerClear = ui.centerClear;
			params.noiseScale = ui.noiseScale;
			params.flickerSpeed = ui.flickerSpeed;
			params.crackStrength = ui.crackStrength;
			params.heatStrength = ui.heatStrength;
			params.pulseStrength = ui.pulseStrength;
			params.alphaScale = ui.alphaScale;
			params.hazardBlend = ui.runtimeNightBlend;
			// 夜Danger中も日向にいる場合は補色を同一画素で混ぜず、
			// 専用の重複危険表現へ切り替える。
			params.combinedHazard = (ui.runtimePlayerInSun && ui.runtimeEffectiveNightState >= 2) ? 1.0f : 0.0f;
			params.nightWarningProgress = ui.runtimeNightWarningProgress;
			params.nightDangerProgress = ui.runtimeNightDangerProgress;
			params.nightState = static_cast<float>(ui.runtimeEffectiveNightState);
			params.nightIndicatorOpacity = ui.nightApproachIndicatorEnabled ? ui.nightApproachIndicatorOpacity : 0.0f;
			params.nightIndicatorScale = ui.nightApproachIndicatorScale;
			params.nightIndicatorY = ui.nightApproachIndicatorY;
			params.burnColor = ui.burnColor;
			params.coreColor = ui.coreColor;
			params.darkColor = ui.darkColor;
			params.nightEdgeColor = ui.nightEdgeColor;
			params.nightCoreColor = ui.nightCoreColor;
			params.nightDarkColor = ui.nightDarkColor;

			m_runtimeShader->shader.Draw(params);
		});
}

namespace HRGen_sys_SunBurnUI
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_SunBurnUI);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_SunBurnUI>();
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

void Register_sys_SunBurnUI(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		// Sprite/Textの後に画面全体へ環境危険UIを重ねる。
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_SunBurnUI, 520, &HRGen_sys_SunBurnUI::InstallFeature);
	}

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_SunBurnUI, &HRGen_sys_SunBurnUI::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_SunBurnUI::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_SunBurnUI::kTypeKey);
		host.Log(message.c_str());
	}
}
