#include "Pch.h"
#include "sys_FpsCamera.h"

#include "Scr/Common/Camera/FpsCamera/cmp_FpsCamera.h"
#include "Scr/Common/Camera/CameraExtension.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/Platform/Win32AppWindow.h"
#include "Scr/Common/Camera/CameraCollisionUtility.h"
#include "Scr/Common/Camera/sys_Camera.h"
#include "Framework/Runtime/UserSettings.h"

namespace Math = DirectX::SimpleMath;

namespace FpsCameraRuntime
{
	constexpr float kMouseSensitivityScale = 0.0020f;
	constexpr float kMinVectorSq = 1.0e-6f;
	constexpr float kMinProjectionNear = 0.001f;
	constexpr float kMinProjectionGap = 0.01f;

	bool ShouldRunCameraSimulation()
	{
		try
		{
			return EditorRuntimeState::ShouldRunGameSimulation();
		}
		catch (...)
		{
			return true;
		}
	}

	float ClampFiniteValue(float value, float fallback, float minValue, float maxValue)
	{
		if (!std::isfinite(value)) return fallback;
		return std::clamp(value, minValue, maxValue);
	}

	float WrapYawRadians(float value)
	{
		if (!std::isfinite(value)) return 0.0f;
		return std::remainder(value, DirectX::XM_2PI);
	}

	bool g_cursorLockRequestedThisFrame = false;
	bool g_cursorLocked = false;
	POINT g_lastCursorLockCenter{};

	HWND ResolveWindowHandle()
	{
		try
		{
			return Win32AppWindow::GetMainWindow();
		}
		catch (...)
		{
			return nullptr;
		}
	}

	bool SamePoint(const POINT& a, const POINT& b)
	{
		return a.x == b.x && a.y == b.y;
	}

	bool ResolveClientScreenRect(HWND hwnd, RECT& outRect, POINT& outCenter)
	{
		if (!hwnd) return false;

		RECT client{};
		if (!::GetClientRect(hwnd, &client)) return false;

		POINT topLeft{ client.left, client.top };
		POINT bottomRight{ client.right, client.bottom };
		if (!::ClientToScreen(hwnd, &topLeft)) return false;
		if (!::ClientToScreen(hwnd, &bottomRight)) return false;

		outRect.left = topLeft.x;
		outRect.top = topLeft.y;
		outRect.right = bottomRight.x;
		outRect.bottom = bottomRight.y;
		outCenter.x = (outRect.left + outRect.right) / 2;
		outCenter.y = (outRect.top + outRect.bottom) / 2;
		return outRect.right > outRect.left && outRect.bottom > outRect.top;
	}

	void ReleaseCursorLock()
	{
		if (!g_cursorLocked) return;
		MOUSE.SetRelativeMouseMode(false, nullptr);
		::ClipCursor(nullptr);
		MOUSE.SetSystemCursorVisible(true);
		MOUSE.ClearRelativeMouseDelta();
		g_cursorLocked = false;
		g_lastCursorLockCenter = POINT{};
	}

	void BeginCursorLockFrame()
	{
		g_cursorLockRequestedThisFrame = false;
	}

	void EndCursorLockFrame()
	{
		if (!ShouldRunCameraSimulation() || !g_cursorLockRequestedThisFrame)
		{
			ReleaseCursorLock();
		}
	}

	void ApplyCursorLockIfNeeded(const cmp_FpsCamera& camera, bool playMode, bool canControlByButton, bool imguiAllowsMouse)
	{
		// 時間つまみは絶対マウス座標で操作する。UI中にカメラが相対モード/中央固定を
		// 再要求すると、FastForwardへ倒した瞬間にカーソルが消えて中央へ戻る。
		if (GamePauseState::IsAnyGameplayInputCaptured())
		{
			return;
		}

		if (!playMode || !camera.m_lockCursorInPlay || !canControlByButton || !imguiAllowsMouse)
		{
			return;
		}

		HWND hwnd = ResolveWindowHandle();
		if (!hwnd || ::GetForegroundWindow() != hwnd)
		{
			ReleaseCursorLock();
			return;
		}

		RECT clipRect{};
		POINT center{};
		if (!ResolveClientScreenRect(hwnd, clipRect, center))
		{
			ReleaseCursorLock();
			return;
		}

		g_cursorLockRequestedThisFrame = true;
		const bool firstLockFrame = !g_cursorLocked;
		const bool centerChanged = g_cursorLocked && !SamePoint(center, g_lastCursorLockCenter);

		const bool rawRelativeReady = MOUSE.SetRelativeMouseMode(true, hwnd);
		(void)rawRelativeReady;
		if (firstLockFrame || centerChanged)
		{
			MOUSE.OverrideCurrentFrameDelta(0, 0);
			MOUSE.ClearRelativeMouseDelta();
		}

		::ClipCursor(&clipRect);
		::SetCursorPos(center.x, center.y);
		MOUSE.NotifyCursorWarpForNextFrame(center);
		MOUSE.SetSystemCursorVisible(!camera.m_hideCursorWhileLocked);

		g_cursorLocked = true;
		g_lastCursorLockCenter = center;
	}

	void ResetFpsCameraRuntime(cmp_FpsCamera& camera)
	{
		camera.m_runtimeCameraValid = false;
		camera.m_runtimeTargetAnchorValid = false;
	}

	void SanitizeFpsCamera(cmp_FpsCamera& camera)
	{
		camera.m_targetMode = std::clamp(camera.m_targetMode, 0, 2);
		camera.m_sensitivity = ClampFiniteValue(camera.m_sensitivity, 1.0f, 0.01f, 50.0f);
		camera.fovDeg = ClampFiniteValue(camera.fovDeg, 60.0f, 1.0f, 170.0f);
		camera.nearClip = ClampFiniteValue(camera.nearClip, Camera::kDefaultMinRange, kMinProjectionNear, 100.0f);
		camera.farClip = ClampFiniteValue(camera.farClip, Camera::kDefaultMaxRange, camera.nearClip + kMinProjectionGap, 100000.0f);
		if (camera.farClip <= camera.nearClip + kMinProjectionGap)
		{
			camera.farClip = camera.nearClip + kMinProjectionGap;
		}

		camera.m_eyeHeight = ClampFiniteValue(camera.m_eyeHeight, 1.55f, -10.0f, 20.0f);
		camera.m_collisionRadius = ClampFiniteValue(camera.m_collisionRadius, 0.22f, 0.03f, 2.0f);
		camera.m_collisionSkin = ClampFiniteValue(camera.m_collisionSkin, 0.10f, 0.0f, 1.0f);
		camera.m_enableCollisionSphereCast = false;
		camera.m_forwardProbeDistance = ClampFiniteValue(camera.m_forwardProbeDistance, 0.45f, 0.02f, 5.0f);
		camera.m_backwardResolveLimit = ClampFiniteValue(camera.m_backwardResolveLimit, 0.55f, 0.02f, 5.0f);
		if (camera.m_collisionUseDefault && camera.m_collisionUseStatic && !camera.m_collisionUseTrigger)
		{
			camera.m_collisionUseTrigger = true;
		}

		camera.m_minPitchDeg = ClampFiniteValue(camera.m_minPitchDeg, -85.0f, -89.0f, 0.0f);
		camera.m_maxPitchDeg = ClampFiniteValue(camera.m_maxPitchDeg, 85.0f, 0.0f, 89.0f);
		if (camera.m_minPitchDeg > camera.m_maxPitchDeg)
		{
			std::swap(camera.m_minPitchDeg, camera.m_maxPitchDeg);
		}
		const float minPitch = DirectX::XMConvertToRadians(camera.m_minPitchDeg);
		const float maxPitch = DirectX::XMConvertToRadians(camera.m_maxPitchDeg);
		camera.m_pitch = ClampFiniteValue(camera.m_pitch, 0.0f, minPitch, maxPitch);
		camera.m_yaw = WrapYawRadians(camera.m_yaw);
	}

	struct TargetInfo
	{
		ECS::Entity entity{};
		ECS::TransformComponent* transform = nullptr;
		Math::Vector3 fixedPosition = Math::Vector3::Zero;
		bool useFixedPosition = false;
	};

	// 既定の追従対象（ゲーム側が CameraExtension に登録。例: 最初のPlayer）。
	TargetInfo FindDefaultFollowTarget(ECS::World& world)
	{
		TargetInfo result{};
		const ECS::Entity entity = CameraExtension::ResolveDefaultFollowTarget(world);
		if (!entity.IsValid()) return result;
		if (auto* trans = world.Get<ECS::TransformComponent>(entity))
		{
			result.entity = entity;
			result.transform = trans;
		}
		return result;
	}

	TargetInfo ResolveFpsCameraTarget(ECS::World& world, ECS::Entity cameraEntity, cmp_FpsCamera& camera)
	{
		if (camera.m_targetMode == cmp_FpsCamera::Target_FixedWorldPosition)
		{
			TargetInfo fixed{};
			fixed.entity = cameraEntity;
			fixed.fixedPosition = camera.m_fixedTargetPosition;
			fixed.useFixedPosition = true;
			return fixed;
		}

		if (camera.m_targetMode == cmp_FpsCamera::Target_DefaultFollowTargetThenSelf)
		{
			TargetInfo playerTarget = FindDefaultFollowTarget(world);
			if (playerTarget.entity.IsValid() && playerTarget.transform)
			{
				return playerTarget;
			}
		}

		if (auto* ownTransform = world.Get<ECS::TransformComponent>(cameraEntity))
		{
			return TargetInfo{ cameraEntity, ownTransform, Math::Vector3::Zero, false };
		}

		return TargetInfo{};
	}

	Math::Vector3 ResolveTargetPosition(const TargetInfo& target)
	{
		if (target.useFixedPosition)
		{
			return target.fixedPosition;
		}
		return target.transform ? target.transform->world.Translation() : Math::Vector3::Zero;
	}

	Math::Quaternion ResolveTargetRotation(const TargetInfo& target)
	{
		if (!target.transform)
		{
			return Math::Quaternion::Identity;
		}

		Math::Vector3 scale = Math::Vector3::One;
		Math::Quaternion rotation = Math::Quaternion::Identity;
		Math::Vector3 translation = Math::Vector3::Zero;
		Math::Matrix world = target.transform->world;
		if (world.Decompose(scale, rotation, translation))
		{
			return rotation;
		}
		return Math::Quaternion::Identity;
	}

	void ApplyFpsCameraInput(cmp_FpsCamera& camera)
	{
		ImGuiIO& io = ImGui::GetIO();

		bool playMode = true;
		bool editorUiVisible = false;
		try
		{
			playMode = EditorRuntimeState::IsPlayMode();
			editorUiVisible = EditorRuntimeState::IsEditorUiVisible();
		}
		catch (...)
		{
			playMode = true;
			editorUiVisible = false;
		}

		const bool rightMouseDown = io.MouseDown[1];
		const bool canControlByButton = playMode ? (!camera.m_requireRightMouse || rightMouseDown) : (!camera.m_requireRightMouse || rightMouseDown);
		const bool imguiAllowsMouse = playMode
			? (!editorUiVisible || !io.WantCaptureMouse || (camera.m_ignoreImGuiMouseCaptureWhenRightMouse && rightMouseDown))
			: (!io.WantCaptureMouse || (camera.m_ignoreImGuiMouseCaptureWhenRightMouse && rightMouseDown));

		ApplyCursorLockIfNeeded(camera, playMode, canControlByButton, imguiAllowsMouse);

		const POINT mouseDelta = MOUSE.GetScreenDelta();
		const float mouseDeltaX = static_cast<float>(mouseDelta.x);
		const float mouseDeltaY = static_cast<float>(mouseDelta.y);

		if (!canControlByButton || !imguiAllowsMouse)
		{
			return;
		}

		// 設定画面の感度・反転は、カメラごとの調整値の上に重ねる。
		const UserSettings::Data& user = UserSettings::Get();
		const float sensitivity = camera.m_sensitivity * kMouseSensitivityScale * user.cameraSensitivity;
		const float yawSign = (camera.m_invertX != user.invertX) ? 1.0f : -1.0f;
		const float pitchSign = (camera.m_invertY != user.invertY) ? 1.0f : -1.0f;
		camera.m_yaw += mouseDeltaX * sensitivity * yawSign;
		camera.m_pitch += mouseDeltaY * sensitivity * pitchSign;

		const float minPitch = DirectX::XMConvertToRadians(camera.m_minPitchDeg);
		const float maxPitch = DirectX::XMConvertToRadians(camera.m_maxPitchDeg);
		camera.m_pitch = std::clamp(camera.m_pitch, minPitch, maxPitch);
	}

	Math::Matrix MakeFpsCameraWorld(const Math::Vector3& eye, const Math::Vector3& forward)
	{
		Math::Vector3 safeForward = forward;
		if (safeForward.LengthSquared() < kMinVectorSq)
		{
			safeForward = Math::Vector3::Forward;
		}
		safeForward.Normalize();

		Math::Vector3 up = Math::Vector3::Up;
		if (std::fabs(safeForward.Dot(up)) > 0.98f)
		{
			up = Math::Vector3::Right;
		}

		const Math::Vector3 target = eye + safeForward;
		const DirectX::XMVECTOR eyeV = DirectX::XMVectorSet(eye.x, eye.y, eye.z, 1.0f);
		const DirectX::XMVECTOR targetV = DirectX::XMVectorSet(target.x, target.y, target.z, 1.0f);
		const DirectX::XMVECTOR upV = DirectX::XMVectorSet(up.x, up.y, up.z, 0.0f);
		const Math::Matrix view(DirectX::XMMatrixLookAtLH(eyeV, targetV, upV));
		return view.Invert();
	}

	void UpdateOneFpsCamera(ECS::World& world, ECS::Entity cameraEntity, cmp_FpsCamera& camera, bool editorPreview)
	{
		camera.m_runtimeCameraValid = false;
		const bool previewTarget = editorPreview && CameraEditorPreviewRuntime::IsEditorPreviewTarget(cameraEntity);
		if ((!editorPreview && !ShouldRunCameraSimulation()) || (!camera.enabled && !previewTarget))
		{
			ResetFpsCameraRuntime(camera);
			return;
		}

		SanitizeFpsCamera(camera);
		if (!editorPreview)
		{
			ApplyFpsCameraInput(camera);
		}
		SanitizeFpsCamera(camera);

		TargetInfo target = ResolveFpsCameraTarget(world, cameraEntity, camera);
		if (!target.entity.IsValid() || (!target.transform && !target.useFixedPosition))
		{
			camera.m_runtimeTargetAnchorValid = false;
			return;
		}

		Math::Vector3 basePosition = ResolveTargetPosition(target);
		if (!CameraCollisionUtility::IsFiniteVector(basePosition))
		{
			basePosition = camera.m_runtimeTargetAnchorValid ? camera.m_runtimeTargetAnchor : Math::Vector3::Zero;
		}
		camera.m_runtimeTargetAnchor = basePosition;
		camera.m_runtimeTargetAnchorValid = true;

		if (camera.m_useTargetYawAsInitialYaw && target.transform)
		{
			const Math::Quaternion targetRot = ResolveTargetRotation(target);
			Math::Vector3 targetForward = Math::Vector3::Transform(Math::Vector3::Forward, targetRot);
			if (targetForward.LengthSquared() > kMinVectorSq)
			{
				targetForward.Normalize();
				camera.m_yaw = std::atan2(targetForward.x, targetForward.z);
				camera.m_useTargetYawAsInitialYaw = false;
			}
		}

		const Math::Matrix yawPitch = Math::Matrix::CreateFromYawPitchRoll(camera.m_yaw, camera.m_pitch, 0.0f);
		Math::Vector3 forward = Math::Vector3::Transform(Math::Vector3::Forward, yawPitch);
		Math::Vector3 right = Math::Vector3::Transform(Math::Vector3::Right, yawPitch);
		if (forward.LengthSquared() < kMinVectorSq) forward = Math::Vector3::Forward;
		if (right.LengthSquared() < kMinVectorSq) right = Math::Vector3::Right;
		forward.Normalize();
		right.Normalize();

		Math::Vector3 desiredEye = basePosition + Math::Vector3(0.0f, camera.m_eyeHeight, 0.0f);
		desiredEye += right * camera.m_eyeLocalOffset.x;
		desiredEye += Math::Vector3::Up * camera.m_eyeLocalOffset.y;
		desiredEye += forward * camera.m_eyeLocalOffset.z;

		const Math::Vector3 finalEye = CameraCollisionUtility::ResolveFpsEyeCollision(world, target.entity, camera, desiredEye, forward, right);

		camera.m_runtimeCameraPosition = finalEye;
		camera.m_runtimeForward = forward;
		camera.m_runtimeCameraWorld = MakeFpsCameraWorld(finalEye, forward);
		camera.m_runtimeCameraValid = true;
	}
}

namespace HRGen_sys_FpsCamera
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_FpsCamera);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<sys_FpsCamera>();
	}

	static void Cmd_Rebuild(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		if (host.RebuildScenePipelines) host.RebuildScenePipelines(scene);
		if (host.Log) host.Log("sys_FpsCamera: 再ビルドを要求しました");
	}
}

void ECS::sys_FpsCamera::PostUpdate(ECS::World& world, float dt)
{
	(void)dt;
	FpsCameraRuntime::BeginCursorLockFrame();
	if (GamePauseState::IsAnyGameplayInputCaptured())
	{
		// requestが無いフレームとして確実に既存ロックを解放する。
		FpsCameraRuntime::EndCursorLockFrame();
		return;
	}

	world.View<cmp_FpsCamera>(
		[&](ECS::Entity cameraEntity, cmp_FpsCamera& camera)
		{
			FpsCameraRuntime::UpdateOneFpsCamera(world, cameraEntity, camera, false);
		});
	FpsCameraRuntime::EndCursorLockFrame();
}

void ECS::sys_FpsCamera::EditorPreview(ECS::World& world, float dt)
{
	(void)dt;
	world.View<cmp_FpsCamera>(
		[&](ECS::Entity cameraEntity, cmp_FpsCamera& camera)
		{
			FpsCameraRuntime::UpdateOneFpsCamera(world, cameraEntity, camera, true);
		});
}

void Register_sys_FpsCamera(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_FpsCamera, 1002, &HRGen_sys_FpsCamera::InstallFeature);
	}

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_FpsCamera, &HRGen_sys_FpsCamera::Cmd_Rebuild);
	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_FpsCamera::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_FpsCamera::kTypeKey);
		host.Log(message.c_str());
	}
}
