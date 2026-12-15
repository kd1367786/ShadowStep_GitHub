#include "Pch.h"
#include "Scr/Game/Gimmick/TimePhasePlatformFacing.h"

#include "Scr/Game/Gimmick/cmp_TimePhasePlatform.h"
#include "Scr/Game/Player/cmp_Player.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"

namespace
{
	constexpr float kHalfPi = DirectX::XM_PIDIV2;
	constexpr float kTwoPi = DirectX::XM_2PI;
	// 90度ずつ回す時、境目（45度）を少し越えるまで今の段に留まる。
	// 境目の上で見ていると、毎フレーム向きが行ったり来たりするのを防ぐ。
	constexpr float kQuarterHysteresis = DirectX::XMConvertToRadians(12.0f);
	// 見る人が足場の真上近くにいると向きが決まらない。この水平距離より近ければ今の向きを保つ。
	constexpr float kMinHorizontalDistance = 0.25f;

	float WrapPi(float a)
	{
		if (!std::isfinite(a)) return 0.0f;
		a = std::fmod(a + DirectX::XM_PI, kTwoPi);
		if (a < 0.0f) a += kTwoPi;
		return a - DirectX::XM_PI;
	}

	// XZ 平面での向き。atan2(x, z)。CreateRotationY の角度と同じ基準（+Z から +X へ回る向きが正）。
	float YawOf(float x, float z) { return std::atan2(x, z); }

	// 見る人から見た「右」の向き（ワールドの Yaw）。決まらなければ false。
	bool ResolveViewerRightYaw(const ECS::cmp_TimePhasePlatform& platform, const DirectX::XMFLOAT3& center,
		const TimePhasePlatformFacing::Viewer& viewer, float& outYaw)
	{
		const bool usePlayer = platform.GetViewerReference() == ECS::cmp_TimePhasePlatform::ViewerReference::Player;
		// カメラ基準: カメラの右軸そのものを使う。足場がどこにあっても、画面上で真右を指す。
		// （カメラ位置→足場 の向きから求めると、画面の端にある足場ほど斜めにずれる）
		if (!usePlayer && viewer.hasCameraRight)
		{
			outYaw = YawOf(viewer.cameraRightXZ.x, viewer.cameraRightXZ.y);
			return true;
		}
		// 選んだ基準が無いフレーム（カメラが未設定など）は、もう片方で代わりにする。
		const DirectX::XMFLOAT3* eye = nullptr;
		if (usePlayer) eye = viewer.hasPlayer ? &viewer.player : (viewer.hasCamera ? &viewer.camera : nullptr);
		else eye = viewer.hasCamera ? &viewer.camera : (viewer.hasPlayer ? &viewer.player : nullptr);
		if (!eye) return false;

		// 見る人 → 足場 が「前」。前を時計回りに90度回したのが「右」。
		const float fx = center.x - eye->x;
		const float fz = center.z - eye->z;
		if (fx * fx + fz * fz < kMinHorizontalDistance * kMinHorizontalDistance) return false;
		outYaw = YawOf(fz, -fx);   // right = (f.z, -f.x)
		return true;
	}
}

namespace TimePhasePlatformFacing
{
	Viewer CollectViewer(ECS::World& world)
	{
		Viewer viewer{};
		if (const Camera* camera = Camera::GetActiveCamera())
		{
			const auto& cm = camera->GetCameraMatrix();
			viewer.camera = DirectX::XMFLOAT3(cm._41, cm._42, cm._43);
			viewer.hasCamera = std::isfinite(cm._41) && std::isfinite(cm._43);
			// 行ベクトルの行列なので、1行目がカメラのローカル +X（画面の右）。
			const float rx = cm._11;
			const float rz = cm._13;
			const float len = std::sqrt(rx * rx + rz * rz);
			if (std::isfinite(len) && len > 1.0e-3f)
			{
				viewer.cameraRightXZ = DirectX::XMFLOAT2(rx / len, rz / len);
				viewer.hasCameraRight = true;
			}
		}
		world.View<cmp_Player, ECS::TransformComponent>(
			[&](ECS::Entity, cmp_Player&, ECS::TransformComponent& transform)
			{
				if (viewer.hasPlayer) return;
				const Math::Vector3 p = transform.world.Translation();
				viewer.player = DirectX::XMFLOAT3(p.x, p.y, p.z);
				viewer.hasPlayer = true;
			});
		return viewer;
	}

	void Advance(ECS::cmp_TimePhasePlatform& platform, const Math::Matrix& entityWorld, const Viewer& viewer,
		float step, bool appearedNow)
	{
		if (!platform.m_faceViewer)
		{
			platform.m_runtimeFacingYaw = 0.0f;
			platform.m_runtimeFacingTargetYaw = 0.0f;
			platform.m_runtimeFacingQuarter = 0;
			platform.m_runtimeFacingInitialized = false;
			return;
		}

		// 乗れる間は向きを止める。現れた瞬間の1回だけは合わせ直す。
		const bool hold = platform.m_holdFacingWhileSolid && platform.m_runtimeSolid &&
			platform.m_runtimeFacingInitialized && !appearedNow;
		if (hold) return;

		const DirectX::XMFLOAT3 center(entityWorld._41, entityWorld._42, entityWorld._43);
		float rightYaw = 0.0f;
		if (ResolveViewerRightYaw(platform, center, viewer, rightYaw))
		{
			// 置いた向きでのローカル +X（矢印の軸）のワールド Yaw。
			const float axisYaw = YawOf(entityWorld._11, entityWorld._13);
			const float wanted = WrapPi(rightYaw - axisYaw);

			if (platform.m_snapQuarterTurns)
			{
				// 今の段から 45度＋余裕 を越えた時だけ段を替える。
				const float currentStep = static_cast<float>(platform.m_runtimeFacingQuarter) * kHalfPi;
				const float offset = WrapPi(wanted - currentStep);
				if (!platform.m_runtimeFacingInitialized || std::fabs(offset) > kHalfPi * 0.5f + kQuarterHysteresis)
				{
					const int quarter = static_cast<int>(std::lround(wanted / kHalfPi));
					platform.m_runtimeFacingQuarter = ((quarter % 4) + 4) % 4;
				}
				platform.m_runtimeFacingTargetYaw = WrapPi(static_cast<float>(platform.m_runtimeFacingQuarter) * kHalfPi);
			}
			else
			{
				platform.m_runtimeFacingTargetYaw = wanted;
			}
		}

		// 最初のフレームと、足場が現れた瞬間は目標へ即座に合わせる。
		// 現れる時はふくらむ演出の最中なので、向きが一度に変わっても目立たない。
		if (!platform.m_runtimeFacingInitialized || appearedNow)
		{
			platform.m_runtimeFacingYaw = platform.m_runtimeFacingTargetYaw;
			platform.m_runtimeFacingInitialized = true;
			return;
		}

		// 近い回り方で寄せる。フレームレートが変わっても寄り方が同じになる形。
		const float diff = WrapPi(platform.m_runtimeFacingTargetYaw - platform.m_runtimeFacingYaw);
		const float blend = 1.0f - std::exp(-platform.m_turnSharpness * (std::max)(step, 0.0f));
		platform.m_runtimeFacingYaw = WrapPi(platform.m_runtimeFacingYaw + diff * blend);
		if (std::fabs(WrapPi(platform.m_runtimeFacingTargetYaw - platform.m_runtimeFacingYaw)) < 1.0e-3f)
			platform.m_runtimeFacingYaw = platform.m_runtimeFacingTargetYaw;
	}

	Math::Matrix CurrentRotation(const ECS::cmp_TimePhasePlatform& platform)
	{
		if (!platform.m_faceViewer || std::fabs(platform.m_runtimeFacingYaw) < 1.0e-5f) return Math::Matrix::Identity;
		return Math::Matrix::CreateRotationY(platform.m_runtimeFacingYaw);
	}
}
