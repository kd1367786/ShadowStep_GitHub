#include "Framework/Physics/PhysicsWorld.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Framework/Runtime/EditorRuntimeState.h"

#include "Framework/Debug/DebugLineRenderer.h"
#include "Framework/Debug/CpuScopeProfiler.h"

#if USE_BULLET_PHYSICS
#include <BulletCollision/Gimpact/btGImpactShape.h>
#include <BulletCollision/CollisionShapes/btPolyhedralConvexShape.h>
#include <BulletCollision/CollisionShapes/btConcaveShape.h>
#endif

using namespace DirectX;

namespace Physics
{
	// ---- 衝突ペアの絞り込み（＋計測） ----
	// この物理世界で接触の応答が要るのは Dynamic な剛体だけ。Player は Ghost（Capsule の掃引で動く）、
	// 床・壁は Static、動く床・壁は Kinematic、Trigger などの判定は Ghost。
	// Bullet は Ghost / Kinematic を含むペアも毎 step 三角形メッシュと接触計算するが、その結果（manifold）は
	// どこからも読んでいない（Trigger の重なりは contactTest / ghost の overlap 一覧で別に取る）。
	// 例: 凸包の Trigger が大きな三角形メッシュに重なっていると、それだけで 1 フレーム 8ms かかっていた。
	// Dynamic が1つも無いペアは接触計算をしない。broadphase の重なり（ghost の overlap 一覧）は今までどおり残る。
	namespace
	{
		std::map<std::string, double> g_pairCostMs;
		int g_pairCount = 0;

		const char* KindOf(const btCollisionObject* o)
		{
			if (!o) return "?";
			if (o->getInternalType() == btCollisionObject::CO_GHOST_OBJECT) return "ghost";
			if (o->isStaticObject()) return "static";
			if (o->isKinematicObject()) return "kinematic";
			return "dynamic";
		}

		bool IsDynamicBody(const btCollisionObject* o)
		{
			return o && o->getInternalType() == btCollisionObject::CO_RIGID_BODY && !o->isStaticOrKinematicObject();
		}

		void ProfiledNearCallback(btBroadphasePair& pair, btCollisionDispatcher& dispatcher, const btDispatcherInfo& info)
		{
			if (!IsDynamicBody(static_cast<const btCollisionObject*>(pair.m_pProxy0->m_clientObject)) &&
				!IsDynamicBody(static_cast<const btCollisionObject*>(pair.m_pProxy1->m_clientObject)))
				return;
			if (!Debug::CpuScopeProfiler::IsEnabled())
			{
				btCollisionDispatcher::defaultNearCallback(pair, dispatcher, info);
				return;
			}
			const auto t0 = std::chrono::steady_clock::now();
			btCollisionDispatcher::defaultNearCallback(pair, dispatcher, info);
			const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
			++g_pairCount;
			auto* a = static_cast<const btCollisionObject*>(pair.m_pProxy0->m_clientObject);
			auto* b = static_cast<const btCollisionObject*>(pair.m_pProxy1->m_clientObject);
			char label[256];
			const btVector3 pa = a ? a->getWorldTransform().getOrigin() : btVector3(0, 0, 0);
			const btVector3 pb = b ? b->getWorldTransform().getOrigin() : btVector3(0, 0, 0);
			std::snprintf(label, sizeof(label), "PhysPair/%s %s (%.0f,%.0f,%.0f) x %s %s (%.0f,%.0f,%.0f)",
				KindOf(a), (a && a->getCollisionShape()) ? a->getCollisionShape()->getName() : "-", pa.x(), pa.y(), pa.z(),
				KindOf(b), (b && b->getCollisionShape()) ? b->getCollisionShape()->getName() : "-", pb.x(), pb.y(), pb.z());
			g_pairCostMs[label] += ms;
		}

		void FlushPairCosts()
		{
			if (!Debug::CpuScopeProfiler::IsEnabled()) { g_pairCostMs.clear(); g_pairCount = 0; return; }
			for (const auto& [name, ms] : g_pairCostMs)
				if (ms >= 0.02) Debug::CpuScopeProfiler::Record(name.c_str(), ms);
			Debug::CpuScopeProfiler::Record("Physics/narrowphase pairs (count)", static_cast<double>(g_pairCount));
			g_pairCostMs.clear();
			g_pairCount = 0;
		}
	}

	PhysicsWorld& PhysicsWorld::Instance()
	{
		static PhysicsWorld instance;
		return instance;
	}


	// collision margin により、小さいオブジェクトが見た目より太く感じることがある。
	// これはワールド単位に近い値（localScalingで拡縮）なので、トリガーが広すぎる場合に調整する。
	static constexpr float kDefaultCollisionMargin = 0.001f;
	static constexpr float kMinCollisionScale = 1.0e-4f;
	static constexpr int kDefaultGImpactDebugTriangleStep = 6;
	static constexpr float kDefaultPhysicsFixedStep = PhysicsWorld::FixedStepSeconds();
	static constexpr float kMaxPhysicsDeltaSeconds = PhysicsWorld::MaxStableNormalDeltaSeconds();
	static constexpr float kMaxFastForwardPhysicsDeltaSeconds = 8.0f / 60.0f;
	static constexpr int kMaxPhysicsStepsPerFrame = PhysicsWorld::MaxNormalStepsPerFrame();
	static constexpr int kMaxFastForwardPhysicsStepsPerFrame = 8;
	static constexpr float kScaleCompareEpsilon = 1.0e-4f;

	// 注意:
	// CollisionMath.h も inline補助として Physics::LengthSq を定義している。
	// CollisionMath.h がPCH経由で入ると、ここでstaticなLengthSqを再宣言した場合に
	// linkage違いで C2375 が発生する。
	// そのため、この翻訳単位内の補助関数は固有名にしておく。
	static float LengthSqLocal(const XMFLOAT3& v)
	{
		return v.x * v.x + v.y * v.y + v.z * v.z;
	}

	static uint32_t GetTypeMaskFromBt(const btCollisionObject* obj)
	{
#if USE_BULLET_PHYSICS
		if (!obj) return static_cast<uint32_t>(CollisionType::Default);
		const int v = obj->getUserIndex();
		return (v != 0) ? static_cast<uint32_t>(v) : static_cast<uint32_t>(CollisionType::Default);
#else
		(void)obj;
		return static_cast<uint32_t>(CollisionType::Default);
#endif
	}


#if USE_BULLET_PHYSICS
	static btVector3 MakeSafeScale(const Transform& t)
	{
		auto safe = [](float s) -> float
			{
				if (!std::isfinite(s)) return 1.0f;
				s = std::fabs(s);            // Bullet は負のスケールを持つコリジョン形状を扱いにくい。
				if (s < kMinCollisionScale) s = kMinCollisionScale; // ゼロスケールで Bullet の assert が出るのを防ぐ。
				return s;
			};
		return btVector3(safe(t.scale.x), safe(t.scale.y), safe(t.scale.z));
	}



	static DirectX::XMFLOAT3 ExtractScale(const DirectX::SimpleMath::Matrix& world)
	{
		DirectX::SimpleMath::Matrix m = world; // 一部の SimpleMath では Decompose が非 const のためコピーする。
		DirectX::SimpleMath::Vector3 s, tr;
		DirectX::SimpleMath::Quaternion rq;
		m.Decompose(s, rq, tr);
		return DirectX::XMFLOAT3(std::fabs(s.x), std::fabs(s.y), std::fabs(s.z));
	}

	static btVector3 MakeSafeScale(const DirectX::SimpleMath::Matrix& world)
	{
		auto safe = [](float s) -> float
			{
				if (!std::isfinite(s)) return 1.0f;
				s = std::fabs(s);            // Bullet は負のスケールを持つコリジョン形状を扱いにくい。
				if (s < kMinCollisionScale) s = kMinCollisionScale; // ゼロスケールを避ける。
				return s;
			};
		const auto sc = ExtractScale(world);
		return btVector3(safe(sc.x), safe(sc.y), safe(sc.z));
	}


	static void ApplyLocalScalingAndRefresh(btCollisionShape* shape, const btVector3& scaling)
	{
		if (!shape) return;

		shape->setLocalScaling(scaling);

		// GImpact は localScaling 変更後に bound を更新しないと、
		// 見た目とAABB/接触判定がずれたり、メッシュなのに箱のように判定されることがある。
		if (shape->getShapeType() == GIMPACT_SHAPE_PROXYTYPE)
		{
			auto* gi = static_cast<btGImpactShapeInterface*>(shape);
			if (gi) gi->updateBound();
		}
	}


	static void ConfigureContinuousCollisionDetection(btRigidBody* body, btCollisionShape* shape, float mass, bool kinematic)
	{
		if (!body || !shape || mass <= 0.0f || kinematic) return;

		btVector3 center(0, 0, 0);
		btScalar radius = btScalar(0.0f);
		shape->getBoundingSphere(center, radius);
		const float radiusF = static_cast<float>(radius);
		if (!std::isfinite(radiusF) || radiusF <= 1.0e-4f) return;

		// 速いDynamic Bodyが1固定tickの間に薄い床や壁を飛び越えないよう、
		// 形状の外接球から保守的なCCD半径と開始閾値を自動設定する。
		const btScalar sweptRadius = static_cast<btScalar>((std::max)(0.005f, radiusF * 0.20f));
		const btScalar motionThreshold = static_cast<btScalar>((std::max)(0.010f, radiusF * 0.50f));
		body->setCcdSweptSphereRadius(sweptRadius);
		body->setCcdMotionThreshold(motionThreshold);
	}


	static bool BtTransformAlmostEqualLocal(const btTransform& a, const btTransform& b)
	{
		constexpr btScalar eps = btScalar(1.0e-5f);
		const btVector3 ao = a.getOrigin();
		const btVector3 bo = b.getOrigin();
		if ((ao - bo).length2() > eps * eps) return false;

		const btMatrix3x3& ab = a.getBasis();
		const btMatrix3x3& bb = b.getBasis();
		for (int r = 0; r < 3; ++r)
		{
			for (int c = 0; c < 3; ++c)
			{
				if (btFabs(ab[r][c] - bb[r][c]) > eps) return false;
			}
		}
		return true;
	}


	static bool BtVectorAlmostEqualLocal(const btVector3& a, const btVector3& b)
	{
		constexpr btScalar eps = btScalar(1.0e-5f);
		return (a - b).length2() <= eps * eps;
	}

	static bool MatrixExactlyEqualLocal(const DirectX::SimpleMath::Matrix& a, const DirectX::SimpleMath::Matrix& b)
	{
		// Matrixは16個のfloatだけで構成される。debug cache判定では値が完全一致している定常frameを
		// 最速で抜け、1bitでも変わった時だけwireを再生成する。
		return std::memcmp(&a, &b, sizeof(DirectX::SimpleMath::Matrix)) == 0;
	}


	// ---- GImpact（動的三角形メッシュ）用の追加デバッグ ----
	// Bullet標準のdebug drawでは、GImpact形状がAABBだけで表示されることが多い。
	// そのため、三角形メッシュのコライダーでも「箱判定」に見える。
	// ここではGImpact形状の三角形ワイヤをサンプリングして明示的に描画する。

	struct GImpactTriDebugCallback : public btTriangleCallback
	{
		DebugLineRenderer* r = nullptr;
		btTransform world;
		DirectX::XMFLOAT4 color{ 1,1,0,1 };
		int drawEveryN = kDefaultGImpactDebugTriangleStep; // 大きいほど軽くなるサンプリング間隔。
		int triCounter = 0;

		GImpactTriDebugCallback(DebugLineRenderer* rr, const btTransform& w, const DirectX::XMFLOAT4& c, int everyN)
			: r(rr), world(w), color(c), drawEveryN(everyN)
		{
			if (drawEveryN < 1) drawEveryN = 1;
		}

		void processTriangle(btVector3* triangle, int partId, int triangleIndex) override
		{
			(void)partId; (void)triangleIndex;
			if (!r) return;

			// 数百万本のラインでCPU/GPUを重くしないよう、簡易サンプリングする。
			if ((triCounter++ % drawEveryN) != 0) return;

			const btVector3 a = world * triangle[0];
			const btVector3 b = world * triangle[1];
			const btVector3 c = world * triangle[2];

			const DirectX::XMFLOAT3 A{ (float)a.x(), (float)a.y(), (float)a.z() };
			const DirectX::XMFLOAT3 B{ (float)b.x(), (float)b.y(), (float)b.z() };
			const DirectX::XMFLOAT3 C{ (float)c.x(), (float)c.y(), (float)c.z() };

			r->AddLine(A, B, color);
			r->AddLine(B, C, color);
			r->AddLine(C, A, color);
		}
	};

	static void DebugDrawGImpactShapeRecursive(DebugLineRenderer* r,
		const btCollisionShape* shape,
		const btTransform& world,
		const DirectX::XMFLOAT4& color)
	{
		if (!r || !shape) return;

		const int type = shape->getShapeType();

		if (type == COMPOUND_SHAPE_PROXYTYPE)
		{
			const btCompoundShape* comp = static_cast<const btCompoundShape*>(shape);
			const int n = comp->getNumChildShapes();
			for (int i = 0; i < n; ++i)
			{
				const btTransform childWorld = world * comp->getChildTransform(i);
				DebugDrawGImpactShapeRecursive(r, comp->getChildShape(i), childWorld, color);
			}
			return;
		}

		// ここではGImpactメッシュ（動的三角形メッシュ）だけを扱う。
		if (type == GIMPACT_SHAPE_PROXYTYPE)
		{
			const btGImpactMeshShape* gi = static_cast<const btGImpactMeshShape*>(shape);

			// ここで渡す AABB は形状ローカル空間。全体を描画できるよう十分大きい範囲を使う。
			const btVector3 aabbMin(-1e30f, -1e30f, -1e30f);
			const btVector3 aabbMax(1e30f, 1e30f, 1e30f);

			// 見やすさと速度のため、N個おきの三角形だけ描画する。
			const int sampleEveryN = 6;
			GImpactTriDebugCallback cb(r, world, color, sampleEveryN);
			gi->processAllTriangles(&cb, aabbMin, aabbMax);
		}
	}

	static void DebugDrawGImpactMeshes(btDynamicsWorld* world, DebugLineRenderer* r)
	{
		if (!world || !r) return;

		// 実メッシュコライダーだと分かりやすいよう、黄色寄りのワイヤにする。
		const DirectX::XMFLOAT4 color{ 1.0f, 0.9f, 0.2f, 1.0f };

		const int n = world->getNumCollisionObjects();
		for (int i = 0; i < n; ++i)
		{
			btCollisionObject* obj = world->getCollisionObjectArray()[i];
			if (!obj) continue;

			const btCollisionShape* shape = obj->getCollisionShape();
			if (!shape) continue;

			const btTransform worldT = obj->getWorldTransform();
			DebugDrawGImpactShapeRecursive(r, shape, worldT, color);
		}
	}


	// ---- デバッグプリミティブ補助（ワールド空間 -> DebugLineRenderer）----

	static void AddCircle(DebugLineRenderer* r,
		const XMFLOAT3& center,
		const XMFLOAT3& axisA,
		const XMFLOAT3& axisB,
		float radius,
		int segments,
		const XMFLOAT4& color)
	{
		if (!r) return;
		if (segments < 8) segments = 8;
		for (int i = 0; i < segments; ++i)
		{
			const float t0 = (float)i / (float)segments * DirectX::XM_2PI;
			const float t1 = (float)(i + 1) / (float)segments * DirectX::XM_2PI;

			const float c0 = std::cos(t0);
			const float s0 = std::sin(t0);
			const float c1 = std::cos(t1);
			const float s1 = std::sin(t1);

			XMFLOAT3 p0{
				center.x + (axisA.x * c0 + axisB.x * s0) * radius,
				center.y + (axisA.y * c0 + axisB.y * s0) * radius,
				center.z + (axisA.z * c0 + axisB.z * s0) * radius,
			};
			XMFLOAT3 p1{
				center.x + (axisA.x * c1 + axisB.x * s1) * radius,
				center.y + (axisA.y * c1 + axisB.y * s1) * radius,
				center.z + (axisA.z * c1 + axisB.z * s1) * radius,
			};
			r->AddLine(p0, p1, color);
		}
	}

	static void AddWireSphere(DebugLineRenderer* r, const XMFLOAT3& c, float radius, const XMFLOAT4& color)
	{
		const XMFLOAT3 X{ 1,0,0 };
		const XMFLOAT3 Y{ 0,1,0 };
		const XMFLOAT3 Z{ 0,0,1 };
		AddCircle(r, c, X, Y, radius, 24, color);
		AddCircle(r, c, X, Z, radius, 24, color);
		AddCircle(r, c, Y, Z, radius, 24, color);
	}

	static void AddWireBox(DebugLineRenderer* r, const XMFLOAT3& c, const XMFLOAT3& he, const XMFLOAT4& color)
	{
		if (!r) return;
		const float x = he.x, y = he.y, z = he.z;
		XMFLOAT3 p[8] =
		{
			{c.x - x, c.y - y, c.z - z},
			{c.x + x, c.y - y, c.z - z},
			{c.x + x, c.y + y, c.z - z},
			{c.x - x, c.y + y, c.z - z},
			{c.x - x, c.y - y, c.z + z},
			{c.x + x, c.y - y, c.z + z},
			{c.x + x, c.y + y, c.z + z},
			{c.x - x, c.y + y, c.z + z},
		};
		auto L = [&](int a, int b) { r->AddLine(p[a], p[b], color); };
		// 底面
		L(0, 1); L(1, 2); L(2, 3); L(3, 0);
		// 上面
		L(4, 5); L(5, 6); L(6, 7); L(7, 4);
		// 側面
		L(0, 4); L(1, 5); L(2, 6); L(3, 7);
	}

	static void AddWireCapsuleY(DebugLineRenderer* r, const XMFLOAT3& c, float radius, float height, const XMFLOAT4& color)
	{
		if (!r) return;
		// height は Bullet の規約に合わせたシリンダー高。
		const float half = height * 0.5f;
		const XMFLOAT3 top{ c.x, c.y + half, c.z };
		const XMFLOAT3 bottom{ c.x, c.y - half, c.z };

		// リング
		const XMFLOAT3 X{ 1,0,0 };
		const XMFLOAT3 Z{ 0,0,1 };
		const XMFLOAT3 Y{ 0,1,0 };
		AddCircle(r, top, X, Z, radius, 24, color);
		AddCircle(r, bottom, X, Z, radius, 24, color);
		// 側面ライン（近似）
		r->AddLine({ c.x + radius, top.y, c.z }, { c.x + radius, bottom.y, c.z }, color);
		r->AddLine({ c.x - radius, top.y, c.z }, { c.x - radius, bottom.y, c.z }, color);
		r->AddLine({ c.x, top.y, c.z + radius }, { c.x, bottom.y, c.z + radius }, color);
		r->AddLine({ c.x, top.y, c.z - radius }, { c.x, bottom.y, c.z - radius }, color);

		// 半球（粗い近似）：X/Y と Z/Y 平面に数本の縦アークを描く。
		// 上側
		AddCircle(r, top, X, Y, radius, 16, color);
		AddCircle(r, top, Z, Y, radius, 16, color);
		// 下側
		AddCircle(r, bottom, X, Y, radius, 16, color);
		AddCircle(r, bottom, Z, Y, radius, 16, color);
	}

	// ---- トリガー用デバッグフォールバック（ghost object / ECS collider）----
	static XMFLOAT3 BtToXm3(const btVector3& v)
	{
		return XMFLOAT3((float)v.x(), (float)v.y(), (float)v.z());
	}

	static void AddLineLocal(DebugLineRenderer* r, const btTransform& t, const btVector3& a, const btVector3& b, const XMFLOAT4& color)
	{
		if (!r) return;
		r->AddLine(BtToXm3(t * a), BtToXm3(t * b), color);
	}

	static void AddCircleLocal(DebugLineRenderer* r, const btTransform& t,
		const btVector3& centerLocal, const btVector3& axisALocal, const btVector3& axisBLocal,
		float radius, int segments, const XMFLOAT4& color)
	{
		if (!r) return;
		if (segments < 8) segments = 8;
		for (int i = 0; i < segments; ++i)
		{
			const float t0 = (float)i / (float)segments * XM_2PI;
			const float t1 = (float)(i + 1) / (float)segments * XM_2PI;
			const btVector3 p0 = centerLocal + (axisALocal * std::cos(t0) + axisBLocal * std::sin(t0)) * radius;
			const btVector3 p1 = centerLocal + (axisALocal * std::cos(t1) + axisBLocal * std::sin(t1)) * radius;
			AddLineLocal(r, t, p0, p1, color);
		}
	}

	static void AddWireBoxLocal(DebugLineRenderer* r, const btTransform& t, const btVector3& he, const XMFLOAT4& color)
	{
		if (!r) return;
		const btVector3 p[8] =
		{
			btVector3(-he.x(), -he.y(), -he.z()),
			btVector3(he.x(), -he.y(), -he.z()),
			btVector3(he.x(),  he.y(), -he.z()),
			btVector3(-he.x(),  he.y(), -he.z()),
			btVector3(-he.x(), -he.y(),  he.z()),
			btVector3(he.x(), -he.y(),  he.z()),
			btVector3(he.x(),  he.y(),  he.z()),
			btVector3(-he.x(),  he.y(),  he.z()),
		};
		auto L = [&](int a, int b) { AddLineLocal(r, t, p[a], p[b], color); };
		L(0, 1); L(1, 2); L(2, 3); L(3, 0);
		L(4, 5); L(5, 6); L(6, 7); L(7, 4);
		L(0, 4); L(1, 5); L(2, 6); L(3, 7);
	}

	static void AddWireSphereLocal(DebugLineRenderer* r, const btTransform& t, float radius, const XMFLOAT4& color)
	{
		AddCircleLocal(r, t, btVector3(0, 0, 0), btVector3(1, 0, 0), btVector3(0, 1, 0), radius, 24, color);
		AddCircleLocal(r, t, btVector3(0, 0, 0), btVector3(1, 0, 0), btVector3(0, 0, 1), radius, 24, color);
		AddCircleLocal(r, t, btVector3(0, 0, 0), btVector3(0, 1, 0), btVector3(0, 0, 1), radius, 24, color);
	}

	static void AddWireCylinderYLocal(DebugLineRenderer* r, const btTransform& t, float radius, float height, const XMFLOAT4& color)
	{
		if (!r) return;
		const float hh = height * 0.5f;
		AddCircleLocal(r, t, btVector3(0, hh, 0), btVector3(1, 0, 0), btVector3(0, 0, 1), radius, 24, color);
		AddCircleLocal(r, t, btVector3(0, -hh, 0), btVector3(1, 0, 0), btVector3(0, 0, 1), radius, 24, color);
		AddLineLocal(r, t, btVector3(radius, hh, 0), btVector3(radius, -hh, 0), color);
		AddLineLocal(r, t, btVector3(-radius, hh, 0), btVector3(-radius, -hh, 0), color);
		AddLineLocal(r, t, btVector3(0, hh, radius), btVector3(0, -hh, radius), color);
		AddLineLocal(r, t, btVector3(0, hh, -radius), btVector3(0, -hh, -radius), color);
	}

	static void AddWireConeYLocal(DebugLineRenderer* r, const btTransform& t, float radius, float height, const XMFLOAT4& color)
	{
		if (!r) return;
		const float hh = height * 0.5f;
		const btVector3 apex(0, hh, 0);
		const btVector3 base(0, -hh, 0);
		AddCircleLocal(r, t, base, btVector3(1, 0, 0), btVector3(0, 0, 1), radius, 24, color);
		AddLineLocal(r, t, apex, base + btVector3(radius, 0, 0), color);
		AddLineLocal(r, t, apex, base + btVector3(-radius, 0, 0), color);
		AddLineLocal(r, t, apex, base + btVector3(0, 0, radius), color);
		AddLineLocal(r, t, apex, base + btVector3(0, 0, -radius), color);
	}

	static void AddWireCapsuleYLocal(DebugLineRenderer* r, const btTransform& t, float radius, float height, const XMFLOAT4& color)
	{
		if (!r) return;
		const float hh = height * 0.5f;
		const btVector3 top(0, hh, 0);
		const btVector3 bottom(0, -hh, 0);

		AddCircleLocal(r, t, top, btVector3(1, 0, 0), btVector3(0, 0, 1), radius, 24, color);
		AddCircleLocal(r, t, bottom, btVector3(1, 0, 0), btVector3(0, 0, 1), radius, 24, color);

		AddLineLocal(r, t, btVector3(radius, hh, 0), btVector3(radius, -hh, 0), color);
		AddLineLocal(r, t, btVector3(-radius, hh, 0), btVector3(-radius, -hh, 0), color);
		AddLineLocal(r, t, btVector3(0, hh, radius), btVector3(0, -hh, radius), color);
		AddLineLocal(r, t, btVector3(0, hh, -radius), btVector3(0, -hh, -radius), color);

		AddCircleLocal(r, t, top, btVector3(1, 0, 0), btVector3(0, 1, 0), radius, 16, color);
		AddCircleLocal(r, t, top, btVector3(0, 0, 1), btVector3(0, 1, 0), radius, 16, color);
		AddCircleLocal(r, t, bottom, btVector3(1, 0, 0), btVector3(0, 1, 0), radius, 16, color);
		AddCircleLocal(r, t, bottom, btVector3(0, 0, 1), btVector3(0, 1, 0), radius, 16, color);
	}

	static void AddWireAabbWorld(DebugLineRenderer* r, const btVector3& mn, const btVector3& mx, const XMFLOAT4& color)
	{
		if (!r) return;
		const XMFLOAT3 c{ (float)((mn.x() + mx.x()) * 0.5f), (float)((mn.y() + mx.y()) * 0.5f), (float)((mn.z() + mx.z()) * 0.5f) };
		const XMFLOAT3 he{ (float)((mx.x() - mn.x()) * 0.5f), (float)((mx.y() - mn.y()) * 0.5f), (float)((mx.z() - mn.z()) * 0.5f) };
		AddWireBox(r, c, he, color);
	}

	static void DebugDrawShapeWireRecursive(DebugLineRenderer* r, const btCollisionShape* shape, const btTransform& world, const XMFLOAT4& color)
	{
		if (!r || !shape) return;

		switch (shape->getShapeType())
		{
		case COMPOUND_SHAPE_PROXYTYPE:
		{
			const btCompoundShape* comp = static_cast<const btCompoundShape*>(shape);
			const int n = comp->getNumChildShapes();
			for (int i = 0; i < n; ++i)
			{
				const btTransform childWorld = world * comp->getChildTransform(i);
				DebugDrawShapeWireRecursive(r, comp->getChildShape(i), childWorld, color);
			}
			return;
		}
		case BOX_SHAPE_PROXYTYPE:
		{
			const btBoxShape* s = static_cast<const btBoxShape*>(shape);
			AddWireBoxLocal(r, world, s->getHalfExtentsWithMargin(), color);
			return;
		}
		case SPHERE_SHAPE_PROXYTYPE:
		{
			const btSphereShape* s = static_cast<const btSphereShape*>(shape);
			AddWireSphereLocal(r, world, s->getRadius(), color);
			return;
		}
		case CAPSULE_SHAPE_PROXYTYPE:
		{
			const btCapsuleShape* s = static_cast<const btCapsuleShape*>(shape);
			AddWireCapsuleYLocal(r, world, s->getRadius(), s->getHalfHeight() * 2.0f, color);
			return;
		}
		case CYLINDER_SHAPE_PROXYTYPE:
		{
			const btCylinderShape* s = static_cast<const btCylinderShape*>(shape);
			const btVector3 he = s->getHalfExtentsWithMargin();
			const float radius = (std::max)((float)he.x(), (float)he.z());
			AddWireCylinderYLocal(r, world, radius, (float)he.y() * 2.0f, color);
			return;
		}
		case CONE_SHAPE_PROXYTYPE:
		{
			const btConeShape* s = static_cast<const btConeShape*>(shape);
			AddWireConeYLocal(r, world, s->getRadius(), s->getHeight(), color);
			return;
		}
		case TRIANGLE_MESH_SHAPE_PROXYTYPE:
		case SCALED_TRIANGLE_MESH_SHAPE_PROXYTYPE:
		case GIMPACT_SHAPE_PROXYTYPE:
		{
			// 三角形メッシュは Bullet 標準の debug draw だとAABB箱に見えることがある。
			// 実際の三角形ワイヤをサンプリングして描き、箱型に見える誤解を避ける。
			const btConcaveShape* s = static_cast<const btConcaveShape*>(shape);
			const btVector3 aabbMin(-1e30f, -1e30f, -1e30f);
			const btVector3 aabbMax( 1e30f,  1e30f,  1e30f);
			GImpactTriDebugCallback cb(r, world, color, kDefaultGImpactDebugTriangleStep);
			s->processAllTriangles(&cb, aabbMin, aabbMax);
			return;
		}
		case CONVEX_HULL_SHAPE_PROXYTYPE:
		{
			// ConvexHull もAABBではなく、Hullのエッジを描く。
			const btPolyhedralConvexShape* s = static_cast<const btPolyhedralConvexShape*>(shape);
			const int edgeCount = s ? s->getNumEdges() : 0;
			for (int i = 0; i < edgeCount; ++i)
			{
				btVector3 a, b;
				s->getEdge(i, a, b);
				AddLineLocal(r, world, a, b, color);
			}
			return;
		}
		default:
			break;
		}

		btVector3 aabbMin, aabbMax;
		shape->getAabb(world, aabbMin, aabbMax);
		AddWireAabbWorld(r, aabbMin, aabbMax, color);
	}
#endif

	bool PhysicsWorld::Init()
	{
		++m_runtimeResetEpoch;
		m_fixedStepAccumulator = 0.0f;
#if USE_BULLET_PHYSICS
		m_collisionConfig = new btDefaultCollisionConfiguration();
		m_dispatcher = new btCollisionDispatcher(m_collisionConfig);
		btGImpactCollisionAlgorithm::registerAlgorithm(m_dispatcher);
		m_dispatcher->setNearCallback(&ProfiledNearCallback);
		m_broadphase = new btDbvtBroadphase();
		m_solver = new btSequentialImpulseConstraintSolver();
		m_world = new btDiscreteDynamicsWorld(m_dispatcher, m_broadphase, m_solver, m_collisionConfig);

		// Static bodies never move after registration in the normal runtime path.
		// Let Bullet update AABBs only for active objects; kinematic/trigger owner changes are
		// explicitly pushed through updateSingleAabb() in SynchronizeOwnerTransforms().
		m_world->setForceUpdateAllAabbs(false);
		m_world->setGravity(btVector3(0, -9.81f, 0));

		m_ghostPairCallback = new btGhostPairCallback();
		m_broadphase->getOverlappingPairCache()->setInternalGhostPairCallback(m_ghostPairCallback);

		InitDebugDraw();
#endif
		return true;
	}

	void PhysicsWorld::Term()
	{
		++m_runtimeResetEpoch;
		m_fixedStepAccumulator = 0.0f;
		ClearAll();

#if USE_BULLET_PHYSICS
		if (m_broadphase && m_broadphase->getOverlappingPairCache())
		{
			m_broadphase->getOverlappingPairCache()->setInternalGhostPairCallback(nullptr);
		}

		TermDebugDraw();

		delete m_world; m_world = nullptr;
		delete m_solver; m_solver = nullptr;
		delete m_broadphase; m_broadphase = nullptr;
		delete m_dispatcher; m_dispatcher = nullptr;
		delete m_collisionConfig; m_collisionConfig = nullptr;

		delete m_ghostPairCallback; m_ghostPairCallback = nullptr;
#endif
	}


	void PhysicsWorld::QueueDebugLine(const XMFLOAT3& from, const XMFLOAT3& to,
		const XMFLOAT4& color, uint32_t ttl)
	{
#if USE_BULLET_PHYSICS
		auto finite3 = [](const XMFLOAT3& value)
		{
			return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
		};
		if (!finite3(from) || !finite3(to) || ttl == 0) return;
		// 実行（ゲーム）モード中はデバッグ線を溜めない。
		if (EditorRuntimeState::IsDebugDrawSuppressed()) return;

		QueuedDebugLine line{};
		line.from = from;
		line.to = to;
		line.color = color;
		line.ttl = (std::min)(ttl, 600u);
		if (m_queuedDebugLines.size() >= 8192u)
		{
			m_queuedDebugLines.erase(m_queuedDebugLines.begin(),
				m_queuedDebugLines.begin() + static_cast<std::ptrdiff_t>(m_queuedDebugLines.size() - 8191u));
		}
		m_queuedDebugLines.push_back(line);
#else
		(void)from; (void)to; (void)color; (void)ttl;
#endif
	}

	void PhysicsWorld::ClearQueuedDebugLines()
	{
#if USE_BULLET_PHYSICS
		m_queuedDebugLines.clear();
#endif
	}

	void PhysicsWorld::SetDebugDrawEnabled(bool enabled)
	{
#if USE_BULLET_PHYSICS
		// 撮影用（演出の確認など）。環境変数 PROJECT1_NO_PHYSICS_DEBUG=1 の間は当たり判定の線を描かない。
		static const bool s_forceOff = []()
		{
			char buf[8]{};
			return ::GetEnvironmentVariableA("PROJECT1_NO_PHYSICS_DEBUG", buf, static_cast<DWORD>(sizeof(buf))) > 0 && buf[0] == '1';
		}();
		if (s_forceOff) enabled = false;
		// 実行（ゲーム）モード中は、エディタ側の設定に関係なく当たり判定の線を描かない。
		if (EditorRuntimeState::IsDebugDrawSuppressed()) enabled = false;
		m_debugDrawEnabled = enabled;
		if (!enabled)
		{
			m_dbgRays.clear();
			m_dbgSpheres.clear();
			m_dbgBoxes.clear();
			m_dbgCapsules.clear();
		}
		if (m_world && m_debugDrawer)
		{
			const int mode = enabled
				? (btIDebugDraw::DBG_DrawWireframe)
				: btIDebugDraw::DBG_NoDebug;

			m_debugDrawer->setDebugMode(mode);
			m_world->setDebugDrawer(enabled ? m_debugDrawer : nullptr);
		}
#else
		(void)enabled;
#endif
	}

#if USE_BULLET_PHYSICS
	// Static Body / Trigger のワイヤは world-space の線を保持し、形状・拡縮・Owner の行列が変わった時だけ作り直す。
	// 同じ TriMesh/Compound を毎フレーム全走査しないため。drawWorld は Owner が無い時の姿勢。
	template <class Entry>
	void PhysicsWorld::AppendCachedDebugWire(Entry& entry, const btCollisionShape* shape, btTransform drawWorld,
		btTransform& cachedTransform, const DirectX::XMFLOAT4& color)
	{
		const btVector3 shapeScale = shape->getLocalScaling();
		bool cacheValid = entry.debugWireCacheValid && entry.debugWireShape == shape && BtVectorAlmostEqualLocal(entry.debugWireScale, shapeScale);
		DirectX::SimpleMath::Matrix ownerWorld = DirectX::SimpleMath::Matrix::Identity;
		bool hasOwnerWorld = false;
		if (entry.ownerIsMatrix && entry.ownerMatrix)
		{
			ownerWorld = *entry.ownerMatrix;
			hasOwnerWorld = true;
			cacheValid = cacheValid && entry.debugWireHasOwnerWorld && MatrixExactlyEqualLocal(entry.debugWireOwnerWorld, ownerWorld);
			if (!cacheValid) drawWorld = ToBt(ownerWorld);
		}
		else if (entry.owner)
		{
			ownerWorld = entry.owner->GetWorldMatrixSM();
			hasOwnerWorld = true;
			cacheValid = cacheValid && entry.debugWireHasOwnerWorld && MatrixExactlyEqualLocal(entry.debugWireOwnerWorld, ownerWorld);
			if (!cacheValid) drawWorld = ToBt(*entry.owner);
		}
		else
		{
			cacheValid = cacheValid && !entry.debugWireHasOwnerWorld && BtTransformAlmostEqualLocal(cachedTransform, drawWorld);
		}

		if (!cacheValid)
		{
			m_debugLines->BeginCapture(entry.debugWireVertices);
			DebugDrawShapeWireRecursive(m_debugLines, shape, drawWorld, color);
			m_debugLines->EndCapture();
			entry.debugWireShape = shape;
			entry.debugWireScale = shapeScale;
			cachedTransform = drawWorld;
			entry.debugWireOwnerWorld = ownerWorld;
			entry.debugWireHasOwnerWorld = hasOwnerWorld;
			entry.debugWireCacheValid = true;
		}
		m_debugLines->AppendVertices(entry.debugWireVertices.data(), entry.debugWireVertices.size());
	}

	// 一時的なデバッグ図形 (球・箱・カプセル・レイ)。
	void PhysicsWorld::AppendDebugPrimitives()
	{
		for (auto& s : m_dbgSpheres) AddWireSphere(m_debugLines, s.center, s.radius, s.color);
		for (auto& b : m_dbgBoxes) AddWireBox(m_debugLines, b.center, b.halfExtents, b.color);
		for (auto& c : m_dbgCapsules) AddWireCapsuleY(m_debugLines, c.center, c.radius, c.height, c.color);
		for (auto& r : m_dbgRays)
		{
			const XMFLOAT4 c0 = r.hit ? XMFLOAT4(0.2f, 1.0f, 0.2f, 1.0f) : XMFLOAT4(0.2f, 0.9f, 1.0f, 1.0f);
			if (!r.hit)
			{
				m_debugLines->AddLine(r.from, r.to, c0);
				continue;
			}
			// 当たった点までを緑、その先を赤、法線を黄色で出す。
			m_debugLines->AddLine(r.from, r.hitPoint, c0);
			m_debugLines->AddLine(r.hitPoint, r.to, XMFLOAT4(1.0f, 0.2f, 0.2f, 1.0f));
			const XMFLOAT3 nTo{ r.hitPoint.x + r.hitNormal.x * 0.6f, r.hitPoint.y + r.hitNormal.y * 0.6f, r.hitPoint.z + r.hitNormal.z * 0.6f };
			m_debugLines->AddLine(r.hitPoint, nTo, XMFLOAT4(1.0f, 1.0f, 0.2f, 1.0f));
		}
	}

	// 全 Body と Trigger の形状ワイヤ。
	void PhysicsWorld::AppendCollisionObjectWires()
	{
		const XMFLOAT4 bodyColor{ 0.92f, 0.92f, 0.92f, 1.0f };
		for (auto& b : m_bodies)
		{
			if (!b.body) continue;
			const btCollisionShape* shape = b.body->getCollisionShape();
			if (!shape) continue;
			// Dynamic/Kinematicは毎frame worldが変わり得るため従来通り即時生成する。
			if (!b.body->isStaticObject() || b.body->isKinematicObject())
			{
				btTransform drawWorld = b.body->getWorldTransform();
				if (b.ownerIsMatrix && b.ownerMatrix) drawWorld = ToBt(*b.ownerMatrix);
				else if (b.owner) drawWorld = ToBt(*b.owner);
				DebugDrawShapeWireRecursive(m_debugLines, shape, drawWorld, bodyColor);
				continue;
			}
			AppendCachedDebugWire(b, shape, b.body->getWorldTransform(), b.debugWireBodyTransform, bodyColor);
		}

		const XMFLOAT4 triggerColor{ 0.2f, 1.0f, 1.0f, 1.0f };
		for (auto& t : m_triggers)
		{
			if (!t.ghost) continue;
			const btCollisionShape* shape = t.ghost->getCollisionShape();
			if (!shape) continue;
			AppendCachedDebugWire(t, shape, t.ghost->getWorldTransform(), t.debugWireTransform, triggerColor);
		}
	}
#endif

	void PhysicsWorld::DebugDraw(D3D12_CPU_DESCRIPTOR_HANDLE rtv, D3D12_CPU_DESCRIPTOR_HANDLE dsv)
	{
#if USE_BULLET_PHYSICS
		// 実行（ゲーム）モード中はデバッグ描画を一切行わない。溜まっている一時図形も捨てる。
		if (EditorRuntimeState::IsDebugDrawSuppressed())
		{
			if (m_debugDrawEnabled) SetDebugDrawEnabled(false);
			m_queuedDebugLines.clear();
			return;
		}
		if (!m_debugDrawEnabled && m_queuedDebugLines.empty()) return;
		if (!m_world || !m_debugLines) return;
		ID3D12GraphicsCommandList* cmd = Dx12Device::Instance().GetCmdList();
		if (!cmd) return;

		m_debugLines->BeginFrame();
		for (const auto& line : m_queuedDebugLines) m_debugLines->AddLine(line.from, line.to, line.color);
		if (m_debugDrawEnabled)
		{
			AppendDebugPrimitives();
			// GImpact / TriangleMesh / ConvexHull は DebugDrawShapeWireRecursive 内で実形状ワイヤを描く。
			AppendCollisionObjectWires();
		}
		m_debugLines->Draw(cmd, rtv, dsv);

		// 寿命 (フレーム数) が尽きた一時図形を消す。
		const auto decay = [](auto& vec)
			{
				for (auto& v : vec) { if (v.ttl > 0) v.ttl--; }
				vec.erase(std::remove_if(vec.begin(), vec.end(), [](const auto& v) { return v.ttl == 0; }), vec.end());
			};
		decay(m_queuedDebugLines);
		decay(m_dbgSpheres);
		decay(m_dbgBoxes);
		decay(m_dbgCapsules);
		decay(m_dbgRays);
#else
		(void)rtv; (void)dsv;
#endif
	}

#if USE_BULLET_PHYSICS
	void PhysicsWorld::InitDebugDraw()
	{
		if (!m_world) return;

		if (!m_debugLines)
		{
			m_debugLines = new DebugLineRenderer();
			m_debugLines->Init(Dx12Device::Instance().GetDevice());
		}

		if (!m_debugDrawer)
		{
			m_debugDrawer = new BulletDebugDrawer(m_debugLines);
		}

		// 既定ではデバッグ描画を無効にする。
		m_world->setDebugDrawer(nullptr);
		m_debugDrawer->setDebugMode(btIDebugDraw::DBG_NoDebug);
	}

	void PhysicsWorld::TermDebugDraw()
	{
		if (m_world)
		{
			m_world->setDebugDrawer(nullptr);
		}
		if (m_debugDrawer) { delete m_debugDrawer; m_debugDrawer = nullptr; }
		if (m_debugLines)
		{
			m_debugLines->Term();
			delete m_debugLines;
			m_debugLines = nullptr;
		}
		m_debugDrawEnabled = false;
	}
#endif

#if USE_BULLET_PHYSICS
	// btCompoundShape は子形状を所有しない。compound だけ delete すると子が漏れる。
	// アニメーション追従Colliderはボーン数ぶんの子を持つので、ここでまとめて解放する。
	static void DeleteCollisionShapeRecursive(btCollisionShape* shape)
	{
		if (!shape) return;
		if (shape->isCompound())
		{
			// 子を compound から外してから解放する。
			// 子を登録したまま delete すると、子を自前で解放する派生 compound
			// （sys_ModelBatchCollider::OwnedBatchCompoundShape など）のデストラクタが
			// 解放済みの子をもう一度 delete し、シーン破棄/終了時にアクセス違反になっていた。
			// 末尾から外せば AABB ツリーの付け替えは起きず、子形状自体にも触れない。
			auto* compound = static_cast<btCompoundShape*>(shape);
			std::vector<btCollisionShape*> children;
			children.reserve(static_cast<size_t>(compound->getNumChildShapes()));
			for (int i = compound->getNumChildShapes() - 1; i >= 0; --i)
			{
				children.push_back(compound->getChildShape(i));
				compound->removeChildShapeByIndex(i);
			}
			for (btCollisionShape* child : children)
			{
				DeleteCollisionShapeRecursive(child);
			}
		}
		delete shape;
	}
#endif

	void PhysicsWorld::ClearAll()
	{
		++m_runtimeResetEpoch;
		// 物理オブジェクトをすべて破棄する。
		for (auto& b : m_bodies)
		{
#if USE_BULLET_PHYSICS
			if (m_world && b.body)
			{
				m_world->removeRigidBody(b.body);
			}
			delete b.body;
			delete b.motionState;
			DeleteCollisionShapeRecursive(b.shape);
			delete b.meshInterface;
#endif
		}
		m_bodies.clear();
		m_bodyIndex.clear();
		m_kinematicBodyIds.clear();
		m_kinematicBodyIndex.clear();

		for (auto& t : m_triggers)
		{
#if USE_BULLET_PHYSICS
			if (m_world && t.ghost)
			{
				m_world->removeCollisionObject(t.ghost);
			}
			delete t.ghost;
			DeleteCollisionShapeRecursive(t.shape);
			delete t.meshInterface;
#endif
		}
		m_triggers.clear();
		m_triggerIndex.clear();
#if USE_BULLET_PHYSICS
		m_queuedDebugLines.clear();
		m_dbgRays.clear();
		m_dbgSpheres.clear();
		m_dbgBoxes.clear();
		m_dbgCapsules.clear();
#endif

		m_nextBodyId = 1;
		m_nextTriggerId = 1;
		m_fixedStepAccumulator = 0.0f;
		++m_collisionStateSerial;
		if (m_collisionStateSerial == 0) m_collisionStateSerial = 1;
	}

	void PhysicsWorld::ReserveBodyCapacity(size_t additionalCount)
	{
		if (additionalCount == 0) return;
		const size_t desired = m_bodies.size() + additionalCount;
		m_bodies.reserve(desired);
		m_bodyIndex.reserve(desired);
	}

	void PhysicsWorld::ReserveTriggerCapacity(size_t additionalCount)
	{
		if (additionalCount == 0) return;
		const size_t desired = m_triggers.size() + additionalCount;
		m_triggers.reserve(desired);
		m_triggerIndex.reserve(desired);
	}

	void PhysicsWorld::SynchronizeOwnerTransforms(bool runCollisionDetection)
	{
#if USE_BULLET_PHYSICS
		if (!m_world) return;

		auto needScaleUpdate = [](const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b)
			{
				const float eps = kScaleCompareEpsilon;
				return (std::fabs(a.x - b.x) > eps) || (std::fabs(a.y - b.y) > eps) || (std::fabs(a.z - b.z) > eps);
			};
		auto ownerWorldChanged = [](const DirectX::SimpleMath::Matrix& current,
			DirectX::SimpleMath::Matrix& snapshot, bool& hasSnapshot) noexcept
			{
				if (hasSnapshot && std::memcmp(&current, &snapshot, sizeof(current)) == 0)
					return false;
				snapshot = current;
				hasSnapshot = true;
				return true;
			};

		bool moved = false;

		// Trigger / Ghost は Bullet step 前に owner 変更だけを同期する。
		// 旧実装は変更が無い Matrix まで毎回 Decompose していたため、Trigger 数に比例して
		// CPU時間が揺れた。まず world 64-byte を比較し、変更時だけ TRS 分解/BT変換する。
		for (auto& t : m_triggers)
		{
			if (!t.ghost || (!t.owner && !t.ownerMatrix)) continue;

			const DirectX::SimpleMath::Matrix currentWorld = t.owner
				? t.owner->GetWorldMatrixSM()
				: *t.ownerMatrix;
			if (!ownerWorldChanged(currentWorld, t.ownerWorldSnapshot, t.hasOwnerWorldSnapshot))
				continue;

			const btTransform btT = ToBt(currentWorld);
			const bool transformChanged = !t.hasLastTransform || !BtTransformAlmostEqualLocal(t.lastTransform, btT);
			if (transformChanged)
			{
				t.ghost->setWorldTransform(btT);
				t.lastTransform = btT;
				t.hasLastTransform = true;
			}

			const DirectX::XMFLOAT3 curScale = ExtractScale(currentWorld);
			const bool scaleChanged = t.shape && needScaleUpdate(t.lastScale, curScale);
			if (scaleChanged)
			{
				ApplyLocalScalingAndRefresh(t.shape, MakeSafeScale(currentWorld));
				t.lastScale = curScale;
			}

			if (transformChanged || scaleChanged)
			{
				m_world->updateSingleAabb(t.ghost);
				moved = true;
			}
		}

		// Static/Dynamicまでm_bodies全件を見ず、登録済みKinematicだけを見る。
		for (const BodyId bodyId : m_kinematicBodyIds)
		{
			BodyEntry* bodyEntry = FindBody(bodyId);
			if (!bodyEntry) continue;
			BodyEntry& b = *bodyEntry;
			if (!b.body || (!b.owner && !b.ownerMatrix)) continue;

			const DirectX::SimpleMath::Matrix currentWorld = b.owner
				? b.owner->GetWorldMatrixSM()
				: *b.ownerMatrix;
			if (!ownerWorldChanged(currentWorld, b.ownerWorldSnapshot, b.hasOwnerWorldSnapshot))
				continue;

			const btTransform btT = ToBt(currentWorld);
			const bool transformChanged = !b.hasLastTransform || !BtTransformAlmostEqualLocal(b.lastTransform, btT);
			if (transformChanged)
			{
				b.body->setWorldTransform(btT);
				if (b.motionState) b.motionState->setWorldTransform(btT);
				b.lastTransform = btT;
				b.hasLastTransform = true;
			}

			const DirectX::XMFLOAT3 curScale = ExtractScale(currentWorld);
			const bool scaleChanged = b.shape && needScaleUpdate(b.lastScale, curScale);
			if (scaleChanged)
			{
				ApplyLocalScalingAndRefresh(b.shape, MakeSafeScale(currentWorld));
				b.lastScale = curScale;
			}

			if (transformChanged || scaleChanged)
			{
				b.body->activate(true);
				m_world->updateSingleAabb(b.body);
				moved = true;
			}
		}

		if (moved)
		{
			++m_collisionStateSerial;
			if (m_collisionStateSerial == 0) m_collisionStateSerial = 1;
		}

		if (runCollisionDetection && moved)
		{
			m_world->performDiscreteCollisionDetection();
			++m_collisionStateSerial;
			if (m_collisionStateSerial == 0) m_collisionStateSerial = 1;
		}
#else
		(void)runCollisionDetection;
#endif
	}

	bool PhysicsWorld::SetRigidBodyWorldTransform(BodyId id, const DirectX::SimpleMath::Matrix& world, bool clearVelocity)
	{
#if USE_BULLET_PHYSICS
		BodyEntry* e = FindBody(id);
		if (!e || !e->body) return false;

		const btTransform btT = ToBt(world);
		e->body->setWorldTransform(btT);
		if (e->motionState) e->motionState->setWorldTransform(btT);
		e->lastTransform = btT;
		e->hasLastTransform = true;
		e->ownerWorldSnapshot = world;
		e->hasOwnerWorldSnapshot = true;
		++m_collisionStateSerial;
		if (m_collisionStateSerial == 0) m_collisionStateSerial = 1;

		if (clearVelocity)
		{
			e->body->setLinearVelocity(btVector3(0, 0, 0));
			e->body->setAngularVelocity(btVector3(0, 0, 0));
			e->body->clearForces();
		}

		e->body->activate(true);
		if (m_world) m_world->updateSingleAabb(e->body);
		return true;
#else
		(void)id; (void)world; (void)clearVelocity;
		return false;
#endif
	}

	void PhysicsWorld::ResetSimulationClock(bool refreshCollisionState)
	{
		m_fixedStepAccumulator = 0.0f;
#if USE_BULLET_PHYSICS
		if (!m_world) return;

		SynchronizeOwnerTransforms(false);
		if (refreshCollisionState)
		{
			m_world->performDiscreteCollisionDetection();
			++m_collisionStateSerial;
			if (m_collisionStateSerial == 0) m_collisionStateSerial = 1;
		}
#else
		(void)refreshCollisionState;
#endif
	}

	void PhysicsWorld::Step(float dt)
	{
#if USE_BULLET_PHYSICS
		if (!m_world) return;

		if (!std::isfinite(dt) || dt <= 0.0f)
			return;

		const bool intentionalFastForward = GamePauseState::IsTimeFastForwarding();
		const float maxDelta = intentionalFastForward ? kMaxFastForwardPhysicsDeltaSeconds : kMaxPhysicsDeltaSeconds;
		const int maxStepsThisFrame = intentionalFastForward ? kMaxFastForwardPhysicsStepsPerFrame : kMaxPhysicsStepsPerFrame;
		dt = (std::min)(dt, maxDelta);

		// step前に、ECS/エディタで動いたTriggerとKinematicをBulletへ渡す。
		SynchronizeOwnerTransforms(false);

		// BulletのstepSimulation(dt, maxSubSteps, fixedStep)に可変dtを渡すと、
		// 16.6ms付近の揺れだけでも内部サブステップ数が変わり、当たり判定とCPU負荷が波打つ。
		// こちらで固定ステップを蓄積し、毎回 1/60 秒の stepSimulation(..., 0) だけを実行する。
		m_fixedStepAccumulator += dt;
		int stepCount = 0;
		while (m_fixedStepAccumulator >= kDefaultPhysicsFixedStep && stepCount < maxStepsThisFrame)
		{
			{
				Debug::CpuScope scope("Physics/stepSimulation");
				m_world->stepSimulation(kDefaultPhysicsFixedStep, 0);
			}
			m_fixedStepAccumulator -= kDefaultPhysicsFixedStep;
			++stepCount;
		}

		// 長いヒッチ後に未消化ステップを溜め続けると、復帰後に物理だけ重くなりfpsが再び落ちる。
		if (stepCount >= maxStepsThisFrame && m_fixedStepAccumulator > kDefaultPhysicsFixedStep)
		{
			m_fixedStepAccumulator = kDefaultPhysicsFixedStep;
		}

		// Bullet::stepSimulation 自身が collision detection を完了している。
		// Dynamic MotionState が owner matrix を書き戻した後は、付随TriggerのAABBだけを同期する。
		// performDiscreteCollisionDetection() をもう一度呼ぶと固定step境界だけ衝突検出が二重になり、
		// 大量Collider Sceneで周期的なframe spikeになるため実行しない。
		FlushPairCosts();
		if (stepCount > 0)
		{
			++m_collisionStateSerial;
			if (m_collisionStateSerial == 0) m_collisionStateSerial = 1;
			SynchronizeOwnerTransforms(false);
		}
#else
		(void)dt;
#endif
	}

	BodyId PhysicsWorld::CreateRigidBody(Transform* owner, const ShapeDesc& shape,
		float mass, CollisionGroup group, CollisionGroup mask, bool kinematic, void* user, uint32_t type)
	{
		if (!owner) return 0;

		BodyEntry entry{};
		entry.id = m_nextBodyId++;
		entry.owner = owner;

#if USE_BULLET_PHYSICS
		if (!m_world) return 0;

		struct TransformMotionState final : public btMotionState
		{
			Transform* t = nullptr;
			explicit TransformMotionState(Transform* tr) : t(tr) {}

			void getWorldTransform(btTransform& worldTrans) const override
			{
				if (!t)
				{
					worldTrans.setIdentity();
					return;
				}
				worldTrans = PhysicsWorld::ToBt(*t);
			}

			void setWorldTransform(const btTransform& worldTrans) override
			{
				if (!t) return;

				const btVector3 o = worldTrans.getOrigin();
				const btQuaternion q = worldTrans.getRotation();

				// Bullet 側の結果を Transform へ戻す。
				const DirectX::SimpleMath::Quaternion dq(q.x(), q.y(), q.z(), q.w());
				const DirectX::SimpleMath::Matrix w =
					DirectX::SimpleMath::Matrix::CreateScale(t->scale.x, t->scale.y, t->scale.z) *
					DirectX::SimpleMath::Matrix::CreateFromQuaternion(dq) *
					DirectX::SimpleMath::Matrix::CreateTranslation(o.x(), o.y(), o.z());

				t->SetWorldMatrix(w);
			}
		};

		entry.shape = CreateBulletShape(shape, &entry.meshInterface);
		if (entry.shape) ApplyLocalScalingAndRefresh(entry.shape, MakeSafeScale(*owner));
		entry.lastScale = owner->scale;

		entry.motionState = new TransformMotionState(owner);

		btVector3 inertia(0, 0, 0);
		if (mass > 0.0f)
		{
			entry.shape->calculateLocalInertia(mass, inertia);
		}

		btRigidBody::btRigidBodyConstructionInfo rbInfo(mass, entry.motionState, entry.shape, inertia);
		entry.body = new btRigidBody(rbInfo);
		entry.lastTransform = ToBt(*owner);
		entry.hasLastTransform = true;
		entry.ownerWorldSnapshot = owner->GetWorldMatrixSM();
		entry.hasOwnerWorldSnapshot = true;

		entry.body->setUserPointer(user ? user : owner);
		entry.body->setUserIndex(static_cast<int>(type));

		if (kinematic)
		{
			entry.body->setCollisionFlags(entry.body->getCollisionFlags() | btCollisionObject::CF_KINEMATIC_OBJECT);
			entry.body->setActivationState(DISABLE_DEACTIVATION);
		}
		ConfigureContinuousCollisionDetection(entry.body, entry.shape, mass, kinematic);

		const int g = static_cast<int>(ToMask(group));
		const int m = static_cast<int>(ToMask(mask));
		m_world->addRigidBody(entry.body, g, m);
		if (mass > 0.0f) entry.body->activate(true);
#else
		entry.shapeDesc = shape;
		entry.mass = mass;
		(void)group; (void)mask; (void)user; (void)kinematic; (void)user;
#endif

		m_bodyIndex[entry.id] = m_bodies.size();
		m_bodies.push_back(entry);
		++m_collisionStateSerial;
		if (m_collisionStateSerial == 0) m_collisionStateSerial = 1;
		if (kinematic)
		{
			m_kinematicBodyIndex[entry.id] = m_kinematicBodyIds.size();
			m_kinematicBodyIds.push_back(entry.id);
		}
		return entry.id;
	}


	BodyId PhysicsWorld::CreateRigidBody(DirectX::SimpleMath::Matrix* ownerWorld, const ShapeDesc& shape,
		float mass, CollisionGroup group, CollisionGroup mask, bool kinematic, void* user, uint32_t type)
	{
		if (!ownerWorld) return 0;

		BodyEntry entry{};
		entry.id = m_nextBodyId++;
		entry.owner = nullptr;
		entry.ownerMatrix = ownerWorld;
		entry.ownerIsMatrix = true;

#if USE_BULLET_PHYSICS
		if (!m_world) return 0;

		struct MatrixMotionState final : public btMotionState
		{
			DirectX::SimpleMath::Matrix* w = nullptr;
			explicit MatrixMotionState(DirectX::SimpleMath::Matrix* world) : w(world) {}

			void getWorldTransform(btTransform& worldTrans) const override
			{
				if (!w) { worldTrans.setIdentity(); return; }
				worldTrans = PhysicsWorld::ToBt(*w);
			}

			void setWorldTransform(const btTransform& worldTrans) override
			{
				if (!w) return;

				DirectX::SimpleMath::Vector3 s, tr;
				DirectX::SimpleMath::Quaternion rq;
				DirectX::SimpleMath::Matrix cur = *w;
				cur.Decompose(s, rq, tr);

				const btVector3 o = worldTrans.getOrigin();
				const btQuaternion q = worldTrans.getRotation();

				const DirectX::SimpleMath::Quaternion dq(q.x(), q.y(), q.z(), q.w());
				const DirectX::SimpleMath::Matrix nw =
					DirectX::SimpleMath::Matrix::CreateScale(s.x, s.y, s.z) *
					DirectX::SimpleMath::Matrix::CreateFromQuaternion(dq) *
					DirectX::SimpleMath::Matrix::CreateTranslation(o.x(), o.y(), o.z());

				*w = nw;
			}
		};

		entry.shape = CreateBulletShape(shape, &entry.meshInterface);
		if (entry.shape) ApplyLocalScalingAndRefresh(entry.shape, MakeSafeScale(*ownerWorld));
		entry.lastScale = ExtractScale(*ownerWorld);

		entry.motionState = new MatrixMotionState(ownerWorld);

		btVector3 inertia(0, 0, 0);
		if (mass > 0.0f)
		{
			entry.shape->calculateLocalInertia(mass, inertia);
		}

		btRigidBody::btRigidBodyConstructionInfo rbInfo(mass, entry.motionState, entry.shape, inertia);
		entry.body = new btRigidBody(rbInfo);
		entry.lastTransform = ToBt(*ownerWorld);
		entry.hasLastTransform = true;
		entry.ownerWorldSnapshot = *ownerWorld;
		entry.hasOwnerWorldSnapshot = true;

		entry.body->setUserPointer(user ? user : ownerWorld);
		entry.body->setUserIndex(static_cast<int>(type));

		if (kinematic)
		{
			entry.body->setCollisionFlags(entry.body->getCollisionFlags() | btCollisionObject::CF_KINEMATIC_OBJECT);
			entry.body->setActivationState(DISABLE_DEACTIVATION);
		}
		ConfigureContinuousCollisionDetection(entry.body, entry.shape, mass, kinematic);

		const int g = static_cast<int>(ToMask(group));
		const int m = static_cast<int>(ToMask(mask));
		m_world->addRigidBody(entry.body, g, m);
		if (mass > 0.0f) entry.body->activate(true);
#else
		entry.shapeDesc = shape;
		entry.mass = mass;
		(void)group; (void)mask; (void)user; (void)kinematic; (void)user;
#endif

		m_bodyIndex[entry.id] = m_bodies.size();
		m_bodies.push_back(entry);
		++m_collisionStateSerial;
		if (m_collisionStateSerial == 0) m_collisionStateSerial = 1;
		if (kinematic)
		{
			m_kinematicBodyIndex[entry.id] = m_kinematicBodyIds.size();
			m_kinematicBodyIds.push_back(entry.id);
		}
		return entry.id;
	}

	TriggerId PhysicsWorld::CreateTrigger(Transform* owner, const ShapeDesc& shape,
		CollisionGroup group, CollisionGroup mask, void* user, uint32_t type)
	{
		if (!owner) return 0;

		TriggerEntry entry{};
		entry.id = m_nextTriggerId++;
		entry.owner = owner;

#if USE_BULLET_PHYSICS
		if (!m_world) return 0;

		entry.shape = CreateBulletShape(shape, &entry.meshInterface);
		if (entry.shape) ApplyLocalScalingAndRefresh(entry.shape, MakeSafeScale(*owner));
		entry.lastScale = owner->scale;

		entry.ghost = new btPairCachingGhostObject();
		entry.ghost->setCollisionShape(entry.shape);
		entry.lastTransform = ToBt(*owner);
		entry.hasLastTransform = true;
		entry.ownerWorldSnapshot = owner->GetWorldMatrixSM();
		entry.hasOwnerWorldSnapshot = true;
		entry.ghost->setWorldTransform(entry.lastTransform);
		entry.ghost->setCollisionFlags(entry.ghost->getCollisionFlags() | btCollisionObject::CF_NO_CONTACT_RESPONSE);
		entry.ghost->setUserPointer(user ? user : owner);
		entry.ghost->setUserIndex(static_cast<int>(type));

		const int g = static_cast<int>(ToMask(group));
		const int m = static_cast<int>(ToMask(mask));
		m_world->addCollisionObject(entry.ghost, g, m);
#else
		entry.shapeDesc = shape;
		(void)group; (void)mask;
#endif

		m_triggerIndex[entry.id] = m_triggers.size();
		m_triggers.push_back(entry);
		++m_collisionStateSerial;
		if (m_collisionStateSerial == 0) m_collisionStateSerial = 1;
		return entry.id;
	}


	TriggerId PhysicsWorld::CreateTrigger(DirectX::SimpleMath::Matrix* ownerWorld, const ShapeDesc& shape,
		CollisionGroup group, CollisionGroup mask, void* user, uint32_t type)
	{
		if (!ownerWorld) return 0;

		TriggerEntry entry{};
		entry.id = m_nextTriggerId++;
		entry.owner = nullptr;
		entry.ownerMatrix = ownerWorld;
		entry.ownerIsMatrix = true;

#if USE_BULLET_PHYSICS
		if (!m_world) return 0;

		entry.shape = CreateBulletShape(shape, &entry.meshInterface);
		if (entry.shape) ApplyLocalScalingAndRefresh(entry.shape, MakeSafeScale(*ownerWorld));
		entry.lastScale = ExtractScale(*ownerWorld);

		entry.ghost = new btPairCachingGhostObject();
		entry.ghost->setCollisionShape(entry.shape);
		entry.lastTransform = ToBt(*ownerWorld);
		entry.hasLastTransform = true;
		entry.ownerWorldSnapshot = *ownerWorld;
		entry.hasOwnerWorldSnapshot = true;
		entry.ghost->setWorldTransform(entry.lastTransform);
		entry.ghost->setCollisionFlags(entry.ghost->getCollisionFlags() | btCollisionObject::CF_NO_CONTACT_RESPONSE);

		entry.ghost->setUserPointer(user ? user : ownerWorld);
		entry.ghost->setUserIndex(static_cast<int>(type));

		const int g = static_cast<int>(ToMask(group));
		const int m = static_cast<int>(ToMask(mask));
		m_world->addCollisionObject(entry.ghost, g, m);
#else
		entry.shapeDesc = shape;
		(void)group; (void)mask;
#endif

		m_triggerIndex[entry.id] = m_triggers.size();
		m_triggers.push_back(entry);
		++m_collisionStateSerial;
		if (m_collisionStateSerial == 0) m_collisionStateSerial = 1;
		return entry.id;
	}



#if USE_BULLET_PHYSICS
	BodyId PhysicsWorld::CreateRigidBodyWithBulletShape(Transform* owner,
		btCollisionShape* shapeOwned, btStridingMeshInterface* meshOwned,
		float mass, CollisionGroup group, CollisionGroup mask, bool kinematic, void* user, uint32_t type)
	{
		if (!owner || !shapeOwned || !m_world) return 0;

		if (!std::isfinite(mass) || mass < 0.0f) mass = 0.0f;
		if (kinematic) mass = 0.0f;

		const int st = shapeOwned->getShapeType();
		if (mass > 0.0f && (st == TRIANGLE_MESH_SHAPE_PROXYTYPE || st == SCALED_TRIANGLE_MESH_SHAPE_PROXYTYPE))
			mass = 0.0f;


		BodyEntry entry{};
		entry.id = m_nextBodyId++;
		entry.owner = owner;
		entry.shape = shapeOwned;
		entry.meshInterface = meshOwned;

		// Transform と Bullet MotionState を接続する。
		struct TransformMotionState final : public btMotionState
		{
			Transform* t = nullptr;
			explicit TransformMotionState(Transform* tr) : t(tr) {}

			void getWorldTransform(btTransform& worldTrans) const override
			{
				if (!t) { worldTrans.setIdentity(); return; }
				worldTrans = PhysicsWorld::ToBt(*t);
			}

			void setWorldTransform(const btTransform& worldTrans) override
			{
				if (!t) return;

				const btVector3 o = worldTrans.getOrigin();
				const btQuaternion q = worldTrans.getRotation();

				// Bullet 側の結果を Transform へ戻す。
				const DirectX::SimpleMath::Quaternion dq(q.x(), q.y(), q.z(), q.w());
				const DirectX::SimpleMath::Matrix w =
					DirectX::SimpleMath::Matrix::CreateScale(t->scale.x, t->scale.y, t->scale.z) *
					DirectX::SimpleMath::Matrix::CreateFromQuaternion(dq) *
					DirectX::SimpleMath::Matrix::CreateTranslation(o.x(), o.y(), o.z());

				t->SetWorldMatrix(w);
			}
		};

		ApplyLocalScalingAndRefresh(entry.shape, MakeSafeScale(*owner));
		entry.lastScale = owner->scale;
		entry.motionState = new TransformMotionState(owner);

		btVector3 inertia(0, 0, 0);
		if (mass > 0.0f) entry.shape->calculateLocalInertia(mass, inertia);

		btRigidBody::btRigidBodyConstructionInfo rbInfo(mass, entry.motionState, entry.shape, inertia);
		entry.body = new btRigidBody(rbInfo);
		entry.lastTransform = ToBt(*owner);
		entry.hasLastTransform = true;
		entry.ownerWorldSnapshot = owner->GetWorldMatrixSM();
		entry.hasOwnerWorldSnapshot = true;

		entry.body->setUserPointer(user ? user : owner);
		entry.body->setUserIndex(static_cast<int>(type));

		if (kinematic)
		{
			entry.body->setCollisionFlags(entry.body->getCollisionFlags() | btCollisionObject::CF_KINEMATIC_OBJECT);
			entry.body->setActivationState(DISABLE_DEACTIVATION);
		}
		ConfigureContinuousCollisionDetection(entry.body, entry.shape, mass, kinematic);

		const int g = static_cast<int>(ToMask(group));
		const int m = static_cast<int>(ToMask(mask));
		m_world->addRigidBody(entry.body, g, m);
		if (mass > 0.0f) entry.body->activate(true);

		m_bodyIndex[entry.id] = m_bodies.size();
		m_bodies.push_back(entry);
		++m_collisionStateSerial;
		if (m_collisionStateSerial == 0) m_collisionStateSerial = 1;
		if (kinematic)
		{
			m_kinematicBodyIndex[entry.id] = m_kinematicBodyIds.size();
			m_kinematicBodyIds.push_back(entry.id);
		}
		return entry.id;
	}



	BodyId PhysicsWorld::CreateRigidBodyWithBulletShape(DirectX::SimpleMath::Matrix* ownerWorld,
		btCollisionShape* shapeOwned, btStridingMeshInterface* meshOwned,
		float mass, CollisionGroup group, CollisionGroup mask, bool kinematic, void* user, uint32_t type)
	{
		if (!ownerWorld || !shapeOwned || !m_world) return 0;

		if (!std::isfinite(mass) || mass < 0.0f) mass = 0.0f;
		if (kinematic) mass = 0.0f;

		const int st =
			(shapeOwned->getShapeType() == TRIANGLE_MESH_SHAPE_PROXYTYPE) ||
			(shapeOwned->getShapeType() == SCALED_TRIANGLE_MESH_SHAPE_PROXYTYPE);
		if (st) mass = 0.0f;

		BodyEntry entry{};
		entry.id = m_nextBodyId++;
		entry.owner = nullptr;
		entry.ownerMatrix = ownerWorld;
		entry.ownerIsMatrix = true;

		struct MatrixMotionState final : public btMotionState
		{
			DirectX::SimpleMath::Matrix* w = nullptr;
			explicit MatrixMotionState(DirectX::SimpleMath::Matrix* world) : w(world) {}

			void getWorldTransform(btTransform& worldTrans) const override
			{
				if (!w) { worldTrans.setIdentity(); return; }
				worldTrans = PhysicsWorld::ToBt(*w);
			}

			void setWorldTransform(const btTransform& worldTrans) override
			{
				if (!w) return;

				DirectX::SimpleMath::Vector3 s, tr;
				DirectX::SimpleMath::Quaternion rq;
				DirectX::SimpleMath::Matrix cur = *w;
				cur.Decompose(s, rq, tr);

				const btVector3 o = worldTrans.getOrigin();
				const btQuaternion q = worldTrans.getRotation();

				const DirectX::SimpleMath::Quaternion dq(q.x(), q.y(), q.z(), q.w());
				const DirectX::SimpleMath::Matrix nw =
					DirectX::SimpleMath::Matrix::CreateScale(s.x, s.y, s.z) *
					DirectX::SimpleMath::Matrix::CreateFromQuaternion(dq) *
					DirectX::SimpleMath::Matrix::CreateTranslation(o.x(), o.y(), o.z());

				*w = nw;
			}
		};

		entry.shape = shapeOwned;
		entry.meshInterface = meshOwned;
		ApplyLocalScalingAndRefresh(entry.shape, MakeSafeScale(*ownerWorld));
		entry.lastScale = ExtractScale(*ownerWorld);
		entry.motionState = new MatrixMotionState(ownerWorld);

		btVector3 inertia(0, 0, 0);
		if (mass > 0.0f)
		{
			entry.shape->calculateLocalInertia(mass, inertia);
		}

		btRigidBody::btRigidBodyConstructionInfo rbInfo(mass, entry.motionState, entry.shape, inertia);
		entry.body = new btRigidBody(rbInfo);
		entry.lastTransform = ToBt(*ownerWorld);
		entry.hasLastTransform = true;
		entry.ownerWorldSnapshot = *ownerWorld;
		entry.hasOwnerWorldSnapshot = true;

		entry.body->setUserPointer(user ? user : ownerWorld);
		entry.body->setUserIndex(static_cast<int>(type));

		if (kinematic)
		{
			entry.body->setCollisionFlags(entry.body->getCollisionFlags() | btCollisionObject::CF_KINEMATIC_OBJECT);
			entry.body->setActivationState(DISABLE_DEACTIVATION);
		}
		ConfigureContinuousCollisionDetection(entry.body, entry.shape, mass, kinematic);

		const int g = static_cast<int>(ToMask(group));
		const int m = static_cast<int>(ToMask(mask));
		m_world->addRigidBody(entry.body, g, m);
		if (mass > 0.0f) entry.body->activate(true);

		m_bodyIndex[entry.id] = m_bodies.size();
		m_bodies.push_back(entry);
		++m_collisionStateSerial;
		if (m_collisionStateSerial == 0) m_collisionStateSerial = 1;
		if (kinematic)
		{
			m_kinematicBodyIndex[entry.id] = m_kinematicBodyIds.size();
			m_kinematicBodyIds.push_back(entry.id);
		}
		return entry.id;
	}


	BodyId PhysicsWorld::CreateStaticRigidBodyWithWorldBakedBulletShape(
		btCollisionShape* shapeOwned, btStridingMeshInterface* meshOwned,
		CollisionGroup group, CollisionGroup mask, void* user, uint32_t type)
	{
		if (!shapeOwned || !m_world) return 0;

		BodyEntry entry{};
		entry.id = m_nextBodyId++;
		entry.owner = nullptr;
		entry.ownerMatrix = nullptr;
		entry.ownerIsMatrix = false;
		entry.shape = shapeOwned;
		entry.meshInterface = meshOwned;

		// 頂点が最終ワールド座標なので、Bullet側では追加のScale/回転/移動を一切掛けない。
		ApplyLocalScalingAndRefresh(entry.shape, btVector3(1.0f, 1.0f, 1.0f));
		entry.lastScale = DirectX::XMFLOAT3(1.0f, 1.0f, 1.0f);
		entry.motionState = nullptr;

		btRigidBody::btRigidBodyConstructionInfo rbInfo(0.0f, nullptr, entry.shape, btVector3(0, 0, 0));
		entry.body = new btRigidBody(rbInfo);
		entry.lastTransform.setIdentity();
		entry.hasLastTransform = true;
		entry.body->setWorldTransform(entry.lastTransform);
		entry.body->setUserPointer(user);
		entry.body->setUserIndex(static_cast<int>(type));

		const int g = static_cast<int>(ToMask(group));
		const int m = static_cast<int>(ToMask(mask));
		m_world->addRigidBody(entry.body, g, m);

		m_bodyIndex[entry.id] = m_bodies.size();
		m_bodies.push_back(entry);
		++m_collisionStateSerial;
		if (m_collisionStateSerial == 0) m_collisionStateSerial = 1;
		return entry.id;
	}


	TriggerId PhysicsWorld::CreateTriggerWithBulletShape(Transform* owner,
		btCollisionShape* shapeOwned, btStridingMeshInterface* meshOwned,
		CollisionGroup group, CollisionGroup mask, void* user, uint32_t type)
	{
		if (!owner || !shapeOwned || !m_world) return 0;

		TriggerEntry entry{};
		entry.id = m_nextTriggerId++;
		entry.owner = owner;
		entry.shape = shapeOwned;
		entry.meshInterface = meshOwned;

		ApplyLocalScalingAndRefresh(entry.shape, MakeSafeScale(*owner));
		entry.lastScale = owner->scale;

		entry.ghost = new btPairCachingGhostObject();
		entry.ghost->setCollisionShape(entry.shape);
		entry.lastTransform = ToBt(*owner);
		entry.hasLastTransform = true;
		entry.ownerWorldSnapshot = owner->GetWorldMatrixSM();
		entry.hasOwnerWorldSnapshot = true;
		entry.ghost->setWorldTransform(entry.lastTransform);
		entry.ghost->setCollisionFlags(entry.ghost->getCollisionFlags() | btCollisionObject::CF_NO_CONTACT_RESPONSE);
		entry.ghost->setUserPointer(user ? user : owner);
		entry.ghost->setUserIndex(static_cast<int>(type));

		const int g = static_cast<int>(ToMask(group));
		const int m = static_cast<int>(ToMask(mask));
		m_world->addCollisionObject(entry.ghost, g, m);

		m_triggerIndex[entry.id] = m_triggers.size();
		m_triggers.push_back(entry);
		++m_collisionStateSerial;
		if (m_collisionStateSerial == 0) m_collisionStateSerial = 1;
		return entry.id;
	}



	TriggerId PhysicsWorld::CreateTriggerWithBulletShape(DirectX::SimpleMath::Matrix* ownerWorld,
		btCollisionShape* shapeOwned, btStridingMeshInterface* meshOwned,
		CollisionGroup group, CollisionGroup mask, void* user, uint32_t type)
	{
		if (!ownerWorld || !shapeOwned || !m_world) return 0;

		TriggerEntry entry{};
		entry.id = m_nextTriggerId++;
		entry.owner = nullptr;
		entry.ownerMatrix = ownerWorld;
		entry.ownerIsMatrix = true;

		entry.shape = shapeOwned;
		entry.meshInterface = meshOwned;
		ApplyLocalScalingAndRefresh(entry.shape, MakeSafeScale(*ownerWorld));
		entry.lastScale = ExtractScale(*ownerWorld);

		entry.ghost = new btPairCachingGhostObject();
		entry.ghost->setCollisionShape(entry.shape);
		entry.lastTransform = ToBt(*ownerWorld);
		entry.hasLastTransform = true;
		entry.ownerWorldSnapshot = *ownerWorld;
		entry.hasOwnerWorldSnapshot = true;
		entry.ghost->setWorldTransform(entry.lastTransform);
		entry.ghost->setCollisionFlags(entry.ghost->getCollisionFlags() | btCollisionObject::CF_NO_CONTACT_RESPONSE);

		entry.ghost->setUserPointer(user ? user : ownerWorld);
		entry.ghost->setUserIndex(static_cast<int>(type));

		const int g = static_cast<int>(ToMask(group));
		const int m = static_cast<int>(ToMask(mask));
		m_world->addCollisionObject(entry.ghost, g, m);

		m_triggerIndex[entry.id] = m_triggers.size();
		m_triggers.push_back(entry);
		++m_collisionStateSerial;
		if (m_collisionStateSerial == 0) m_collisionStateSerial = 1;
		return entry.id;
	}

#endif

	void PhysicsWorld::DestroyRigidBody(BodyId id)
	{
		if (id == 0) return;

		const auto found = m_bodyIndex.find(id);
		if (found == m_bodyIndex.end()) return;

		const size_t index = found->second;
		if (index >= m_bodies.size())
		{
			m_bodyIndex.erase(found);
			return;
		}

		const auto kinematicFound = m_kinematicBodyIndex.find(id);
		if (kinematicFound != m_kinematicBodyIndex.end())
		{
			const size_t kinematicIndex = kinematicFound->second;
			const size_t kinematicLast = m_kinematicBodyIds.size() - 1u;
			m_kinematicBodyIndex.erase(kinematicFound);
			if (kinematicIndex != kinematicLast)
			{
				m_kinematicBodyIds[kinematicIndex] = m_kinematicBodyIds[kinematicLast];
				m_kinematicBodyIndex[m_kinematicBodyIds[kinematicIndex]] = kinematicIndex;
			}
			m_kinematicBodyIds.pop_back();
		}

		BodyEntry& entry = m_bodies[index];
#if USE_BULLET_PHYSICS
		if (m_world && entry.body)
		{
			m_world->removeRigidBody(entry.body);
		}
		delete entry.body;
		delete entry.motionState;
		DeleteCollisionShapeRecursive(entry.shape);
		delete entry.meshInterface;
#endif

		const size_t last = m_bodies.size() - 1u;
		m_bodyIndex.erase(found);
		if (index != last)
		{
			m_bodies[index] = std::move(m_bodies[last]);
			m_bodyIndex[m_bodies[index].id] = index;
		}
		m_bodies.pop_back();
		++m_collisionStateSerial;
		if (m_collisionStateSerial == 0) m_collisionStateSerial = 1;
	}

	void PhysicsWorld::RefreshBodyShapeBounds(BodyId id)
	{
#if USE_BULLET_PHYSICS
		if (id == 0 || !m_world) return;
		BodyEntry* entry = FindBody(id);
		if (!entry || !entry->body || !entry->shape) return;

		// 子の姿勢を変えた compound は、自分の AABB を作り直さないと
		// ブロードフェーズが古い箱のままになり、離れた所で当たったままになる。
		if (entry->shape->isCompound())
		{
			static_cast<btCompoundShape*>(entry->shape)->recalculateLocalAabb();
		}
		entry->body->activate(true);
		m_world->updateSingleAabb(entry->body);
		++m_collisionStateSerial;
		if (m_collisionStateSerial == 0) m_collisionStateSerial = 1;
#else
		(void)id;
#endif
	}

	void PhysicsWorld::RefreshTriggerShapeBounds(TriggerId id)
	{
#if USE_BULLET_PHYSICS
		if (id == 0 || !m_world) return;
		TriggerEntry* entry = FindTrigger(id);
		if (!entry || !entry->ghost || !entry->shape) return;

		if (entry->shape->isCompound())
		{
			static_cast<btCompoundShape*>(entry->shape)->recalculateLocalAabb();
		}
		m_world->updateSingleAabb(entry->ghost);
		++m_collisionStateSerial;
		if (m_collisionStateSerial == 0) m_collisionStateSerial = 1;
#else
		(void)id;
#endif
	}

	void PhysicsWorld::DestroyTrigger(TriggerId id)
	{
		if (id == 0) return;

		const auto found = m_triggerIndex.find(id);
		if (found == m_triggerIndex.end()) return;

		const size_t index = found->second;
		if (index >= m_triggers.size())
		{
			m_triggerIndex.erase(found);
			return;
		}

		TriggerEntry& entry = m_triggers[index];
#if USE_BULLET_PHYSICS
		if (m_world && entry.ghost)
		{
			m_world->removeCollisionObject(entry.ghost);
		}
		delete entry.ghost;
		DeleteCollisionShapeRecursive(entry.shape);
		delete entry.meshInterface;
#endif

		const size_t last = m_triggers.size() - 1u;
		m_triggerIndex.erase(found);
		if (index != last)
		{
			m_triggers[index] = std::move(m_triggers[last]);
			m_triggerIndex[m_triggers[index].id] = index;
		}
		m_triggers.pop_back();
		++m_collisionStateSerial;
		if (m_collisionStateSerial == 0) m_collisionStateSerial = 1;
	}

	bool PhysicsWorld::HasTrigger(TriggerId id) const
	{
		return id != 0 && m_triggerIndex.find(id) != m_triggerIndex.end();
	}


	void PhysicsWorld::SetGravity(const XMFLOAT3& g)
	{
#if USE_BULLET_PHYSICS
		if (!m_world) return;
		m_world->setGravity(btVector3(g.x, g.y, g.z));
#else
		(void)g;
#endif
	}

	void PhysicsWorld::SetLinearVelocity(BodyId id, const XMFLOAT3& v)
	{
#if USE_BULLET_PHYSICS
		const BodyEntry* e = FindBody(id);
		if (!e || !e->body) return;
		e->body->setLinearVelocity(btVector3(v.x, v.y, v.z));
#else
		(void)id; (void)v;
#endif
	}

	XMFLOAT3 PhysicsWorld::GetLinearVelocity(BodyId id) const
	{
#if USE_BULLET_PHYSICS
		const BodyEntry* e = FindBody(id);
		if (!e || !e->body) return XMFLOAT3(0, 0, 0);
		const btVector3 v = e->body->getLinearVelocity();
		return XMFLOAT3(v.x(), v.y(), v.z());
#else
		(void)id;
		return XMFLOAT3(0, 0, 0);
#endif
	}

	void PhysicsWorld::ApplyCentralImpulse(BodyId id, const XMFLOAT3& impulse)
	{
#if USE_BULLET_PHYSICS
		const BodyEntry* e = FindBody(id);
		if (!e || !e->body) return;
		e->body->activate(true);
		e->body->applyCentralImpulse(btVector3(impulse.x, impulse.y, impulse.z));
#else
		(void)id; (void)impulse;
#endif
	}

	bool PhysicsWorld::ApplyCentralImpulseToUser(void* userPtr, const XMFLOAT3& impulse)
	{
#if USE_BULLET_PHYSICS
		if (!m_world || !userPtr) return false;

		for (auto& e : m_bodies)
		{
			if (e.body && e.body->getUserPointer() == userPtr)
			{
				e.body->activate(true);
				e.body->applyCentralImpulse(btVector3(impulse.x, impulse.y, impulse.z));
				return true;
			}
		}
		return false;
#else
		(void)userPtr; (void)impulse;
		return false;
#endif
	}

	void PhysicsWorld::ApplyTorqueImpulse(BodyId id, const XMFLOAT3& torqueImpulse)
	{
#if USE_BULLET_PHYSICS
		const BodyEntry* e = FindBody(id);
		if (!e || !e->body) return;
		e->body->activate(true);
		e->body->applyTorqueImpulse(btVector3(torqueImpulse.x, torqueImpulse.y, torqueImpulse.z));
#else
		(void)id; (void)torqueImpulse;
#endif
	}

	void PhysicsWorld::SetAngularVelocity(BodyId id, const XMFLOAT3& v)
	{
#if USE_BULLET_PHYSICS
		const BodyEntry* e = FindBody(id);
		if (!e || !e->body) return;
		e->body->setAngularVelocity(btVector3(v.x, v.y, v.z));
#else
		(void)id; (void)v;
#endif
	}

	XMFLOAT3 PhysicsWorld::GetAngularVelocity(BodyId id) const
	{
#if USE_BULLET_PHYSICS
		const BodyEntry* e = FindBody(id);
		if (!e || !e->body) return XMFLOAT3(0, 0, 0);
		const btVector3 v = e->body->getAngularVelocity();
		return XMFLOAT3(v.x(), v.y(), v.z());
#else
		(void)id;
		return XMFLOAT3(0, 0, 0);
#endif
	}

	void PhysicsWorld::SetFriction(BodyId id, float friction)
	{
#if USE_BULLET_PHYSICS
		const BodyEntry* e = FindBody(id);
		if (!e || !e->body) return;
		e->body->setFriction(friction);
#else
		(void)id; (void)friction;
#endif
	}

	void PhysicsWorld::SetRestitution(BodyId id, float restitution)
	{
#if USE_BULLET_PHYSICS
		const BodyEntry* e = FindBody(id);
		if (!e || !e->body) return;
		e->body->setRestitution(restitution);
#else
		(void)id; (void)restitution;
#endif
	}

	void PhysicsWorld::SetDamping(BodyId id, float linear, float angular)
	{
#if USE_BULLET_PHYSICS
		const BodyEntry* e = FindBody(id);
		if (!e || !e->body) return;
		e->body->setDamping(linear, angular);
#else
		(void)id; (void)linear; (void)angular;
#endif
	}

	void PhysicsWorld::SetLinearFactor(BodyId id, const XMFLOAT3& factor)
	{
#if USE_BULLET_PHYSICS
		const BodyEntry* e = FindBody(id);
		if (!e || !e->body) return;
		e->body->setLinearFactor(btVector3(factor.x, factor.y, factor.z));
#else
		(void)id; (void)factor;
#endif
	}

	void PhysicsWorld::SetAngularFactor(BodyId id, const XMFLOAT3& factor)
	{
#if USE_BULLET_PHYSICS
		const BodyEntry* e = FindBody(id);
		if (!e || !e->body) return;
		e->body->setAngularFactor(btVector3(factor.x, factor.y, factor.z));
#else
		(void)id; (void)factor;
#endif
	}

	void PhysicsWorld::LockTranslation(BodyId id, bool lockX, bool lockY, bool lockZ)
	{
		SetLinearFactor(id, XMFLOAT3(lockX ? 0.0f : 1.0f, lockY ? 0.0f : 1.0f, lockZ ? 0.0f : 1.0f));
	}

	void PhysicsWorld::LockRotation(BodyId id, bool lockX, bool lockY, bool lockZ)
	{
		SetAngularFactor(id, XMFLOAT3(lockX ? 0.0f : 1.0f, lockY ? 0.0f : 1.0f, lockZ ? 0.0f : 1.0f));
	}

	bool PhysicsWorld::Raycast(const XMFLOAT3& from, const XMFLOAT3& to, RaycastHit& out, CollisionGroup mask)
	{
		return RaycastIgnoringUser(from, to, out, nullptr, mask, static_cast<uint32_t>(CollisionType::All));
	}

	bool PhysicsWorld::Raycast(const XMFLOAT3& from, const XMFLOAT3& to, RaycastHit& out, CollisionGroup mask, uint32_t typeMask)
	{
		return RaycastIgnoringUser(from, to, out, nullptr, mask, typeMask);
	}

	bool PhysicsWorld::RaycastIgnoringUser(const XMFLOAT3& from, const XMFLOAT3& to, RaycastHit& out,
		void* ignoredUser, CollisionGroup mask)
	{
		return RaycastIgnoringUser(from, to, out, ignoredUser, mask, static_cast<uint32_t>(CollisionType::All));
	}

	bool PhysicsWorld::RaycastIgnoringUser(const XMFLOAT3& from, const XMFLOAT3& to, RaycastHit& out,
		void* ignoredUser, CollisionGroup mask, uint32_t typeMask)
	{
#if USE_BULLET_PHYSICS
		out = RaycastHit{};
		if (!m_world) return false;

		const btVector3 bFrom(from.x, from.y, from.z);
		const btVector3 bTo(to.x, to.y, to.z);

		btCollisionWorld::AllHitsRayResultCallback cb(bFrom, bTo);
		cb.m_collisionFilterGroup = static_cast<short>(ToMask(CollisionGroup::Ray));
		cb.m_collisionFilterMask = static_cast<short>(ToMask(mask));
		m_world->rayTest(bFrom, bTo, cb);

		if (!cb.hasHit())
		{
			if (m_debugDrawEnabled && !m_suppressDebugRayRecording)
			{
				DebugRay dr{};
				dr.from = from;
				dr.to = to;
				dr.hit = false;
				dr.ttl = 2;
				if (m_dbgRays.size() > 256) m_dbgRays.erase(m_dbgRays.begin());
				m_dbgRays.push_back(dr);
			}
			return false;
		}

		float bestFrac = 1.0f;
		int bestIdx = -1;
		for (int i = 0; i < (int)cb.m_hitFractions.size(); ++i)
		{
			const btCollisionObject* obj = cb.m_collisionObjects[i];
			if (!obj) continue;
			if (ignoredUser && obj->getUserPointer() == ignoredUser) continue;

			const uint32_t t = GetTypeMaskFromBt(obj);
			if (typeMask != 0u && !HasAnyType(t, typeMask)) continue;

			const float f = cb.m_hitFractions[i];
			if (f < bestFrac)
			{
				bestFrac = f;
				bestIdx = i;
			}
		}

		if (bestIdx < 0)
		{
			if (m_debugDrawEnabled && !m_suppressDebugRayRecording)
			{
				DebugRay dr{};
				dr.from = from;
				dr.to = to;
				dr.hit = false;
				dr.ttl = 2;
				if (m_dbgRays.size() > 256) m_dbgRays.erase(m_dbgRays.begin());
				m_dbgRays.push_back(dr);
			}
			return false;
		}

		out.hit = true;
		out.fraction = bestFrac;
		const btVector3 p = cb.m_hitPointWorld[bestIdx];
		const btVector3 n = cb.m_hitNormalWorld[bestIdx];
		out.point = XMFLOAT3((float)p.x(), (float)p.y(), (float)p.z());
		out.normal = XMFLOAT3((float)n.x(), (float)n.y(), (float)n.z());
		out.user = cb.m_collisionObjects[bestIdx]->getUserPointer();
		out.type = GetTypeMaskFromBt(cb.m_collisionObjects[bestIdx]);

		if (m_debugDrawEnabled && !m_suppressDebugRayRecording)
		{
			DebugRay dr{};
			dr.from = from;
			dr.to = to;
			dr.hit = true;
			dr.hitPoint = out.point;
			dr.hitNormal = out.normal;
			dr.ttl = 2;
			if (m_dbgRays.size() > 256) m_dbgRays.erase(m_dbgRays.begin());
			m_dbgRays.push_back(dr);
		}
		return true;
#else
		(void)from; (void)to; (void)out; (void)ignoredUser; (void)mask; (void)typeMask;
		return false;
#endif
	}

	bool PhysicsWorld::RaycastIgnoringUserByGroupOnly(const XMFLOAT3& from, const XMFLOAT3& to, RaycastHit& out,
		void* ignoredUser, CollisionGroup mask, uint32_t typeMask)
	{
#if USE_BULLET_PHYSICS
		out = RaycastHit{};
		if (!m_world) return false;

		const btVector3 bFrom(from.x, from.y, from.z);
		const btVector3 bTo(to.x, to.y, to.z);

		struct GroupOnlyClosestRayResultCallback final : public btCollisionWorld::ClosestRayResultCallback
		{
			void* ignoredUserPtr = nullptr;
			uint16_t acceptedGroups = 0;
			uint32_t acceptedTypes = 0u;

			GroupOnlyClosestRayResultCallback(const btVector3& rayFromWorld, const btVector3& rayToWorld,
				void* ignored, uint16_t groups, uint32_t types)
				: btCollisionWorld::ClosestRayResultCallback(rayFromWorld, rayToWorld)
				, ignoredUserPtr(ignored)
				, acceptedGroups(groups)
				, acceptedTypes(types)
			{
				m_collisionFilterGroup = static_cast<short>(ToMask(CollisionGroup::Ray));
				m_collisionFilterMask = static_cast<short>(groups);
			}

			bool needsCollision(btBroadphaseProxy* proxy0) const override
			{
				if (!proxy0) return false;

				// 相手側maskにRayが含まれるかは見ない。呼び出し側が指定したGroupで候補を絞る。
				if ((static_cast<uint16_t>(proxy0->m_collisionFilterGroup) & acceptedGroups) == 0)
					return false;

				// type/ignoredUserを三角形Ray判定の後で捨てると、巨大なTriMesh/GImpactを無駄に走査する。
				// broadphase proxyのclientObjectから先に判定し、不要なMesh narrowphase自体を開始しない。
				const auto* obj = static_cast<const btCollisionObject*>(proxy0->m_clientObject);
				if (!obj) return true;
				if (ignoredUserPtr && obj->getUserPointer() == ignoredUserPtr) return false;

				const uint32_t t = GetTypeMaskFromBt(obj);
				return acceptedTypes == 0u || HasAnyType(t, acceptedTypes);
			}

			btScalar addSingleResult(btCollisionWorld::LocalRayResult& rayResult, bool normalInWorldSpace) override
			{
				const btCollisionObject* obj = rayResult.m_collisionObject;
				if (!obj) return btScalar(1.0);
				if (ignoredUserPtr && obj->getUserPointer() == ignoredUserPtr) return btScalar(1.0);

				const uint32_t t = GetTypeMaskFromBt(obj);
				if (acceptedTypes != 0u && !HasAnyType(t, acceptedTypes)) return btScalar(1.0);

				return btCollisionWorld::ClosestRayResultCallback::addSingleResult(rayResult, normalInWorldSpace);
			}
		};

		// 足元判定は「全Hit収集→後から最短選択」にする必要がない。
		// 巨大な地面Meshや重複する地形でAllHitsの配列を毎Ray生成すると、GameSceneのPlayer更新だけで
		// CPU負荷が跳ねやすいため、filter済みのClosest callbackで最初から最短の有効Hitだけ保持する。
		GroupOnlyClosestRayResultCallback cb(bFrom, bTo, ignoredUser, ToMask(mask), typeMask);
		m_world->rayTest(bFrom, bTo, cb);

		if (!cb.hasHit())
		{
			if (m_debugDrawEnabled && !m_suppressDebugRayRecording)
			{
				DebugRay dr{};
				dr.from = from;
				dr.to = to;
				dr.hit = false;
				dr.ttl = 2;
				if (m_dbgRays.size() > 256) m_dbgRays.erase(m_dbgRays.begin());
				m_dbgRays.push_back(dr);
			}
			return false;
		}

		out.hit = true;
		out.fraction = std::clamp(static_cast<float>(cb.m_closestHitFraction), 0.0f, 1.0f);
		out.point = XMFLOAT3((float)cb.m_hitPointWorld.x(), (float)cb.m_hitPointWorld.y(), (float)cb.m_hitPointWorld.z());
		out.normal = XMFLOAT3((float)cb.m_hitNormalWorld.x(), (float)cb.m_hitNormalWorld.y(), (float)cb.m_hitNormalWorld.z());
		out.user = cb.m_collisionObject ? cb.m_collisionObject->getUserPointer() : nullptr;
		out.type = cb.m_collisionObject ? GetTypeMaskFromBt(cb.m_collisionObject) : static_cast<uint32_t>(CollisionType::Default);

		if (m_debugDrawEnabled && !m_suppressDebugRayRecording)
		{
			DebugRay dr{};
			dr.from = from;
			dr.to = to;
			dr.hit = true;
			dr.hitPoint = out.point;
			dr.hitNormal = out.normal;
			dr.ttl = 2;
			if (m_dbgRays.size() > 256) m_dbgRays.erase(m_dbgRays.begin());
			m_dbgRays.push_back(dr);
		}
		return true;
#else
		(void)from; (void)to; (void)out; (void)ignoredUser; (void)mask; (void)typeMask;
		return false;
#endif
	}


	bool PhysicsWorld::CapsuleCastIgnoringUserByGroupOnly(const XMFLOAT3& fromCenter, const XMFLOAT3& toCenter,
		float radius, float height, RaycastHit& out, void* ignoredUser, CollisionGroup mask, uint32_t typeMask)
	{
		return CapsuleCastIgnoringUsersByGroupOnly(fromCenter, toCenter, radius, height, out, ignoredUser, nullptr, mask, typeMask);
	}

	bool PhysicsWorld::CapsuleCastIgnoringUsersByGroupOnly(const XMFLOAT3& fromCenter, const XMFLOAT3& toCenter,
		float radius, float height, RaycastHit& out, void* ignoredUser, void* ignoredUser2, CollisionGroup mask, uint32_t typeMask)
	{
#if USE_BULLET_PHYSICS
		out = RaycastHit{};
		if (!m_world) return false;

		if (!std::isfinite(radius) || radius <= 0.0f) radius = 0.01f;
		if (!std::isfinite(height) || height <= 0.0f) height = 0.01f;

		btCapsuleShape capsule(radius, height);
		capsule.setMargin(kDefaultCollisionMargin);

		btTransform from;
		from.setIdentity();
		from.setOrigin(btVector3(fromCenter.x, fromCenter.y, fromCenter.z));

		btTransform to;
		to.setIdentity();
		to.setOrigin(btVector3(toCenter.x, toCenter.y, toCenter.z));

		struct GroupOnlyClosestConvexResultCallback final : public btCollisionWorld::ClosestConvexResultCallback
		{
			void* ignoredUserPtr = nullptr;
			void* ignoredUserPtr2 = nullptr;
			uint16_t acceptedGroups = 0;
			uint32_t acceptedTypes = 0u;

			GroupOnlyClosestConvexResultCallback(const btVector3& fromWorld, const btVector3& toWorld,
				void* ignored, void* ignored2, uint16_t groups, uint32_t types)
				: btCollisionWorld::ClosestConvexResultCallback(fromWorld, toWorld)
				, ignoredUserPtr(ignored)
				, ignoredUserPtr2(ignored2)
				, acceptedGroups(groups)
				, acceptedTypes(types)
			{
				m_collisionFilterGroup = static_cast<short>(ToMask(CollisionGroup::Ray));
				m_collisionFilterMask = static_cast<short>(groups);
			}

			bool needsCollision(btBroadphaseProxy* proxy0) const override
			{
				if (!proxy0) return false;
				if ((static_cast<uint16_t>(proxy0->m_collisionFilterGroup) & acceptedGroups) == 0)
					return false;

				const auto* obj = static_cast<const btCollisionObject*>(proxy0->m_clientObject);
				if (!obj) return true;
				if (ignoredUserPtr && obj->getUserPointer() == ignoredUserPtr) return false;
				if (ignoredUserPtr2 && obj->getUserPointer() == ignoredUserPtr2) return false;

				const uint32_t t = GetTypeMaskFromBt(obj);
				return acceptedTypes == 0u || HasAnyType(t, acceptedTypes);
			}

			btScalar addSingleResult(btCollisionWorld::LocalConvexResult& convexResult, bool normalInWorldSpace) override
			{
				const btCollisionObject* obj = convexResult.m_hitCollisionObject;
				if (!obj) return btScalar(1.0);
				if (ignoredUserPtr && obj->getUserPointer() == ignoredUserPtr) return btScalar(1.0);
				if (ignoredUserPtr2 && obj->getUserPointer() == ignoredUserPtr2) return btScalar(1.0);

				const uint32_t t = GetTypeMaskFromBt(obj);
				if (acceptedTypes != 0u && !HasAnyType(t, acceptedTypes)) return btScalar(1.0);

				return btCollisionWorld::ClosestConvexResultCallback::addSingleResult(convexResult, normalInWorldSpace);
			}
		};

		GroupOnlyClosestConvexResultCallback cb(
			from.getOrigin(),
			to.getOrigin(),
			ignoredUser,
			ignoredUser2,
			ToMask(mask),
			typeMask);

		m_world->convexSweepTest(&capsule, from, to, cb, btScalar(0.0));
		if (!cb.hasHit())
		{
			if (m_debugDrawEnabled)
			{
				DebugCapsule dc{};
				dc.center = fromCenter;
				dc.radius = radius;
				dc.height = height;
				dc.color = XMFLOAT4(1.0f, 1.0f, 0.2f, 1.0f);
				dc.ttl = 2;
				if (m_dbgCapsules.size() > 256) m_dbgCapsules.erase(m_dbgCapsules.begin());
				m_dbgCapsules.push_back(dc);
			}
			return false;
		}

		out.hit = true;
		out.fraction = std::clamp(static_cast<float>(cb.m_closestHitFraction), 0.0f, 1.0f);
		out.point = XMFLOAT3((float)cb.m_hitPointWorld.x(), (float)cb.m_hitPointWorld.y(), (float)cb.m_hitPointWorld.z());
		out.normal = XMFLOAT3((float)cb.m_hitNormalWorld.x(), (float)cb.m_hitNormalWorld.y(), (float)cb.m_hitNormalWorld.z());
		out.user = cb.m_hitCollisionObject ? cb.m_hitCollisionObject->getUserPointer() : nullptr;
		out.type = cb.m_hitCollisionObject ? GetTypeMaskFromBt(cb.m_hitCollisionObject) : static_cast<uint32_t>(CollisionType::Default);

		if (m_debugDrawEnabled)
		{
			DebugCapsule dc{};
			dc.center = XMFLOAT3(
				fromCenter.x + (toCenter.x - fromCenter.x) * out.fraction,
				fromCenter.y + (toCenter.y - fromCenter.y) * out.fraction,
				fromCenter.z + (toCenter.z - fromCenter.z) * out.fraction);
			dc.radius = radius;
			dc.height = height;
			dc.color = XMFLOAT4(1.0f, 0.2f, 0.2f, 1.0f);
			dc.ttl = 2;
			if (m_dbgCapsules.size() > 256) m_dbgCapsules.erase(m_dbgCapsules.begin());
			m_dbgCapsules.push_back(dc);
		}
		return true;
#else
		(void)fromCenter; (void)toCenter; (void)radius; (void)height; (void)out; (void)ignoredUser; (void)ignoredUser2; (void)mask; (void)typeMask;
		return false;
#endif
	}


#if USE_BULLET_PHYSICS
	namespace
	{
		// contactTest 用のその場限りのカプセル (応答なし)。
		struct CapsuleProbe
		{
			btCapsuleShape capsule;
			btCollisionObject object;

			CapsuleProbe(const XMFLOAT3& center, float radius, float height)
				: capsule(radius, height)
			{
				capsule.setMargin(kDefaultCollisionMargin);
				object.setCollisionShape(&capsule);
				object.setCollisionFlags(object.getCollisionFlags() | btCollisionObject::CF_NO_CONTACT_RESPONSE);
				btTransform transform;
				transform.setIdentity();
				transform.setOrigin(btVector3(center.x, center.y, center.z));
				object.setWorldTransform(transform);
			}
		};

		// カプセル Probe の接触を、Group・Type・無視する User で絞り込む共通部分。
		struct CapsuleProbeContactCallback : public btCollisionWorld::ContactResultCallback
		{
			const btCollisionObject* self = nullptr;
			void* ignoredUserPtr = nullptr;
			uint16_t acceptedGroups = 0;
			uint32_t acceptedTypes = 0u;

			CapsuleProbeContactCallback(const btCollisionObject* probe, void* ignoredUser, CollisionGroup mask, uint32_t typeMask)
				: self(probe), ignoredUserPtr(ignoredUser), acceptedGroups(ToMask(mask)), acceptedTypes(typeMask)
			{
				m_collisionFilterGroup = static_cast<short>(ToMask(CollisionGroup::Ray));
				m_collisionFilterMask = static_cast<short>(ToMask(mask));
			}

			bool needsCollision(btBroadphaseProxy* proxy0) const override
			{
				if (!proxy0) return false;
				if ((static_cast<uint16_t>(proxy0->m_collisionFilterGroup) & acceptedGroups) == 0) return false;
				const auto* obj = static_cast<const btCollisionObject*>(proxy0->m_clientObject);
				if (!obj) return true;
				if (obj == self) return false;
				if (ignoredUserPtr && obj->getUserPointer() == ignoredUserPtr) return false;
				return acceptedTypes == 0u || HasAnyType(GetTypeMaskFromBt(obj), acceptedTypes);
			}

			// 接触の相手。Probe 自身・無視する User・対象外の Type なら nullptr。
			const btCollisionObject* AcceptedOther(const btCollisionObject* obj0, const btCollisionObject* obj1) const
			{
				const btCollisionObject* other = (obj0 == self) ? obj1 : obj0;
				if (!other || other == self) return nullptr;
				if (ignoredUserPtr && other->getUserPointer() == ignoredUserPtr) return nullptr;
				if (acceptedTypes != 0u && !HasAnyType(GetTypeMaskFromBt(other), acceptedTypes)) return nullptr;
				return other;
			}
		};

		const btCollisionObject* WrapperObject(const btCollisionObjectWrapper* wrapper)
		{
			return wrapper ? wrapper->getCollisionObject() : nullptr;
		}

		// 許容量より深くめり込んでいる接触が1つでもあるか。
		struct PenetrationCallback final : public CapsuleProbeContactCallback
		{
			using CapsuleProbeContactCallback::CapsuleProbeContactCallback;
			float allowedDistance = 0.0f;
			bool penetrating = false;

			btScalar addSingleResult(btManifoldPoint& cp, const btCollisionObjectWrapper* colObj0Wrap, int, int,
				const btCollisionObjectWrapper* colObj1Wrap, int, int) override
			{
				if (!AcceptedOther(WrapperObject(colObj0Wrap), WrapperObject(colObj1Wrap))) return btScalar(0.0);
				if (cp.getDistance() < -allowedDistance) penetrating = true;
				return btScalar(0.0);
			}
		};

		// めり込みを法線ごとに集める。法線の Y が範囲外の面 (床・天井の除外など) は使わない。
		struct DepenetrationCallback final : public CapsuleProbeContactCallback
		{
			struct ContactCorrection
			{
				btVector3 normal{ 0.0f, 0.0f, 0.0f };
				float depth = 0.0f;
			};

			using CapsuleProbeContactCallback::CapsuleProbeContactCallback;
			float allowedDistance = 0.0f;
			float minY = -1.0f;
			float maxY = 1.0f;
			std::vector<ContactCorrection> corrections;

			btScalar addSingleResult(btManifoldPoint& cp, const btCollisionObjectWrapper* colObj0Wrap, int, int,
				const btCollisionObjectWrapper* colObj1Wrap, int, int) override
			{
				const btCollisionObject* obj1 = WrapperObject(colObj1Wrap);
				if (!AcceptedOther(WrapperObject(colObj0Wrap), obj1)) return btScalar(0.0);

				const float penetration = -static_cast<float>(cp.getDistance()) - allowedDistance;
				if (penetration <= 0.0f) return btScalar(0.0);

				btVector3 normal = cp.m_normalWorldOnB;
				if (obj1 == self) normal = -normal;
				if (normal.length2() <= btScalar(1.0e-8)) return btScalar(0.0);
				normal.normalize();

				const float ny = static_cast<float>(normal.y());
				if (ny < minY || ny > maxY) return btScalar(0.0);

				// 同じ面から複数の接触点が返るため、近い法線は一つにまとめて最深値だけ使う。
				for (ContactCorrection& correction : corrections)
				{
					if (correction.normal.dot(normal) >= btScalar(0.92))
					{
						correction.depth = std::max(correction.depth, penetration);
						return btScalar(0.0);
					}
				}
				corrections.push_back(ContactCorrection{ normal, penetration });
				return btScalar(0.0);
			}
		};

		void SanitizeCapsuleProbeSize(float& radius, float& height, float& allowedPenetration)
		{
			if (!std::isfinite(radius) || radius <= 0.0f) radius = 0.01f;
			if (!std::isfinite(height) || height <= 0.0f) height = 0.01f;
			if (!std::isfinite(allowedPenetration) || allowedPenetration < 0.0f) allowedPenetration = 0.0f;
		}
	}
#endif

	bool PhysicsWorld::IsCapsulePenetratingIgnoringUserByGroupOnly(const XMFLOAT3& center,
		float radius, float height, void* ignoredUser, CollisionGroup mask, uint32_t typeMask, float allowedPenetration)
	{
#if USE_BULLET_PHYSICS
		if (!m_world) return false;
		SanitizeCapsuleProbeSize(radius, height, allowedPenetration);

		CapsuleProbe probe(center, radius, height);
		PenetrationCallback callback(&probe.object, ignoredUser, mask, typeMask);
		callback.allowedDistance = allowedPenetration;
		m_world->contactTest(&probe.object, callback);
		return callback.penetrating;
#else
		(void)center; (void)radius; (void)height; (void)ignoredUser; (void)mask; (void)typeMask; (void)allowedPenetration;
		return false;
#endif
	}


	bool PhysicsWorld::ComputeCapsuleDepenetrationIgnoringUserByGroupOnly(const XMFLOAT3& center,
		float radius, float height, void* ignoredUser, CollisionGroup mask, uint32_t typeMask,
		XMFLOAT3& outCorrection, XMFLOAT3& outNormal,
		float allowedPenetration, float maxCorrection, float minNormalY, float maxNormalY)
	{
		outCorrection = XMFLOAT3(0.0f, 0.0f, 0.0f);
		outNormal = XMFLOAT3(0.0f, 0.0f, 0.0f);
#if USE_BULLET_PHYSICS
		if (!m_world) return false;
		SanitizeCapsuleProbeSize(radius, height, allowedPenetration);
		if (!std::isfinite(maxCorrection) || maxCorrection <= 0.0f) maxCorrection = 0.25f;
		if (!std::isfinite(minNormalY)) minNormalY = -1.0f;
		if (!std::isfinite(maxNormalY)) maxNormalY = 1.0f;
		if (minNormalY > maxNormalY) std::swap(minNormalY, maxNormalY);

		CapsuleProbe probe(center, radius, height);
		DepenetrationCallback callback(&probe.object, ignoredUser, mask, typeMask);
		callback.allowedDistance = allowedPenetration;
		callback.minY = minNormalY;
		callback.maxY = maxNormalY;
		m_world->contactTest(&probe.object, callback);
		if (callback.corrections.empty()) return false;

		// 面ごとの押し出しを足し合わせ、長さを maxCorrection までに抑える。法線は一番深い面のもの。
		btVector3 correction(0.0f, 0.0f, 0.0f);
		btVector3 deepestNormal(0.0f, 0.0f, 0.0f);
		float deepest = 0.0f;
		for (const auto& c : callback.corrections)
		{
			correction += c.normal * btScalar(c.depth);
			if (c.depth > deepest)
			{
				deepest = c.depth;
				deepestNormal = c.normal;
			}
		}

		const btScalar len2 = correction.length2();
		if (len2 <= btScalar(1.0e-8)) return false;
		const btScalar len = btSqrt(len2);
		if (len > btScalar(maxCorrection)) correction *= btScalar(maxCorrection) / len;

		outCorrection = XMFLOAT3(static_cast<float>(correction.x()), static_cast<float>(correction.y()), static_cast<float>(correction.z()));
		outNormal = XMFLOAT3(static_cast<float>(deepestNormal.x()), static_cast<float>(deepestNormal.y()), static_cast<float>(deepestNormal.z()));
		return true;
#else
		(void)center; (void)radius; (void)height; (void)ignoredUser; (void)mask; (void)typeMask;
		(void)allowedPenetration; (void)maxCorrection; (void)minNormalY; (void)maxNormalY;
		return false;
#endif
	}


	bool PhysicsWorld::ComputeCapsuleDepenetrationAgainstUser(const XMFLOAT3& center,
		float radius, float height, void* targetUser, const XMFLOAT3& offset,
		XMFLOAT3& outCorrection, XMFLOAT3& outNormal, float allowedPenetration, float maxCorrection)
	{
		outCorrection = XMFLOAT3(0.0f, 0.0f, 0.0f);
		outNormal = XMFLOAT3(0.0f, 0.0f, 0.0f);
#if USE_BULLET_PHYSICS
		if (!m_world || !targetUser) return false;
		SanitizeCapsuleProbeSize(radius, height, allowedPenetration);
		if (!std::isfinite(maxCorrection) || maxCorrection <= 0.0f) maxCorrection = 0.5f;
		if (!std::isfinite(offset.x) || !std::isfinite(offset.y) || !std::isfinite(offset.z)) return false;

		// 相手をずらす代わりに、カプセルを逆へずらして測る（結果の押し戻しは同じ）。
		const XMFLOAT3 probeCenter(center.x - offset.x, center.y - offset.y, center.z - offset.z);
		CapsuleProbe probe(probeCenter, radius, height);
		DepenetrationCallback callback(&probe.object, nullptr, CollisionGroup::All, 0u);
		callback.allowedDistance = allowedPenetration;

		bool found = false;
		const btCollisionObjectArray& objects = m_world->getCollisionObjectArray();
		for (int i = 0; i < objects.size(); ++i)
		{
			btCollisionObject* obj = objects[i];
			if (!obj || obj->getUserPointer() != targetUser) continue;
			found = true;
			m_world->contactPairTest(&probe.object, obj, callback);
		}
		if (!found || callback.corrections.empty()) return false;

		btVector3 correction(0.0f, 0.0f, 0.0f);
		btVector3 deepestNormal(0.0f, 0.0f, 0.0f);
		float deepest = 0.0f;
		for (const auto& c : callback.corrections)
		{
			correction += c.normal * btScalar(c.depth);
			if (c.depth > deepest)
			{
				deepest = c.depth;
				deepestNormal = c.normal;
			}
		}

		const btScalar len2 = correction.length2();
		if (len2 <= btScalar(1.0e-10)) return false;
		const btScalar len = btSqrt(len2);
		if (len > btScalar(maxCorrection)) correction *= btScalar(maxCorrection) / len;

		outCorrection = XMFLOAT3(static_cast<float>(correction.x()), static_cast<float>(correction.y()), static_cast<float>(correction.z()));
		outNormal = XMFLOAT3(static_cast<float>(deepestNormal.x()), static_cast<float>(deepestNormal.y()), static_cast<float>(deepestNormal.z()));
		return true;
#else
		(void)center; (void)radius; (void)height; (void)targetUser; (void)offset; (void)allowedPenetration; (void)maxCorrection;
		return false;
#endif
	}


	std::vector<OverlapHit> PhysicsWorld::OverlapSphere(const XMFLOAT3& center, float radius, CollisionGroup mask)
	{
		return OverlapSphere(center, radius, mask, static_cast<uint32_t>(CollisionType::All));
	}

	std::vector<OverlapHit> PhysicsWorld::OverlapSphere(const XMFLOAT3& center, float radius, CollisionGroup mask, uint32_t typeMask)
	{
		std::vector<OverlapHit> hits;
#if USE_BULLET_PHYSICS
		if (!m_world) return hits;

		btSphereShape sphere(radius);
		btPairCachingGhostObject ghost;
		ghost.setCollisionShape(&sphere);
		btTransform t; t.setIdentity(); t.setOrigin(btVector3(center.x, center.y, center.z));
		ghost.setWorldTransform(t);
		ghost.setCollisionFlags(ghost.getCollisionFlags() | btCollisionObject::CF_NO_CONTACT_RESPONSE);

		const int g = static_cast<int>(ToMask(CollisionGroup::Trigger));
		const int m = static_cast<int>(ToMask(mask));
		m_world->addCollisionObject(&ghost, g, m);

		m_world->performDiscreteCollisionDetection();

		const int n = ghost.getNumOverlappingObjects();
		hits.reserve(static_cast<size_t>(n));
		for (int i = 0; i < n; ++i)
		{
			const btCollisionObject* obj = ghost.getOverlappingObject(i);
			if (!obj) continue;
			const uint32_t tmask = GetTypeMaskFromBt(obj);
			if (typeMask != 0u && !HasAnyType(tmask, typeMask)) continue;
			hits.push_back({ obj->getUserPointer(), tmask });
		}

		m_world->removeCollisionObject(&ghost);

		if (m_debugDrawEnabled)
		{
			DebugSphere ds{};
			ds.center = center;
			ds.radius = radius;
			ds.color = (n > 0) ? XMFLOAT4(1.0f, 0.2f, 0.2f, 1.0f) : XMFLOAT4(1.0f, 1.0f, 0.2f, 1.0f);
			ds.ttl = 2;
			if (m_dbgSpheres.size() > 256) m_dbgSpheres.erase(m_dbgSpheres.begin());
			m_dbgSpheres.push_back(ds);
		}
#else
		(void)center; (void)radius; (void)mask; (void)typeMask;
#endif
		return hits;
	}



	std::vector<OverlapHit> PhysicsWorld::OverlapBox(const XMFLOAT3& center, const XMFLOAT3& halfExtents, CollisionGroup mask)
	{
		return OverlapBox(center, halfExtents, mask, static_cast<uint32_t>(CollisionType::All));
	}

	std::vector<OverlapHit> PhysicsWorld::OverlapBox(const XMFLOAT3& center, const XMFLOAT3& halfExtents, CollisionGroup mask, uint32_t typeMask)
	{
		std::vector<OverlapHit> hits;
#if USE_BULLET_PHYSICS
		if (!m_world) return hits;

		btBoxShape box(btVector3(halfExtents.x, halfExtents.y, halfExtents.z));
		btPairCachingGhostObject ghost;
		ghost.setCollisionShape(&box);
		btTransform t; t.setIdentity(); t.setOrigin(btVector3(center.x, center.y, center.z));
		ghost.setWorldTransform(t);
		ghost.setCollisionFlags(ghost.getCollisionFlags() | btCollisionObject::CF_NO_CONTACT_RESPONSE);

		const int g = static_cast<int>(ToMask(CollisionGroup::Trigger));
		const int m = static_cast<int>(ToMask(mask));
		m_world->addCollisionObject(&ghost, g, m);

		m_world->performDiscreteCollisionDetection();

		const int n = ghost.getNumOverlappingObjects();
		hits.reserve(static_cast<size_t>(n));
		for (int i = 0; i < n; ++i)
		{
			const btCollisionObject* obj = ghost.getOverlappingObject(i);
			if (!obj) continue;
			const uint32_t tmask = GetTypeMaskFromBt(obj);
			if (typeMask != 0u && !HasAnyType(tmask, typeMask)) continue;
			hits.push_back({ obj->getUserPointer(), tmask });
		}

		m_world->removeCollisionObject(&ghost);

		if (m_debugDrawEnabled)
		{
			DebugBox db{};
			db.center = center;
			db.halfExtents = halfExtents;
			db.color = (n > 0) ? XMFLOAT4(1.0f, 0.2f, 0.2f, 1.0f) : XMFLOAT4(1.0f, 1.0f, 0.2f, 1.0f);
			db.ttl = 2;
			if (m_dbgBoxes.size() > 256) m_dbgBoxes.erase(m_dbgBoxes.begin());
			m_dbgBoxes.push_back(db);
		}
#else
		(void)center; (void)halfExtents; (void)mask; (void)typeMask;
#endif
		return hits;
	}


	std::vector<OverlapHit> PhysicsWorld::OverlapCapsule(const XMFLOAT3& center, float radius, float height, CollisionGroup mask)
	{
		return OverlapCapsule(center, radius, height, mask, static_cast<uint32_t>(CollisionType::All));
	}

	std::vector<OverlapHit> PhysicsWorld::OverlapCapsule(const XMFLOAT3& center, float radius, float height, CollisionGroup mask, uint32_t typeMask)
	{
		std::vector<OverlapHit> hits;
#if USE_BULLET_PHYSICS
		if (!m_world) return hits;

		btCapsuleShape capsule(radius, height);
		btPairCachingGhostObject ghost;
		ghost.setCollisionShape(&capsule);
		btTransform t; t.setIdentity(); t.setOrigin(btVector3(center.x, center.y, center.z));
		ghost.setWorldTransform(t);
		ghost.setCollisionFlags(ghost.getCollisionFlags() | btCollisionObject::CF_NO_CONTACT_RESPONSE);

		const int g = static_cast<int>(ToMask(CollisionGroup::Trigger));
		const int m = static_cast<int>(ToMask(mask));
		m_world->addCollisionObject(&ghost, g, m);

		m_world->performDiscreteCollisionDetection();

		const int n = ghost.getNumOverlappingObjects();
		hits.reserve(static_cast<size_t>(n));
		for (int i = 0; i < n; ++i)
		{
			const btCollisionObject* obj = ghost.getOverlappingObject(i);
			if (!obj) continue;
			const uint32_t tmask = GetTypeMaskFromBt(obj);
			if (typeMask != 0u && !HasAnyType(tmask, typeMask)) continue;
			hits.push_back({ obj->getUserPointer(), tmask });
		}

		m_world->removeCollisionObject(&ghost);

		if (m_debugDrawEnabled)
		{
			DebugCapsule dc{};
			dc.center = center;
			dc.radius = radius;
			dc.height = height;
			dc.color = (n > 0) ? XMFLOAT4(1.0f, 0.2f, 0.2f, 1.0f) : XMFLOAT4(1.0f, 1.0f, 0.2f, 1.0f);
			dc.ttl = 2;
			if (m_dbgCapsules.size() > 256) m_dbgCapsules.erase(m_dbgCapsules.begin());
			// 注意: this vector already exists in original implementation
			m_dbgCapsules.push_back(dc);
		}
#else
		(void)center; (void)radius; (void)height; (void)mask; (void)typeMask;
#endif
		return hits;
	}


	TriggerOverlaps PhysicsWorld::GetTriggerOverlaps(TriggerId id) const
	{
		return GetTriggerOverlaps(id, static_cast<uint32_t>(CollisionType::All));
	}

	TriggerOverlaps PhysicsWorld::GetTriggerOverlaps(TriggerId id, uint32_t typeMask) const
	{
		return GetTriggerOverlapsImpl(id, typeMask, true);
	}

	TriggerOverlaps PhysicsWorld::GetTriggerOverlapsAlreadySynced(TriggerId id, uint32_t typeMask) const
	{
		return GetTriggerOverlapsImpl(id, typeMask, false);
	}

	TriggerOverlaps PhysicsWorld::GetTriggerOverlapsImpl(TriggerId id, uint32_t typeMask, bool syncOwnerTransforms) const
	{
		TriggerOverlaps out;

#if USE_BULLET_PHYSICS
		const TriggerEntry* trigger = FindTrigger(id);
		if (!m_world || !trigger || !trigger->ghost) return out;

		// GhostObjectの内部overlapキャッシュは、Transformを直接動かした直後に古いペアが残ることがある。
		// 通常APIではここで同期する。大量のTriggerを読む処理は先に一度だけ同期して
		// GetTriggerOverlapsAlreadySynced() を使うことで、Trigger数ぶんの全体同期を避ける。
		if (syncOwnerTransforms)
		{
			const_cast<PhysicsWorld*>(this)->SynchronizeOwnerTransforms(false);
		}

		if (trigger->overlapCacheSerial == m_collisionStateSerial &&
			trigger->overlapCacheTypeMask == typeMask)
		{
			return trigger->overlapCache;
		}

		m_world->updateSingleAabb(trigger->ghost);

		const btCollisionObject* self = trigger->ghost;
		const btBroadphaseProxy* selfProxy = self->getBroadphaseHandle();
		const int selfGroup = selfProxy ? selfProxy->m_collisionFilterGroup : static_cast<int>(CollisionGroup::All);
		const int selfMask = selfProxy ? selfProxy->m_collisionFilterMask : static_cast<int>(CollisionGroup::All);

		struct Callback final : public btCollisionWorld::ContactResultCallback
		{
			TriggerOverlaps* out = nullptr;
			const btCollisionObject* self = nullptr;
			int selfGroup = 0;
			int selfMask = 0;
			uint32_t typeMask = 0u;

			bool PassFilter(const btCollisionObject* other) const
			{
				if (!other || other == self) return false;

				const btBroadphaseProxy* otherProxy = other->getBroadphaseHandle();
				if (otherProxy)
				{
					const int otherGroup = otherProxy->m_collisionFilterGroup;
					const int otherMask = otherProxy->m_collisionFilterMask;
					if ((selfGroup & otherMask) == 0 || (otherGroup & selfMask) == 0)
						return false;
				}

				const uint32_t t = GetTypeMaskFromBt(other);
				return (typeMask == 0u) || HasAnyType(t, typeMask);
			}

			void PushUnique(const btCollisionObject* other)
			{
				if (!out || !PassFilter(other)) return;

				void* user = other->getUserPointer();
				const uint32_t t = GetTypeMaskFromBt(other);
				for (void* existing : out->users)
				{
					if (existing == user)
						return;
				}
				out->users.push_back(user);
				out->types.push_back(t);
			}

			// 種類（typeMask）とグループで外れる相手は、接触計算（三角形メッシュとの詳しい判定）の前に外す。
			// 例: 島の下の落下判定（Player だけを見る大きな箱）が、毎回 地形のメッシュ 2万三角形と接触計算していた。
			bool needsCollision(btBroadphaseProxy* proxy0) const override
			{
				if (!btCollisionWorld::ContactResultCallback::needsCollision(proxy0)) return false;
				const auto* other = proxy0 ? static_cast<const btCollisionObject*>(proxy0->m_clientObject) : nullptr;
				return other == self || PassFilter(other);
			}

			btScalar addSingleResult(btManifoldPoint& /*cp*/,
				const btCollisionObjectWrapper* colObj0Wrap, int /*partId0*/, int /*index0*/,
				const btCollisionObjectWrapper* colObj1Wrap, int /*partId1*/, int /*index1*/) override
			{
				PushUnique(colObj0Wrap ? colObj0Wrap->getCollisionObject() : nullptr);
				PushUnique(colObj1Wrap ? colObj1Wrap->getCollisionObject() : nullptr);
				return 0.0f;
			}
		} cb;
		cb.out = &out;
		cb.self = self;
		cb.selfGroup = selfGroup;
		cb.selfMask = selfMask;
		cb.typeMask = typeMask;

		m_world->contactTest(trigger->ghost, cb);
		trigger->overlapCache = out;
		trigger->overlapCacheSerial = m_collisionStateSerial;
		trigger->overlapCacheTypeMask = typeMask;
#else
		(void)id; (void)typeMask; (void)syncOwnerTransforms;
#endif
		return out;
	}


	bool PhysicsWorld::HasAnyTriggerOverlap(TriggerId id, uint32_t typeMask) const
	{
		return !GetTriggerOverlaps(id, typeMask).users.empty();
	}

	int PhysicsWorld::CountTriggerOverlaps(TriggerId id, uint32_t typeMask) const
	{
		return static_cast<int>(GetTriggerOverlaps(id, typeMask).users.size());
	}


	bool PhysicsWorld::TestSphereSphere(const XMFLOAT3& a, float ar, const XMFLOAT3& b, float br)
	{
		XMFLOAT3 d{ a.x - b.x, a.y - b.y, a.z - b.z };
		const float rr = ar + br;
		return LengthSqLocal(d) <= rr * rr;
	}

#if USE_BULLET_PHYSICS
	btCollisionShape* PhysicsWorld::CreateBulletShape(const ShapeDesc& desc, btStridingMeshInterface** outMeshInterface)
	{
		if (outMeshInterface) *outMeshInterface = nullptr;

		switch (desc.type)
		{
		case ShapeType::Sphere:
		{ auto* s = new btSphereShape(desc.radius); s->setMargin(0.0f); return s; }
		case ShapeType::Box:
		{ auto* s = new btBoxShape(btVector3(desc.halfExtents.x, desc.halfExtents.y, desc.halfExtents.z)); s->setMargin(kDefaultCollisionMargin); return s; }
		case ShapeType::Capsule:
			// Bullet の btCapsuleShape は height を円柱部分の高さとして扱う。
		{ auto* s = new btCapsuleShape(desc.radius, desc.height); s->setMargin(kDefaultCollisionMargin); return s; }

		case ShapeType::CylinderY:
		{
			const float halfH = desc.height * 0.5f;
			{ auto* s = new btCylinderShape(btVector3(desc.radius, halfH, desc.radius)); s->setMargin(kDefaultCollisionMargin); return s; }
		}

		case ShapeType::ConeY:
		{ auto* s = new btConeShape(desc.radius, desc.height); s->setMargin(kDefaultCollisionMargin); return s; }

		case ShapeType::Plane:
			return new btStaticPlaneShape(btVector3(desc.planeNormal.x, desc.planeNormal.y, desc.planeNormal.z), desc.planeConstant);

		case ShapeType::TriMesh:
		{
			if (!desc.mesh.positions || desc.mesh.positionCount == 0)
				{ auto* fallback = new btBoxShape(btVector3(0.5f, 0.5f, 0.5f)); fallback->setMargin(kDefaultCollisionMargin); return fallback; }

			auto* triMesh = new btTriangleMesh(true, false);

			auto addTri = [&](uint32_t i0, uint32_t i1, uint32_t i2)
				{
					if (i0 >= desc.mesh.positionCount || i1 >= desc.mesh.positionCount || i2 >= desc.mesh.positionCount) return;
					const auto& p0 = desc.mesh.positions[i0];
					const auto& p1 = desc.mesh.positions[i1];
					const auto& p2 = desc.mesh.positions[i2];
					triMesh->addTriangle(
						btVector3(p0.x, p0.y, p0.z),
						btVector3(p1.x, p1.y, p1.z),
						btVector3(p2.x, p2.y, p2.z),
						true
					);
				};

			if (desc.mesh.indices && desc.mesh.indexCount >= 3)
			{
				for (size_t i = 0; i + 2 < desc.mesh.indexCount; i += 3)
				{
					addTri(desc.mesh.indices[i + 0], desc.mesh.indices[i + 1], desc.mesh.indices[i + 2]);
				}
			}
			else
			{
				for (size_t i = 0; i + 2 < desc.mesh.positionCount; i += 3)
				{
					addTri(static_cast<uint32_t>(i), static_cast<uint32_t>(i + 1), static_cast<uint32_t>(i + 2));
				}
			}

			btCollisionShape* shape = nullptr;
			if (desc.mesh.useGImpact)
			{
				auto* gimpact = new btGImpactMeshShape(triMesh);
				gimpact->setMargin(kDefaultCollisionMargin);
				gimpact->updateBound();
				shape = gimpact;
			}
			else
			{
				shape = new btBvhTriangleMeshShape(triMesh, true, true);
			}

			if (outMeshInterface) *outMeshInterface = triMesh;
			return shape;
		}
		case ShapeType::ConvexHull:
		{
			if (!desc.mesh.positions || desc.mesh.positionCount == 0)
				{ auto* fallback = new btBoxShape(btVector3(0.5f, 0.5f, 0.5f)); fallback->setMargin(kDefaultCollisionMargin); return fallback; }

			auto* hull = new btConvexHullShape();
			for (size_t i = 0; i < desc.mesh.positionCount; ++i)
			{
				const auto& p = desc.mesh.positions[i];
				hull->addPoint(btVector3(p.x, p.y, p.z), false);
			}
			hull->recalcLocalAabb();
			hull->setMargin(kDefaultCollisionMargin);
			return hull;
		}

		default:
		{
			auto* fallback = new btBoxShape(btVector3(0.5f, 0.5f, 0.5f));
			fallback->setMargin(kDefaultCollisionMargin);
			return fallback;
		}
		}
	}

	btTransform PhysicsWorld::ToBt(const Transform& t)
	{
		DirectX::SimpleMath::Matrix wm = t.GetWorldMatrixSM();

		DirectX::SimpleMath::Vector3 s, tr;
		DirectX::SimpleMath::Quaternion rq;
		wm.Decompose(s, rq, tr);

		btTransform btT;
		btT.setIdentity();
		btT.setOrigin(btVector3(tr.x, tr.y, tr.z));
		btT.setRotation(btQuaternion(rq.x, rq.y, rq.z, rq.w));
		return btT;
	}



	btTransform PhysicsWorld::ToBt(const DirectX::SimpleMath::Matrix& world)
	{
		DirectX::SimpleMath::Matrix wm = world;
		DirectX::SimpleMath::Vector3 s, tr;
		DirectX::SimpleMath::Quaternion rq;
		wm.Decompose(s, rq, tr);

		btTransform btT;
		btT.setIdentity();
		btT.setOrigin(btVector3(tr.x, tr.y, tr.z));
		btT.setRotation(btQuaternion(rq.x, rq.y, rq.z, rq.w));
		return btT;
	}

	XMFLOAT3 PhysicsWorld::FromBt(const btVector3& v)
	{
		return XMFLOAT3(v.x(), v.y(), v.z());
	}

	XMFLOAT3 PhysicsWorld::EulerFromBtQuat(const btQuaternion& q)
	{
		// デバッグ描画用。
		const double qw = q.w();
		const double qx = q.x();
		const double qy = q.y();
		const double qz = q.z();

		const double sinp = 2.0 * (qw * qx - qy * qz);
		double pitch;
		if (std::abs(sinp) >= 1.0)
			pitch = std::copysign(DirectX::XM_PI / 2.0, sinp);
		else
			pitch = std::asin(sinp);

		const double siny_cosp = 2.0 * (qw * qy + qx * qz);
		const double cosy_cosp = 1.0 - 2.0 * (qx * qx + qy * qy);
		const double yaw = std::atan2(siny_cosp, cosy_cosp);

		const double sinr_cosp = 2.0 * (qw * qz + qx * qy);
		const double cosr_cosp = 1.0 - 2.0 * (qx * qx + qz * qz);
		const double roll = std::atan2(sinr_cosp, cosr_cosp);

		return XMFLOAT3(static_cast<float>(pitch), static_cast<float>(yaw), static_cast<float>(roll));
	}

	PhysicsWorld::BodyEntry* PhysicsWorld::FindBody(BodyId id)
	{
		const auto it = m_bodyIndex.find(id);
		if (it == m_bodyIndex.end() || it->second >= m_bodies.size()) return nullptr;
		return &m_bodies[it->second];
	}

	const PhysicsWorld::BodyEntry* PhysicsWorld::FindBody(BodyId id) const
	{
		const auto it = m_bodyIndex.find(id);
		if (it == m_bodyIndex.end() || it->second >= m_bodies.size()) return nullptr;
		return &m_bodies[it->second];
	}

	PhysicsWorld::TriggerEntry* PhysicsWorld::FindTrigger(TriggerId id)
	{
		const auto it = m_triggerIndex.find(id);
		if (it == m_triggerIndex.end() || it->second >= m_triggers.size()) return nullptr;
		return &m_triggers[it->second];
	}

	const PhysicsWorld::TriggerEntry* PhysicsWorld::FindTrigger(TriggerId id) const
	{
		const auto it = m_triggerIndex.find(id);
		if (it == m_triggerIndex.end() || it->second >= m_triggers.size()) return nullptr;
		return &m_triggers[it->second];
	}
#endif
}
