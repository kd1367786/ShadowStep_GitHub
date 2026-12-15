#include "Pch.h"
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationCommon.h"
#include "Framework/Core/ExceptionDiagnostics.h"
#include "Framework/Core/Easing.h"
#include <imgui_internal.h>
#include "Framework/Runtime/RuntimeFontManager.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Scr/Common/Camera/cmp_Camera.h"
#include "Scr/Game/Stage/cmp_Goal.h"
#include "Scr/Game/Player/cmp_Player.h"
#include "Scr/Common/Render/Light/cmp_Light.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Render/cmp_StringRender.h"
#include "Scr/Common/Physics/cmp_Collider.h"
#include "Scr/Common/Render/cmp_ModelBatchRenderer.h"
#include "Scr/Game/Gimmick/cmp_MovingWall.h"
#include "Scr/Game/Gimmick/cmp_OffsetMover.h"
#include "Scr/Game/Gimmick/cmp_TimePhasePlatform.h"
#include "Scr/Game/Gimmick/cmp_TreeGrowth.h"
#include "Scr/Game/Stage/StageProgressContext.h"
#include "Scr/Game/Presentation/GameFeelRuntime.h"
#include "Scr/Common/Camera/sys_Camera.h"
#include "Scr/Common/Camera/CameraCollisionUtility.h"
#include "Scr/Common/Render/sys_RenderString2D.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Framework/Core/Logger.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"
#include "Scr/Game/Presentation/GameSe.h"
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationCamera.h"
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationBanner.h"
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationCoffin.h"
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationFx3D.h"

namespace GoalCelebrationRuntime
{
	float Sat(float v) { return EngineMath::Clamp01Finite(v); }
	float SmoothStep(float t) { return EngineMath::SmoothStep01Finite(t); }
	float Smoother(float t) { return EngineMath::SmootherStep01Finite(t); }
	float EaseOutCubic(float t) { return EngineMath::EaseOutCubic01Finite(t); }
	float EaseInOutSine(float t) { t = Sat(t); return -(std::cos(kPi * t) - 1.0f) * 0.5f; }
	float EaseOutBack(float t)
	{
		return EngineMath::EaseOutBack01Finite(t);
	}
	float WrapPi(float a)
	{
		while (a > kPi) a -= 2.0f * kPi;
		while (a < -kPi) a += 2.0f * kPi;
		return a;
	}
	float LerpAngle(float a, float b, float t) { return a + WrapPi(b - a) * t; }
	float Lerp(float a, float b, float t) { return a + (b - a) * t; }
	namespace
	{

	// 棺桶に入る区間の時刻（既定 1.45 秒の時の値。coffinSeconds に合わせて伸び縮みする）。
	constexpr float kCoffinNominal = 1.45f;
	constexpr float kLidOpenEnd = 0.34f;
	constexpr float kCoffinHopStart = 0.18f;
	constexpr float kCoffinHopEnd = 0.60f;
	constexpr float kCoffinDropEnd = 0.86f;
	constexpr float kLidCloseStart = 0.84f;
	constexpr float kLidCloseEnd = 1.08f;
	// 沈む間にここまで縮める（中に収まり、閉じたふたから頭が出ないように）。
	constexpr float kInsideScale = 0.6f;
	}

	Math::Vector3 SquashScale(float amount)
	{
		const float y = (std::max)(1.0f + amount, 0.3f);
		const float xz = 1.0f / std::sqrt(y);
		return Math::Vector3(xz, y, xz);
	}
	float LandSpring(float x, float strength)
	{
		if (x < 0.0f) return 0.0f;
		return -strength * std::exp(-7.0f * x) * std::cos(17.0f * x);
	}
	float CoffinTimeScale(const Runtime& s) { return (std::max)(s.params.coffinSeconds, 0.3f) / kCoffinNominal; }
	float CoffinSeconds(const Runtime& s) { return s.coffinEnabled ? (std::max)(s.params.coffinSeconds, 0.3f) : 0.0f; }
	Runtime& State()
	{
		static Runtime runtime;
		return runtime;
	}
	bool IsAlive(ECS::World& world, ECS::Entity e) { return e.IsValid() && world.IsAlive(e); }
	bool IsCurrentSceneWorld(ECS::World& world)
	{
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		return scene && &scene->GetECS() == &world;
	}
	namespace
	{

	const Math::Matrix* ParentWorld(ECS::World& world, const ECS::TransformComponent& tr)
	{
		if (!tr.hasParent || !tr.parent.IsValid() || !world.IsAlive(tr.parent)) return nullptr;
		const auto* parent = world.Get<ECS::TransformComponent>(tr.parent);
		return parent ? &parent->world : nullptr;
	}

	void RefreshWorld(ECS::World& world, ECS::TransformComponent& tr)
	{
		Math::Matrix m = tr.transform.GetLocalMatrixSM();
		if (const Math::Matrix* parent = ParentWorld(world, tr)) m = m * (*parent);
		tr.world = m;
	}
	}

	void WritePositionYaw(ECS::World& world, ECS::TransformComponent& tr, const Vec3& worldPos, float yaw)
	{
		Vec3 local = worldPos;
		if (const Math::Matrix* parent = ParentWorld(world, tr)) local = Vec3::Transform(worldPos, parent->Invert());
		tr.transform.position = local;
		tr.transform.rotation.y = yaw;
		tr.transform.matrixMode = false;
		tr.transform.MarkDirty();
		tr.dirty = true;
		RefreshWorld(world, tr);
	}
	void WriteWorldMatrix(ECS::World& world, ECS::TransformComponent& tr, const Math::Matrix& worldMatrix)
	{
		Math::Matrix local = worldMatrix;
		if (const Math::Matrix* parent = ParentWorld(world, tr)) local = worldMatrix * parent->Invert();
		tr.transform.SetLocalMatrix(local);
		tr.dirty = true;
		tr.world = worldMatrix;
	}
	Math::Matrix LookAtWorld(const Vec3& eye, const Vec3& target)
	{
		const DirectX::XMVECTOR e = DirectX::XMVectorSet(eye.x, eye.y, eye.z, 1.0f);
		const DirectX::XMVECTOR t = DirectX::XMVectorSet(target.x, target.y, target.z, 1.0f);
		const DirectX::XMVECTOR up = DirectX::XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
		return Math::Matrix(DirectX::XMMatrixLookAtLH(e, t, up)).Invert();
	}
	float YawFacing(ECS::World& world, ECS::Entity player, const Vec3& direction, float fallback)
	{
		Vec3 d = direction;
		d.y = 0.0f;
		if (!std::isfinite(d.x) || !std::isfinite(d.z) || d.LengthSquared() < 1.0e-6f) return fallback;
		float yaw = std::atan2(d.x, d.z) + kPi;
		if (const auto* p = world.Get<cmp_Player>(player))
			yaw += DirectX::XMConvertToRadians(p->m_modelForwardYawOffsetDeg);
		return yaw;
	}
	float ElapsedSeconds()
	{
		float dt = 1.0f / 60.0f;
		try { dt = static_cast<float>(FpsCounter::Instance().GetDeltaSeconds()); }
		catch (...)
		{
			static std::atomic_flag s_exceptionReported = ATOMIC_FLAG_INIT;
			Debug::LogCaughtExceptionOnceNoThrow(s_exceptionReported, "GoalCelebrationCommon", "フレーム計測値の取得（既定値を使用）");
		}
		if (!std::isfinite(dt) || dt < 0.0f) dt = 0.0f;
		return (std::min)(dt, 0.1f);
	}
}
