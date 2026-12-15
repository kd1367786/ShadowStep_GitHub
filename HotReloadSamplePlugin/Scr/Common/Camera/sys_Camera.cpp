#include "Pch.h"
#include "sys_Camera.h"
#include "Framework/Core/ExceptionDiagnostics.h"

#include "Scr/Common/Camera/cmp_Camera.h"
#include "Scr/Common/Camera/FpsCamera/cmp_FpsCamera.h"
#include "Scr/Common/Camera/TpsCamera/cmp_TpsCamera.h"
#include "Scr/Common/Camera/CameraExtension.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Runtime/UserSettings.h"

namespace HRGen_sys_Camera
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_Camera);

	static constexpr float kProjectionEpsilon = 0.0001f;
	static constexpr float kBlendMinDuration = 0.0001f;
	static constexpr float kBlendMaxDeltaSeconds = 0.1f;

	struct CameraCandidate
	{
		ECS::Entity entity{};
		cmp_Camera* camera = nullptr;
		Math::Matrix worldMatrix = Math::Matrix::Identity;
		int priority = 0;
		int typeOrder = 0;
	};

	struct CameraBlendState
	{
		bool requested = false;
		bool active = false;
		ECS::Entity targetEntity{};
		float durationSeconds = 0.75f;
		float elapsedSeconds = 0.0f;
		bool easeInOut = true;
		bool disableOtherCamerasWhenFinished = true;
		Math::Matrix sourceWorld = Math::Matrix::Identity;
		Camera blendCamera;

		uint64_t nextRequestId = 1;
		uint64_t requestId = 0;
		uint64_t lastCompletedRequestId = 0;
	};

	struct CameraEditorPreviewState
	{
		bool requested = false;
		ECS::Entity targetEntity{};
	};

	static CameraBlendState& BlendState()
	{
		static CameraBlendState state;
		return state;
	}

	static CameraEditorPreviewState& EditorPreviewState()
	{
		static CameraEditorPreviewState state;
		return state;
	}

	static bool SameEntity(ECS::Entity a, ECS::Entity b)
	{
		return a.index == b.index && a.generation == b.generation;
	}

	static bool NearlyEqual(float a, float b)
	{
		return std::fabs(a - b) <= kProjectionEpsilon;
	}

	static bool IsBetterCandidate(const CameraCandidate& candidate, const CameraCandidate& currentBest, bool hasCurrentBest)
	{
		if (!candidate.camera || !candidate.camera->m_camera)
		{
			return false;
		}

		return !hasCurrentBest ||
			candidate.priority > currentBest.priority ||
			(candidate.priority == currentBest.priority && candidate.typeOrder > currentBest.typeOrder) ||
			(candidate.priority == currentBest.priority && candidate.typeOrder == currentBest.typeOrder && candidate.entity.index < currentBest.entity.index);
	}

	static float Saturate(float value)
	{
		return std::clamp(value, 0.0f, 1.0f);
	}

	static float ApplyEase(float t, bool easeInOut)
	{
		t = Saturate(t);
		if (!easeInOut)
		{
			return t;
		}
		// SmoothStep。開始/終了の急なガクつきを抑える。
		return t * t * (3.0f - 2.0f * t);
	}

	static Math::Matrix MakeCameraWorldMatrixNoScale(const Math::Matrix& world)
	{
		Math::Vector3 scale = Math::Vector3::One;
		Math::Quaternion rotation = Math::Quaternion::Identity;
		Math::Vector3 translation = Math::Vector3::Zero;

		Math::Matrix worldForDecompose = world;

		if (!worldForDecompose.Decompose(scale, rotation, translation))
		{
			return world;
		}

		return Math::Matrix::CreateFromQuaternion(rotation) *
			Math::Matrix::CreateTranslation(translation);
	}

	static bool DecomposeCameraWorld(const Math::Matrix& world, Math::Vector3& outPosition, Math::Quaternion& outRotation)
	{
		Math::Vector3 scale = Math::Vector3::One;
		Math::Matrix copy = MakeCameraWorldMatrixNoScale(world);
		if (!copy.Decompose(scale, outRotation, outPosition))
		{
			return false;
		}
		outRotation.Normalize();
		return true;
	}

	static Math::Matrix BlendCameraWorldMatrix(const Math::Matrix& fromWorld, const Math::Matrix& toWorld, float t)
	{
		Math::Vector3 fromPos = Math::Vector3::Zero;
		Math::Vector3 toPos = Math::Vector3::Zero;
		Math::Quaternion fromRot = Math::Quaternion::Identity;
		Math::Quaternion toRot = Math::Quaternion::Identity;

		if (!DecomposeCameraWorld(fromWorld, fromPos, fromRot) || !DecomposeCameraWorld(toWorld, toPos, toRot))
		{
			return toWorld;
		}

		const Math::Vector3 pos = Math::Vector3::Lerp(fromPos, toPos, Saturate(t));
		DirectX::XMVECTOR q0 = DirectX::XMLoadFloat4(&fromRot);
		DirectX::XMVECTOR q1 = DirectX::XMLoadFloat4(&toRot);
		DirectX::XMVECTOR q = DirectX::XMQuaternionSlerp(q0, q1, Saturate(t));
		q = DirectX::XMQuaternionNormalize(q);

		Math::Quaternion rot = Math::Quaternion::Identity;
		DirectX::XMStoreFloat4(&rot, q);
		return Math::Matrix::CreateFromQuaternion(rot) * Math::Matrix::CreateTranslation(pos);
	}

	// fovOffset: 設定画面の「視野角」。プレイヤーが操作するカメラ（TPS / FPS / Player）にだけ足す。
	static void EnsureProjection(cmp_Camera& cam, float fovOffset = 0.0f)
	{
		const float fovDeg = std::clamp(cam.fovDeg + fovOffset, 1.0f, 170.0f);
		cam.EnsureCameraObject();

		float aspect = 0.0f;
		try
		{
			aspect = Dx12Device::Instance().GetAspectRatio();
		}
		catch (...)
		{
			aspect = 0.0f;
		}

		if (aspect <= 0.0f)
		{
			aspect = 16.0f / 9.0f;
		}

		const bool projectionChanged =
			cam.projectionDirty ||
			!NearlyEqual(cam.cachedFovDeg, fovDeg) ||
			!NearlyEqual(cam.cachedNearClip, cam.nearClip) ||
			!NearlyEqual(cam.cachedFarClip, cam.farClip) ||
			!NearlyEqual(cam.cachedAspectRatio, aspect);

		if (!projectionChanged)
		{
			return;
		}

		cam.m_camera->SetProjectionMatrix(fovDeg, cam.farClip, cam.nearClip, aspect);
		cam.cachedFovDeg = fovDeg;
		cam.cachedNearClip = cam.nearClip;
		cam.cachedFarClip = cam.farClip;
		cam.cachedAspectRatio = aspect;
		cam.projectionDirty = false;
	}

	static float ResolveBlendDeltaSeconds()
	{
		float dt = 1.0f / 60.0f;
		try
		{
			dt = static_cast<float>(FpsCounter::Instance().GetDeltaSeconds());
		}
		catch (...)
		{
			dt = 1.0f / 60.0f;
		}

		if (!std::isfinite(dt) || dt < 0.0f)
		{
			dt = 1.0f / 60.0f;
		}
		return std::min(dt, kBlendMaxDeltaSeconds);
	}

	static bool TryGetActiveCameraWorld(Math::Matrix& outWorld)
	{
		const Camera* active = Camera::GetActiveCamera();
		if (!active)
		{
			return false;
		}
		outWorld = active->GetCameraMatrix();
		return true;
	}

	static void DisableOtherCameraComponents(ECS::World& world, ECS::Entity keepEntity)
	{
		world.View<cmp_Camera>([&](ECS::Entity entity, cmp_Camera& cam)
		{
			if (!SameEntity(entity, keepEntity)) cam.SetCameraEnabled(false);
		});

		world.View<cmp_TpsCamera>([&](ECS::Entity entity, cmp_TpsCamera& cam)
		{
			if (SameEntity(entity, keepEntity)) return;
			cam.SetCameraEnabled(false);
			cam.m_runtimeCameraValid = false;
			cam.m_runtimeTargetAnchorValid = false;
			cam.m_enterLookActive = false;
		});

		world.View<cmp_FpsCamera>([&](ECS::Entity entity, cmp_FpsCamera& cam)
		{
			if (SameEntity(entity, keepEntity)) return;
			cam.SetCameraEnabled(false);
			cam.m_runtimeCameraValid = false;
			cam.m_runtimeTargetAnchorValid = false;
		});

		// ゲーム側が追加したカメラ型（CameraExtension::Provider）も同様に無効化する。
		CameraExtension::DisableProviderCamerasExcept(world, keepEntity);
	}

	static void FinishBlendToTarget(ECS::World& world, const CameraCandidate& target)
	{
		CameraBlendState& state = BlendState();
		if (state.disableOtherCamerasWhenFinished)
		{
			DisableOtherCameraComponents(world, target.entity);
		}

		target.camera->m_camera->SetCameraMatrix(target.worldMatrix);
		target.camera->m_camera->SetToShader();

		state.lastCompletedRequestId = state.requestId;
		state.requested = false;
		state.active = false;
		state.elapsedSeconds = 0.0f;
	}

	static bool ApplyCameraBlendIfNeeded(ECS::World& world, const CameraCandidate& best, bool hasBest, const CameraCandidate& target, bool hasTarget)
	{
		CameraBlendState& state = BlendState();
		if (!state.requested)
		{
			return false;
		}

		if (!state.targetEntity.IsValid() || !world.IsAlive(state.targetEntity))
		{
			state.requested = false;
			state.active = false;
			return false;
		}

		// TPS/FPS/StageViewのように有効化した次フレームまでRuntime行列ができないCameraがある。
		// その場合は、現在のCameraを描いたまま、目標Cameraの候補ができるまで待つ。
		if (!hasTarget || !target.camera || !target.camera->m_camera)
		{
			if (state.active)
			{
				state.requested = false;
				state.active = false;
			}
			return false;
		}

		if (state.durationSeconds <= kBlendMinDuration)
		{
			FinishBlendToTarget(world, target);
			return true;
		}

		if (!state.active)
		{
			if (!TryGetActiveCameraWorld(state.sourceWorld))
			{
				state.sourceWorld = hasBest ? best.worldMatrix : target.worldMatrix;
			}
			state.elapsedSeconds = 0.0f;
			state.active = true;
		}

		state.elapsedSeconds += ResolveBlendDeltaSeconds();
		const float normalized = Saturate(state.elapsedSeconds / std::max(state.durationSeconds, kBlendMinDuration));
		const float eased = ApplyEase(normalized, state.easeInOut);
		const Math::Matrix blendedWorld = BlendCameraWorldMatrix(state.sourceWorld, target.worldMatrix, eased);

		state.blendCamera.SetProjectionMatrix(target.camera->m_camera->GetProjMatrix());
		state.blendCamera.SetCameraMatrix(CameraExtension::ApplyWorldMatrixModifiers(blendedWorld));
		state.blendCamera.SetToShader();

		if (normalized >= 1.0f)
		{
			FinishBlendToTarget(world, target);
		}
		return true;
	}

	static uint64_t RequestBlendTo(ECS::Entity targetEntity, float durationSeconds, bool easeInOut, bool disableOtherCamerasWhenFinished)
	{
		CameraBlendState& state = BlendState();
		uint64_t requestId = state.nextRequestId++;
		if (requestId == 0)
		{
			requestId = state.nextRequestId++;
		}

		state.requestId = requestId;
		state.requested = targetEntity.IsValid();
		state.active = false;
		state.targetEntity = targetEntity;
		state.durationSeconds = std::clamp(durationSeconds, 0.0f, 60.0f);
		state.elapsedSeconds = 0.0f;
		state.easeInOut = easeInOut;
		state.disableOtherCamerasWhenFinished = disableOtherCamerasWhenFinished;
		state.sourceWorld = Math::Matrix::Identity;
		return requestId;
	}

	static void CancelBlend()
	{
		CameraBlendState& state = BlendState();
		state.requested = false;
		state.active = false;
		state.elapsedSeconds = 0.0f;
		state.targetEntity = {};
	}

	static bool IsBlendActive()
	{
		const CameraBlendState& state = BlendState();
		return state.requested && state.active;
	}

	static bool IsBlendRequested()
	{
		return BlendState().requested;
	}

	static bool IsBlendTarget(ECS::Entity targetEntity)
	{
		const CameraBlendState& state = BlendState();
		return state.requested && targetEntity.IsValid() && SameEntity(state.targetEntity, targetEntity);
	}

	static bool IsBlendRequestPending(uint64_t requestId)
	{
		const CameraBlendState& state = BlendState();
		return requestId != 0 && state.requested && state.requestId == requestId;
	}

	static bool IsBlendRequestCompleted(uint64_t requestId)
	{
		const CameraBlendState& state = BlendState();
		return requestId != 0 && state.lastCompletedRequestId == requestId;
	}

	static bool IsEditorMode()
	{
		try
		{
			return !EditorRuntimeState::IsPlayMode();
		}
		catch (...)
		{
			return true;
		}
	}

	static bool IsEditorPreviewFrame()
	{
		const CameraEditorPreviewState& state = EditorPreviewState();
		return state.requested && state.targetEntity.IsValid() && IsEditorMode();
	}

	static bool IsEditorPreviewTarget(ECS::Entity entity)
	{
		const CameraEditorPreviewState& state = EditorPreviewState();
		return state.requested && SameEntity(entity, state.targetEntity);
	}

	static void SyncFreeCameraSuppression()
	{
		try
		{
			EditorRuntimeState::RequestFreeCameraSuppression(IsEditorPreviewFrame());
		}
		catch (...)
		{
			static std::atomic_flag s_exceptionReported = ATOMIC_FLAG_INIT;
			Debug::LogCaughtExceptionOnceNoThrow(s_exceptionReported, "sys_Camera", "プレビュー中の自由カメラ抑制切り替え");
		}
	}

	static void RequestEditorPreview(ECS::Entity targetEntity)
	{
		CameraEditorPreviewState& state = EditorPreviewState();
		state.requested = targetEntity.IsValid();
		state.targetEntity = targetEntity;
		SyncFreeCameraSuppression();
	}

	static void StopEditorPreview()
	{
		CameraEditorPreviewState& state = EditorPreviewState();
		state.requested = false;
		state.targetEntity = {};
		SyncFreeCameraSuppression();
	}

	static bool IsEditorPreviewEnabled()
	{
		return EditorPreviewState().requested;
	}

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<sys_Camera>();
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

namespace CameraBlendRuntime
{
	BlendRequestId RequestBlendTo(ECS::Entity targetEntity, float durationSeconds, bool easeInOut, bool disableOtherCamerasWhenFinished)
	{
		return HRGen_sys_Camera::RequestBlendTo(targetEntity, durationSeconds, easeInOut, disableOtherCamerasWhenFinished);
	}

	void CancelBlend()
	{
		HRGen_sys_Camera::CancelBlend();
	}

	bool IsBlendActive()
	{
		return HRGen_sys_Camera::IsBlendActive();
	}

	bool IsBlendRequested()
	{
		return HRGen_sys_Camera::IsBlendRequested();
	}

	bool IsBlendTarget(ECS::Entity targetEntity)
	{
		return HRGen_sys_Camera::IsBlendTarget(targetEntity);
	}

	bool IsBlendRequestPending(BlendRequestId requestId)
	{
		return HRGen_sys_Camera::IsBlendRequestPending(requestId);
	}

	bool IsBlendRequestCompleted(BlendRequestId requestId)
	{
		return HRGen_sys_Camera::IsBlendRequestCompleted(requestId);
	}
}

namespace CameraEditorPreviewRuntime
{
	void RequestEditorPreview(ECS::Entity targetEntity)
	{
		HRGen_sys_Camera::RequestEditorPreview(targetEntity);
	}

	void StopEditorPreview()
	{
		HRGen_sys_Camera::StopEditorPreview();
	}

	bool IsEditorPreviewEnabled()
	{
		return HRGen_sys_Camera::IsEditorPreviewEnabled();
	}

	bool IsEditorPreviewTarget(ECS::Entity targetEntity)
	{
		return HRGen_sys_Camera::IsEditorPreviewTarget(targetEntity);
	}
}

namespace HRGen_sys_Camera
{
	// PreDraw で候補を比べて、通常採用・Blend 先・Editor Preview 先をそれぞれ1つ選ぶ。
	struct CameraSelection
	{
		bool editorPreviewFrame = false;
		CameraCandidate best{};
		bool hasBest = false;
		CameraCandidate blendTarget{};
		bool hasBlendTarget = false;
		CameraCandidate editorPreviewTarget{};
		bool hasEditorPreviewTarget = false;

		void Submit(const CameraCandidate& candidate)
		{
			if (!candidate.camera || !candidate.camera->m_camera) return;
			if (IsBetterCandidate(candidate, best, hasBest))
			{
				best = candidate;
				hasBest = true;
			}
			const auto& state = BlendState();
			if (state.requested && SameEntity(candidate.entity, state.targetEntity) &&
				IsBetterCandidate(candidate, blendTarget, hasBlendTarget))
			{
				blendTarget = candidate;
				hasBlendTarget = true;
			}
			if (editorPreviewFrame && IsEditorPreviewTarget(candidate.entity) &&
				IsBetterCandidate(candidate, editorPreviewTarget, hasEditorPreviewTarget))
			{
				editorPreviewTarget = candidate;
				hasEditorPreviewTarget = true;
			}
		}
	};

	// 追従計算を別 System で済ませ、m_runtimeCameraWorld を持つ Camera (TPS / FPS / Stage View / Player)。
	// typeOrder は同じ Priority の時の優先順。applyFovOffset はユーザー設定の FOV 補正を掛けるか。
	// CameraExtension::RuntimeCameraSink の実装。Common/ゲーム側どちらのカメラ型も同じ判定で候補にする。
	class SelectionSink final : public CameraExtension::RuntimeCameraSink
	{
	public:
		explicit SelectionSink(CameraSelection& selection) : m_selection(selection) {}

		void SubmitRuntimeCamera(
			ECS::Entity entity,
			cmp_Camera& cam,
			bool runtimeValid,
			const Math::Matrix& runtimeWorld,
			int typeOrder,
			bool applyFovOffset) override
		{
			const bool previewTarget = m_selection.editorPreviewFrame && IsEditorPreviewTarget(entity);
			if ((!cam.enabled && !previewTarget) || !runtimeValid)
			{
				cam.ClearActiveCameraIfOwned();
				return;
			}
			if (applyFovOffset) EnsureProjection(cam, UserSettings::Get().fovOffset);
			else EnsureProjection(cam);
			if (!cam.m_camera) return;

			CameraCandidate candidate{};
			candidate.entity = entity;
			candidate.camera = &cam;
			candidate.worldMatrix = runtimeWorld;
			candidate.priority = cam.cameraPriority;
			candidate.typeOrder = typeOrder;
			m_selection.Submit(candidate);
		}

	private:
		CameraSelection& m_selection;
	};
}

void ECS::sys_Camera::PreDraw(ECS::World& world)
{
	using namespace HRGen_sys_Camera;
	{
		auto& previewState = EditorPreviewState();
		if (previewState.requested && (!previewState.targetEntity.IsValid() || !world.IsAlive(previewState.targetEntity)))
			StopEditorPreview();
	}
	SyncFreeCameraSuppression();

	CameraSelection selection{};
	selection.editorPreviewFrame = IsEditorPreviewFrame();

	// 通常Camera候補。Transformをそのままカメラ姿勢として使う。
	world.View<ECS::TransformComponent, cmp_Camera>([&](ECS::Entity entity, ECS::TransformComponent& tr, cmp_Camera& cam)
		{
			const bool previewTarget = selection.editorPreviewFrame && IsEditorPreviewTarget(entity);
			if (!cam.enabled && !previewTarget)
			{
				cam.ClearActiveCameraIfOwned();
				return;
			}
			EnsureProjection(cam);
			if (!cam.m_camera) return;
			CameraCandidate candidate{};
			candidate.entity = entity;
			candidate.camera = &cam;
			candidate.worldMatrix = MakeCameraWorldMatrixNoScale(tr.world);
			candidate.priority = cam.cameraPriority;
			candidate.typeOrder = 0;
			selection.Submit(candidate);
		});
	// TPS / FPS Camera候補。追従計算はそれぞれの System の PostUpdate で行い、ここでは採用だけを行う。
	SelectionSink sink(selection);
	CameraExtension::SubmitRuntimeCamerasOfType<cmp_TpsCamera>(world, sink, 10, true);
	CameraExtension::SubmitRuntimeCamerasOfType<cmp_FpsCamera>(world, sink, 10, true);
	// ゲーム側が登録したカメラ型の候補（演出カメラ・TPS互換派生など）。typeOrderは各Providerが決める。
	CameraExtension::SubmitProviderCandidates(world, sink);

	if (selection.editorPreviewFrame && selection.hasEditorPreviewTarget && selection.editorPreviewTarget.camera &&
		selection.editorPreviewTarget.camera->m_camera)
	{
		selection.editorPreviewTarget.camera->m_camera->SetCameraMatrix(selection.editorPreviewTarget.worldMatrix);
		selection.editorPreviewTarget.camera->m_camera->SetToShader();
		return;
	}
	if (ApplyCameraBlendIfNeeded(world, selection.best, selection.hasBest, selection.blendTarget, selection.hasBlendTarget)) return;
	if (!selection.hasBest || !selection.best.camera || !selection.best.camera->m_camera)
	{
		Camera::EnsureFallbackCameraActive();
		return;
	}

	// 揺れは描画に使う行列だけへ掛ける。各CameraComponentのRuntime行列や
	// EntityのTransformは書き換えないので、追従計算や当たり判定には影響しない。
	// 加工内容（演出カメラ・揺れなど）はゲーム側が CameraExtension::RegisterWorldMatrixModifier で登録する。
	selection.best.camera->m_camera->SetCameraMatrix(CameraExtension::ApplyWorldMatrixModifiers(selection.best.worldMatrix));
	selection.best.camera->m_camera->SetToShader();
}

void Register_sys_Camera(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_Camera, 1000, &HRGen_sys_Camera::InstallFeature);
	}


	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_Camera, &HRGen_sys_Camera::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_Camera::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_Camera::kTypeKey);
		host.Log(message.c_str());
	}
}
