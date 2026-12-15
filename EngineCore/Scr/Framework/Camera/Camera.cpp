#include "Camera.h"
#include "Framework/Core/ExceptionDiagnostics.h"

using namespace DirectX;

namespace
{
	constexpr float kNdcScale = 2.0f;
	constexpr float kViewportHalf = 0.5f;

	Camera& FallbackCamera()
	{
		static Camera s_fallbackCamera;
		return s_fallbackCamera;
	}

	void ConfigureFallbackCamera(Camera& cam)
	{
		float aspect = 16.0f / 9.0f;
		try
		{
			const float deviceAspect = Dx12Device::Instance().GetAspectRatio();
			if (deviceAspect > 0.0f)
			{
				aspect = deviceAspect;
			}
		}
		catch (...)
		{
			static std::atomic_flag s_exceptionReported = ATOMIC_FLAG_INIT;
			Debug::LogCaughtExceptionOnceNoThrow(s_exceptionReported, "Camera", "カメラ縦横比の取得（既定値を使用）");
		}

		cam.SetLookAt(
			DirectX::SimpleMath::Vector3(0.0f, 2.0f, -8.0f),
			DirectX::SimpleMath::Vector3(0.0f, 1.0f, 0.0f));
		cam.SetProjectionMatrix(60.0f, Camera::kDefaultMaxRange, Camera::kDefaultMinRange, aspect);
	}
}

void Camera::SetProjectionMatrix(float fovDeg, float maxRange, float minRange, float aspectRatio)
{
	if (aspectRatio == 0.0f) aspectRatio = Dx12Device::Instance().GetAspectRatio();
	assert(aspectRatio > 0.0f);
	float fovRad = XMConvertToRadians(fovDeg);
	m_proj = XMMatrixPerspectiveFovLH(fovRad, aspectRatio, minRange, maxRange);
}

void Camera::SetProjectionMatrix(const DirectX::SimpleMath::Matrix& rProj)
{
	m_proj = rProj;
}

void Camera::SetFocus(float focusDist, float focusForeRange, float focusBackRange)
{
	m_focusDistance = focusDist;
	m_focusForeRange = focusForeRange;
	m_focusBackRange = focusBackRange;
}

// 座標系変換用の調整。
void Camera::GenerateRayInfoFromClientPos(const POINT& clientPos, Math::Vector3& rayPos, Math::Vector3& rayDir, float& rayRange)
{
	const float width = static_cast<float>(Dx12Device::Instance().GetWidth());
	const float height = static_cast<float>(Dx12Device::Instance().GetHeight());
	if (width <= 0.0f || height <= 0.0f)
	{
		rayPos = Math::Vector3::Zero;
		rayDir = Math::Vector3::Forward;
		rayRange = 0.0f;
		return;
	}

	// クライアント座標を NDC 座標（-1..1）へ変換する。
	const float ndcX = (kNdcScale * clientPos.x) / width - 1.0f;
	const float ndcY = 1.0f - (kNdcScale * clientPos.y) / height;

	// ViewProjection の逆行列でワールド空間へ戻す。
	XMMATRIX vp = m_view * m_proj;
	XMMATRIX invVP = XMMatrixInverse(nullptr, vp);

	// 近クリップ面と遠クリップ面上の点を作る。
	XMVECTOR vNear = XMVectorSet(ndcX, ndcY, 0.0f, 1.0f);
	XMVECTOR vFar = XMVectorSet(ndcX, ndcY, 1.0f, 1.0f);

	vNear = XMVector4Transform(vNear, invVP);
	vFar = XMVector4Transform(vFar, invVP);

	XMFLOAT4 fNear, fFar;
	XMStoreFloat4(&fNear, vNear);
	XMStoreFloat4(&fFar, vFar);

	// 同次座標を 3D 座標へ戻す。
	Math::Vector3 worldNear(fNear.x / fNear.w, fNear.y / fNear.w, fNear.z / fNear.w);
	Math::Vector3 worldFar(fFar.x / fFar.w, fFar.y / fFar.w, fFar.z / fFar.w);

	rayPos = worldNear;
	rayDir = worldFar - worldNear;
	rayRange = rayDir.Length();
	if (rayRange > 0.0f) rayDir.Normalize();
}

// ワールド座標をスクリーン座標へ変換する（X/Y はピクセル、Z は 0..1）。
void Camera::ConvertWorldToScreenDetail(const Math::Vector3& pos, Math::Vector3& result)
{
	using namespace DirectX::SimpleMath;

	Vector4 clip(pos.x, pos.y, pos.z, 1.0f);
	clip = XMVector4Transform(clip, m_view);
	clip = XMVector4Transform(clip, m_proj);

	float w = XMVectorGetW(clip);
	if (w == 0.0f)
	{
		result = Vector3(0.f, 0.f, 0.f);
		return;
	}

	Vector3 ndc;
	ndc.x = XMVectorGetX(clip) / w;
	ndc.y = XMVectorGetY(clip) / w;
	ndc.z = XMVectorGetZ(clip) / w;

	const float width = static_cast<float>(Dx12Device::Instance().GetWidth());
	const float height = static_cast<float>(Dx12Device::Instance().GetHeight());

	result.x = (ndc.x * kViewportHalf + kViewportHalf) * width;
	result.y = (-ndc.y * kViewportHalf + kViewportHalf) * height;
	result.z = ndc.z; // 0=近クリップ、1=遠クリップ
}

void Camera::SetToShader()
{
	// 現在のアクティブカメラとして登録する。
	s_activeCamera = this;

	ShaderManager::Instance().Standard().SetCamera(*this);
}


const Camera* Camera::s_activeCamera = nullptr;

const Camera* Camera::GetActiveCamera()
{
	return s_activeCamera;
}

bool Camera::HasActiveCamera()
{
	return s_activeCamera != nullptr;
}

void Camera::EnsureFallbackCameraActive()
{
	if (s_activeCamera)
	{
		return;
	}

	Camera& fallback = FallbackCamera();
	ConfigureFallbackCamera(fallback);
	fallback.SetToShader();
}

void Camera::SetActiveCamera(const Camera* cam)
{
	s_activeCamera = cam;
}

void Camera::ClearActiveCamera()
{
	s_activeCamera = nullptr;
}
