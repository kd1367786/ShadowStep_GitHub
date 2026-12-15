#include "Pch.h"
#include "sys_GoalCelebration.h"
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationCommon.h"
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationCamera.h"
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationBanner.h"
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationCoffin.h"
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationFx3D.h"
#include "Scr/Game/Stage/GoalCelebrationFx.h"

using namespace GoalCelebrationRuntime;
using namespace Fx3D;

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
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/NodeGraph/NodeGraphSignalRegistry.h"

// ゴール演出の節目のイベント。主役のプレイヤーの NodeGraph へ送る（Goal Celebration ノードを置くEntity）。
// 棺の開閉の音などは、これらの受信ノード（Audio.PlayCue など）が出す。
NODEGRAPH_DEFINE_SIGNAL_KEY(kGoalImpact, "Goal.Celebration.Impact", "ゴール演出: 触れた瞬間", "Goal Celebration", "ゴールに触れて演出が始まった瞬間。")
NODEGRAPH_DEFINE_SIGNAL_KEY(kGoalLanded, "Goal.Celebration.Landed", "ゴール演出: 着地", "Goal Celebration", "跳躍から着地した瞬間。")
NODEGRAPH_DEFINE_SIGNAL_KEY(kGoalFinale, "Goal.Celebration.Finale", "ゴール演出: 締め", "Goal Celebration", "決めポーズの締めのきらめきの瞬間。")
NODEGRAPH_DEFINE_SIGNAL_KEY(kGoalCoffinOpen, "Goal.Celebration.CoffinOpen", "ゴール演出: 棺が開く", "Goal Celebration", "棺のふたが開く瞬間。")
NODEGRAPH_DEFINE_SIGNAL_KEY(kGoalCoffinClosing, "Goal.Celebration.CoffinClosing", "ゴール演出: 棺が閉まる直前", "Goal Celebration", "ふたが閉じきる少し前（閉まる音を合わせるタイミング）。")
NODEGRAPH_DEFINE_SIGNAL_KEY(kGoalCoffinClosed, "Goal.Celebration.CoffinClosed", "ゴール演出: 棺が閉じた", "Goal Celebration", "ふたが閉じきった瞬間。")


// =====================================================================
// GoalCelebration
// =====================================================================
namespace GoalCelebration
{
	namespace
	{
		// 今のゲームカメラの位置（回り込みの始点）。取れなければプレイヤーの後ろ上。
		Vec3 ResolveGameCameraStart(const Runtime& s)
		{
			Vec3 camStart = s.p0 + Vec3(0.0f, s.chestOffset + 1.2f * s.bodyHeight, -3.5f * s.bodyHeight);
			if (const Camera* active = Camera::GetActiveCamera())
			{
				const auto& m = active->GetCameraMatrix();
				const Vec3 pos(m._41, m._42, m._43);
				if (std::isfinite(pos.x) && std::isfinite(pos.y) && std::isfinite(pos.z)) camStart = pos;
			}
			return camStart;
		}

		// ゴールモデルの回転付き箱 (OBB) とワールド AABB を、少しふくらませて覚える。
		void CaptureGoalBox(ECS::World& world, Runtime& s)
		{
			GoalObb obb{};
			if (!s.goal.IsValid() || !ResolveModelObb(world, s.goal, obb) || !ResolveModelBox(world, s.goal, s.goalMin, s.goalMax)) return;
			// モデル空間でも同じだけ（ワールドで 8cm）ふくらませる。
			const Vec3 axisScale(obb.halfWorld.x / (std::max)(0.5f * (obb.lmax.x - obb.lmin.x), 1.0e-4f),
				obb.halfWorld.y / (std::max)(0.5f * (obb.lmax.y - obb.lmin.y), 1.0e-4f),
				obb.halfWorld.z / (std::max)(0.5f * (obb.lmax.z - obb.lmin.z), 1.0e-4f));
			const Vec3 padL(0.08f / axisScale.x, 0.02f / axisScale.y, 0.08f / axisScale.z);
			s.goalBoxInv = obb.inv;
			s.goalLocalMin = obb.lmin - padL;
			s.goalLocalMax = obb.lmax + padL;
			// 少しふくらませ、カメラが表面すれすれを通らないようにする。
			const Vec3 pad(0.08f, 0.02f, 0.08f);
			s.goalMin -= pad;
			s.goalMax += pad;
			s.goalBoxValid = true;
		}

		// ゴール中心から着地側への水平方向。プレイヤーが来た側。
		// ゴールの真上・中に居る（ワープ等）時は、今のカメラ側へ降りる。
		Vec3 ResolveLandingSide(const Runtime& s, const Vec3& camStart)
		{
			Vec3 fromGoal = s.p0 - s.goalPos;
			fromGoal.y = 0.0f;
			const bool onGoal = s.goalBoxValid ? InsideGoalXZ(s, s.p0) : fromGoal.LengthSquared() < 0.25f;
			if (onGoal || fromGoal.LengthSquared() < 1.0e-4f)
			{
				fromGoal = camStart - s.goalPos;
				fromGoal.y = 0.0f;
			}
			if (fromGoal.LengthSquared() < 1.0e-4f) fromGoal = Vec3(0.0f, 0.0f, -1.0f);
			fromGoal.Normalize();
			return fromGoal;
		}

		// 着地点: ゴールの手前（来た側）を第一候補に、遠すぎる・高すぎる・低すぎる・壁の向こうなら
		// 少しずつ近く・横へずらして探す。見つからなければその場で跳ぶ。
		//
		// 地面は今の足元と同じくらいの高さだけを認める。高い塔の上のゴールで、床の端の外を
		// 着地点に選ぶと、ずっと下の地面まで飛び降りてしまい、途中でプレイヤーが画面から消える。
		// 下向きのレイは十分上から飛ばす。低い所から飛ばすと、坂や段の上の着地点では
		// 地面の中から始まって表面を素通りし、地面の下に着地してしまう（カメラごと潜って何も映らない）。
		// referenceFeetY: 着地点として認める地面の高さの基準（ふつうは今の足元）。
		// 見つからなければ outFound = false で、今の位置（s.p0）を返す。
		Vec3 ChooseLandingSpot(const Runtime& s, const Vec3& fromGoal, float landDistance, float referenceFeetY, bool& outFound)
		{
			outFound = true;
			const float H = s.bodyHeight;
			const float feetY = referenceFeetY;
			const auto groundAt = [&](const Vec3& at, float& outY)
			{
				float y = 0.0f;
				if (!FindGroundY(Vec3(at.x, feetY, at.z), 1.5f * H + 0.5f, 40.0f, y)) return false;
				if (y > feetY + 0.9f * H + 0.3f) return false; // 壁の上・屋根
				if (y < feetY - 1.2f * H - 0.5f) return false; // 段差の下・崖の下
				outY = y;
				return true;
			};
			// 跳んでいく途中に壁があるなら、すり抜けて向こうへ降りないよう使わない。
			const auto pathClear = [&](const Vec3& to)
			{
				const Vec3 from = s.p0 + Vec3(0.0f, s.feetOffset + 0.5f * H, 0.0f);
				const Vec3 end(to.x, from.y, to.z);
				if ((end - from).LengthSquared() < 1.0e-4f) return true;
				Physics::RaycastHit hit{};
				const Physics::CollisionGroup mask = Physics::CollisionGroup::Default | Physics::CollisionGroup::Static;
				const uint32_t types = CameraCollisionUtility::DefaultCameraCollisionTypeMask();
				return !(CameraCollisionUtility::RaycastSegment(from, end, s.playerCollider, mask, types, hit) && hit.hit);
			};
			// 向きごとの、棺の表面（回転を含む）までの距離。箱が無ければ既定の距離。
			const auto exitAlong = [&](const Vec3& dir)
			{
				if (!s.goalBoxValid) return landDistance;
				const Vec3 lo = Vec3::Transform(s.goalPos, s.goalBoxInv);
				const Vec3 ld = Vec3::TransformNormal(dir, s.goalBoxInv);
				return ExitDistanceXZ(lo, ld, s.goalLocalMin, s.goalLocalMax);
			};

			if (s.goal.IsValid())
			{
				// 向きごとに、棺の表面から gap だけ離れた所を試す。
				// 広く空けた所が無い狭い台の上では、gap を縮めて探し直す。
				static const float kAngles[] = { 0.0f, 0.6f, -0.6f, 1.2f, -1.2f, 1.9f, -1.9f, 2.5f, -2.5f, 3.14159f };
				static const float kGaps[] = { 1.0f, 0.6f, 0.35f };
				for (const float gap : kGaps)
				{
					for (const float angle : kAngles)
					{
						const float ca = std::cos(angle), sa = std::sin(angle);
						const Vec3 dir(fromGoal.x * ca + fromGoal.z * sa, 0.0f, -fromGoal.x * sa + fromGoal.z * ca);
						const float dist = (std::max)(landDistance, exitAlong(dir) + 0.35f * H + gap);
						const Vec3 at = s.goalPos + dir * dist;
						float groundY = 0.0f;
						if (InsideGoalXZ(s, at) || !pathClear(at)) continue;
						if (!groundAt(at, groundY)) continue;
						return Vec3(at.x, groundY - s.feetOffset, at.z);
					}
				}
			}
			if (s.goalBoxValid && InsideGoalXZ(s, s.p0))
			{
				// 棺の上に乗ったままでは、棺に入る所でも構図が作れない。来た側（今のカメラ側）の表面のすぐ外へ降りる。
				const Vec3 at = s.goalPos + fromGoal * (exitAlong(fromGoal) + 0.35f * H + 0.2f);
				float groundY = s.goalMin.y;
				if (!groundAt(at, groundY)) groundY = s.goalMin.y;
				return Vec3(at.x, groundY - s.feetOffset, at.z);
			}
			float groundY = 0.0f;
			if (groundAt(s.p0, groundY)) return Vec3(s.p0.x, groundY - s.feetOffset, s.p0.z);
			outFound = false;
			return s.p0;
		}

		// 空中でゴールに触れた時も、必ず地面へ降りる着地点を選ぶ。
		// 着地点の地面は「今の足元と同じくらいの高さ」だけを認めるため、跳んでいる最中に触れると
		// 足元（空中）を基準に探してどの地面も高さが合わず、今の位置（空中）が着地点になっていた。
		// その場で跳ぶ演出・決めポーズ・棺に入るまで、プレイヤーがずっと宙に浮いたままになっていた。
		//   1. 今の足元を基準に探す（地上で触れた時と同じ。近くの高台の上にも降りられる）
		//   2. 見つからなければ、真下の地面を基準に探し直す
		//   3. それでも無ければ、真下の地面へそのまま降りる
		Vec3 ChooseLandingSpotFromAir(const Runtime& s, const Vec3& fromGoal, float landDistance)
		{
			const float feetY = s.p0.y + s.feetOffset;
			bool found = false;
			const Vec3 fromFeet = ChooseLandingSpot(s, fromGoal, landDistance, feetY, found);
			if (found || !s.startAirborne) return fromFeet;

			float belowY = 0.0f;
			if (!FindGroundY(Vec3(s.p0.x, feetY, s.p0.z), 0.05f, 40.0f, belowY)) return fromFeet;
			const Vec3 fromBelow = ChooseLandingSpot(s, fromGoal, landDistance, belowY, found);
			if (found) return fromBelow;
			return Vec3(s.p0.x, belowY - s.feetOffset, s.p0.z);
		}

		// 回り込みの始点 (今のゲームカメラ) を、着地後の胸の位置からの方位・距離・高さで覚える。
		void CaptureCameraStart(Runtime& s, const Vec3& camStart)
		{
			const Vec3 v = camStart - s.chestEnd;
			s.az0 = std::atan2(v.x, v.z);
			// 今のカメラの距離から始める。下限を大きく取ると、壁際で寄っていたゲームカメラが
			// 始めの1フレームで背後の壁の中へ押し出され、壁の裏から映していた。
			s.r0 = std::clamp(std::sqrt(v.x * v.x + v.z * v.z), 0.6f * s.bodyHeight, 6.0f * s.bodyHeight);
			s.h0 = std::clamp(v.y, 0.0f, 3.0f * s.bodyHeight);

			s.camStartEye = camStart;
			s.camStartLook = s.p0 + Vec3(0.0f, s.lookOffset, 0.0f);
			if (const Camera* active = Camera::GetActiveCamera())
			{
				const auto& m = active->GetCameraMatrix();
				Vec3 fwd(m._31, m._32, m._33);
				if (std::isfinite(fwd.x) && fwd.LengthSquared() > 1.0e-6f)
				{
					fwd.Normalize();
					s.camStartLook = camStart + fwd * (std::max)((s.chestEnd - camStart).Length(), 1.0f);
				}
			}
		}

		// 決めポーズの構図: ゴールを背にしたプレイヤーの斜め前・少し上から。
		// 足元・胸・頭・喜びの小ジャンプの頂点がすべて見えて、「STAGE CLEAR」の帯より上に収まる位置と画角を選ぶ。
		void ChoosePoseShot(Runtime& s, const Vec3& fromGoal)
		{
			const float H = s.bodyHeight;
			const Vec3 pts[] = {
				s.landing + Vec3(0.0f, s.feetOffset + 0.15f * H, 0.0f), // 足元
				s.chestEnd,
				s.landing + Vec3(0.0f, s.feetOffset + 1.0f * H, 0.0f),  // 頭
				s.landing + Vec3(0.0f, s.feetOffset + 1.5f * H, 0.0f),  // 小ジャンプの頂点
			};
			for (int i = 0; i < 4; ++i) s.posePts[i] = pts[i];
			const bool needsGoalClear[] = { true, true, true, false };
			// 「ゴールを背にしたプレイヤー」の正面 = 棺の中心から着地点への向き（来た向きではなく、実際に降りた所で決める）。
			Vec3 goalToLanding = s.landing - s.goalPos;
			goalToLanding.y = 0.0f;
			if (goalToLanding.LengthSquared() < 1.0e-4f) goalToLanding = fromGoal;
			const float front = std::atan2(goalToLanding.x, goalToLanding.z);
			const float optionA = WrapPi(front + 0.5f);
			const float optionB = WrapPi(front - 0.5f);
			const float pref = std::fabs(WrapPi(optionA - s.az0)) < std::fabs(WrapPi(optionB - s.az0)) ? optionA : optionB;
			ChooseShot(s, pts, needsGoalClear, 4, pref, 10.0f, (std::max)(s.params.endDistance, 1.5f) * H,
				kPoseBandLo, kPoseBandHi, s.shotEye, s.shotLook, s.shotFov);
		}

		// 花火は終わりのカメラから見て、プレイヤーの奥の空に上げる。
		void SetupFireworksFrame(Runtime& s, const Vec3& camEnd)
		{
			Vec3 fwd = s.landing - camEnd;
			fwd.y = 0.0f;
			if (fwd.LengthSquared() < 1.0e-4f) fwd = Vec3(0.0f, 0.0f, 1.0f);
			fwd.Normalize();
			s.fwForward = fwd;
			// 画面の右（左手系: 上 × 奥 = 右）。
			s.fwRight = Vec3(fwd.z, 0.0f, -fwd.x);
		}

		void ActivateCelebrationCamera(ECS::World& world, Runtime& s)
		{
			if (!s.camera.IsValid()) return;
			auto* cam = world.Get<cmp_Camera>(s.camera);
			s.fovBase = std::clamp(cam->fovDeg, 20.0f, 100.0f);
			// 演出カメラはシーン上では無効で置かれている。有効にしないと描画候補に入らず、
			// Blend が目標を待ち続けてプレイヤーカメラのままになる（Camera.BlendTo ノードと同じ手順）。
			cam->SetCameraEnabled(true);
			// 最初の位置は今のゲームカメラと同じ場所。そこから Blend で滑らかに引き継ぐ。
			WriteWorldMatrix(world, *world.Get<ECS::TransformComponent>(s.camera), LookAtWorld(CameraEyeAt(s, 0.0f, 0.0f), s.chestEnd));
			CameraBlendRuntime::RequestBlendTo(s.camera, 0.55f, true, true);
		}
	}

	bool Start(ECS::World& world, ECS::Entity player, ECS::Entity goal, ECS::Entity camera, const Params& params)
	{
		auto* playerTr = IsAlive(world, player) ? world.Get<ECS::TransformComponent>(player) : nullptr;
		if (!playerTr) return false;

		// 同じ World で演出をやり直す時は、前の文字 Entity を消してから始める。
		ResetState(State().world == &world);
		Runtime& s = State();
		s.world = &world;
		s.sceneSerial = SceneManager::Instance().GetSceneChangeSerial();
		s.player = player;
		s.goal = IsAlive(world, goal) && world.Get<ECS::TransformComponent>(goal) ? goal : ECS::Entity{};
		s.camera = IsAlive(world, camera) && world.Get<ECS::TransformComponent>(camera) && world.Get<cmp_Camera>(camera)
			? camera : ECS::Entity{};
		s.params = params;
		s.params.durationSeconds = std::clamp(params.durationSeconds, 1.5f, 15.0f);
		s.params.coffinSeconds = std::clamp(params.coffinSeconds, 0.6f, 4.0f);

		s.p0 = playerTr->world.Translation();
		s.goalPos = s.goal.IsValid() ? world.Get<ECS::TransformComponent>(s.goal)->world.Translation() : s.p0;
		s.yawStart = playerTr->transform.rotation.y;
		s.baseScale = playerTr->transform.scale;
		s.baseRoll = playerTr->transform.rotation.z;
		ResolveBody(world, player, s.feetOffset, s.bodyHeight);
		s.chestOffset = s.feetOffset + 0.55f * s.bodyHeight;
		s.lookOffset = s.feetOffset + 0.62f * s.bodyHeight;

		const Vec3 camStart = ResolveGameCameraStart(s);
		CaptureGoalBox(world, s);
		const Vec3 fromGoal = ResolveLandingSide(s, camStart);
		s.playerCollider = CameraCollisionUtility::ResolveIgnoredColliderUser(world, player);
		if (const auto* playerState = world.Get<cmp_Player>(player)) s.startAirborne = !playerState->m_grounded;
		s.landing = ChooseLandingSpotFromAir(s, fromGoal, params.landDistance);

		Vec3 travel = s.landing - s.p0;
		travel.y = 0.0f;
		s.hopInPlace = travel.LengthSquared() < 0.35f * 0.35f;
		if (s.hopInPlace) { s.landing.x = s.p0.x; s.landing.z = s.p0.z; }
		s.yawTravel = s.hopInPlace ? s.yawStart : YawFacing(world, player, travel, s.yawStart);
		s.chestEnd = s.landing + Vec3(0.0f, s.chestOffset, 0.0f);

		// カメラ: 今のゲームカメラの位置から始め、ゴールを背にしたプレイヤーの斜め前へ回り込む。
		CaptureCameraStart(s, camStart);
		CollectDecorBoxes(world, s);
		ChoosePoseShot(s, fromGoal);
		const Vec3 camEnd = s.shotEye;
		s.yawEnd = YawFacing(world, player, camEnd - s.landing, s.yawTravel);
		s.holdPos = s.landing;
		s.holdYaw = s.yawEnd;
		s.holdScale = 1.0f;
		SetupFireworksFrame(s, camEnd);

		// クリア演出の後に棺桶へ入る。ふたのアニメーションはここで取り込んでおく（入る瞬間に読み込みで止まらないように）。
		s.coffinEnabled = params.enterCoffin && s.goalBoxValid && PrepareCoffinLid(world, s);
		ActivateCelebrationCamera(world, s);

		const StageProgress::Context context = StageProgress::ResolveCurrent();
		if (context.IsStage())
		{
			char buf[64];
			std::snprintf(buf, sizeof(buf), "WORLD %d  -  STAGE %d", context.worldIndex, context.stageIndex);
			s.subtitle = buf;
		}

		// 体の動き（跳躍・回転・棺に入る）はこの演出が全部つける。モデルのアニメーションは待機にしておく。
		// 以前は着地で "StageClear" を流していたが、ゴーストの StageClear は 1.8 秒後に体（Bip001）を
		// 約1.1m持ち上げて空へ昇るクリップで、決めポーズの途中で体が画面の上へ抜け、
		// ふたが閉まった後も棺の上に浮いたまま残っていた（棺に入らないように見えていた）。
		if (auto* renderer = world.Get<ECS::cmp_ModelRenderer>(player))
		{
			renderer->RequestPlayMotionCue("Idle");
		}

		// 触れた瞬間: 3D の結晶・閃光（本物の光）と、画面側の柔らかい光（後光・放射線・流れ星）を重ねる。
		const Vec3 impactChest = s.p0 + Vec3(0.0f, s.chestOffset, 0.0f);
		Fx3D::Impact(world, impactChest, s.bodyHeight);
		GoalCelebrationFx::RequestImpact(DirectX::XMFLOAT3(impactChest.x, impactChest.y, impactChest.z));
		GameFeelRuntime::AddTrauma(0.30f);
		NODEGRAPH_SIGNAL(world, s.player, kGoalImpact);
		EnsureFont(s);
		CreateBannerEntities(world, s);
		MeasureTitle(s);
		if (s.params.showBanner) LoadBannerTextures();

		s.active = true;
		Debug::Logger::Instance().Info("GoalCelebration", "Started (hopInPlace=%d, camera=%d, body=%.2fm feet=%.2f, r0=%.2f h0=%.2f sweep=%.0fdeg end=%.2fm/%.2fm clear=%d, goalBox=%d size=(%.2f,%.2f,%.2f), landing=(%.2f,%.2f,%.2f), coffin=%d)",
			s.hopInPlace ? 1 : 0, s.camera.IsValid() ? 1 : 0, s.bodyHeight, s.feetOffset, s.r0, s.h0,
			DirectX::XMConvertToDegrees(s.azEnd - s.az0), s.endDist, s.endEyeH, SeesLandedPlayer(s, camEnd) ? 1 : 0, s.goalBoxValid ? 1 : 0,
			s.goalMax.x - s.goalMin.x, s.goalMax.y - s.goalMin.y, s.goalMax.z - s.goalMin.z, s.landing.x, s.landing.y, s.landing.z,
			s.coffinEnabled ? 1 : 0);
		return true;
	}

	bool IsActive() { return State().active; }

	bool HoldsPlayerBody()
	{
		const Runtime& s = State();
		if (!s.coffinEnabled) return false;
		// 棺桶の場面に入ったフレームから体を預かる。
		// 以前は 0.4 秒前から浮遊を止めて沈ませていたため、決めポーズの最後に体がガクッと下がっていた。
		// 今は棺桶の場面が今の浮きの高さから始めるので（coffinStartLift）、前もって沈ませる必要はない。
		if (s.active) return s.coffinBegun;
		return s.finished;
	}

	float TotalSeconds()
	{
		const Runtime& s = State();
		return s.params.durationSeconds + CoffinSeconds(s);
	}

	void Stop() { ResetState(true); }
}

// =====================================================================
// 棺桶に入る区間
// =====================================================================
namespace
{
	// ---------------- 棺の中へ仰向けに横たわる ----------------
	// 棺の内側は浅い（ゴールの大きさ 0.5 で深さ約 0.5m）。立ったまま縮めて沈めると、足が底を、
	// 頭や角がふたを突き抜けていた。体を棺の長い向きへ寝かせ、内側に収まる大きさにしてから、
	// 口の真上から真下へ下ろす。横へ動くのは体が縁より上にある間だけなので、壁を通り抜けない。

	// Coffin.gltf の内側（モデル空間）。底の発光面（y 0.70）から縁（y 1.70）まで。少し内側へ寄せてある。
	constexpr float kCoffinInnerMin[3] = { -1.20f, 0.70f, -4.30f };
	constexpr float kCoffinInnerMax[3] = { 1.30f, 1.70f, 3.20f };

	// 区間の中の時刻（全体を 1 とした割合）。
	constexpr float kLidOpenTo = 0.16f;
	constexpr float kRiseFrom = 0.04f, kRiseTo = 0.28f;   // 着地点の真上へ浮く
	constexpr float kGlideTo = 0.50f;                      // 棺の口の真上へ
	constexpr float kLieFrom = 0.46f, kLieTo = 0.66f;      // 寝そべりながら棺に収まる大きさへ
	constexpr float kDropTo = 0.80f;                       // 真下へ下りて横たわる
	constexpr float kCloseFrom = 0.79f, kCloseTo = 0.89f;  // ふたが閉まる
	constexpr float kCloseBounce = 0.05f;
	constexpr float kCoffinCloseSeLeadSeconds = 0.08f;
	constexpr float kCameraMoveTo = 0.30f;

	Math::Quaternion YawQuat(float yaw)
	{
		return Math::Quaternion::CreateFromRotationMatrix(Math::Matrix::CreateRotationY(yaw));
	}

	// 体の中心 center・回転 q・倍率 k から、プレイヤーのワールド行列を作る（モデルの境界の中心が center に来る）。
	Math::Matrix BodyPoseMatrix(const Runtime& s, const Math::Quaternion& q, float k, const Vec3& center)
	{
		const float scale = s.bodyScale * k;
		const Math::Matrix sr = Math::Matrix::CreateScale(scale) * Math::Matrix::CreateFromQuaternion(q);
		const Vec3 offset = Vec3::Transform(s.bodyCenterL, sr);
		return sr * Math::Matrix::CreateTranslation(center - offset);
	}

	// その姿勢の体のいちばん低い点（中心からの下向きの距離）。
	float BodyLowestBelowCenter(const Runtime& s, const Math::Quaternion& q, float k)
	{
		const Math::Matrix r = Math::Matrix::CreateFromQuaternion(q);
		const float scale = s.bodyScale * k;
		float lowest = 0.0f;
		for (int i = 0; i < 8; ++i)
		{
			const Vec3 corner((i & 1) ? s.bodyHalfL.x : -s.bodyHalfL.x, (i & 2) ? s.bodyHalfL.y : -s.bodyHalfL.y, (i & 4) ? s.bodyHalfL.z : -s.bodyHalfL.z);
			lowest = (std::min)(lowest, Vec3::TransformNormal(corner, r).y * scale);
		}
		return -lowest;
	}

	Vec3 GoalLocalToWorld(const Runtime& s, float x, float y, float z) { return Vec3::Transform(Vec3(x, y, z), s.goalWorld); }

	// 棺の内側 (ゴールのモデル空間の箱) と、そこから求めたワールドでの寸法。
	struct CoffinInterior
	{
		float inMin[3]{};
		float inMax[3]{};
		float midX = 0.0f;
		float midZ = 0.0f;
		Vec3 floorCenter{};
		Vec3 rimCenter{};
		float width = 0.0f;
		float depth = 0.0f;
		float length = 0.0f;
		Vec3 lengthDir{ 0.0f, 0.0f, 1.0f }; // 棺の頭の向き（+Z、水平）

		// 内側の上面 (口) の四隅。
		void RimCorners(const Runtime& s, Vec3 (&out)[4]) const
		{
			out[0] = GoalLocalToWorld(s, inMin[0], inMax[1], inMin[2]);
			out[1] = GoalLocalToWorld(s, inMax[0], inMax[1], inMin[2]);
			out[2] = GoalLocalToWorld(s, inMin[0], inMax[1], inMax[2]);
			out[3] = GoalLocalToWorld(s, inMax[0], inMax[1], inMax[2]);
		}
	};

	CoffinInterior ResolveCoffinInterior(ECS::World& world, Runtime& s)
	{
		CoffinInterior in;
		for (int i = 0; i < 3; ++i)
		{
			in.inMin[i] = kCoffinInnerMin[i];
			in.inMax[i] = kCoffinInnerMax[i];
		}
		if (const auto* goalTr = world.Get<ECS::TransformComponent>(s.goal))
		{
			s.goalWorld = goalTr->world;
			const auto* renderer = world.Get<ECS::cmp_ModelRenderer>(s.goal);
			const auto data = renderer ? renderer->GetModelDataShared() : nullptr;
			if (data && data->HasBounds())
			{
				// Coffin.gltf 以外（大きさが違う）なら、境界から割合で決める。
				const DirectX::XMFLOAT3 c = data->GetBoundsCenter();
				const DirectX::XMFLOAT3 h = data->GetBoundsExtents();
				const bool isCoffin = std::fabs(h.x - 1.64f) < 0.3f && std::fabs(h.z - 4.4f) < 0.6f;
				if (!isCoffin)
				{
					const float lo[3] = { c.x - h.x, c.y - h.y, c.z - h.z };
					const float sz[3] = { 2.0f * h.x, 2.0f * h.y, 2.0f * h.z };
					in.inMin[0] = lo[0] + 0.12f * sz[0]; in.inMax[0] = lo[0] + 0.88f * sz[0];
					in.inMin[1] = lo[1] + 0.40f * sz[1]; in.inMax[1] = lo[1] + 0.80f * sz[1];
					in.inMin[2] = lo[2] + 0.10f * sz[2]; in.inMax[2] = lo[2] + 0.90f * sz[2];
				}
			}
		}
		s.innerMinL = Vec3(in.inMin[0], in.inMin[1], in.inMin[2]);
		s.innerMaxL = Vec3(in.inMax[0], in.inMax[1], in.inMax[2]);
		in.midX = 0.5f * (in.inMin[0] + in.inMax[0]);
		in.midZ = 0.5f * (in.inMin[2] + in.inMax[2]);
		in.floorCenter = GoalLocalToWorld(s, in.midX, in.inMin[1], in.midZ);
		in.rimCenter = GoalLocalToWorld(s, in.midX, in.inMax[1], in.midZ);
		const float axisX = Vec3::TransformNormal(Vec3(1.0f, 0.0f, 0.0f), s.goalWorld).Length();
		const float axisY = Vec3::TransformNormal(Vec3(0.0f, 1.0f, 0.0f), s.goalWorld).Length();
		const float axisZ = Vec3::TransformNormal(Vec3(0.0f, 0.0f, 1.0f), s.goalWorld).Length();
		in.width = (in.inMax[0] - in.inMin[0]) * axisX;
		in.depth = (in.inMax[1] - in.inMin[1]) * axisY;
		in.length = (in.inMax[2] - in.inMin[2]) * axisZ;
		Vec3 lengthDir = Vec3::TransformNormal(Vec3(0.0f, 0.0f, 1.0f), s.goalWorld);
		lengthDir.y = 0.0f;
		if (lengthDir.LengthSquared() < 1.0e-6f) lengthDir = Vec3(0.0f, 0.0f, 1.0f);
		lengthDir.Normalize();
		in.lengthDir = lengthDir;
		return in;
	}

	// 体の大きさ（モデル空間の境界）。角や体の揺れのぶん、少し大きめに見ておく。
	void ResolveCoffinBodyBounds(ECS::World& world, Runtime& s)
	{
		s.bodyScale = (std::max)(s.baseScale.y, 0.01f);
		const auto* renderer = world.Get<ECS::cmp_ModelRenderer>(s.player);
		const auto data = renderer ? renderer->GetModelDataShared() : nullptr;
		if (data && data->HasBounds())
		{
			const DirectX::XMFLOAT3 c = data->GetBoundsCenter();
			const DirectX::XMFLOAT3 h = data->GetBoundsExtents();
			s.bodyCenterL = Vec3(c.x, c.y, c.z);
			s.bodyHalfL = Vec3(h.x * 1.08f, h.y * 1.08f, h.z * 1.08f);
		}
		if (s.bodyHalfL.y < 1.0e-3f) s.bodyHalfL = Vec3(0.3f, 0.5f * s.bodyHeight, 0.3f);
	}

	// 立った向き・棺の口を向く向き・寝た向きと、棺に収まる大きさ・横たわる位置。
	void ResolveCoffinPoses(ECS::World& world, Runtime& s, const CoffinInterior& in)
	{
		s.qUpright = YawQuat(s.holdYaw);
		s.qFace = YawQuat(YawFacing(world, s.player, in.rimCenter - s.holdPos, s.holdYaw));

		// 寝た向き: 体の上（モデルの +Y）を棺の頭の向きへ、顔（モデルの前）を空へ向ける。
		float yawOffset = 0.0f;
		if (const auto* p = world.Get<cmp_Player>(s.player)) yawOffset = DirectX::XMConvertToRadians(p->m_modelForwardYawOffsetDeg);
		// YawFacing は「atan2(d.x, d.z) + π + オフセット」なので、モデルの前は回転前の -Z をオフセットぶん戻した向き。
		const Vec3 faceL = Vec3::TransformNormal(Vec3(0.0f, 0.0f, -1.0f), Math::Matrix::CreateRotationY(-yawOffset));
		const Vec3 upL(0.0f, 1.0f, 0.0f);
		const Vec3 sideL = upL.Cross(faceL);
		const Vec3 upW = in.lengthDir;
		const Vec3 faceW(0.0f, 1.0f, 0.0f);
		const Vec3 sideW = upW.Cross(faceW);
		// 行ベクトルの規約: world = local * M。local の基底 (upL, faceL, sideL) を (upW, faceW, sideW) へ移す。
		const Math::Matrix from(upL.x, upL.y, upL.z, 0.0f, faceL.x, faceL.y, faceL.z, 0.0f, sideL.x, sideL.y, sideL.z, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f);
		const Math::Matrix to(upW.x, upW.y, upW.z, 0.0f, faceW.x, faceW.y, faceW.z, 0.0f, sideW.x, sideW.y, sideW.z, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f);
		s.qLie = Math::Quaternion::CreateFromRotationMatrix(from.Transpose() * to);
		s.qLie.Normalize();

		// 棺に収まる大きさ: 厚み（顔の向き）・幅（横）・長さ（体の上下）をそれぞれ内側に収める。
		const float thick = std::fabs(faceL.x) * s.bodyHalfL.x + std::fabs(faceL.z) * s.bodyHalfL.z;
		const float wide = std::fabs(sideL.x) * s.bodyHalfL.x + std::fabs(sideL.z) * s.bodyHalfL.z;
		const float tall = s.bodyHalfL.y;
		float k = 1.0f;
		k = (std::min)(k, in.depth * 0.78f / (2.0f * thick * s.bodyScale));
		k = (std::min)(k, in.width * 0.85f / (2.0f * wide * s.bodyScale));
		k = (std::min)(k, in.length * 0.85f / (2.0f * tall * s.bodyScale));
		s.lieScale = std::clamp(k, 0.2f, 1.0f);
		// 横たわった時の体の中心: 底から体の厚みの半分 + 少しだけ上。
		s.restCenter = in.floorCenter + Vec3(0.0f, thick * s.bodyScale * s.lieScale + 0.03f, 0.0f);
	}

	// 通り道: 今の位置 → 真上へ浮く → 棺の口の真上へ。
	void ResolveCoffinPath(Runtime& s, const CoffinInterior& in)
	{
		const float H = s.bodyHeight;
		s.startCenter = s.holdPos + Vec3::Transform(s.bodyCenterL, Math::Matrix::CreateScale(s.bodyScale) * Math::Matrix::CreateFromQuaternion(s.qUpright))
			+ s.coffinStartLift;
		// 立った体の足が縁より上に出る高さ。寝そべる途中の姿勢でも縁に掛からないよう、両方の低い方を見る。
		const float clearance = (std::max)(BodyLowestBelowCenter(s, s.qFace, 1.0f), BodyLowestBelowCenter(s, s.qLie, 1.0f)) + 0.12f;
		const float hoverY = (std::max)(s.startCenter.y + 0.15f * H, in.rimCenter.y + clearance);
		s.riseCenter = Vec3(s.startCenter.x, hoverY, s.startCenter.z);
		s.hoverCenter = Vec3(s.restCenter.x, hoverY, s.restCenter.z);
	}

	// カメラ: 開いた口・浮いた体・横たわった体がすべて見える、見下ろす構図。
	void ChooseCoffinCamera(ECS::World& world, Runtime& s, const CoffinInterior& in)
	{
		Vec3 rim[4];
		in.RimCorners(s, rim);
		const Vec3 hoverTop = s.hoverCenter + Vec3(0.0f, s.bodyHalfL.y * s.bodyScale, 0.0f);
		const Vec3 riseTop = s.riseCenter + Vec3(0.0f, s.bodyHalfL.y * s.bodyScale, 0.0f);
		const Vec3 pts[] = { rim[0], rim[1], rim[2], rim[3], hoverTop, riseTop, s.restCenter };
		const bool needsGoalClear[] = { false, false, false, false, false, false, false };
		const Vec3 from = (s.lastEyeValid ? s.lastEye : s.holdPos) - in.rimCenter;
		const float prefAz = (from.x * from.x + from.z * from.z) > 1.0e-4f ? std::atan2(from.x, from.z) : 0.0f;
		ChooseShot(s, pts, needsGoalClear, 7, prefAz, 55.0f, (std::max)(in.length * 0.95f, 2.2f * s.bodyHeight),
			kCoffinBandLo, kCoffinBandHi, s.coffinShotEye, s.coffinShotLook, s.coffinShotFov);

		s.coffinEyeFrom = s.lastEyeValid ? s.lastEye : s.coffinShotEye;
		s.coffinLookFrom = s.lastEyeValid ? s.lastLook : s.coffinShotLook;
		s.coffinFovFrom = s.fovBase;
		if (IsAlive(world, s.camera))
		{
			if (const auto* cam = world.Get<cmp_Camera>(s.camera)) s.coffinFovFrom = cam->fovDeg;
		}
	}

	// ふたはカメラの反対側の長辺を蝶番にして開く。開いたふたが奥の壁になり、口の中がカメラから見える。
	// 奥に立ったふたの上端まで画面に収まるよう、構図の画角を合わせ直す。
	void ChooseCoffinLidSide(Runtime& s, const CoffinInterior& in)
	{
		const Vec3 eyeLocal = Vec3::Transform(s.coffinShotEye, s.goalWorld.Invert());
		// +X 側にカメラ → -X 側が蝶番（LidOpen_NX）。
		const bool hingeNegX = eyeLocal.x > in.midX;
		s.lidClip = hingeNegX ? s.lidClipNX : s.lidClipPX;

		const float hingeX = hingeNegX ? in.inMin[0] : in.inMax[0];
		const float lidRise = (in.inMax[0] - in.inMin[0]) + 0.3f; // ふたの幅ぶん立ち上がる（モデル空間）
		Vec3 rim[4];
		in.RimCorners(s, rim);
		const Vec3 pts[] = {
			rim[0], rim[1], rim[2], rim[3],
			GoalLocalToWorld(s, hingeX, in.inMax[1] + lidRise, in.inMin[2]),
			GoalLocalToWorld(s, hingeX, in.inMax[1] + lidRise, in.inMax[2]),
			s.riseCenter, s.restCenter };
		Vec3 centroid{};
		for (int i = 0; i < 8; ++i)
		{
			s.coffinPts[i] = pts[i];
			centroid += pts[i];
		}
		centroid /= 8.0f;
		s.coffinShotFov = FitShot(s.coffinShotEye, centroid, pts, 8, kCoffinBandLo, kCoffinBandHi, s.coffinShotLook);
	}

	// 区間の始めに一度だけ: 棺の内側、体の大きさ、寝かせる向き、通り道、カメラの構図、ふたを開く側を決める。
	void BeginCoffinPhase(ECS::World& world, Runtime& s)
	{
		s.coffinBegun = true;
		s.lidClosed = false;

		const CoffinInterior in = ResolveCoffinInterior(world, s);
		// 光の演出（ふたが開く・閉まる）用。
		s.coffinTopY = in.rimCenter.y;
		s.coffinGroundY = s.goalMin.y + 0.02f;
		s.coffinCenter = in.rimCenter;
		s.coffinRadius = 0.5f * in.length;

		ResolveCoffinBodyBounds(world, s);
		ResolveCoffinPoses(world, s, in);
		// 今見えている浮きの分だけ上から始める。この後 sys_MovementFeel は同じフレームで浮きを外すので、
		// 見た目の高さは途切れずにつながる。
		s.coffinStartLift = Vec3::Zero;
		if (const auto* renderer = world.Get<ECS::cmp_ModelRenderer>(s.player))
		{
			if (renderer->m_runtimeVisualPoseActive)
			{
				const Math::Matrix& visual = renderer->m_runtimeVisualPose;
				const Vec3 lift(visual._41, visual._42, visual._43);
				if (std::isfinite(lift.x) && std::isfinite(lift.y) && std::isfinite(lift.z) && lift.Length() < 2.0f) s.coffinStartLift = lift;
			}
		}
		ResolveCoffinPath(s, in);
		ChooseCoffinCamera(world, s, in);
		ChooseCoffinLidSide(s, in);
	}

	// 動いている間、一定間隔で小さな光の玉を置いていく（その場で縮んで消える）。
	void LeavePearl(ECS::World& world, Runtime& s, const Vec3& at, float step, float size)
	{
		s.trailTimer -= step;
		if (s.trailTimer > 0.0f) return;
		s.trailTimer = 0.045f;
		Fx3D::Pearl(world, at, Fx3D::kViolet, size, 0.45f);
	}

	void UpdateCoffinPhase(ECS::World& world, Runtime& s, float c, float step)
	{
		if (!s.coffinBegun) BeginCoffinPhase(world, s);
		const float total = (std::max)(CoffinSeconds(s), 0.3f);
		const float f = c / total; // 区間の中の割合
		const float H = s.bodyHeight;
		const Vec3 top = s.coffinCenter;
		const Vec3 ground(s.coffinCenter.x, s.coffinGroundY, s.coffinCenter.z);

		// ---- ふた: 跳ね上がって開き、体が横たわったら勢いよく閉まって一度跳ね返る ----
		if (f < kCloseTo + kCloseBounce)
		{
			float open = EaseOutCubic(f / kLidOpenTo);
			if (f > kLidOpenTo)
			{
				const float v = (f - kLidOpenTo) * total;
				open = 1.0f - 0.08f * std::exp(-9.0f * v) * std::fabs(std::sin(16.0f * v));
			}
			if (f >= kCloseFrom && f < kCloseTo)
			{
				const float u = Sat((f - kCloseFrom) / (kCloseTo - kCloseFrom));
				open = 1.0f - u * u; // だんだん速く（最後に「バタン」）
			}
			else if (f >= kCloseTo)
			{
				open = 0.06f * std::sin(kPi * (f - kCloseTo) / kCloseBounce); // 閉まった反動で一度浮く
			}
			SetLidOpen(world, s, open);
		}
		else
		{
			CloseLid(world, s);
		}

		// 開いている間は、口から光の筋と紫の魂（光の玉）が立ちのぼる。
		if (f >= 0.03f && f < kCloseFrom)
		{
			Fx3D::CoffinRise(world, top, s.coffinRadius, H, step, s.coffinStreakTimer, s.coffinSoulTimer);
		}
		if (!s.coffinOpenFx && f >= 0.03f)
		{
			s.coffinOpenFx = true;
			Fx3D::CoffinOpen(world, top, s.coffinRadius, H, (kCloseTo - 0.03f) * total);
			GameFeelRuntime::AddTrauma(0.10f);
			// ふたが跳ね上がって開く「ギィ」。
			NODEGRAPH_SIGNAL(world, s.player, kGoalCoffinOpen);
		}
		// 閉まる音は打撃が鳴り始めて約0.08秒で最大になるので、ふたが閉じきる瞬間（kCloseTo）に合うよう少し先に鳴らす。
		if (!s.coffinCloseSe && f >= kCloseTo - kCoffinCloseSeLeadSeconds / total)
		{
			s.coffinCloseSe = true;
			NODEGRAPH_SIGNAL(world, s.player, kGoalCoffinClosing);
		}
		if (!s.coffinCloseFx && f >= kCloseTo)
		{
			s.coffinCloseFx = true;
			Fx3D::CoffinClose(world, top, ground, s.coffinRadius, H);
			// 閉まった瞬間、画面側でも白金に弾けさせ、着地の輪を地面に重ねる。
			const Vec3 burstAt = top + Vec3(0.0f, 0.35f * H, 0.0f);
			GoalCelebrationFx::RequestImpact(DirectX::XMFLOAT3(burstAt.x, burstAt.y, burstAt.z));
			GoalCelebrationFx::RequestLanding(DirectX::XMFLOAT3(ground.x, ground.y, ground.z),
				DirectX::XMFLOAT3(burstAt.x, burstAt.y, burstAt.z));
			GameFeelRuntime::AddTrauma(0.32f);
			NODEGRAPH_SIGNAL(world, s.player, kGoalCoffinClosed);
		}

		// ---- プレイヤー: ふわりと浮いて棺の方を向く → 口の真上へ → 寝そべりながら小さくなる → 真下へ横たわる ----
		if (auto* tr = world.Get<ECS::TransformComponent>(s.player))
		{
			Vec3 center = s.startCenter;
			Math::Quaternion q = s.qUpright;
			float k = 1.0f;
			bool moving = false;
			if (f < kRiseFrom)
			{
				center = s.startCenter;
			}
			else if (f < kRiseTo)
			{
				const float u = Smoother((f - kRiseFrom) / (kRiseTo - kRiseFrom));
				center = Vec3::Lerp(s.startCenter, s.riseCenter, u);
				q = Math::Quaternion::Slerp(s.qUpright, s.qFace, u);
				moving = true;
			}
			else if (f < kGlideTo)
			{
				const float u = EaseInOutSine((f - kRiseTo) / (kGlideTo - kRiseTo));
				center = Vec3::Lerp(s.riseCenter, s.hoverCenter, u);
				center.y += 0.12f * H * std::sin(kPi * u); // ゆるい弧
				q = s.qFace;
				moving = true;
			}
			else
			{
				center = s.hoverCenter;
				q = s.qFace;
			}
			if (f >= kLieFrom)
			{
				const float u = Smoother((f - kLieFrom) / (kLieTo - kLieFrom));
				q = Math::Quaternion::Slerp(s.qFace, s.qLie, u);
				k = Lerp(1.0f, s.lieScale, u);
			}
			if (f >= kLieTo)
			{
				const float u = Smoother((f - kLieTo) / (kDropTo - kLieTo));
				center = Vec3::Lerp(s.hoverCenter, s.restCenter, u);
				moving = u < 1.0f;
			}
			// 浮いている間は、ゆっくり上下に揺れる（幽霊らしく）。下りる前に止める。
			const float bobFade = 1.0f - SmoothStep((f - kLieFrom) / 0.1f);
			center.y += 0.035f * H * std::sin(c * 5.0f) * bobFade;
			q.Normalize();

			const Math::Matrix pose = BodyPoseMatrix(s, q, k, center);
			WriteWorldMatrix(world, *tr, pose);
			s.holdMatrix = pose;
			s.holdMatrixValid = true;
			if (moving) LeavePearl(world, s, center, step, 0.045f * H * k);
			if (auto* player = world.Get<cmp_Player>(s.player)) player->m_verticalVelocity = 0.0f;
		}

		// ---- カメラ: 選んだ見下ろす構図へ回り込むように移り、閉まった瞬間に一瞬寄る ----
		if (IsAlive(world, s.camera))
		{
			auto* camTr = world.Get<ECS::TransformComponent>(s.camera);
			auto* cam = world.Get<cmp_Camera>(s.camera);
			if (camTr && cam)
			{
				const float u = Smoother(f / kCameraMoveTo);
				Vec3 eye = OrbitLerp(s.coffinEyeFrom, s.coffinShotEye, s.coffinShotLook, u);
				Vec3 centroid{};
				for (const Vec3& p : s.coffinPts) centroid += p;
				centroid /= 8.0f;
				// 浮いて棺へ向かう体にも、カメラがめり込まないようにする。
				if (const auto* playerTr = world.Get<ECS::TransformComponent>(s.player))
				{
					const Vec3 feet = playerTr->world.Translation() + Vec3(0.0f, s.feetOffset, 0.0f);
					eye = KeepEyeAwayFromBody(s, feet, eye, s.coffinShotEye - centroid);
				}
				eye = ClampEyeToClear(s, centroid, KeepEyeOutOfGoal(s, eye));
				Vec3 fitLook = s.coffinShotLook;
				const float fitFov = FitShot(eye, centroid, s.coffinPts, 8, kCoffinBandLo, kCoffinBandHi, fitLook);
				const Vec3 look = Vec3::Lerp(s.coffinLookFrom, fitLook, u);
				WriteWorldMatrix(world, *camTr, LookAtWorld(eye, look));
				s.lastEye = eye;
				s.lastLook = look;
				s.lastEyeValid = true;
				const float slam = f >= kCloseTo ? std::exp(-(f - kCloseTo) * total * 9.0f) : 0.0f;
				cam->fovDeg = std::clamp(Lerp(s.coffinFovFrom, fitFov, u) - 4.0f * slam, 25.0f, 100.0f);
			}
		}
	}
}

// =====================================================================
// sys_GoalCelebration
// =====================================================================
namespace
{
	// 演出が終わった後も、シーンが切り替わるまで最後の姿勢（決めポーズ、または棺桶の中）に留め、カメラで映し続ける。
	void HoldFinalCelebrationPose(ECS::World& world, Runtime& s)
	{
		if (auto* tr = world.Get<ECS::TransformComponent>(s.player))
		{
			if (s.holdMatrixValid) WriteWorldMatrix(world, *tr, s.holdMatrix);
			else WritePlayerPose(world, s, *tr, s.holdPos, s.holdYaw, s.holdScale);
			if (auto* player = world.Get<cmp_Player>(s.player)) player->m_verticalVelocity = 0.0f;
		}
		if (s.coffinBegun) CloseLid(world, s);
		if (s.lastEyeValid && IsAlive(world, s.camera))
		{
			if (auto* camTr = world.Get<ECS::TransformComponent>(s.camera))
				WriteWorldMatrix(world, *camTr, LookAtWorld(s.lastEye, s.lastLook));
		}
	}

	struct CelebrationPose
	{
		Vec3 pos{};
		float yaw = 0.0f;
		float squash = 0.0f;
		float roll = 0.0f;
	};

	// 着地後: 喜びの小ジャンプを 2 回（左右に 1 回転ずつ）→ 体を揺らして決めポーズ。
	void ApplyJoyBounces(ECS::World& world, Runtime& s, CelebrationPose& pose)
	{
		const float H = s.bodyHeight;
		pose.pos = s.landing;
		pose.yaw = LerpAngle(s.yawTravel, s.yawEnd, SmoothStep((s.t - kHopEnd) / 0.3f));
		pose.squash = LandSpring(s.t - kHopEnd, 0.30f);
		bool bouncing = false;
		for (int b = 0; b < Runtime::kJoyBounces; ++b)
		{
			const float start = kJoyStart[b];
			if (start + kJoyDuration > s.params.durationSeconds - 0.35f) continue; // 短い演出では省く
			const float local = s.t - start;
			if (local < -0.12f) continue;
			if (local < 0.0f)
			{
				pose.squash += -0.18f * SmoothStep((local + 0.12f) / 0.12f); // 屈む
				bouncing = true;
			}
			else if (local < kJoyDuration)
			{
				const float u = local / kJoyDuration;
				pose.pos.y += kJoyHeight[b] * H * 4.0f * u * (1.0f - u);
				pose.yaw = s.yawEnd + kJoySpinDir[b] * kTwoPi * Smoother(u);
				pose.squash = u < 0.12f ? Lerp(-0.18f, 0.2f, u / 0.12f) : 0.2f * (1.0f - SmoothStep((u - 0.12f) / 0.4f));
				pose.roll = kJoySpinDir[b] * 0.18f * std::sin(kPi * u);
				bouncing = true;
			}
			else
			{
				pose.squash += LandSpring(local - kJoyDuration, 0.24f);
				if (!s.joyLanded[b])
				{
					s.joyLanded[b] = true;
					Fx3D::JoyBounce(world, s.landing + Vec3(0.0f, s.feetOffset, 0.0f), H);
					GameFeelRuntime::AddTrauma(0.10f);
				}
			}
		}
		// 跳んでいない間は、嬉しそうに体を左右へ揺らす。
		if (!bouncing)
		{
			const float wiggleIn = SmoothStep((s.t - kHopEnd - 0.25f) / 0.3f);
			pose.roll += 0.08f * wiggleIn * std::sin(s.t * 9.0f);
			pose.squash += 0.025f * wiggleIn * std::sin(s.t * 18.0f);
		}
	}

	// プレイヤー: 溜め → くるっと 1 回転しながら跳ぶ → 着地でつぶれて弾む → 喜びの小ジャンプ → 決めポーズ。
	// TransformComponent は参照で受け取らない。ApplyJoyBounces の光の欠片が新しい Entity を作ると
	// ECS の TransformComponent の配列（std::vector）が再確保され、先に取った参照が解放済みのメモリを指して落ちていた。
	// 姿勢を決め終わってから（Entity を作り終えてから）取り直して書く。
	void UpdateCelebrationPlayer(ECS::World& world, Runtime& s, float step)
	{
		const float H = s.bodyHeight;
		// 空中で触れた時は溜め（屈む）を飛ばす。宙で縮こまって止まって見えるため、すぐ跳び始める。
		const float hopStart = s.startAirborne ? 0.0f : kHopStart;
		const float hop = Sat((s.t - hopStart) / (kHopEnd - hopStart));
		CelebrationPose pose{};
		pose.pos = s.p0;
		pose.yaw = s.yawStart;
		if (s.t < hopStart)
		{
			// 溜め: 縮こまる。
			pose.squash = -0.22f * SmoothStep(s.t / kHopStart);
		}
		else if (s.t < kHopEnd)
		{
			const float arc = (s.hopInPlace ? 0.65f : 1.0f) * s.params.hopHeight * H;
			pose.pos = Vec3::Lerp(s.p0, s.landing, EaseInOutSine(hop));
			pose.pos.y = Lerp(s.p0.y, s.landing.y, hop) + 4.0f * arc * hop * (1.0f - hop);
			const float face = LerpAngle(s.yawStart, s.yawTravel, SmoothStep((s.t - hopStart) / 0.12f));
			pose.yaw = face + kTwoPi * Smoother(hop / 0.85f); // 空中で 1 回転
			// 踏み切りで一気に伸び、頂点で丸く戻り、着地の直前に少し伸びる。
			// 空中から始める時は溜めで縮んでいないので、縮んだ形から始めない（1フレーム目に急に縮んで見える）。
			const float takeoffSquash = s.startAirborne ? 0.0f : -0.22f;
			pose.squash = hop < 0.1f ? Lerp(takeoffSquash, 0.24f, hop / 0.1f) : 0.24f * (1.0f - SmoothStep((hop - 0.1f) / 0.4f));
			pose.squash += 0.08f * SmoothStep((hop - 0.75f) / 0.25f);
			pose.roll = 0.22f * std::sin(kPi * hop);
		}
		else
		{
			ApplyJoyBounces(world, s, pose);
		}
		if (auto* tr = world.Get<ECS::TransformComponent>(s.player))
		{
			WritePlayerPose(world, s, *tr, pose.pos, pose.yaw, 1.0f, SquashScale(pose.squash), pose.roll);
		}

		// 演出の間は重力を持ち越さない。
		if (auto* player = world.Get<cmp_Player>(s.player)) player->m_verticalVelocity = 0.0f;
		if (s.t >= hopStart && hop < 1.0f && !s.hopInPlace)
		{
			const Vec3 chest = pose.pos + Vec3(0.0f, s.chestOffset, 0.0f);
			LeavePearl(world, s, chest, step, 0.05f * s.bodyHeight);
			// 画面側でも細かいきらめきを残し、跳んだ軌跡を光の帯に見せる。
			GoalCelebrationFx::RequestTrail(DirectX::XMFLOAT3(chest.x, chest.y, chest.z));
		}

		if (s.landed || s.t < kHopEnd) return;
		s.landed = true;
		const Vec3 landFeet = s.landing + Vec3(0.0f, s.feetOffset, 0.0f);
		Fx3D::Landing(world, landFeet, s.bodyHeight);
		GoalCelebrationFx::RequestLanding(DirectX::XMFLOAT3(landFeet.x, landFeet.y, landFeet.z),
			DirectX::XMFLOAT3(s.chestEnd.x, s.chestEnd.y, s.chestEnd.z));
		GameFeelRuntime::AddTrauma(0.28f);
		// 画面全体を白く飛ばすと、せっかくの着地の絵が見えなくなる。ごく薄く、縁だけを光らせる。
		GameFeelRuntime::Flash(DirectX::XMFLOAT3(1.0f, 0.85f, 0.55f), 0.12f, 0.35f);
		GameFeelRuntime::EdgePulse(DirectX::XMFLOAT3(1.0f, 0.80f, 0.40f), 0.20f, 1.0f);
		NODEGRAPH_SIGNAL(world, s.player, kGoalLanded);
	}

	// 着地後の光の玉と、奥の空に上がる花火。
	void UpdateLandedEffects(ECS::World& world, Runtime& s, float T)
	{
		// 決めポーズの間、体のまわりを光の玉が静かに回る（棺桶に入る前に消える）。
		if (!s.haloStarted)
		{
			s.haloStarted = true;
			Fx3D::Halo(world, s.player, s.bodyHeight, s.feetOffset, (std::max)(T - s.t - 0.15f, 0.5f));
		}

		const float H = s.bodyHeight;
		const Vec3 feet = s.landing + Vec3(0.0f, s.feetOffset, 0.0f);
		// 着地の少し後、ゴールから空へ光の柱が立ちのぼる（3D）。決めポーズの背景になる。
		if (!s.pillarDone && s.t >= kHopEnd + 0.12f)
		{
			s.pillarDone = true;
			Vec3 goalGround = s.goalPos;
			if (s.goalBoxValid) goalGround.y = s.goalMax.y;
			Fx3D::Pillar(world, goalGround, H, (std::max)(T - s.t, 0.8f));
		}

		// 決めポーズの間: 画面側で紙吹雪と光の噴水を降らせ、3D の結晶がまわりで瞬く。
		// 棺桶の場面・終わりの構図の前には止め、締めのきらめきで区切る。
		const float showerEnd = T - 0.45f;
		const bool wantShower = s.t < showerEnd;
		if (wantShower != s.showerOn)
		{
			s.showerOn = wantShower;
			GoalCelebrationFx::SetShower(wantShower, DirectX::XMFLOAT3(feet.x, feet.y, feet.z));
		}
		if (wantShower)
		{
			Fx3D::Twinkle(world, s.chestEnd, H, ElapsedSeconds(), s.sparkleTimer);
		}
		if (!s.finaleFx && s.t >= showerEnd)
		{
			s.finaleFx = true;
			GoalCelebrationFx::RequestFinale(DirectX::XMFLOAT3(feet.x, feet.y, feet.z));
			Fx3D::Finale(world, feet, H);
			NODEGRAPH_SIGNAL(world, s.player, kGoalFinale);
		}

		for (int i = 0; i < Runtime::kFireworks; ++i)
		{
			if (s.fireworkDone[i] || s.t < kFireworkTime[i] || kFireworkTime[i] > T - 0.15f) continue;
			s.fireworkDone[i] = true;
			const Vec3 at = s.landing + s.fwForward * ((2.6f + 0.9f * static_cast<float>(i % 2)) * H)
				+ s.fwRight * (kFireworkSide[i] * H) + Vec3(0.0f, kFireworkHeight[i] * H, 0.0f);
			Fx3D::Firework(world, at, i % Fx3D::kTintCount, H);
		}
	}

	// カメラ: ゲームカメラの位置から、選んだ構図へ回り込むように移り、あとはほんの少しずつ寄る。
	void UpdateCelebrationCamera(ECS::World& world, Runtime& s, float T)
	{
		if (!IsAlive(world, s.camera)) return;
		auto* camTr = world.Get<ECS::TransformComponent>(s.camera);
		auto* cam = world.Get<cmp_Camera>(s.camera);
		if (!camTr || !cam) return;

		// ゲームカメラが体のそばにあった時（壁際で寄っていた等）は、早めに引いてドアップの時間を短くする。
		const float startDist = (s.camStartEye - s.chestEnd).Length();
		const float farStart = SmoothStep((startDist - 1.0f * s.bodyHeight) / (1.2f * s.bodyHeight));
		const float kMoveSeconds = Lerp(0.80f, 1.15f, farStart);
		// 近い時は出だしから動く（Smoother は出だしが遅く、体の前に止まって見える）。
		const float x = Sat(s.t / kMoveSeconds);
		const float u = Lerp(SmoothStep(x) * 0.5f + EaseOutCubic(x) * 0.5f, Smoother(x), farStart);
		Vec3 eye = OrbitLerp(s.camStartEye, s.shotEye, s.shotLook, u);
		const float drift = SmoothStep((s.t - kMoveSeconds) / (std::max)(T - kMoveSeconds, 0.1f));
		eye = s.shotLook + (eye - s.shotLook) * (1.0f - 0.06f * drift);
		Vec3 centroid{};
		for (const Vec3& p : s.posePts) centroid += p;
		centroid /= 4.0f;
		// 跳んでいる途中の体に、カメラがめり込まないようにする（今のプレイヤーの位置で調べる）。
		if (const auto* playerTr = world.Get<ECS::TransformComponent>(s.player))
		{
			const Vec3 feet = playerTr->world.Translation() + Vec3(0.0f, s.feetOffset, 0.0f);
			eye = KeepEyeAwayFromBody(s, feet, eye, s.shotEye - s.landing);
		}
		eye = KeepEyeAwayFromBody(s, s.landing + Vec3(0.0f, s.feetOffset, 0.0f), eye, s.shotEye - s.landing);
		// 壁との当たりは体の中心から調べる。見る点（shotLook）は画角合わせで地面近くに下がることがあり、
		// そこから球を飛ばすと始めから地面に当たって、カメラが体のすぐ前に貼りついたままになっていた。
		eye = ClampEyeToClear(s, centroid, KeepEyeOutOfGoal(s, eye));
		// 実際のカメラの位置から、体（足元〜跳躍の頂点）が帯より上に収まる見る点と画角を求め直す。
		// 狭い場所で壁に押し戻されて近づいても、画角が広がるので見切れない。
		Vec3 fitLook = s.shotLook;
		const float fitFov = FitShot(eye, centroid, s.posePts, 4, kPoseBandLo, kPoseBandHi, fitLook);
		const Vec3 look = Vec3::Lerp(s.camStartLook, fitLook, u);
		WriteWorldMatrix(world, *camTr, LookAtWorld(eye, look));
		s.lastEye = eye;
		s.lastLook = look;
		s.lastEyeValid = true;

		// 触れた瞬間だけ一瞬寄る（FOV パンチ）。
		// 始めからカメラが体のそばにあった時は寄らない（ドアップが余計に強くなる）。
		const float punch = (s.t < 0.10f ? (s.t / 0.10f) : std::exp(-(s.t - 0.10f) * 5.0f)) * farStart;
		cam->fovDeg = std::clamp(Lerp(s.fovBase, fitFov, u) - 6.0f * punch * (1.0f - u), 25.0f, 100.0f);
	}
}

namespace
{
	// ゴール演出で初めて使うもの（棺のふたのアニメーション gltf と、棺の効果音）を、
	// ステージが始まる前（ロード画面の裏）に読んでおく。ビルド直後の初回はゴールに触った瞬間に
	// gltf の取り込みと wav の読み込みが走り、一瞬固まっていた。
	struct GoalAssetPrewarm
	{
		ECS::World* world = nullptr;
		uint64_t sceneSerial = 0;
		bool done = false;
		bool soundsLoaded = false;
		int frames = 0;
	};
	GoalAssetPrewarm g_goalAssetPrewarm;

	// モデルの読み込みを待つのはこのフレーム数まで（それ以上は諦めて、従来どおりゴール時に取り込む）。
	constexpr int kGoalPrewarmMaxFrames = 600;

	void PrewarmGoalAssets(ECS::World& world)
	{
		if (world.IsInitializationPass()) return;
		bool running = false;
		try { running = EditorRuntimeState::ShouldRunGameSimulation(); }
		catch (...) { running = false; }
		if (!running) return;

		GoalAssetPrewarm& p = g_goalAssetPrewarm;
		const uint64_t serial = SceneManager::Instance().GetSceneChangeSerial();
		if (p.world != &world || p.sceneSerial != serial)
		{
			const bool soundsLoaded = p.soundsLoaded;
			p = GoalAssetPrewarm{};
			p.world = &world;
			p.sceneSerial = serial;
			p.soundsLoaded = soundsLoaded; // 音は Scene をまたいで残るので1回でよい
		}
		if (p.done) return;

		bool hasGoal = false;
		bool pending = false;
		world.View<ECS::cmp_Goal>([&](ECS::Entity goal, ECS::cmp_Goal&)
			{
				hasGoal = true;
				if (GoalCelebrationRuntime::PrewarmCoffinLid(world, goal) == GoalCelebrationRuntime::CoffinLidPrewarm::NotReady)
					pending = true;
			});

		// 棺の音はプレイヤーの cmp_SoundEmitter の Cue なので、読み込みは sys_SoundEmitter が受け持つ。
		p.soundsLoaded = true;

		++p.frames;
		if (!pending || p.frames >= kGoalPrewarmMaxFrames)
		{
			p.done = true;
			return;
		}
		// シーン切り替え中（ロード画面の裏）だけ、準備が済むまで幕を開けさせない。
		if (SceneManager::Instance().IsSwitching())
			SceneManager::Instance().HoldCurrentScenePresentation(&world, 0.3f);
	}
}

void ECS::sys_GoalCelebration::Update(ECS::World& world, float dt)
{
	(void)dt;
	PrewarmGoalAssets(world);
	Runtime& s = State();
	if (!s.active && !s.finished) return;
	if (s.world != &world) return;

	// シーンが変わったら、古い World の Entity には触らずに片付ける。
	if (s.sceneSerial != SceneManager::Instance().GetSceneChangeSerial() || !IsAlive(world, s.player))
	{
		ResetState(false);
		return;
	}
	if (!s.active)
	{
		HoldFinalCelebrationPose(world, s);
		return;
	}

	EnsureFont(s);
	MeasureTitle(s);
	const float step = ElapsedSeconds();
	s.t += step;
	const float T = s.params.durationSeconds;
	const bool inCoffin = s.coffinEnabled && s.t >= T;

	if (!inCoffin)
	{
		if (world.Get<ECS::TransformComponent>(s.player)) UpdateCelebrationPlayer(world, s, step);
	}
	if (s.landed) UpdateLandedEffects(world, s, T);
	// 棺桶: ふたが開き、プレイヤーが入って、ふたが閉まる。
	if (inCoffin) UpdateCoffinPhase(world, s, s.t - T, step);
	else UpdateCelebrationCamera(world, s, T);

	if (s.t >= T + CoffinSeconds(s))
	{
		// 最後の構図で止め、文字はシーンが切り替わるまで残す（直後のフェードに重ねて消えるように）。
		// 棺桶に入った時は文字は消えていて、閉じた棺桶を映したまま遷移する。
		if (s.coffinBegun) CloseLid(world, s);
		s.active = false;
		s.finished = true;
	}

	UpdateBannerEntities(world, s);

	// ゲーム時間が止まっている間は sys_RenderString2D の Update（文字のアトラス準備）が走らない。
	// 新しく作った文字 Entity がアトラスに載らず描かれなくなるので、その間はここで代わりに準備する。
	const GamePauseState::TimeFlowMode timeMode = GamePauseState::GetTimeFlowMode();
	const bool renderStringSkipped = GamePauseState::IsStopPaused() ||
		timeMode == GamePauseState::TimeFlowMode::Paused || timeMode == GamePauseState::TimeFlowMode::Rewind;
	if (s.bannerCreated && renderStringSkipped && !world.IsInitializationPass())
		ECS::sys_RenderString2D::PrepareStringRenderResources(world);
}

void ECS::sys_GoalCelebration::DrawSprite2D(ECS::World& world)
{
	if (!BannerDrawable(world)) return;
	DrawBannerForeground(State());
}

void ECS::sys_GoalCelebrationBackdrop::DrawSprite2D(ECS::World& world)
{
	if (!BannerDrawable(world)) return;
	DrawBannerBackdrop(State());
}

namespace HRGen_sys_GoalCelebration
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_GoalCelebration);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<sys_GoalCelebration>();
	}

	static void InstallBackdrop(ECS::World& world)
	{
		world.AddSystem<sys_GoalCelebrationBackdrop>();
	}


	static void Cmd_Rebuild(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		if (host.RebuildScenePipelines) host.RebuildScenePipelines(scene);
		if (host.Log)
		{
			const std::string message = HotReload::MakeCommandLabel(kTypeKey, ": rebuild requested");
			host.Log(message.c_str());
		}
	}
}

void Register_sys_GoalCelebration(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		// NodeGraph（Update）より後で動かし、同じフレームに Start された演出をすぐ進める。
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_GoalCelebration, 30500, &HRGen_sys_GoalCelebration::InstallFeature);
		// 帯は文字（sys_RenderString2D = 509）より先に描く。
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_GoalCelebrationBackdrop, 508, &HRGen_sys_GoalCelebration::InstallBackdrop) && registered;
	}

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_GoalCelebration, &HRGen_sys_GoalCelebration::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_GoalCelebration::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_GoalCelebration::kTypeKey);
		host.Log(message.c_str());
	}
}
