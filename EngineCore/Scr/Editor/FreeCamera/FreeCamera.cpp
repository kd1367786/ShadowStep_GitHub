#include "FreeCamera.h"

#include "Editor/ImGuiManager.h"

namespace
{
	constexpr float kDefaultFovDegrees = 60.0f;
	constexpr float kInitialCameraHeight = 1.5f;
	constexpr float kInitialCameraDistance = -25.0f;
	constexpr float kRotationSpeedDegreesPerSecond = 60.0f;
	constexpr float kPitchLimitDegrees = 89.0f;
}

void FreeCamera::Init()
{
	m_camera = std::make_shared<Camera>();
	m_camera->SetProjectionMatrix(kDefaultFovDegrees);

	// obj_Camera と同じ初期値にする。
	m_transform.position = { 0.0f, kInitialCameraHeight, kInitialCameraDistance };
	m_transform.rotation = { 0.0f, 0.0f, 0.0f }; // x=pitch, y=yaw, z=roll（ラジアン）
	m_transform.scale = { 1.0f, 1.0f, 1.0f };

	const Math::Matrix S = Math::Matrix::CreateScale(m_transform.scale.x, m_transform.scale.y, m_transform.scale.z);
	const Math::Matrix R = Math::Matrix::CreateFromYawPitchRoll(m_transform.rotation.y, m_transform.rotation.x, m_transform.rotation.z);
	const Math::Matrix T = Math::Matrix::CreateTranslation(m_transform.position.x, m_transform.position.y, m_transform.position.z);

	// FreeCamera だけ特殊なCameraWorldを作らず、obj_Camera と同じ S * R * T を渡す。
	const Math::Matrix camWorld = S * R * T;
	m_camera->SetCameraMatrix(camWorld);
}

void FreeCamera::Update()
{
	const float dt = DELTA_TIME;

	// ========= 回転更新 =========
	const float rotSpeed = XMConvertToRadians(kRotationSpeedDegreesPerSecond);

	// obj_Camera と同じ入力取得方式に寄せる。
	if (KEY.ButtonPush('Q')) { m_transform.rotation.y -= rotSpeed * dt; }
	if (GetAsyncKeyState('E') & 0x8000) { m_transform.rotation.y += rotSpeed * dt; }

	if (GetAsyncKeyState('R') & 0x8000) { m_transform.rotation.x += rotSpeed * dt; }
	if (GetAsyncKeyState('F') & 0x8000) { m_transform.rotation.x -= rotSpeed * dt; }

	// ピッチ角を制限する。
	const float limitPitch = XMConvertToRadians(kPitchLimitDegrees);
	m_transform.rotation.x = std::clamp(m_transform.rotation.x, -limitPitch, limitPitch);

	// ========= 現在の向きから移動軸を作る =========
	const Math::Matrix S = Math::Matrix::CreateScale(m_transform.scale.x, m_transform.scale.y, m_transform.scale.z);
	const Math::Matrix R = Math::Matrix::CreateFromYawPitchRoll(m_transform.rotation.y, m_transform.rotation.x, m_transform.rotation.z);

	Math::Vector3 right(R._11, R._12, R._13);
	Math::Vector3 forward(R._31, R._32, R._33);
	right.Normalize();
	forward.Normalize();

	// ========= 位置更新 =========
	Math::Vector3 pos(m_transform.position.x, m_transform.position.y, m_transform.position.z);

	float moveSpeed = m_moveSpeed;
	if (GetAsyncKeyState(VK_SHIFT) & 0x8000) { moveSpeed *= m_fastMoveMultiplier; }

	if (GetAsyncKeyState('W') & 0x8000) { pos += forward * moveSpeed * dt; }
	if (GetAsyncKeyState('S') & 0x8000) { pos -= forward * moveSpeed * dt; }
	if (GetAsyncKeyState('A') & 0x8000) { pos -= right * moveSpeed * dt; }
	if (GetAsyncKeyState('D') & 0x8000) { pos += right * moveSpeed * dt; }
	if (GetAsyncKeyState(VK_SPACE) & 0x8000) { pos.y += moveSpeed * dt; }
	if (GetAsyncKeyState(VK_CONTROL) & 0x8000) { pos.y -= moveSpeed * dt; }

	m_transform.position = { pos.x, pos.y, pos.z };

	// ========= 最終カメラ行列を設定 =========
	const Math::Matrix T = Math::Matrix::CreateTranslation(pos.x, pos.y, pos.z);
	// obj_Camera と同じ S * R * T。FreeCamera専用のScale除去やLookAt化は行わない。
	const Math::Matrix camWorld = S * R * T;
	m_camera->SetCameraMatrix(camWorld);
}

void FreeCamera::PreDraw()
{
	if (m_camera)
	{
		m_camera->SetToShader();
	}
}



void FreeCameraEditor::Init()
{
	m_freeCamera = std::make_shared<FreeCamera>();
	m_freeCamera->Init();
}

void FreeCameraEditor::Update()
{
	// Edit中/Play中どちらでも F2 で FreeCamera へ切り替えられる。
	// Play開始時は EditorManager::StartPlayMode() で SetActive(false) 済みなので、
	// Play へ入った直後は必ずゲーム側カメラから始まる。
	if (KEY.ButtonOne(VK_F2))
	{
		m_isActive = !m_isActive;
	}

	// FreeCamera が無効な場合は、ゲーム側/エディタ側で設定した
	// ActiveCamera をそのまま使う。
	if (!m_isActive)
	{
		return;
	}

	m_freeCamera->Update();
}


void FreeCameraEditor::PreDraw()
{
	// Play中でも Active なら描画カメラを FreeCamera へ確定する。
	if (!IsActiveCameraForFrame()) return;
	m_freeCamera->PreDraw();
}

void FreeCameraEditor::DrawUI()
{
	ImGui::Begin("フリーカメラ###Free Camera");
	const bool playMode = ImGuiManager::Instance().GetPlayMode();
	ImGui::Checkbox("自由カメラを使う（F2）###Use Free Camera (F2)", &m_isActive);
	if (playMode)
	{
		ImGui::TextDisabled("Play中もF2でFreeCameraへ切替できます。F3で一時停止しながら自由視点で確認できます。");
	}
	else
	{
		ImGui::TextDisabled("編集モードではこのカメラを使用します。Play中もF2で切り替えられます。");
	}
	ImGui::End();
}
