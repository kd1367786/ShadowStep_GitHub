#include "Pch.h"
#include "Scr/Game/Stage/sys_StagePreviewCapture.h"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <string>
#include <vector>

#include "Framework/Core/Logger.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Graphics/Device/Dx12Device.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Runtime/RuntimeDisplaySettings.h"
#include "Framework/Scene/SceneManager.h"
#include "Scr/Common/Camera/cmp_Camera.h"

namespace
{
	using Clock = std::chrono::steady_clock;

	// ---- 撮影の構図 ----
	// 全ステージ共通の島（Stage候補.gltf ×0.8）は、x=-17～21 / z=-20～18 に広がる。
	// 島の中心を、+X 側の斜め上から見下ろす（旧 Stageview 画像と同じ向き。画面の右が +Z）。
	constexpr float kTargetX = 3.5f;
	constexpr float kTargetY = 1.5f;
	constexpr float kTargetZ = -1.1f;
	constexpr float kDistance = 43.0f;
	constexpr float kPitchDeg = 42.0f;   // 下向きの角度
	constexpr float kYawDeg = -90.0f;    // -X 方向を見る
	constexpr float kFovDeg = 50.0f;

	// 読み込み完了から撮影までの待ち時間（テクスチャの読み込みと自動露出が落ち着くまで）。
	constexpr float kSettleSeconds = 6.0f;
	// 1ステージの読み込みがこれより長く終わらない時は、飛ばして次へ進む。
	constexpr float kLoadTimeoutSeconds = 90.0f;

	struct StageEntry
	{
		int world = 0;
		int stage = 0;
		std::string jsonPath;
	};

	enum class Phase
	{
		Inactive,
		Start,
		Loading,
		Settling,
		Capturing,
		Finished,
	};

	struct CaptureState
	{
		bool initialized = false;
		Phase phase = Phase::Inactive;
		std::vector<StageEntry> stages;
		size_t index = 0;
		Clock::time_point phaseStart{};
		const ECS::World* cameraWorld = nullptr;
		ECS::Entity camera{};
		uint32_t attemptsBefore = 0;
		uint32_t successesBefore = 0;
		std::filesystem::path outputDir;
		int captured = 0;
		int failed = 0;
	};

	CaptureState& State()
	{
		static CaptureState s;
		return s;
	}

	float SecondsSince(Clock::time_point t)
	{
		return std::chrono::duration<float>(Clock::now() - t).count();
	}

	void SetPhase(CaptureState& s, Phase phase)
	{
		s.phase = phase;
		s.phaseStart = Clock::now();
	}

	bool HasCaptureArgument()
	{
		const wchar_t* cmd = ::GetCommandLineW();
		return cmd && std::wstring(cmd).find(L"--capture-stage-previews") != std::wstring::npos;
	}

	void Initialize(CaptureState& s)
	{
		s.initialized = true;
		if (!HasCaptureArgument()) return;

		const std::filesystem::path root = Win32PathUtils::GetProjectRootPath();
		for (int w = 1; w <= 9; ++w)
		{
			for (int st = 1; st <= 9; ++st)
			{
				const std::string rel = "Data/Stage/scn_Stage" + std::to_string(w) + "-" + std::to_string(st) + ".json";
				std::error_code ec;
				if (std::filesystem::exists(root / Win32PathUtils::Utf8ToFsPath(rel), ec) && !ec)
					s.stages.push_back({ w, st, rel });
			}
		}
		s.outputDir = root / L"AssetCache" / L"StagePreviewCapture";
		std::error_code ec;
		std::filesystem::create_directories(s.outputDir, ec);

		Debug::Logger::Instance().Info("StagePreviewCapture", "capture mode: %d stages", static_cast<int>(s.stages.size()));
		SetPhase(s, s.stages.empty() ? Phase::Finished : Phase::Start);
	}

	bool IsCurrentSceneWorld(ECS::World& world)
	{
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		return scene && &scene->GetECS() == &world;
	}

	bool EndsWithStagePath(const std::string& current, const std::string& stagePath)
	{
		auto normalize = [](std::string v)
			{
				for (char& c : v) if (c == '\\') c = '/';
				return v;
			};
		const std::string a = normalize(current);
		const std::string b = normalize(stagePath);
		return a.size() >= b.size() && a.compare(a.size() - b.size(), b.size(), b) == 0;
	}

	void RequestStage(CaptureState& s)
	{
		const StageEntry& e = s.stages[s.index];
		Debug::Logger::Instance().Info("StagePreviewCapture", "load %s", e.jsonPath.c_str());
		SceneManager::Instance().RequestChangeSceneCutWithJson(SceneId::scn_Game, e.jsonPath);
		s.cameraWorld = nullptr;
		s.camera = {};
		SetPhase(s, Phase::Loading);
	}

	Math::Matrix CaptureCameraWorld()
	{
		const float pitch = kPitchDeg * (3.14159265f / 180.0f);
		const float yaw = kYawDeg * (3.14159265f / 180.0f);
		// CreateFromYawPitchRoll の前方(+Z)は (sin(yaw)cos(pitch), -sin(pitch), cos(yaw)cos(pitch))。
		const Math::Vector3 forward(std::sin(yaw) * std::cos(pitch), -std::sin(pitch), std::cos(yaw) * std::cos(pitch));
		const Math::Vector3 target(kTargetX, kTargetY, kTargetZ);
		const Math::Vector3 position = target - forward * kDistance;
		return Math::Matrix::CreateFromYawPitchRoll(yaw, pitch, 0.0f) * Math::Matrix::CreateTranslation(position);
	}

	// 撮影用カメラを、他のどのカメラ（開始演出の周回カメラを含む）より優先して使わせる。
	void EnsureCaptureCamera(CaptureState& s, ECS::World& world)
	{
		if (s.cameraWorld != &world || !s.camera.IsValid() || !world.IsAlive(s.camera))
		{
			s.camera = world.Create();
			s.cameraWorld = &world;
			world.Emplace<ECS::TransformComponent>(s.camera);
			world.Emplace<ECS::cmp_Camera>(s.camera);
		}

		const float pitch = kPitchDeg * (3.14159265f / 180.0f);
		const float yaw = kYawDeg * (3.14159265f / 180.0f);
		const Math::Matrix camWorld = CaptureCameraWorld();
		if (auto* tr = world.Get<ECS::TransformComponent>(s.camera))
		{
			tr->transform.position = camWorld.Translation();
			tr->transform.rotation = Math::Vector3(pitch, yaw, 0.0f);
			tr->transform.scale = Math::Vector3::One;
			tr->world = camWorld;
			tr->dirty = true;
		}
		if (auto* cam = world.Get<ECS::cmp_Camera>(s.camera))
		{
			cam->SetCameraEnabled(true);
			cam->cameraPriority = 1000000;
			cam->fovDeg = kFovDeg;
			cam->nearClip = 0.1f;
			cam->farClip = 2000.0f;
		}
	}

	void Finish(CaptureState& s)
	{
		Dx12Device::Instance().SetCaptureHideUi(false);
		Debug::Logger::Instance().Info("StagePreviewCapture", "finished: captured=%d failed=%d", s.captured, s.failed);
		SetPhase(s, Phase::Finished);
		RuntimeDisplaySettings::RequestApplicationExit();
	}

	void Advance(CaptureState& s)
	{
		++s.index;
		if (s.index >= s.stages.size()) Finish(s);
		else RequestStage(s);
	}
}

void ECS::sys_StagePreviewCapture::PreDraw(ECS::World& world)
{
	CaptureState& s = State();
	if (!s.initialized) Initialize(s);
	if (s.phase == Phase::Inactive || s.phase == Phase::Finished) return;
	if (!IsCurrentSceneWorld(world)) return;

	SceneManager& manager = SceneManager::Instance();
	switch (s.phase)
	{
	case Phase::Start:
		// 起動直後のスプラッシュ/タイトルの読み込みが終わってから最初のステージへ移る。
		if (!manager.IsSwitching() && SecondsSince(s.phaseStart) > 1.0f) RequestStage(s);
		break;

	case Phase::Loading:
	{
		const StageEntry& e = s.stages[s.index];
		if (!manager.IsSwitching() && EndsWithStagePath(manager.GetCurrentSceneJsonPath(), e.jsonPath))
		{
			Dx12Device::Instance().SetCaptureHideUi(true);
			EnsureCaptureCamera(s, world);
			SetPhase(s, Phase::Settling);
		}
		else if (SecondsSince(s.phaseStart) > kLoadTimeoutSeconds)
		{
			Debug::Logger::Instance().Error("StagePreviewCapture", "load timeout: %s", e.jsonPath.c_str());
			++s.failed;
			Advance(s);
		}
		break;
	}

	case Phase::Settling:
		EnsureCaptureCamera(s, world);
		if (SecondsSince(s.phaseStart) >= kSettleSeconds)
		{
			const StageEntry& e = s.stages[s.index];
			const std::wstring file = L"Stage" + std::to_wstring(e.world) + L"-" + std::to_wstring(e.stage) + L".png";
			s.attemptsBefore = Dx12Device::Instance().GetBackBufferCaptureAttemptCount();
			s.successesBefore = Dx12Device::Instance().GetBackBufferCaptureSuccessCount();
			Dx12Device::Instance().RequestBackBufferCapture((s.outputDir / file).wstring());
			SetPhase(s, Phase::Capturing);
		}
		break;

	case Phase::Capturing:
	{
		EnsureCaptureCamera(s, world);
		Dx12Device& dev = Dx12Device::Instance();
		if (dev.GetBackBufferCaptureAttemptCount() != s.attemptsBefore)
		{
			const bool ok = dev.GetBackBufferCaptureSuccessCount() != s.successesBefore;
			if (ok) ++s.captured; else ++s.failed;
			Advance(s);
		}
		break;
	}

	default:
		break;
	}
}

namespace HRGen_sys_StagePreviewCapture
{
	static void InstallFeature(ECS::World& world) { world.AddSystem<sys_StagePreviewCapture>(); }
}

void Register_sys_StagePreviewCapture(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	if (host.RegisterEcsInstaller)
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_StagePreviewCapture, 1001, &HRGen_sys_StagePreviewCapture::InstallFeature);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HOTRELOAD_TYPE_KEY(sys_StagePreviewCapture))
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HOTRELOAD_TYPE_KEY(sys_StagePreviewCapture));
		host.Log(message.c_str());
	}
}
