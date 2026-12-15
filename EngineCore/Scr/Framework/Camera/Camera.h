#pragma once
#include "Framework/Core/EngineCoreAPI.h"
#include <DirectXMath.h>
#include <SimpleMath.h>

class Dx12Device;

class ENGINECORE_API Camera
{
public:
	static constexpr float kDefaultMaxRange = 2000.0f;
	static constexpr float kDefaultMinRange = 0.1f;

	Camera() = default;
	static const Camera* GetActiveCamera();
	static bool HasActiveCamera();
	// SceneにCameraが1つも無いフレームでも、描画用CameraCBを必ず安定した値にする。
	static void EnsureFallbackCameraActive();
	// シーン切り替え時の安全対策として、エンジン側からアクティブカメラを解除・復元できるようにする。
	// タイトルシーンなどカメラが存在しない場面で、無効ポインタを保持したまま後続処理が落ちるのを防ぐ。
	static void SetActiveCamera(const Camera* cam);
	static void ClearActiveCamera();

	// カメラ行列を直接設定する。
	void SetCameraMatrix(const DirectX::SimpleMath::Matrix& mCam) {
		m_mCam = mCam;
		m_view = m_mCam.Invert();
	}

	void SetProjectionMatrix(float fovDeg, float maxRange = kDefaultMaxRange, float minRange = kDefaultMinRange, float aspectRatio = 0.0f);
	void SetProjectionMatrix(const DirectX::SimpleMath::Matrix& rProj);

	// フォーカス距離を設定する。
	void SetFocus(float focusDist, float focusForeRange, float focusBackRange);
	// カメラ行列を取得する。
	inline const DirectX::SimpleMath::Matrix& GetCameraMatrix() const { return m_mCam; }
	// ビュー行列を取得する。
	inline const DirectX::SimpleMath::Matrix& GetCameraViewMatrix() const { return m_view; }
	// 投影行列を取得する。
	inline const DirectX::SimpleMath::Matrix& GetProjMatrix() const { return m_proj; }

	// クライアント座標から3D空間用のレイを生成する。
	void GenerateRayInfoFromClientPos(const POINT& clientPos, Math::Vector3& rayPos, Math::Vector3& rayDir, float& rayRange);
	// ワールド座標をスクリーン座標へ変換する。
	void ConvertWorldToScreenDetail(const Math::Vector3& pos, Math::Vector3& result);


	void SetLookAt(const DirectX::SimpleMath::Vector3& eye,
		const DirectX::SimpleMath::Vector3& target,
		const DirectX::SimpleMath::Vector3& up = DirectX::SimpleMath::Vector3::Up)
	{
		using namespace DirectX;
		using namespace DirectX::SimpleMath;

		// DirectXMath の LH View 行列を生成する。
		XMVECTOR vEye = XMVectorSet(eye.x, eye.y, eye.z, 1.0f);
		XMVECTOR vTarget = XMVectorSet(target.x, target.y, target.z, 1.0f);
		XMVECTOR vUp = XMVectorSet(up.x, up.y, up.z, 0.0f);

		XMMATRIX viewXM = XMMatrixLookAtLH(vEye, vTarget, vUp);
		m_view = Matrix(viewXM);
		m_mCam = m_view.Invert(); // カメラ行列は View の逆行列として保持する。
	}

	void SetToShader();

private:
	static const Camera* s_activeCamera;

	DirectX::SimpleMath::Matrix m_mCam;   // カメラ行列。
	DirectX::SimpleMath::Matrix m_view;   // ビュー行列。
	DirectX::SimpleMath::Matrix m_proj;   // 投影行列。

	// フォーカス範囲。
	float m_focusDistance = 0.0f;
	float m_focusForeRange = 0.0f;
	float m_focusBackRange = kDefaultMaxRange;

};
