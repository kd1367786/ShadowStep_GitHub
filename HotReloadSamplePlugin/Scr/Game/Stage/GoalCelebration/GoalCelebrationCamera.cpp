#include "Pch.h"
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationCamera.h"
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
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationBanner.h"
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationCoffin.h"
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationFx3D.h"

namespace GoalCelebrationRuntime
{
	void ResolveBody(ECS::World& world, ECS::Entity player, float& outFeetOffset, float& outHeight)
	{
		float capsuleTotal = 1.8f;
		float capsuleFeet = 0.0f;
		if (const auto* p = world.Get<cmp_Player>(player))
		{
			capsuleTotal = std::clamp(p->m_capsuleHeight + 2.0f * p->m_capsuleRadius, 0.3f, 5.0f);
			capsuleFeet = p->m_useFootPositionAsOrigin ? 0.0f : -(p->m_capsuleRadius + p->m_capsuleHeight * 0.5f);
		}
		outFeetOffset = capsuleFeet;
		outHeight = capsuleTotal;

		const auto* tr = world.Get<ECS::TransformComponent>(player);
		const auto* renderer = world.Get<ECS::cmp_ModelRenderer>(player);
		if (!tr || !renderer) return;
		const auto data = renderer->GetModelDataShared();
		if (!data || !data->HasBounds()) return;

		const float originY = tr->world.Translation().y;
		const DirectX::XMFLOAT3 c = data->GetBoundsCenter();
		const DirectX::XMFLOAT3 h = data->GetBoundsExtents();
		float minY = FLT_MAX, maxY = -FLT_MAX;
		for (int i = 0; i < 8; ++i)
		{
			const Vec3 corner(c.x + ((i & 1) ? h.x : -h.x), c.y + ((i & 2) ? h.y : -h.y), c.z + ((i & 4) ? h.z : -h.z));
			const float y = Vec3::Transform(corner, tr->world).y;
			minY = (std::min)(minY, y);
			maxY = (std::max)(maxY, y);
		}
		if (!std::isfinite(minY) || !std::isfinite(maxY)) return;
		const float visualHeight = maxY - minY;
		const float visualFeet = minY - originY;
		const bool plausible =
			visualHeight > 0.3f * capsuleTotal && visualHeight < 2.5f * capsuleTotal &&
			std::fabs(visualFeet - capsuleFeet) < 0.5f * capsuleTotal;
		if (plausible) outHeight = visualHeight;
	}
	bool ResolveModelBox(ECS::World& world, ECS::Entity e, Vec3& outMin, Vec3& outMax)
	{
		const auto* tr = world.Get<ECS::TransformComponent>(e);
		const auto* renderer = world.Get<ECS::cmp_ModelRenderer>(e);
		if (!tr || !renderer) return false;
		const auto data = renderer->GetModelDataShared();
		if (!data || !data->HasBounds()) return false;
		const DirectX::XMFLOAT3 c = data->GetBoundsCenter();
		const DirectX::XMFLOAT3 h = data->GetBoundsExtents();
		outMin = Vec3(FLT_MAX, FLT_MAX, FLT_MAX);
		outMax = Vec3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
		for (int i = 0; i < 8; ++i)
		{
			const Vec3 corner(c.x + ((i & 1) ? h.x : -h.x), c.y + ((i & 2) ? h.y : -h.y), c.z + ((i & 4) ? h.z : -h.z));
			const Vec3 w = Vec3::Transform(corner, tr->world);
			outMin = Vec3((std::min)(outMin.x, w.x), (std::min)(outMin.y, w.y), (std::min)(outMin.z, w.z));
			outMax = Vec3((std::max)(outMax.x, w.x), (std::max)(outMax.y, w.y), (std::max)(outMax.z, w.z));
		}
		return std::isfinite(outMin.x) && std::isfinite(outMax.x) && outMax.x > outMin.x && outMax.z > outMin.z;
	}
	bool ResolveModelObb(ECS::World& world, ECS::Entity e, GoalObb& out)
	{
		const auto* tr = world.Get<ECS::TransformComponent>(e);
		const auto* renderer = world.Get<ECS::cmp_ModelRenderer>(e);
		if (!tr || !renderer) return false;
		const auto data = renderer->GetModelDataShared();
		if (!data || !data->HasBounds()) return false;
		const DirectX::XMFLOAT3 c = data->GetBoundsCenter();
		const DirectX::XMFLOAT3 h = data->GetBoundsExtents();
		out.world = tr->world;
		out.inv = tr->world.Invert();
		out.lmin = Vec3(c.x - h.x, c.y - h.y, c.z - h.z);
		out.lmax = Vec3(c.x + h.x, c.y + h.y, c.z + h.z);
		const float ax = Vec3(tr->world._11, tr->world._12, tr->world._13).Length();
		const float ay = Vec3(tr->world._21, tr->world._22, tr->world._23).Length();
		const float az = Vec3(tr->world._31, tr->world._32, tr->world._33).Length();
		out.halfWorld = Vec3(h.x * ax, h.y * ay, h.z * az);
		out.baseCenter = Vec3::Transform(Vec3(c.x, c.y - h.y, c.z), tr->world);
		out.yaw = std::atan2(tr->world._31, tr->world._33);
		return std::isfinite(out.halfWorld.x) && out.halfWorld.x > 0.0f && out.halfWorld.z > 0.0f;
	}
	float ExitDistanceXZ(const Vec3& origin, const Vec3& dir, const Vec3& bmin, const Vec3& bmax)
	{
		const bool inside = origin.x > bmin.x && origin.x < bmax.x && origin.z > bmin.z && origin.z < bmax.z;
		if (!inside) return 0.0f;
		float t = FLT_MAX;
		if (dir.x > 1.0e-4f) t = (std::min)(t, (bmax.x - origin.x) / dir.x);
		if (dir.x < -1.0e-4f) t = (std::min)(t, (bmin.x - origin.x) / dir.x);
		if (dir.z > 1.0e-4f) t = (std::min)(t, (bmax.z - origin.z) / dir.z);
		if (dir.z < -1.0e-4f) t = (std::min)(t, (bmin.z - origin.z) / dir.z);
		return t == FLT_MAX ? 0.0f : t;
	}
	namespace
	{

	// 線分 a→b が箱を通るか（スラブ法）。
	bool SegmentHitsBox(const Vec3& a, const Vec3& b, const Vec3& bmin, const Vec3& bmax)
	{
		float t0 = 0.0f, t1 = 1.0f;
		const float o[3] = { a.x, a.y, a.z };
		const float d[3] = { b.x - a.x, b.y - a.y, b.z - a.z };
		const float lo[3] = { bmin.x, bmin.y, bmin.z };
		const float hi[3] = { bmax.x, bmax.y, bmax.z };
		for (int i = 0; i < 3; ++i)
		{
			if (std::fabs(d[i]) < 1.0e-6f)
			{
				if (o[i] < lo[i] || o[i] > hi[i]) return false;
				continue;
			}
			float ta = (lo[i] - o[i]) / d[i];
			float tb = (hi[i] - o[i]) / d[i];
			if (ta > tb) std::swap(ta, tb);
			t0 = (std::max)(t0, ta);
			t1 = (std::min)(t1, tb);
			if (t0 > t1) return false;
		}
		return true;
	}
	}

	bool FindGroundY(const Vec3& at, float up, float down, float& outY)
	{
		using namespace Physics;
		const DirectX::XMFLOAT3 from{ at.x, at.y + up, at.z };
		const DirectX::XMFLOAT3 to{ at.x, at.y - down, at.z };
		RaycastHit hit{};
		const CollisionGroup groupMask = CollisionGroup::Default | CollisionGroup::Static;
		// 足場は Ground だけとは限らない（塔の上の床・段などは Default / Bump のことがある）。
		const uint32_t typeMask = ToTypeMask(CollisionType::Ground) | ToTypeMask(CollisionType::Default) | ToTypeMask(CollisionType::Bump);
		if (!PhysicsWorld::Instance().Raycast(from, to, hit, groupMask, typeMask) || !hit.hit) return false;
		if (!std::isfinite(hit.point.y)) return false;
		outY = hit.point.y;
		return true;
	}
	namespace
	{

	Vec3 OrbitEye(const Runtime& s, float azEnd, float endDist, float endEyeH, float u)
	{
		const float az = Lerp(s.az0, azEnd, u);
		const float r = Lerp(s.r0, endDist, u);
		const float h = Lerp(s.h0, endEyeH, SmoothStep(u));
		return s.chestEnd + Vec3(std::sin(az) * r, h, std::cos(az) * r);
	}
	}

	Vec3 CameraEyeAt(const Runtime& s, float u, float t)
	{
		const float H = s.bodyHeight;
		// 触れた瞬間だけ一歩寄る（FOV パンチと合わせて衝撃を強調する）。
		const float punch = t < 0.10f ? (t / 0.10f) : std::exp(-(t - 0.10f) * 5.0f);
		const float az = Lerp(s.az0, s.azEnd, u);
		const float r = Lerp(s.r0, s.endDist, u) - 0.25f * H * punch;
		const float h = Lerp(s.h0, s.endEyeH, SmoothStep(u));
		Vec3 eye = s.chestEnd + Vec3(std::sin(az) * r, h, std::cos(az) * r);

		// 手持ちカメラのような、ごく小さい揺らぎ。止まった絵にならないようにする。
		const float sway = (0.35f + 0.65f * u) * H * 0.025f;
		eye += Vec3(std::sin(t * 1.3f), std::sin(t * 1.9f + 0.7f) * 0.7f, std::cos(t * 1.1f) * 0.8f) * sway;
		return eye;
	}
	namespace
	{

	// ---------------- 視線（プレイヤーが隠れないか） ----------------
	// target から eye まで、地形・壁・床（ステージの当たり判定）に遮られていないか。
	// 体の中（target）から外のカメラへ向けて飛ばすので、プレイヤー自身の当たり判定は無視する。
	// 遮られた時は outFraction に target から何割の所で当たったかを返す。
	// 視線とカメラの当たり判定に使う球の半径（m）。カメラのニアクリップより少し大きくする。
	constexpr float kSightRadius = 0.15f;
	constexpr float kEyeRadius = 0.22f;

	bool SightClear(const Runtime& s, const Vec3& eye, const Vec3& target, float* outFraction = nullptr)
	{
		if (outFraction) *outFraction = 1.0f;
		if ((eye - target).LengthSquared() < 1.0e-4f) return true;
		Physics::RaycastHit hit{};
		const Physics::CollisionGroup mask = Physics::CollisionGroup::Default | Physics::CollisionGroup::Static;
		const uint32_t types = CameraCollisionUtility::DefaultCameraCollisionTypeMask();
		// 細いレイだと、カメラが壁の表面すれすれ（ニアクリップで壁の中が映る位置）でも「見える」になる。
		// カメラの大きさぶんの球で確かめる。
		if (!CameraCollisionUtility::SphereCastSegment(target, eye, kSightRadius, s.playerCollider, mask, types, hit) || !hit.hit) return true;
		if (outFraction) *outFraction = std::clamp(hit.fraction, 0.0f, 1.0f);
		return false;
	}

	// 動く壁・動く床・出入りする足場・成長する木など、演出の間も形や位置が変わる物か（親もたどる）。
	bool IsMovingObstacle(ECS::World& world, ECS::Entity e)
	{
		for (int depth = 0; depth < 16 && IsAlive(world, e); ++depth)
		{
			if (world.Get<cmp_MovingWall>(e) || world.Get<cmp_OffsetMover>(e) || world.Get<cmp_TimePhasePlatform>(e) ||
				world.Get<ECS::cmp_TreeGrowth>(e))
				return true;
			if (const auto* collider = world.Get<ECS::cmp_Collider>(e))
			{
				if (collider->bodyMode == ECS::ColliderBodyMode::Kinematic || collider->bodyMode == ECS::ColliderBodyMode::Dynamic) return true;
			}
			const auto* tr = world.Get<ECS::TransformComponent>(e);
			if (!tr || !tr->hasParent || !tr->parent.IsValid() || tr->parent == e) break;
			e = tr->parent;
		}
		return false;
	}
	}

	Vec3 ClampEyeToClear(const Runtime& s, const Vec3& look, const Vec3& eye)
	{
		Vec3 d = eye - look;
		const float len = d.Length();
		if (!std::isfinite(len) || len < 1.0e-3f) return eye;
		d /= len;
		const Physics::CollisionGroup mask = Physics::CollisionGroup::Default | Physics::CollisionGroup::Static;
		const uint32_t types = CameraCollisionUtility::DefaultCameraCollisionTypeMask();
		auto* physics = s.world ? s.world->GetSystem<ECS::sys_PhysicsCollider>() : nullptr;
		void* ignored = s.playerCollider;
		float traveled = 0.0f; // look から、いま調べ始める点までの距離
		for (int attempt = 0; attempt < 8; ++attempt)
		{
			const Vec3 from = look + d * traveled;
			Physics::RaycastHit hit{};
			if (!CameraCollisionUtility::SphereCastSegment(from, eye, kEyeRadius, ignored, mask, types, hit) || !hit.hit) return eye;
			const float hitDistance = traveled + (len - traveled) * std::clamp(hit.fraction, 0.0f, 1.0f);
			const ECS::Entity hitEntity = physics ? physics->DecodeOwnedEntity(hit.user) : ECS::Entity{};
			const bool skip = hitEntity.IsValid() && s.world &&
				(hitEntity == s.player || IsMovingObstacle(*s.world, hitEntity));
			if (!skip)
			{
				const float safe = (std::max)(hitDistance - 0.05f, 0.25f);
				return look + d * safe;
			}
			// 動く物の少し先から調べ直す（その物自体は無視する）。
			ignored = hit.user;
			traveled = hitDistance + 0.02f;
			if (traveled >= len) return eye;
		}
		return eye;
	}
	namespace
	{

	// look を中心に上下 halfExtent（m）が画面に収まる縦の画角（度）。
	// 壁際でカメラを寄せるしかない時に、画角を広げてプレイヤーの頭や足が切れないようにする。
	// 上下の黒帯と「STAGE CLEAR」の帯のぶん、余白を多めに取る。
	float FitFovDeg(const Runtime& s, const Vec3& eye, const Vec3& look, float halfExtent)
	{
		(void)s;
		const float dist = (std::max)((look - eye).Length(), 0.05f);
		constexpr float kMargin = 1.45f;
		return DirectX::XMConvertToDegrees(2.0f * std::atan(halfExtent * kMargin / dist));
	}
	}

	bool InsideGoalXZ(const Runtime& s, const Vec3& p)
	{
		if (!s.goalBoxValid) return false;
		const Vec3 l = Vec3::Transform(p, s.goalBoxInv);
		return l.x > s.goalLocalMin.x && l.x < s.goalLocalMax.x && l.z > s.goalLocalMin.z && l.z < s.goalLocalMax.z;
	}
	namespace
	{

	// カメラが棺の箱（少しふくらませた）の中にあるか。棺の当たり判定は Trigger なので物理のレイでは見えない。
	bool EyeInsideGoal(const Runtime& s, const Vec3& eye)
	{
		if (!s.goalBoxValid) return false;
		const Vec3 l = Vec3::Transform(eye, s.goalBoxInv);
		const Vec3 pad(0.6f, 0.6f, 0.6f); // モデル空間（ゴールの大きさ 0.5 で約 0.3m）
		return l.x > s.goalLocalMin.x - pad.x && l.x < s.goalLocalMax.x + pad.x &&
			l.y > s.goalLocalMin.y - pad.y && l.y < s.goalLocalMax.y + pad.y &&
			l.z > s.goalLocalMin.z - pad.z && l.z < s.goalLocalMax.z + pad.z;
	}
	}

	Vec3 KeepEyeOutOfGoal(const Runtime& s, Vec3 eye)
	{
		if (EyeInsideGoal(s, eye)) eye.y = (std::max)(eye.y, s.goalMax.y + 0.35f);
		return eye;
	}
	namespace
	{

	// 細いレイで、eye から点が見えるか（地面すれすれの足元を見るため。球だと地面に当たって常に「見えない」になる）。
	bool PointVisible(const Runtime& s, const Vec3& eye, const Vec3& target, bool goalBlocks)
	{
		if (goalBlocks && s.goalBoxValid &&
			SegmentHitsBox(Vec3::Transform(eye, s.goalBoxInv), Vec3::Transform(target, s.goalBoxInv), s.goalLocalMin, s.goalLocalMax)) return false;
		for (const auto& box : s.decorBoxes)
		{
			if (SegmentHitsBox(eye, target, box.first, box.second)) return false;
		}
		Physics::RaycastHit hit{};
		const Physics::CollisionGroup mask = Physics::CollisionGroup::Default | Physics::CollisionGroup::Static;
		const uint32_t types = CameraCollisionUtility::DefaultCameraCollisionTypeMask();
		return !(CameraCollisionUtility::RaycastSegment(target, eye, s.playerCollider, mask, types, hit) && hit.hit);
	}
	}

	void CollectDecorBoxes(ECS::World& world, Runtime& s)
	{
		s.decorBoxes.clear();
		const Vec3 center = s.landing;
		world.View<ECS::cmp_ModelRenderer, ECS::TransformComponent>(
			[&](ECS::Entity e, ECS::cmp_ModelRenderer& renderer, ECS::TransformComponent&)
			{
				if (!renderer.enabled || e == s.player || e == s.goal) return;
				if (renderer.path.find("GoalFx") != std::string::npos) return;
				if (world.Get<ECS::cmp_Collider>(e)) return; // 当たり判定がある物は物理のレイで見える
				Vec3 bmin, bmax;
				if (!ResolveModelBox(world, e, bmin, bmax)) return;
				const Vec3 size = bmax - bmin;
				if (size.x > 8.0f || size.z > 8.0f || size.y > 12.0f) return; // 地面・遠景
				if (size.x < 0.15f && size.y < 0.15f && size.z < 0.15f) return; // 小石・草
				const Vec3 c = (bmin + bmax) * 0.5f;
				if ((c - center).Length() > 9.0f) return;
				// 着地点を含む箱（足元の床など）は除く。
				if (center.x > bmin.x && center.x < bmax.x && center.z > bmin.z && center.z < bmax.z) return;
				s.decorBoxes.emplace_back(bmin, bmax);
			});

		// まとめて描く木・岩（cmp_ModelBatchRenderer）も、1本ずつの箱にする。
		world.View<ECS::cmp_ModelBatchRenderer, ECS::TransformComponent>(
			[&](ECS::Entity, ECS::cmp_ModelBatchRenderer& renderer, ECS::TransformComponent& tr)
			{
				if (!renderer.enabled) return;
				const auto data = renderer.GetModelDataShared();
				if (!data || !data->HasBounds()) return;
				const DirectX::XMFLOAT3 c = data->GetBoundsCenter();
				const DirectX::XMFLOAT3 h = data->GetBoundsExtents();
				const auto& locals = renderer.EnsureLocalWorlds();
				const size_t count = (std::min)(locals.size(), static_cast<size_t>(4096));
				for (size_t i = 0; i < count; ++i)
				{
					const Math::Matrix m = Math::Matrix(locals[i]) * tr.world;
					const Vec3 wc = Vec3::Transform(Vec3(c.x, c.y, c.z), m);
					if ((wc - center).Length() > 9.0f) continue;
					Vec3 bmin(FLT_MAX, FLT_MAX, FLT_MAX), bmax(-FLT_MAX, -FLT_MAX, -FLT_MAX);
					for (int k = 0; k < 8; ++k)
					{
						const Vec3 w = Vec3::Transform(Vec3(c.x + ((k & 1) ? h.x : -h.x), c.y + ((k & 2) ? h.y : -h.y), c.z + ((k & 4) ? h.z : -h.z)), m);
						bmin = Vec3::Min(bmin, w);
						bmax = Vec3::Max(bmax, w);
					}
					const Vec3 size = bmax - bmin;
					if (size.x > 8.0f || size.z > 8.0f || size.y > 14.0f) continue;
					if (size.y < 0.3f) continue; // 草・小石
					if (center.x > bmin.x && center.x < bmax.x && center.z > bmin.z && center.z < bmax.z) continue;
					s.decorBoxes.emplace_back(bmin, bmax);
				}
			});
	}
	namespace
	{

	// ゴールの箱も含めて、eye から target が見えるか。
	bool CanSee(const Runtime& s, const Vec3& eye, const Vec3& target)
	{
		if (s.goalBoxValid && SegmentHitsBox(Vec3::Transform(eye, s.goalBoxInv), Vec3::Transform(target, s.goalBoxInv), s.goalLocalMin, s.goalLocalMax)) return false;
		return SightClear(s, eye, target);
	}
	}

	bool SeesLandedPlayer(const Runtime& s, const Vec3& eye)
	{
		const Vec3 head = s.landing + Vec3(0.0f, s.feetOffset + 0.92f * s.bodyHeight, 0.0f);
		// 足元も見えること。胸と頭だけで選ぶと、棺の側面が手前に来て下半身が隠れる構図になっていた。
		const Vec3 feet = s.landing + Vec3(0.0f, s.feetOffset + 0.12f * s.bodyHeight, 0.0f);
		return CanSee(s, eye, s.chestEnd) && CanSee(s, eye, head) && CanSee(s, eye, feet);
	}
	namespace
	{

	// 終わりの構図を決める。
	// 既定の向き（ゴールを背にしたプレイヤーの斜め前）から少しずつ角度をずらして、
	// 「終わりの位置からプレイヤーが見え、回り込みの途中も遮られにくい」向きを選ぶ。
	// 狭い場所で見つからなければ、距離を詰めてカメラを上げた構図でもう一度探す。
	void PlanFinalShot(Runtime& s, float preferredDelta, float minSweep)
	{
		const float H = s.bodyHeight;
		const float baseDist = s.params.endDistance * H;
		const float baseEyeH = s.params.endEyeHeight * H;
		s.endDist = baseDist;
		s.endEyeH = baseEyeH;
		s.azEnd = s.az0 + preferredDelta;

		struct Framing { float distScale; float eyeRaise; };
		static const Framing kFramings[] = { { 1.0f, 0.0f }, { 0.80f, 0.35f }, { 0.65f, 0.80f }, { 0.50f, 1.30f } };
		const float stepRad = DirectX::XMConvertToRadians(15.0f);
		const float maxSweep = DirectX::XMConvertToRadians(200.0f);

		for (const Framing& framing : kFramings)
		{
			const float dist = baseDist * framing.distScale;
			const float eyeH = baseEyeH + framing.eyeRaise * H;
			float bestDelta = 0.0f;
			int bestScore = INT_MAX;
			for (int k = 0; k <= 12; ++k)
			{
				for (const float sign : { 1.0f, -1.0f })
				{
					if (k == 0 && sign < 0.0f) continue;
					const float delta = preferredDelta + sign * stepRad * static_cast<float>(k);
					// 回り込みが小さすぎると止まった絵になり、大きすぎると目が回る。
					if (std::fabs(delta) < minSweep * 0.6f || std::fabs(delta) > maxSweep) continue;
					const float azEnd = s.az0 + delta;
					if (!SeesLandedPlayer(s, OrbitEye(s, azEnd, dist, eyeH, 1.0f))) continue;

					// 途中で遮られる回数。少ないほど良い。既定の向きから離れるほど少しだけ減点。
					int blocked = 0;
					for (const float u : { 0.25f, 0.5f, 0.75f })
					{
						if (!CanSee(s, OrbitEye(s, azEnd, dist, eyeH, u), s.chestEnd)) ++blocked;
					}
					const int score = blocked * 4 + k;
					if (score < bestScore)
					{
						bestScore = score;
						bestDelta = delta;
					}
				}
			}
			if (bestScore != INT_MAX)
			{
				s.azEnd = s.az0 + bestDelta;
				s.endDist = dist;
				s.endEyeH = eyeH;
				return;
			}
		}
		// どこからも見えない（極端に狭い）時は既定の構図のまま。毎フレームの持ち上げ・寄せで補う。
	}
	constexpr float kAspect = 16.0f / 9.0f;

	// 点 p が、eye から look を見た画角 fov（縦・度）の画面のどこに映るか（NDC）。後ろなら false。
	bool ProjectNdc(const Vec3& eye, const Vec3& look, float fovDeg, const Vec3& p, float& outX, float& outY)
	{
		Vec3 fwd = look - eye;
		if (fwd.LengthSquared() < 1.0e-8f) return false;
		fwd.Normalize();
		Vec3 right = Vec3(0.0f, 1.0f, 0.0f).Cross(fwd);
		if (right.LengthSquared() < 1.0e-8f) right = Vec3(1.0f, 0.0f, 0.0f);
		right.Normalize();
		const Vec3 up = fwd.Cross(right);
		const Vec3 v = p - eye;
		const float z = v.Dot(fwd);
		if (z < 0.05f) return false;
		const float tanH = std::tan(DirectX::XMConvertToRadians(fovDeg) * 0.5f);
		outX = v.Dot(right) / z / (tanH * kAspect);
		outY = v.Dot(up) / z / tanH;
		return true;
	}
	}

	float FitShot(const Vec3& eye, const Vec3& centroid, const Vec3* pts, int n, float lo, float hi, Vec3& outLook)
	{
		Vec3 dir0 = centroid - eye;
		const float dist = (std::max)(dir0.Length(), 0.1f);
		dir0 /= dist;
		Vec3 upPerp = Vec3(0.0f, 1.0f, 0.0f) - dir0 * dir0.y;
		if (upPerp.LengthSquared() < 1.0e-6f) upPerp = Vec3(0.0f, 0.0f, 1.0f);
		upPerp.Normalize();
		const float yc = 0.5f * (lo + hi);
		for (float fov = 30.0f; fov <= 86.0f; fov += 1.0f)
		{
			const float a = std::atan(yc * std::tan(DirectX::XMConvertToRadians(fov) * 0.5f));
			const Vec3 lookDir = dir0 * std::cos(a) - upPerp * std::sin(a);
			const Vec3 look = eye + lookDir * dist;
			bool ok = true;
			for (int i = 0; i < n && ok; ++i)
			{
				float x = 0.0f, y = 0.0f;
				ok = ProjectNdc(eye, look, fov, pts[i], x, y) && std::fabs(x) <= 0.86f && y >= lo && y <= hi;
			}
			outLook = look;
			if (ok) return fov;
		}
		return 86.0f;
	}
	Vec3 OrbitLerp(const Vec3& from, const Vec3& to, const Vec3& pivot, float u)
	{
		const Vec3 a = from - pivot;
		const Vec3 b = to - pivot;
		const float ra = std::sqrt(a.x * a.x + a.z * a.z);
		const float rb = std::sqrt(b.x * b.x + b.z * b.z);
		if (ra < 0.05f || rb < 0.05f) return Vec3::Lerp(from, to, u);
		const float az = LerpAngle(std::atan2(a.x, a.z), std::atan2(b.x, b.z), u);
		const float r = Lerp(ra, rb, u);
		return pivot + Vec3(std::sin(az) * r, Lerp(a.y, b.y, u), std::cos(az) * r);
	}
	Vec3 KeepEyeAwayFromBody(const Runtime& s, const Vec3& feet, const Vec3& eye, const Vec3& awayHint)
	{
		const float H = s.bodyHeight;
		// 体の軸（足元〜頭の少し上）。カメラはプレイヤーの当たり判定を無視するので、ここで別に避ける。
		const Vec3 a = feet;
		const Vec3 b = feet + Vec3(0.0f, 1.05f * H, 0.0f);
		const Vec3 ab = b - a;
		const float t = std::clamp((eye - a).Dot(ab) / (std::max)(ab.LengthSquared(), 1.0e-6f), 0.0f, 1.0f);
		const Vec3 closest = a + ab * t;
		Vec3 off = eye - closest;
		const float keep = 0.55f * H + 0.15f; // 体の太さ + ニアクリップぶん
		const float d = off.Length();
		if (!std::isfinite(d) || d >= keep) return eye;
		// 横へ押し出す。真上・真下にいる時は、行き先（awayHint）の向きへ。
		Vec3 side(off.x, 0.0f, off.z);
		if (side.LengthSquared() < 1.0e-4f) side = Vec3(awayHint.x, 0.0f, awayHint.z);
		if (side.LengthSquared() < 1.0e-4f) side = Vec3(0.0f, 0.0f, 1.0f);
		side.Normalize();
		if (t > 0.0f && t < 1.0f)
		{
			// 体の横: 水平に押し出す。
			const float horiz = std::sqrt(off.x * off.x + off.z * off.z);
			return eye + side * (keep - horiz);
		}
		// 頭の上・足の下: 球として押し出す。
		if (d < 1.0e-3f) off = side;
		else off /= d;
		return closest + off * keep;
	}

	void ChooseShot(const Runtime& s, const Vec3* pts, const bool* needsGoalClear, int n,
		float prefAz, float prefElevDeg, float baseDist, float lo, float hi,
		Vec3& outEye, Vec3& outLook, float& outFov)
	{
		Vec3 centroid{};
		for (int i = 0; i < n; ++i) centroid += pts[i];
		centroid /= static_cast<float>((std::max)(n, 1));

		static const float kDistScales[] = { 1.0f, 0.85f, 0.7f, 0.55f, 1.25f };
		// 狭い所（壁際・通路）では横からの構図が取れないので、上から見下ろす角度まで探す。
		static const float kElevOffsets[] = { 0.0f, 10.0f, -6.0f, 20.0f, 32.0f, 46.0f, 60.0f };
		const float stepRad = DirectX::XMConvertToRadians(15.0f);
		// これより近い構図は選ばない（プレイヤーのドアップ・体へのめり込みになる）。
		const float minKeep = (std::max)(0.8f * s.bodyHeight, 0.45f * baseDist);
		float bestScore = -FLT_MAX;
		Vec3 bestEye = centroid + Vec3(std::sin(prefAz), 0.4f, std::cos(prefAz)) * baseDist;
		for (const float ds : kDistScales)
		{
			for (const float de : kElevOffsets)
			{
				const float elev = DirectX::XMConvertToRadians(std::clamp(prefElevDeg + de, -10.0f, 80.0f));
				for (int k = 0; k <= 12; ++k)
				{
					for (const float sign : { 1.0f, -1.0f })
					{
						if (k == 0 && sign < 0.0f) continue;
						const float az = prefAz + sign * stepRad * static_cast<float>(k);
						const float dist = baseDist * ds;
						Vec3 eye = centroid + Vec3(std::sin(az) * std::cos(elev), std::sin(elev), std::cos(az) * std::cos(elev)) * dist;
						if (EyeInsideGoal(s, eye)) continue;
						// 壁に少し当たるだけなら、当たる手前まで寄せた位置を候補にする（減点つき）。
						// 以前は少しでも当たると捨てていたため、壁際ではどの候補も残らず、
						// 調べていない既定の位置が選ばれて、毎フレームの押し戻しでドアップのままになっていた。
						const Vec3 clamped = ClampEyeToClear(s, centroid, eye);
						const float pulled = (clamped - eye).Length();
						if (pulled > 0.03f)
						{
							if ((clamped - centroid).Length() < minKeep) continue;
							eye = clamped;
							if (EyeInsideGoal(s, eye)) continue;
						}
						if (!SightClear(s, eye, centroid)) continue;
						int visible = 0;
						for (int i = 0; i < n; ++i)
						{
							const bool seen = PointVisible(s, eye, pts[i], needsGoalClear[i]);
							if (seen) ++visible;
						}
						const float score = static_cast<float>(visible) * 1000.0f
							- static_cast<float>(k) * 15.0f
							- std::fabs(de) * 1.5f
							- std::fabs(1.0f - ds) * 60.0f
							- pulled * 80.0f;
						if (score > bestScore)
						{
							bestScore = score;
							bestEye = eye;
						}
					}
				}
			}
		}
		if (bestScore == -FLT_MAX)
		{
			// どの向きも取れない時は、真上寄りから見下ろす（天井があればその手前まで）。
			const Vec3 overhead = centroid + Vec3(std::sin(prefAz) * 0.35f, 0.94f, std::cos(prefAz) * 0.35f) * baseDist;
			const Vec3 clamped = ClampEyeToClear(s, centroid, KeepEyeOutOfGoal(s, overhead));
			if ((clamped - centroid).Length() >= 0.6f * s.bodyHeight) bestEye = clamped;
		}
		outEye = bestEye;
		outFov = FitShot(bestEye, centroid, pts, n, lo, hi, outLook);
	}
}
