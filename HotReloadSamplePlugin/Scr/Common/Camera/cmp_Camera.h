#pragma once

#include <memory>

#include "Framework/Camera/Camera.h"
#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace CameraEditorPreviewRuntime
{
	void RequestEditorPreview(ECS::Entity targetEntity);
	void StopEditorPreview();
	bool IsEditorPreviewEnabled();
	bool IsEditorPreviewTarget(ECS::Entity targetEntity);
}

namespace ECS
{
struct cmp_Camera : public ECS::IComponent
{
	bool enabled = true;

	// カメラ選択優先度。
	// 各Systemが勝手にSetToShader()するのではなく、sys_Cameraが全カメラ候補から
	// enabled かつ有効なものを集め、この値が大きいカメラを1つだけ描画用に採用する。
	int cameraPriority = 0;

	float fovDeg = 60.0f;
	float nearClip = 0.1f;
	float farClip = 2000.0f;

	// 実行時キャッシュ。
	// Application が FSR3 用の temporal jitter を投影行列へ適用するため、
	// sys_Camera 側で毎フレーム投影行列を作り直さない。
	bool projectionDirty = true;
	float cachedFovDeg = -1.0f;
	float cachedNearClip = -1.0f;
	float cachedFarClip = -1.0f;
	float cachedAspectRatio = -1.0f;

	std::shared_ptr<Camera> m_camera = std::make_shared<Camera>();

	~cmp_Camera() override
	{
		ClearActiveCameraIfOwned();
	}

	void EnsureCameraObject()
	{
		if (!m_camera)
		{
			m_camera = std::make_shared<Camera>();
			projectionDirty = true;
		}
	}

	void ResetProjectionCache()
	{
		projectionDirty = true;
		cachedFovDeg = -1.0f;
		cachedNearClip = -1.0f;
		cachedFarClip = -1.0f;
		cachedAspectRatio = -1.0f;
	}

	bool IsActiveCameraOwned() const
	{
		return m_camera && Camera::GetActiveCamera() == m_camera.get();
	}

	void ClearActiveCameraIfOwned() const
	{
		if (IsActiveCameraOwned())
		{
			Camera::ClearActiveCamera();
		}
	}

	void SetCameraEnabled(bool value)
	{
		enabled = value;
		if (!enabled)
		{
			ClearActiveCameraIfOwned();
		}
		else
		{
			projectionDirty = true;
		}
	}

	bool DrawProjectionEditor(const char* fovLabel = "FOV Deg");


	void SaveProjectionData(Json& json, const char* fovKey = "fovDeg") const
	{
		json[fovKey] = fovDeg;
		json["nearClip"] = nearClip;
		json["farClip"] = farClip;
	}

	void LoadProjectionData(const Json& json, const char* fovKey = "fovDeg", const char* legacyFovKey = nullptr)
	{
		fovDeg = json.value(fovKey, fovDeg);
		if (legacyFovKey && !json.contains(fovKey) && json.contains(legacyFovKey))
		{
			fovDeg = json.value(legacyFovKey, fovDeg);
		}
		nearClip = json.value("nearClip", nearClip);
		farClip = json.value("farClip", farClip);
		EnsureCameraObject();
		ResetProjectionCache();
	}

	void DrawEditorPreviewControls(ECS::Entity ownerEntity, const char* idLabel = "Camera");


	void ExposeToEditor() override;

	void SaveData(Json& json) const override;

	void LoadData(const Json& json) override;
};
} // namespace ECS

// 旧コード向けの型名。保存データ・HotReload登録キーは変更しません。
using cmp_Camera = ECS::cmp_Camera;

void Register_cmp_Camera(HotReload::HostContext& host, HotReload::SceneContext& scene);
