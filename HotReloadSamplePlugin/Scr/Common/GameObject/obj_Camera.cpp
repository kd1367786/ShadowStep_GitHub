#include "Pch.h"
#include "Framework/Runtime/GamePauseState.h"
#include "obj_Camera.h"

using namespace DirectX;
using namespace DirectX::SimpleMath;

namespace HRGen_obj_Camera
{
	static constexpr const char* kClassName = HOTRELOAD_TYPE_KEY(obj_Camera);
	// 既存JSON互換: 旧Application側は REGISTER_GAMEOBJECT_KEY_AS_CATEGORY(obj_Camera, "Camera") だった。
	static constexpr const char* kFactoryKey = "Camera";
	static constexpr const char* kCategory = "Camera";

	constexpr float kDefaultFovDegrees = 60.0f;
	constexpr float kDefaultMoveSpeed = 5.0f;
	constexpr float kDashMoveMultiplier = 3.0f;
	constexpr float kRotationSpeedDegreesPerSecond = 60.0f;
	constexpr float kMaxPitchDegrees = 89.0f;
	constexpr DirectX::XMFLOAT3 kInitialCameraPosition{ 0.0f, 1.5f, -25.0f };

	static bool TrySpawn(HotReload::HostContext& host, HotReload::SceneContext& scene, const char* key, bool deferredInit)
	{
		if (!key || !*key) return false;
		if (host.QueueSpawnGameObjectByKey) return host.QueueSpawnGameObjectByKey(scene, key, deferredInit);
		if (host.SpawnGameObjectByKey)      return host.SpawnGameObjectByKey(scene, key, deferredInit);
		return false;
	}

	static GameObject* CreateRaw() { return new obj_Camera(); }
	static void DestroyRaw(GameObject* p) { delete static_cast<obj_Camera*>(p); }

	static void Cmd_Spawn(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		const bool ok = TrySpawn(host, scene, kFactoryKey, true);
		if (host.Log) host.Log(ok ? "Spawn queued/created: Camera" : "Spawn failed: Camera");
	}
}

void obj_Camera::Init()
{
	m_camera.SetProjectionMatrix(HRGen_obj_Camera::kDefaultFovDegrees);

	m_transform.position = HRGen_obj_Camera::kInitialCameraPosition;
	m_transform.rotation = { 0.0f, 0.0f, 0.0f };
	m_transform.scale = { 1.0f, 1.0f, 1.0f };

	Matrix S = Matrix::CreateScale(m_transform.scale.x, m_transform.scale.y, m_transform.scale.z);
	Matrix R = Matrix::CreateFromYawPitchRoll(
		m_transform.rotation.y,
		m_transform.rotation.x,
		m_transform.rotation.z);
	Matrix T = Matrix::CreateTranslation(
		m_transform.position.x,
		m_transform.position.y,
		m_transform.position.z);

	m_camera.SetCameraMatrix(S * R * T);
	m_isMove = true;
}

void obj_Camera::Update()
{
	const float dt = GamePauseState::ScaleGameplayDelta(DELTA_TIME);
	const float rotSpeed = XMConvertToRadians(HRGen_obj_Camera::kRotationSpeedDegreesPerSecond);

	if (m_isMove)
	{
		if (KEY.ButtonPush('Q')) { m_transform.rotation.y -= rotSpeed * dt; }
		if (GetAsyncKeyState('E') & 0x8000) { m_transform.rotation.y += rotSpeed * dt; }
		if (GetAsyncKeyState('R') & 0x8000) { m_transform.rotation.x += rotSpeed * dt; }
		if (GetAsyncKeyState('F') & 0x8000) { m_transform.rotation.x -= rotSpeed * dt; }
	}

	const float limitPitch = XMConvertToRadians(HRGen_obj_Camera::kMaxPitchDegrees);
	m_transform.rotation.x = std::clamp(m_transform.rotation.x, -limitPitch, limitPitch);

	Matrix S = Matrix::CreateScale(m_transform.scale.x, m_transform.scale.y, m_transform.scale.z);
	Matrix R = Matrix::CreateFromYawPitchRoll(
		m_transform.rotation.y,
		m_transform.rotation.x,
		m_transform.rotation.z);

	Vector3 right(R._11, R._12, R._13);
	Vector3 forward(R._31, R._32, R._33);
	right.Normalize();
	forward.Normalize();

	Vector3 pos(m_transform.position.x, m_transform.position.y, m_transform.position.z);

	float moveSpeed = HRGen_obj_Camera::kDefaultMoveSpeed;
	if (m_isMove)
	{
		if (GetAsyncKeyState(VK_SHIFT) & 0x8000) { moveSpeed *= HRGen_obj_Camera::kDashMoveMultiplier; }

		if (GetAsyncKeyState('W') & 0x8000) { pos += forward * moveSpeed * dt; }
		if (GetAsyncKeyState('S') & 0x8000) { pos -= forward * moveSpeed * dt; }
		if (GetAsyncKeyState('A') & 0x8000) { pos -= right * moveSpeed * dt; }
		if (GetAsyncKeyState('D') & 0x8000) { pos += right * moveSpeed * dt; }
		if (GetAsyncKeyState(VK_SPACE) & 0x8000) { pos.y += moveSpeed * dt; }
		if (GetAsyncKeyState(VK_CONTROL) & 0x8000) { pos.y -= moveSpeed * dt; }
	}

	m_transform.position = { pos.x, pos.y, pos.z };

	Matrix T = Matrix::CreateTranslation(pos.x, pos.y, pos.z);
	m_camera.SetCameraMatrix(S * R * T);
}

void obj_Camera::PreDraw()
{
	m_camera.SetToShader();
}

void obj_Camera::Release()
{
}

void Register_obj_Camera(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	bool registered = false;
	if (host.RegisterGameObjectType)
	{
		registered = HOTRELOAD_REGISTER_GAMEOBJECT_TYPE_AUTO(
			host,
			obj_Camera,
			HRGen_obj_Camera::kFactoryKey,
			HRGen_obj_Camera::kCategory,
			&HRGen_obj_Camera::CreateRaw,
			&HRGen_obj_Camera::DestroyRaw);
	}
	if (host.RegisterCommand)
	{
		HotReload::RegisterSpawnCommand(host, HRGen_obj_Camera::kFactoryKey, &HRGen_obj_Camera::Cmd_Spawn);
	}
	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload GameObject: ", HRGen_obj_Camera::kFactoryKey)
			: HotReload::MakePrefixedLabel("RegisterGameObjectType unavailable or failed: ", HRGen_obj_Camera::kFactoryKey);
		host.Log(message.c_str());
	}
	(void)scene;
}
