#include "Pch.h"
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationCoffin.h"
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
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationCommon.h"
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationCamera.h"
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationBanner.h"
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationFx3D.h"
#include "Scr/Game/Stage/GoalCelebrationFx.h"

namespace GoalCelebrationRuntime
{
	namespace
	{
	std::shared_ptr<ModelWork> GoalModelWork(ECS::World& world, ECS::Entity goal)
	{
		if (!IsAlive(world, goal)) return {};
		auto* renderer = world.Get<ECS::cmp_ModelRenderer>(goal);
		return renderer ? renderer->GetModelWorkShared() : std::shared_ptr<ModelWork>{};
	}
	}

	CoffinLidPrewarm PrewarmCoffinLid(ECS::World& world, ECS::Entity goal)
	{
		if (!IsAlive(world, goal)) return CoffinLidPrewarm::NoLid;
		auto* renderer = world.Get<ECS::cmp_ModelRenderer>(goal);
		if (!renderer) return CoffinLidPrewarm::NoLid;
		const std::shared_ptr<ModelWork> current = renderer->GetModelWorkShared();
		if (!current) return CoffinLidPrewarm::NotReady;
		// ふたの無いモデル（棺桶でないゴール）は、編集用の複製も作らずに終わる。
		if (current->FindNode(kLidNodeName) < 0) return CoffinLidPrewarm::NoLid;
		if (current->FindAnimation("LidOpen_PX") >= 0 && current->FindAnimation("LidOpen_NX") >= 0) return CoffinLidPrewarm::Done;
		Runtime probe{};
		probe.goal = goal;
		return PrepareCoffinLid(world, probe) ? CoffinLidPrewarm::Done : CoffinLidPrewarm::NoLid;
	}

	bool PrepareCoffinLid(ECS::World& world, Runtime& s)
	{
		s.lidClipPX = -1;
		s.lidClipNX = -1;
		if (!IsAlive(world, s.goal)) return false;
		auto* renderer = world.Get<ECS::cmp_ModelRenderer>(s.goal);
		if (!renderer) return false;
		const std::shared_ptr<ModelData> data = renderer->EnsureEditableModelData();
		const std::shared_ptr<ModelWork> work = renderer->GetModelWorkShared();
		if (!data || !work || work->FindNode(kLidNodeName) < 0) return false;

		if (work->FindAnimation("LidOpen_PX") < 0 || work->FindAnimation("LidOpen_NX") < 0)
		{
			ModelData::AnimationImportOptions options;
			options.replaceExisting = false;
			options.includeTranslation = true;
			options.includeRotation = true;
			options.includeScale = false;
			// ふたは根のノード。根の平行移動を消すと蝶番の位置からずれて回ってしまう。
			options.keepRootMotion = true;
			options.simplifyClipNames = false;
			options.overwriteDuplicateNames = true;
			options.autoTranslationScale = false;
			options.translationScale = 1.0f;
			ModelData::AnimationImportReport report;
			const std::string resolved = ECS::cmp_ModelRenderer::ResolveAssetPathForLoad(kLidAnimationPath);
			if (!data->ImportAnimationsFromGltf(resolved.empty() ? std::string(kLidAnimationPath) : resolved, options, &report))
			{
				Debug::Logger::Instance().Warn("GoalCelebration", "Coffin lid animation was not imported: %s", report.error.c_str());
				return false;
			}
		}
		s.lidClipPX = work->FindAnimation("LidOpen_PX");
		s.lidClipNX = work->FindAnimation("LidOpen_NX");
		return s.lidClipPX >= 0 && s.lidClipNX >= 0;
	}
	void SetLidOpen(ECS::World& world, const Runtime& s, float open01)
	{
		const std::shared_ptr<ModelWork> work = GoalModelWork(world, s.goal);
		if (!work || s.lidClip < 0) return;
		work->PlayAnimation(s.lidClip, false, std::clamp(open01, 0.0f, 1.0f));
		work->Update(0.0f);
	}
	void CloseLid(ECS::World& world, Runtime& s)
	{
		if (s.lidClosed) return;
		s.lidClosed = true;
		if (const std::shared_ptr<ModelWork> work = GoalModelWork(world, s.goal))
		{
			work->StopAnimation();
			work->Update(0.0f);
		}
	}
	void WritePlayerPose(ECS::World& world, Runtime& s, ECS::TransformComponent& tr, const Vec3& pos, float yaw, float scale,
		const Vec3& squash, float roll)
	{
		tr.transform.scale = s.baseScale * squash * scale;
		tr.transform.rotation.z = s.baseRoll + roll;
		WritePositionYaw(world, tr, pos, yaw);
		s.holdPos = pos;
		s.holdYaw = yaw;
		s.holdScale = scale;
	}
	void ResetState(bool touchEntities)
	{
		Runtime& s = State();
		if (touchEntities && s.world && IsAlive(*s.world, s.camera))
		{
			if (auto* cam = s.world->Get<cmp_Camera>(s.camera)) cam->fovDeg = s.fovBase;
		}
		if (touchEntities && s.world && (s.active || s.finished))
		{
			if (s.coffinBegun) CloseLid(*s.world, s);
			// 伸び縮み・傾き・縮小を元へ戻す。
			if (IsAlive(*s.world, s.player))
			{
				if (auto* tr = s.world->Get<ECS::TransformComponent>(s.player))
				{
					tr->transform.matrixMode = false; // 横たわった姿勢（行列）を外す
					tr->transform.scale = s.baseScale;
					tr->transform.rotation.z = s.baseRoll;
					tr->transform.MarkDirty();
					tr->dirty = true;
				}
			}
		}
		if (touchEntities && s.world) DestroyBannerEntities(*s.world, s);
		// 画面側の光の粒（紙吹雪・噴水）も止める。中断やリトライで降り続けないように。
		GoalCelebrationFx::Clear();
		s = Runtime{};
	}
}
