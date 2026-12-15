#include "Pch.h"
#include "Framework/Core/Logger.h"
#include "sys_SoundEmitter.h"
#include "Framework/Core/ExceptionDiagnostics.h"

#include "Scr/Common/Audio/cmp_SoundEmitter.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Runtime/UserSettings.h"

namespace HRGen_sys_SoundEmitter
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_SoundEmitter);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<sys_SoundEmitter>();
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

	static bool IsPlayableSoundPath(const std::string& path)
	{
		if (path.empty()) return false;

		const std::string resolved = Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(path.c_str());
		if (resolved.empty()) return false;

		std::error_code ec;
		const std::filesystem::path fsPath = Win32PathUtils::Utf8ToFsPath(resolved);
		return std::filesystem::exists(fsPath, ec) && std::filesystem::is_regular_file(fsPath, ec);
	}

	static bool IsApplicationWindowActive()
	{
		HWND foreground = ::GetForegroundWindow();
		if (!foreground) return true;

		DWORD foregroundProcessId = 0;
		::GetWindowThreadProcessId(foreground, &foregroundProcessId);
		return foregroundProcessId == ::GetCurrentProcessId();
	}

	static bool IsEntityUpdateStopped(ECS::World& world, ECS::Entity entity)
	{
		return !world.ShouldRunEntity(entity, ECS::SystemPhase::Update);
	}

	static void RemoveStopped(cmp_SoundEmitter::Cue& cue)
	{
		cue.active2D.erase(
			std::remove_if(cue.active2D.begin(), cue.active2D.end(),
				[](const std::shared_ptr<SoundInstance>& instance)
				{
					return !instance || instance->IsStopped();
				}),
			cue.active2D.end());

		cue.active3D.erase(
			std::remove_if(cue.active3D.begin(), cue.active3D.end(),
				[](const std::shared_ptr<SoundInstance3D>& instance)
				{
					return !instance || instance->IsStopped();
				}),
			cue.active3D.end());
	}

	static bool HasActiveInstance(const cmp_SoundEmitter::Cue& cue)
	{
		return !cue.active2D.empty() || !cue.active3D.empty();
	}

	static void StopCue(cmp_SoundEmitter::Cue& cue)
	{
		for (auto& instance : cue.active2D)
		{
			if (instance) instance->Stop();
		}
		for (auto& instance : cue.active3D)
		{
			if (instance) instance->Stop();
		}
		cue.active2D.clear();
		cue.active3D.clear();
		cue.requestStop = false;
		cue.requestPlay = false;
	}

	static void StopAll(cmp_SoundEmitter& emitter)
	{
		for (auto& cue : emitter.cues)
		{
			StopCue(cue);
		}
		emitter.requestStopAll = false;
		emitter.requestStopCategory = -1;
	}

	static void StopCategory(cmp_SoundEmitter& emitter, int category)
	{
		const int targetCategory = cmp_SoundEmitter::ClampCueCategoryIndex(category);
		for (auto& cue : emitter.cues)
		{
			if (cmp_SoundEmitter::ClampCueCategoryIndex(cue.category) == targetCategory)
			{
				StopCue(cue);
			}
		}
		emitter.requestStopCategory = -1;
	}

	static void PauseCue(cmp_SoundEmitter::Cue& cue)
	{
		for (auto& instance : cue.active2D)
		{
			if (instance && instance->IsPlaying()) instance->Pause();
		}
		for (auto& instance : cue.active3D)
		{
			if (instance && instance->IsPlaying()) instance->Pause();
		}
	}

	static void ResumeCue(cmp_SoundEmitter::Cue& cue)
	{
		for (auto& instance : cue.active2D)
		{
			if (instance && instance->IsPaused()) instance->Resume();
		}
		for (auto& instance : cue.active3D)
		{
			if (instance && instance->IsPaused()) instance->Resume();
		}
	}

	static void PauseAllForInactiveStop(cmp_SoundEmitter& emitter)
	{
		for (auto& cue : emitter.cues)
		{
			PauseCue(cue);
		}
	}

	static void ResumeAllForInactiveStop(cmp_SoundEmitter& emitter)
	{
		for (auto& cue : emitter.cues)
		{
			ResumeCue(cue);
		}
	}

	static Math::Vector3 ResolveWorldPosition(ECS::World& world, ECS::Entity entity)
	{
		if (const auto* transform = world.Get<ECS::TransformComponent>(entity))
		{
			return transform->transform.position;
		}
		return Math::Vector3::Zero;
	}

	static float ResolveCueVolume(const cmp_SoundEmitter& emitter, const cmp_SoundEmitter::Cue& cue, bool appActive, bool entityUpdateStopped)
	{
		if (!emitter.enabled || emitter.muted || !cue.enabled) return 0.0f;
		// 「ウィンドウが裏にある時に消音」は設定画面の値で全シーン共通に決める。
		if (UserSettings::Get().muteInBackground && !appActive) return 0.0f;
		if (emitter.muteWhenEntityUpdateStopped && entityUpdateStopped) return 0.0f;

		const int category = cmp_SoundEmitter::ClampCueCategoryIndex(cue.category);
		if (emitter.IsCategoryMuted(category)) return 0.0f;

		// 設定画面の音量（全体 × 種類）を全シーン共通の倍率として掛ける。
		const float volume = cue.volume * emitter.volumeScale * emitter.GetCategoryVolume(category) *
			UserSettings::AudioCategoryScale(category);
		return (std::max)(0.0f, volume);
	}

	static void ApplyCueVolume(const cmp_SoundEmitter& emitter, cmp_SoundEmitter::Cue& cue, bool appActive, bool entityUpdateStopped)
	{
		const float effectiveVolume = ResolveCueVolume(emitter, cue, appActive, entityUpdateStopped);
		for (auto& instance : cue.active2D)
		{
			if (instance) instance->SetVolume(effectiveVolume);
		}
		for (auto& instance : cue.active3D)
		{
			if (instance) instance->SetVolume(effectiveVolume);
		}
	}

	static void Update3DPositions(cmp_SoundEmitter::Cue& cue, const Math::Vector3& position)
	{
		for (auto& instance : cue.active3D)
		{
			if (instance)
			{
				instance->SetPos(position);
				instance->SetCurveDistanceScaler((std::max)(0.01f, cue.distanceScale));
			}
		}
	}

	static void ApplyInactiveStopPolicy(cmp_SoundEmitter& emitter, bool appActive, bool entityUpdateStopped)
	{
		const bool windowInactive = !appActive;
		const bool shouldSuspend =
			(emitter.stopWhenWindowInactive && windowInactive) ||
			(emitter.stopWhenEntityUpdateStopped && entityUpdateStopped);

		// Stop() してインスタンスを破棄すると復帰時に曲頭から再生される。
		// 設定UI上の「停止」は非アクティブ中だけ音を止める目的なので、
		// 内部では Pause/Resume にして再生位置を保持する。
		if (shouldSuspend)
		{
			// 非アクティブ中に新しく再生された音も、その次のUpdateで必ず止める。
			PauseAllForInactiveStop(emitter);
			emitter.runtimeInactiveStopSuspended = true;
		}
		else if (emitter.runtimeInactiveStopSuspended)
		{
			ResumeAllForInactiveStop(emitter);
			emitter.runtimeInactiveStopSuspended = false;
		}

		emitter.wasWindowInactive = windowInactive;
		emitter.wasEntityUpdateStopped = entityUpdateStopped;
	}

	static void PlayCue(ECS::World& world, ECS::Entity entity, cmp_SoundEmitter& emitter, cmp_SoundEmitter::Cue& cue, bool appActive, bool entityUpdateStopped)
	{
		if (!emitter.enabled || !cue.enabled) return;
		if (!IsPlayableSoundPath(cue.path))
		{
			cue.requestPlay = false;
			return;
		}
		if (cue.runtimeCooldown > 0.0f) return;

		RemoveStopped(cue);
		if (!cue.allowOverlap && HasActiveInstance(cue)) return;

		const float effectiveVolume = ResolveCueVolume(emitter, cue, appActive, entityUpdateStopped);
		// Cue の音程に、ノードから頼まれたこの回だけのずらしを足す（再生したら戻す）。
		const float pitch = (std::clamp)(cue.pitch + cue.requestPitchOffset, -1.0f, 1.0f);
		cue.requestPitchOffset = 0.0f;
		if (cue.is3D)
		{
			const Math::Vector3 position = ResolveWorldPosition(world, entity);
			auto instance = MyAudio::Instance().Play3D(cue.path, position, cue.loop);
			if (instance)
			{
				if (cue.timeMixExempt) instance->SetTimeMixExempt(true);
				instance->SetVolume(effectiveVolume);
				instance->SetPitch(pitch);
				instance->SetCurveDistanceScaler((std::max)(0.01f, cue.distanceScale));
				cue.active3D.push_back(std::move(instance));
			}
		}
		else
		{
			auto instance = MyAudio::Instance().Play(cue.path, cue.loop);
			if (instance)
			{
				if (cue.timeMixExempt) instance->SetTimeMixExempt(true);
				instance->SetVolume(effectiveVolume);
				instance->SetPitch(pitch);
				cue.active2D.push_back(std::move(instance));
			}
		}

		cue.runtimeCooldown = (std::max)(0.0f, cue.cooldownSeconds);
		Debug::Logger::Instance().Info("SoundDiag", "play cue=%s vol=%.2f pitch=%.2f stopped=%d", cue.name.c_str(), effectiveVolume, pitch, entityUpdateStopped ? 1 : 0); // SOUND_DIAG
	}
}

void ECS::sys_SoundEmitter::Update(ECS::World& world, float dt)
{
	if (dt < 0.0f) dt = 0.0f;

	if (world.IsInitializationPass())
	{
		// 読み込み中（画面が幕で完全に覆われている間）に、このシーンの音を先に読んでおく。
		// ステージ開始のBGMなどを初めて鳴らす瞬間に読むと、フェードインの最中に20ms近く止まっていた。
		// 読み込み済みの音は MyAudio 側のキャッシュで即座に返るので、毎回呼んでも重くない。
		world.ViewAll<cmp_SoundEmitter>([&](ECS::Entity, cmp_SoundEmitter& emitter)
			{
				for (const auto& cue : emitter.cues)
				{
					if (cue.path.empty()) continue;
					try { MyAudio::Instance().LoadSounds({ cue.path }); }
					catch (...)
					{
						static std::atomic_flag s_exceptionReported = ATOMIC_FLAG_INIT;
						Debug::LogCaughtExceptionOnceNoThrow(s_exceptionReported, "sys_SoundEmitter", "効果音の読み込み・再生（失敗時はスキップ）");
					}
				}
			});
	}

	const bool appActive = HRGen_sys_SoundEmitter::IsApplicationWindowActive();

	// 音はEntity更新停止中でも、停止・ミュート・非アクティブ時制御だけは反映したいのでViewAllで走査する。
	world.ViewAll<cmp_SoundEmitter>([&](ECS::Entity entity, cmp_SoundEmitter& emitter)
		{
			const bool entityUpdateStopped = HRGen_sys_SoundEmitter::IsEntityUpdateStopped(world, entity);
			HRGen_sys_SoundEmitter::ApplyInactiveStopPolicy(emitter, appActive, entityUpdateStopped);

			if (emitter.requestStopAll)
			{
				HRGen_sys_SoundEmitter::StopAll(emitter);
			}

			if (emitter.requestStopCategory >= 0)
			{
				HRGen_sys_SoundEmitter::StopCategory(emitter, emitter.requestStopCategory);
			}

			const Math::Vector3 position = HRGen_sys_SoundEmitter::ResolveWorldPosition(world, entity);

			for (auto& cue : emitter.cues)
			{
				cue.category = cmp_SoundEmitter::ClampCueCategoryIndex(cue.category);

				if (cue.runtimeCooldown > 0.0f)
				{
					cue.runtimeCooldown -= dt;
					if (cue.runtimeCooldown < 0.0f) cue.runtimeCooldown = 0.0f;
				}

				HRGen_sys_SoundEmitter::RemoveStopped(cue);
				HRGen_sys_SoundEmitter::Update3DPositions(cue, position);
				HRGen_sys_SoundEmitter::ApplyCueVolume(emitter, cue, appActive, entityUpdateStopped);

				if (cue.requestStop)
				{
					HRGen_sys_SoundEmitter::StopCue(cue);
					continue;
				}

				if (cue.requestPlay)
				{
					cue.requestPlay = false;
					HRGen_sys_SoundEmitter::PlayCue(world, entity, emitter, cue, appActive, entityUpdateStopped);
				}
			}
		});
}

void Register_sys_SoundEmitter(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		// NodeGraphExecutorが出した再生リクエストを同じUpdate内で処理するため、NodeGraphExecutorより後ろに入れる。
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_SoundEmitter, 970, &HRGen_sys_SoundEmitter::InstallFeature);
	}


	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_SoundEmitter, &HRGen_sys_SoundEmitter::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_SoundEmitter::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_SoundEmitter::kTypeKey);
		host.Log(message.c_str());
	}
}
