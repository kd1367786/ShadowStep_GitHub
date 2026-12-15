#pragma once

#include <memory>

#include "Framework/Camera/Camera.h"
#include "Framework/Object/GameObject.h"
#include "Editor/BaseEditor/BaseEditor.h"

class FreeCamera : public GameObject
{
public:
	FreeCamera() = default;
	virtual ~FreeCamera() = default;

	void Init() override;
	void Update() override;
	void PreDraw() override;

	const Camera* GetCamera() const { return m_camera.get(); }

private:
	float m_moveSpeed = 10.0f;
	float m_fastMoveMultiplier = 4.0f;

	std::shared_ptr<Camera> m_camera;

};


class FreeCameraEditor : public BaseEditor
{
public:
	FreeCameraEditor() = default;
	~FreeCameraEditor()override = default;

	void Init()override;
	void Update()override;
	void PreDraw()override;
	void DrawUI()override;

	void SetActive(bool active) { m_isActive = active; }
	bool IsActive() const { return m_isActive; }
	// このフレームで本当にFreeCameraを描画カメラとして使うかを1か所で判定する。
	// Application側とEditor側で条件がズレると、描画カメラとVelocity/FSR3用カメラが不一致になり震えの原因になる。
	bool IsActiveCameraForFrame() const
	{
		return m_isActive && m_freeCamera && m_freeCamera->GetCamera() != nullptr;
	}

private:
	std::shared_ptr<FreeCamera> m_freeCamera;

	bool m_isActive = true;

};
