#include "Pch.h"
#include "sys_TpsCamera.h"

#include "Scr/Common/Camera/CameraExtension.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/Platform/Win32AppWindow.h"
#include "Scr/Common/Camera/CameraCollisionUtility.h"
#include "Scr/Common/Camera/sys_Camera.h"
#include "Framework/Runtime/UserSettings.h"

namespace Math = DirectX::SimpleMath;

namespace TpsCameraRuntime
{
	constexpr float kMouseSensitivityScale = 0.0020f;
	// 右スティックを倒し切った時の回転速度（マウスを1秒に何ピクセル動かしたのと同じか）。
	constexpr float kPadLookPixelsPerSecond = 1250.0f;
	constexpr float kPadLookPitchRatio = 0.62f;
	constexpr float kMinTargetDistanceSq = 1.0e-6f;
	constexpr float kMinCameraDistance = 0.05f;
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

	void ResetTpsCameraRuntime(cmp_TpsCamera& camera)
	{
		camera.m_enterLookActive = false;
		camera.m_runtimeCameraValid = false;
		camera.m_runtimeTargetAnchorValid = false;
		camera.m_runtimeCollisionDistanceValid = false;
		camera.m_runtimeCollisionDistance = 0.0f;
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

	void ApplyCursorLockIfNeeded(const cmp_TpsCamera& camera, bool playMode, bool canControlByButton, bool imguiAllowsMouse)
	{
		// 手動の時間つまみは絶対マウス座標で操作する。入力専有中にカメラが相対モード/中央固定を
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

	void SanitizeTpsCamera(cmp_TpsCamera& camera)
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

		camera.m_maxCameraDistance = ClampFiniteValue(camera.m_maxCameraDistance, 30.0f, 1.0f, 100.0f);
		camera.m_minCameraDistance = ClampFiniteValue(camera.m_minCameraDistance, 0.75f, kMinCameraDistance, camera.m_maxCameraDistance);
		if (camera.m_maxCameraDistance < camera.m_minCameraDistance)
		{
			camera.m_maxCameraDistance = camera.m_minCameraDistance;
		}
		camera.m_cameraDistance = ClampFiniteValue(camera.m_cameraDistance, 6.5f, camera.m_minCameraDistance, camera.m_maxCameraDistance);
		camera.m_zoomSpeed = ClampFiniteValue(camera.m_zoomSpeed, 1.25f, 0.01f, 100.0f);
		camera.m_targetHeight = ClampFiniteValue(camera.m_targetHeight, 1.45f, -10.0f, 20.0f);
		camera.m_cameraHeightOffset = ClampFiniteValue(camera.m_cameraHeightOffset, 0.15f, -20.0f, 20.0f);
		camera.m_shoulderOffset = ClampFiniteValue(camera.m_shoulderOffset, 0.45f, -20.0f, 20.0f);
		camera.m_lookAtSideOffset = ClampFiniteValue(camera.m_lookAtSideOffset, 0.0f, -20.0f, 20.0f);
		camera.m_lookAtForwardOffset = ClampFiniteValue(camera.m_lookAtForwardOffset, 0.0f, -20.0f, 20.0f);
		camera.m_followLerp = ClampFiniteValue(camera.m_followLerp, 1.0f, 0.0f, 1.0f);
		camera.m_targetDeadZone = ClampFiniteValue(camera.m_targetDeadZone, 0.003f, 0.0f, 1.0f);
		camera.m_collisionRadius = ClampFiniteValue(camera.m_collisionRadius, 0.28f, 0.03f, 2.0f);
		camera.m_collisionSkin = ClampFiniteValue(camera.m_collisionSkin, 0.25f, 0.0f, 1.0f);
		camera.m_collisionProbeLift = ClampFiniteValue(camera.m_collisionProbeLift, 0.0f, 0.0f, 2.0f);
		camera.m_collisionReleaseSpeed = ClampFiniteValue(camera.m_collisionReleaseSpeed, 12.0f, 1.0f, 100.0f);
		// Do not silently turn Trigger collision back on. Player/event Trigger volumes are not
		// camera walls and can overlap the camera path by design.

		camera.m_minPitchDeg = ClampFiniteValue(camera.m_minPitchDeg, -65.0f, -89.0f, 0.0f);
		camera.m_maxPitchDeg = ClampFiniteValue(camera.m_maxPitchDeg, 70.0f, 0.0f, 89.0f);
		if (camera.m_minPitchDeg > camera.m_maxPitchDeg)
		{
			std::swap(camera.m_minPitchDeg, camera.m_maxPitchDeg);
		}

		camera.m_fixedPitchDeg = ClampFiniteValue(camera.m_fixedPitchDeg, 18.0f, -89.0f, 89.0f);
		const float minPitch = DirectX::XMConvertToRadians(camera.m_minPitchDeg);
		const float maxPitch = DirectX::XMConvertToRadians(camera.m_maxPitchDeg);
		camera.m_pitch = ClampFiniteValue(camera.m_pitch, 0.0f, minPitch, maxPitch);
		if (camera.m_lockPitchToFixedAngle)
		{
			camera.m_pitch = std::clamp(DirectX::XMConvertToRadians(camera.m_fixedPitchDeg), minPitch, maxPitch);
		}
		camera.m_yaw = WrapYawRadians(camera.m_yaw);
	}

	bool IsFiniteVector(const Math::Vector3& value)
	{
		return CameraCollisionUtility::IsFiniteVector(value);
	}

	// 臨界減衰のばね（行き過ぎずに目標へ寄る）。smoothTime はおおよそ目標へ届くまでの秒数。
	float SmoothDampScalar(float current, float target, float& velocity, float smoothTime, float dt)
	{
		if (smoothTime <= 1.0e-4f || dt <= 0.0f)
		{
			velocity = 0.0f;
			return target;
		}
		const float omega = 2.0f / smoothTime;
		const float x = omega * dt;
		const float decay = 1.0f / (1.0f + x + 0.48f * x * x + 0.235f * x * x * x);
		const float change = current - target;
		const float temp = (velocity + omega * change) * dt;
		velocity = (velocity - omega * temp) * decay;
		const float result = target + (change + temp) * decay;
		if (!std::isfinite(result))
		{
			velocity = 0.0f;
			return target;
		}
		return result;
	}

	Math::Vector3 StabilizeTargetPosition(cmp_TpsCamera& camera, const Math::Vector3& rawPosition)
	{
		if (!IsFiniteVector(rawPosition))
		{
			return camera.m_runtimeTargetAnchorValid ? camera.m_runtimeTargetAnchor : Math::Vector3::Zero;
		}

		const float deadZone = (std::max)(0.0f, camera.m_targetDeadZone);
		if (camera.m_runtimeTargetAnchorValid)
		{
			const Math::Vector3 delta = rawPosition - camera.m_runtimeTargetAnchor;
			if (delta.LengthSquared() <= deadZone * deadZone)
			{
				return camera.m_runtimeTargetAnchor;
			}
			// Teleports/scene-return placement must not inherit a short collision distance from the
			// previous location. Normal walking/falling stays well below this threshold.
			if (delta.LengthSquared() > 9.0f)
			{
				camera.m_runtimeCollisionDistanceValid = false;
				camera.m_runtimeCollisionDistance = 0.0f;
			}
		}

		camera.m_runtimeTargetAnchor = rawPosition;
		camera.m_runtimeTargetAnchorValid = true;
		return rawPosition;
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

	TargetInfo ResolveTpsCameraTarget(ECS::World& world, ECS::Entity cameraEntity, cmp_TpsCamera& camera)
	{
		if (camera.m_targetMode == cmp_TpsCamera::Target_FixedWorldPosition)
		{
			TargetInfo fixed{};
			fixed.entity = cameraEntity;
			fixed.fixedPosition = camera.m_fixedTargetPosition;
			fixed.useFixedPosition = true;
			return fixed;
		}

		if (camera.m_targetMode == cmp_TpsCamera::Target_DefaultFollowTargetThenSelf)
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

	void ApplyTpsCameraInput(cmp_TpsCamera& camera, bool playerCameraCompatInput)
	{
		ImGuiIO& io = ImGui::GetIO();
		camera.m_enterLookActive = false;

		// sys_PlayerCameraは自動巻き戻し中も動かすため、System自体はRewind中に実行する。
		// ただし手動ダイアル中は絶対座標マウスをUIだけに渡し、視点回転/ズームへ混ぜない。
		if (GamePauseState::IsAnyGameplayInputCaptured())
		{
			MOUSE.OverrideCurrentFrameDelta(0, 0);
			MOUSE.ClearRelativeMouseDelta();
			return;
		}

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

		// PlayerCameraは既存仕様へ戻す。
		// カーソル固定/非表示はcmp_MouseCursor側に任せ、Play中は右ドラッグ必須設定に関係なく視点操作できる。
		const bool canControlByButton = (playMode && playerCameraCompatInput)
			? true
			: (!camera.m_requireRightMouse || rightMouseDown);
		const bool imguiAllowsMouse = playMode
			? (!editorUiVisible || !io.WantCaptureMouse || (camera.m_ignoreImGuiMouseCaptureWhenRightMouse && rightMouseDown))
			: (!io.WantCaptureMouse || (camera.m_ignoreImGuiMouseCaptureWhenRightMouse && rightMouseDown));

		if (!playerCameraCompatInput)
		{
			ApplyCursorLockIfNeeded(camera, playMode, canControlByButton, imguiAllowsMouse);
		}

		const POINT mouseDelta = MOUSE.GetScreenDelta();
		float mouseDeltaX = static_cast<float>(mouseDelta.x);
		float mouseDeltaY = static_cast<float>(mouseDelta.y);

		if (camera.m_enableMouseWheelZoom && canControlByButton && imguiAllowsMouse && std::fabs(io.MouseWheel) > 0.0001f)
		{
			camera.m_cameraDistance -= io.MouseWheel * camera.m_zoomSpeed;
			camera.m_cameraDistance = std::clamp(camera.m_cameraDistance, camera.m_minCameraDistance, camera.m_maxCameraDistance);
		}

		// パッドの右スティック。マウスの取り込み（ImGui / 右ドラッグ必須）には関係なく、Play 中だけ回す。
		float padX = 0.0f, padY = 0.0f;
		if (playMode && (playerCameraCompatInput || camera.m_lockCursorInPlay))
		{
			KEY.GetRightStick(padX, padY);
			// 小さく倒した時は細かく、大きく倒した時は速く（なだらかな曲線）。
			padX = padX * (0.35f + 0.65f * std::fabs(padX));
			padY = padY * (0.35f + 0.65f * std::fabs(padY));
		}
		const bool padLook = padX != 0.0f || padY != 0.0f;
		const bool mouseLook = canControlByButton && imguiAllowsMouse;

		if (!mouseLook && !padLook)
		{
			return;
		}
		if (!mouseLook)
		{
			mouseDeltaX = 0.0f;
			mouseDeltaY = 0.0f;
		}
		if (padLook)
		{
			// ゲーム時間（巻き戻し・早送り）ではなく実時間で回す。
			const float realDt = std::clamp(io.DeltaTime, 0.0f, 0.1f);
			mouseDeltaX += padX * kPadLookPixelsPerSecond * realDt;
			// スティックの上は +Y、マウスの上は -Y。
			mouseDeltaY += -padY * kPadLookPixelsPerSecond * kPadLookPitchRatio * realDt;
		}

		// 設定画面の感度・反転は、カメラごとの調整値の上に重ねる。
		const UserSettings::Data& user = UserSettings::Get();
		const float sensitivity = camera.m_sensitivity * kMouseSensitivityScale * user.cameraSensitivity;
		const float yawSign = (camera.m_invertX != user.invertX) ? 1.0f : -1.0f;
		const float pitchSign = (camera.m_invertY != user.invertY) ? 1.0f : -1.0f;
		camera.m_yaw += mouseDeltaX * sensitivity * yawSign;
		if (camera.m_lockPitchToFixedAngle)
		{
			const float minPitch = DirectX::XMConvertToRadians(camera.m_minPitchDeg);
			const float maxPitch = DirectX::XMConvertToRadians(camera.m_maxPitchDeg);
			camera.m_pitch = std::clamp(DirectX::XMConvertToRadians(camera.m_fixedPitchDeg), minPitch, maxPitch);
		}
		else
		{
			camera.m_pitch += mouseDeltaY * sensitivity * pitchSign;

			const float minPitch = DirectX::XMConvertToRadians(camera.m_minPitchDeg);
			const float maxPitch = DirectX::XMConvertToRadians(camera.m_maxPitchDeg);
			camera.m_pitch = std::clamp(camera.m_pitch, minPitch, maxPitch);
		}
	}

	Math::Matrix MakeCameraWorld(const Math::Vector3& cameraPosition, const Math::Vector3& lookAt)
	{
		Math::Vector3 up = Math::Vector3::Up;
		Math::Vector3 forward = lookAt - cameraPosition;
		if (forward.LengthSquared() < kMinTargetDistanceSq)
		{
			forward = Math::Vector3::Forward;
		}
		forward.Normalize();

		if (std::fabs(forward.Dot(up)) > 0.98f)
		{
			up = Math::Vector3::Right;
		}

		const DirectX::XMVECTOR eye = DirectX::XMVectorSet(cameraPosition.x, cameraPosition.y, cameraPosition.z, 1.0f);
		const DirectX::XMVECTOR target = DirectX::XMVectorSet(lookAt.x, lookAt.y, lookAt.z, 1.0f);
		const DirectX::XMVECTOR upVector = DirectX::XMVectorSet(up.x, up.y, up.z, 0.0f);
		const Math::Matrix view(DirectX::XMMatrixLookAtLH(eye, target, upVector));
		return view.Invert();
	}

	ECS::Entity ResolveFollowTargetEntity(ECS::World& world, ECS::Entity cameraEntity, cmp_TpsCamera& camera)
	{
		const TargetInfo target = ResolveTpsCameraTarget(world, cameraEntity, camera);
		if (target.useFixedPosition || !target.transform) return {};
		return target.entity;
	}

	void UpdateOneTpsCamera(ECS::World& world, ECS::Entity cameraEntity, cmp_TpsCamera& camera, bool playerCameraCompatInput, bool editorPreview,
		const Math::Vector3* targetPositionOverride, const Math::Vector3* collisionOriginOverride)
	{
		const bool hadValidCamera = camera.m_runtimeCameraValid;
		camera.m_runtimeCameraValid = false;
		const bool previewTarget = editorPreview && CameraEditorPreviewRuntime::IsEditorPreviewTarget(cameraEntity);
		if ((!editorPreview && !ShouldRunCameraSimulation()) || (!camera.enabled && !previewTarget))
		{
			ResetTpsCameraRuntime(camera);
			return;
		}

		if (playerCameraCompatInput)
		{
			camera.m_lockCursorInPlay = false;
			camera.m_hideCursorWhileLocked = false;
		}

		SanitizeTpsCamera(camera);
		if (!editorPreview)
		{
			ApplyTpsCameraInput(camera, playerCameraCompatInput);
		}
		SanitizeTpsCamera(camera);

		TargetInfo target = ResolveTpsCameraTarget(world, cameraEntity, camera);
		if (!target.entity.IsValid() || (!target.transform && !target.useFixedPosition))
		{
			camera.m_runtimeTargetAnchorValid = false;
			return;
		}

		const Math::Vector3 rawTargetPosition = (targetPositionOverride && IsFiniteVector(*targetPositionOverride))
			? *targetPositionOverride
			: ResolveTargetPosition(target);
		const Math::Vector3 basePosition = StabilizeTargetPosition(camera, rawTargetPosition);
		const Math::Matrix rotation = Math::Matrix::CreateFromYawPitchRoll(camera.m_yaw, camera.m_pitch, 0.0f);

		const Math::Vector3 baseBackward = camera.m_placeBehindTarget
			? Math::Vector3(0.0f, 0.0f, -1.0f)
			: Math::Vector3(0.0f, 0.0f, 1.0f);
		Math::Vector3 backward = Math::Vector3::Transform(baseBackward, rotation);
		Math::Vector3 right = Math::Vector3::Transform(Math::Vector3::Right, rotation);
		if (backward.LengthSquared() < kMinTargetDistanceSq) backward = baseBackward;
		if (right.LengthSquared() < kMinTargetDistanceSq) right = Math::Vector3::Right;
		backward.Normalize();
		right.Normalize();

		const Math::Vector3 viewForward = -backward;
		const Math::Vector3 lookAt = basePosition +
			Math::Vector3(0.0f, camera.m_targetHeight, 0.0f) +
			right * camera.m_lookAtSideOffset +
			viewForward * camera.m_lookAtForwardOffset;

		Math::Vector3 desiredPosition = lookAt +
			backward * camera.m_cameraDistance +
			right * camera.m_shoulderOffset +
			Math::Vector3(0.0f, camera.m_cameraHeightOffset, 0.0f);

		const Math::Vector3 toCamera = desiredPosition - lookAt;
		const float distance = toCamera.Length();
		if (distance < camera.m_minCameraDistance)
		{
			Math::Vector3 dir = toCamera;
			if (dir.LengthSquared() < kMinTargetDistanceSq)
			{
				dir = Math::Vector3(0.0f, 0.0f, 1.0f);
			}
			dir.Normalize();
			desiredPosition = lookAt + dir * camera.m_minCameraDistance;
		}

		const Math::Vector3 probeAnchor = (collisionOriginOverride && IsFiniteVector(*collisionOriginOverride))
			? *collisionOriginOverride + Math::Vector3(0.0f, camera.m_collisionProbeLift, 0.0f)
			: lookAt + Math::Vector3(0.0f, camera.m_collisionProbeLift, 0.0f);
		const Math::Vector3 requestedPosition = desiredPosition;

		// 回す先の先読み用。今の回る速さ（ばねで均す）から、少し先のカメラの向きを予想する。
		float cameraDtForRotation = static_cast<float>(FpsCounter::Instance().GetRawDeltaSeconds());
		if (!std::isfinite(cameraDtForRotation) || cameraDtForRotation <= 0.0f || cameraDtForRotation > 0.10f) cameraDtForRotation = 1.0f / 60.0f;
		if (camera.m_runtimeRotationRateValid && hadValidCamera)
		{
			const float rawYawRate = std::remainder(camera.m_yaw - camera.m_runtimePrevYaw, DirectX::XM_2PI) / cameraDtForRotation;
			const float rawPitchRate = (camera.m_pitch - camera.m_runtimePrevPitch) / cameraDtForRotation;
			// 1フレームの揺れで予想が暴れないよう、少しだけ均す。回し始めにはすぐ追いつく速さ。
			const float blend = 1.0f - std::exp(-cameraDtForRotation / 0.05f);
			camera.m_runtimeYawRate += (rawYawRate - camera.m_runtimeYawRate) * blend;
			camera.m_runtimePitchRate += (rawPitchRate - camera.m_runtimePitchRate) * blend;
		}
		else
		{
			camera.m_runtimeYawRate = 0.0f;
			camera.m_runtimePitchRate = 0.0f;
		}
		camera.m_runtimePrevYaw = camera.m_yaw;
		camera.m_runtimePrevPitch = camera.m_pitch;
		camera.m_runtimeRotationRateValid = true;
		const auto armPositionFor = [&](float yaw, float pitch)
		{
			const Math::Matrix r = Math::Matrix::CreateFromYawPitchRoll(yaw, pitch, 0.0f);
			Math::Vector3 b = Math::Vector3::Transform(baseBackward, r);
			Math::Vector3 rt = Math::Vector3::Transform(Math::Vector3::Right, r);
			if (b.LengthSquared() < kMinTargetDistanceSq) b = baseBackward;
			if (rt.LengthSquared() < kMinTargetDistanceSq) rt = Math::Vector3::Right;
			b.Normalize();
			rt.Normalize();
			return lookAt + b * (std::max)(camera.m_cameraDistance, camera.m_minCameraDistance) + rt * camera.m_shoulderOffset +
				Math::Vector3(0.0f, camera.m_cameraHeightOffset, 0.0f);
		};
		const Math::Vector3 requestedVector = requestedPosition - probeAnchor;
		const float requestedDistance = requestedVector.Length();
		const Math::Vector3 collisionPosition = CameraCollisionUtility::ResolveSegmentCollision(
			world, target.entity, camera, probeAnchor, requestedPosition);
		camera.m_runtimeRequestedCameraDistance = requestedDistance;
		float collisionSafeDistance = (collisionPosition - probeAnchor).Length();
		if (camera.m_collisionKeepDistanceBehindOccluders && camera.m_enableCollisionRay)
		{
			// 間に挟まった物では寄らない（カメラの位置が壁・地面の中に入る時だけ寄る）。挟まった物はシースルーで透かす。
			collisionSafeDistance = CameraCollisionUtility::ResolveCameraDistanceKeepingBehindOccluders(
				world, target.entity, camera, probeAnchor, requestedPosition, collisionSafeDistance);
		}

		float cameraDt = static_cast<float>(FpsCounter::Instance().GetRawDeltaSeconds());
		if (!std::isfinite(cameraDt) || cameraDt <= 0.0f || cameraDt > 0.10f) cameraDt = 1.0f / 60.0f;

		// Obstruction entry is immediate, but obstruction release is rate-limited. This prevents
		// roof/ledge triangle changes from changing the camera radius by metres in one frame while
		// the player is falling beside geometry.
		// なめらかさ（秒）が指定されていれば、寄る・離れるのどちらも臨界減衰のばねで動かす（行き過ぎない）。
		float resolvedDistance = std::clamp(collisionSafeDistance, kMinCameraDistance, requestedDistance);
		// 視線を遮る物の手前（これより遠くには絶対に置かない）。
		const float hardDistance = resolvedDistance;
		if (camera.m_enableCollisionRay && camera.m_collisionAnticipationRadius > camera.m_collisionRadius)
		{
			// 先読み: 物が視線に近づく段階から、寄り先を少しずつ手前へ移す。
			const float anticipated = CameraCollisionUtility::ResolveAnticipatedCameraDistance(
				world, target.entity, camera, probeAnchor, requestedPosition, camera.m_collisionAnticipationRadius);
			resolvedDistance = (std::min)(resolvedDistance, std::clamp(anticipated, kMinCameraDistance, requestedDistance));

			// 回す先の先読み: 素早くカメラを回している時は、少し先に向く方向も同じように調べ、
			// そちらに物があれば今のうちから寄り始める。回しきってから一気に寄ると、カメラが跳んで見える。
			const float lookAhead = camera.m_collisionRotationLookAhead;
			const float predictedYaw = camera.m_yaw + camera.m_runtimeYawRate * lookAhead;
			const float predictedPitch = camera.m_pitch + camera.m_runtimePitchRate * lookAhead;
			if (lookAhead > 1.0e-4f &&
				(std::fabs(predictedYaw - camera.m_yaw) > 0.02f || std::fabs(predictedPitch - camera.m_pitch) > 0.02f))
			{
				const Math::Vector3 predictedPosition = armPositionFor(predictedYaw, predictedPitch);
				const float predictedRequested = (predictedPosition - probeAnchor).Length();
				float predicted = CameraCollisionUtility::ResolveAnticipatedCameraDistance(
					world, target.entity, camera, probeAnchor, predictedPosition, camera.m_collisionAnticipationRadius);
				// 回した先の細い視線も見る（先読みの球が始点で何かに触れて判断できない時の保険）。
				const Math::Vector3 predictedHard = CameraCollisionUtility::ResolveSegmentCollision(
					world, target.entity, camera, probeAnchor, predictedPosition);
				predicted = (std::min)(predicted, (predictedHard - probeAnchor).Length());
				// 回した先の距離の比を、今の向きの距離へ当てはめる。
				if (predictedRequested > 1.0e-3f)
				{
					const float ratio = std::clamp(predicted / predictedRequested, 0.0f, 1.0f);
					resolvedDistance = (std::min)(resolvedDistance, (std::max)(kMinCameraDistance, requestedDistance * ratio));
				}
			}
		}
		const bool smoothPullIn = camera.m_collisionPullInSmoothTime > 1.0e-4f;
		const bool smoothRelease = camera.m_collisionReleaseSmoothTime > 1.0e-4f;
		if (!camera.m_runtimeCollisionDistanceValid || !hadValidCamera)
		{
			camera.m_runtimeCollisionDistance = resolvedDistance;
			camera.m_runtimeCollisionDistanceVelocity = 0.0f;
			camera.m_runtimeCollisionDistanceValid = true;
		}
		else if (resolvedDistance < camera.m_runtimeCollisionDistance - (smoothPullIn ? 0.0f : 0.02f))
		{
			if (smoothPullIn)
			{
				camera.m_runtimeCollisionDistance = SmoothDampScalar(camera.m_runtimeCollisionDistance, resolvedDistance,
					camera.m_runtimeCollisionDistanceVelocity, camera.m_collisionPullInSmoothTime, cameraDt);
			}
			else
			{
				camera.m_runtimeCollisionDistance = resolvedDistance;
				camera.m_runtimeCollisionDistanceVelocity = 0.0f;
			}
		}
		else if (resolvedDistance > camera.m_runtimeCollisionDistance)
		{
			if (smoothRelease)
			{
				camera.m_runtimeCollisionDistance = (std::min)(resolvedDistance, SmoothDampScalar(camera.m_runtimeCollisionDistance,
					resolvedDistance, camera.m_runtimeCollisionDistanceVelocity, camera.m_collisionReleaseSmoothTime, cameraDt));
			}
			else
			{
				const float releaseStep = camera.m_collisionReleaseSpeed * cameraDt;
				camera.m_runtimeCollisionDistance = (std::min)(resolvedDistance, camera.m_runtimeCollisionDistance + releaseStep);
			}
		}
		else
		{
			camera.m_runtimeCollisionDistanceVelocity = 0.0f;
		}
		// なめらかに寄せている途中でも、視線を遮る物の向こうには残さない（プレイヤーとカメラの間に物を挟まない）。
		// 先読みが効いていれば、ここに来る頃にはもう手前まで寄っているので、跳ぶことはほとんどない。
		if (camera.m_runtimeCollisionDistance > hardDistance)
		{
			camera.m_runtimeCollisionDistance = hardDistance;
			camera.m_runtimeCollisionDistanceVelocity = (std::min)(camera.m_runtimeCollisionDistanceVelocity, 0.0f);
		}
		camera.m_runtimeCollisionDistance = std::clamp(
			camera.m_runtimeCollisionDistance, kMinCameraDistance, (std::max)(kMinCameraDistance, requestedDistance));

		if (requestedDistance > 1.0e-4f)
		{
			Math::Vector3 requestedDirection = requestedVector / requestedDistance;
			desiredPosition = probeAnchor + requestedDirection * camera.m_runtimeCollisionDistance;
		}
		else
		{
			desiredPosition = collisionPosition;
		}

		Math::Vector3 finalPosition = desiredPosition;
		if (hadValidCamera && camera.m_followLerp < 1.0f)
		{
			const float t = std::clamp(camera.m_followLerp, 0.0f, 1.0f);
			finalPosition = camera.m_runtimeCameraPosition + (desiredPosition - camera.m_runtimeCameraPosition) * t;
			// Never allow follow smoothing to move through a newly detected obstruction.
			finalPosition = CameraCollisionUtility::ResolveSegmentCollision(world, target.entity, camera, probeAnchor, finalPosition);
		}

		camera.m_runtimeCameraPosition = finalPosition;
		camera.m_runtimeLookAt = lookAt;
		camera.m_runtimeCameraWorld = MakeCameraWorld(finalPosition, lookAt);
		camera.m_runtimeCameraValid = true;
	}
}

namespace HRGen_sys_TpsCamera
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_TpsCamera);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<sys_TpsCamera>();
	}

	static void Cmd_Rebuild(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		if (host.RebuildScenePipelines) host.RebuildScenePipelines(scene);
		if (host.Log) host.Log("sys_TpsCamera: 再ビルドを要求しました");
	}
}

void ECS::sys_TpsCamera::PostUpdate(ECS::World& world, float dt)
{
	(void)dt;
	TpsCameraRuntime::BeginCursorLockFrame();
	if (GamePauseState::IsAnyGameplayInputCaptured())
	{
		// requestが無いフレームとして確実に既存ロックを解放する。
		TpsCameraRuntime::EndCursorLockFrame();
		return;
	}

	world.View<cmp_TpsCamera>(
		[&](ECS::Entity cameraEntity, cmp_TpsCamera& camera)
		{
			TpsCameraRuntime::UpdateOneTpsCamera(world, cameraEntity, camera, false, false);
		});
	TpsCameraRuntime::EndCursorLockFrame();
}

void ECS::sys_TpsCamera::EditorPreview(ECS::World& world, float dt)
{
	(void)dt;
	world.View<cmp_TpsCamera>(
		[&](ECS::Entity cameraEntity, cmp_TpsCamera& camera)
		{
			TpsCameraRuntime::UpdateOneTpsCamera(world, cameraEntity, camera, false, true);
		});
}

void Register_sys_TpsCamera(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_TpsCamera, 1001, &HRGen_sys_TpsCamera::InstallFeature);
	}

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_TpsCamera, &HRGen_sys_TpsCamera::Cmd_Rebuild);
	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_TpsCamera::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_TpsCamera::kTypeKey);
		host.Log(message.c_str());
	}
}
