#pragma once
#include "Framework/Core/EngineCoreAPI.h"

#include <vector>
#include <cstddef>
#include <memory>
#include <cstdint>
#include <unordered_map>
#include <d3d12.h>

#include "Framework/Core/Transform.h"
#include "Framework/Physics/PhysicsConfig.h"
#include "Framework/Physics/PhysicsTypes.h"

#if USE_BULLET_PHYSICS

#include "Framework/Debug/DebugLineRenderer.h"
class BulletDebugDrawer;

#include <btBulletDynamicsCommon.h>
#include <BulletCollision/CollisionDispatch/btGhostObject.h>
#include <BulletCollision/Gimpact/btGImpactCollisionAlgorithm.h>
#include <BulletCollision/Gimpact/btGImpactShape.h>
#endif

namespace Physics
{
	using BodyId = uint32_t;
	using TriggerId = uint32_t;

	struct TriggerOverlaps
	{
		std::vector<void*> users;
		std::vector<uint32_t> types; // ユーザー側から参照する補助情報。
	};

	class ENGINECORE_API PhysicsWorld
	{
	public:
		static PhysicsWorld& Instance();

		bool Init();
		void Term();

		void SetDebugDrawEnabled(bool enabled);
		bool IsDebugDrawEnabled() const { return m_debugDrawEnabled; }
		// 演出用にたくさん飛ばすRayなど、Debug Draw に線を残したくないRayの間だけ true にする。
		// 直接使わず ScopedDebugRaySuppression を使うこと。
		void SetDebugRayRecordingSuppressed(bool suppressed) { m_suppressDebugRayRecording = suppressed; }
		bool IsDebugRayRecordingSuppressed() const { return m_suppressDebugRayRecording; }
		void DebugDraw(D3D12_CPU_DESCRIPTOR_HANDLE rtv, D3D12_CPU_DESCRIPTOR_HANDLE dsv);

		// Gameplay / editor components can enqueue lightweight debug lines without
		// enabling the full Bullet collider wireframe. ttl is measured in rendered frames.
		void QueueDebugLine(const DirectX::XMFLOAT3& from, const DirectX::XMFLOAT3& to,
			const DirectX::XMFLOAT4& color, uint32_t ttl = 2);
		void ClearQueuedDebugLines();

		void ClearAll();

		void Step(float dt);

		// Play/Edit切替や重い同期処理の直後に、前フレームの未消化時間を持ち越さない。
		// 必要なら現在TransformをBulletへ同期し、接触状態も即時更新する。
		void ResetSimulationClock(bool refreshCollisionState = true);

		static constexpr float FixedStepSeconds() noexcept { return 1.0f / 60.0f; }
		static constexpr int MaxNormalStepsPerFrame() noexcept { return 2; }
		static constexpr float MaxStableNormalDeltaSeconds() noexcept
		{
			return FixedStepSeconds() * static_cast<float>(MaxNormalStepsPerFrame());
		}

		// ECSやエディタで移動したTransformを、BulletのTrigger/Kinematicへ即時同期する。
		// ContactColorChangeなど、Step前に接触状態を読む処理から使う。
		void SynchronizeOwnerTransforms(bool runCollisionDetection = true);

		// 大量Colliderを一括生成する前にdense storage/hash tableを先に確保し、
		// vector再配置とunordered_map rehashのスパイクを避ける。
		void ReserveBodyCapacity(size_t additionalCount);
		void ReserveTriggerCapacity(size_t additionalCount);

		// Dynamic RigidBodyをエディタ操作などで現在位置へワープさせる。
		bool SetRigidBodyWorldTransform(BodyId id, const DirectX::SimpleMath::Matrix& world, bool clearVelocity = true);

		// ----  ----
		BodyId CreateRigidBody(Transform* owner, const ShapeDesc& shape, float mass,
			CollisionGroup group = CollisionGroup::Default,
			CollisionGroup mask = CollisionGroup::All,
			bool kinematic = false,
			void* user = nullptr,
			uint32_t type = static_cast<uint32_t>(CollisionType::Default));

		BodyId CreateRigidBody(DirectX::SimpleMath::Matrix* ownerWorld, const ShapeDesc& shape, float mass,
			CollisionGroup group = CollisionGroup::Default,
			CollisionGroup mask = CollisionGroup::All,
			bool kinematic = false,
			void* user = nullptr,
			uint32_t type = static_cast<uint32_t>(CollisionType::Default));


		TriggerId CreateTrigger(Transform* owner, const ShapeDesc& shape,
			CollisionGroup group = CollisionGroup::Trigger,
			CollisionGroup mask = CollisionGroup::All,
			void* user = nullptr,
			uint32_t type = static_cast<uint32_t>(CollisionType::Default));

		TriggerId CreateTrigger(DirectX::SimpleMath::Matrix* ownerWorld, const ShapeDesc& shape,
			CollisionGroup group = CollisionGroup::Trigger,
			CollisionGroup mask = CollisionGroup::All,
			void* user = nullptr,
			uint32_t type = static_cast<uint32_t>(CollisionType::Default));



#if USE_BULLET_PHYSICS


		BodyId CreateRigidBodyWithBulletShape(Transform* owner,
			btCollisionShape* shapeOwned,
			btStridingMeshInterface* meshOwned,
			float mass,
			CollisionGroup group = CollisionGroup::Default,
			CollisionGroup mask = CollisionGroup::All,
			bool kinematic = false,
			void* user = nullptr,
			uint32_t type = static_cast<uint32_t>(CollisionType::Default));
		BodyId CreateRigidBodyWithBulletShape(DirectX::SimpleMath::Matrix* ownerWorld,
			btCollisionShape* shapeOwned,
			btStridingMeshInterface* meshOwned,
			float mass,
			CollisionGroup group = CollisionGroup::Default,
			CollisionGroup mask = CollisionGroup::All,
			bool kinematic = false,
			void* user = nullptr,
			uint32_t type = static_cast<uint32_t>(CollisionType::Default));

		// 頂点が既にワールド空間へ焼き込まれたStatic Mesh専用。
		// body transform / localScalingを重ねず、描画行列のshearまで正確に保つ。
		BodyId CreateStaticRigidBodyWithWorldBakedBulletShape(
			btCollisionShape* shapeOwned,
			btStridingMeshInterface* meshOwned,
			CollisionGroup group = CollisionGroup::Static,
			CollisionGroup mask = CollisionGroup::All,
			void* user = nullptr,
			uint32_t type = static_cast<uint32_t>(CollisionType::Default));


		TriggerId CreateTriggerWithBulletShape(Transform* owner,
			btCollisionShape* shapeOwned,
			btStridingMeshInterface* meshOwned,
			CollisionGroup group = CollisionGroup::Trigger,
			CollisionGroup mask = CollisionGroup::All,
			void* user = nullptr,
			uint32_t type = static_cast<uint32_t>(CollisionType::Default));
		TriggerId CreateTriggerWithBulletShape(DirectX::SimpleMath::Matrix* ownerWorld,
			btCollisionShape* shapeOwned,
			btStridingMeshInterface* meshOwned,
			CollisionGroup group = CollisionGroup::Trigger,
			CollisionGroup mask = CollisionGroup::All,
			void* user = nullptr,
			uint32_t type = static_cast<uint32_t>(CollisionType::Default));

#endif

		void DestroyRigidBody(BodyId id);
		void DestroyTrigger(TriggerId id);

		// 形状そのものを毎フレーム作り替える用途向け。
		// btCompoundShape の子の姿勢を外から更新した後に呼ぶと、
		// Bullet 側の境界ボックスとブロードフェーズを今の形へ合わせ直す。
		// 形を変えていないフレームで呼ぶ必要は無い。
		void RefreshBodyShapeBounds(BodyId id);
		void RefreshTriggerShapeBounds(TriggerId id);
		bool HasTrigger(TriggerId id) const;
		uint64_t GetRuntimeResetEpoch() const { return m_runtimeResetEpoch; }

		void SetGravity(const DirectX::XMFLOAT3& g);
		void SetLinearVelocity(BodyId id, const DirectX::XMFLOAT3& v);
		DirectX::XMFLOAT3 GetLinearVelocity(BodyId id) const;
		void ApplyCentralImpulse(BodyId id, const DirectX::XMFLOAT3& impulse);
		bool ApplyCentralImpulseToUser(void* userPtr, const DirectX::XMFLOAT3& impulse);

		// 転倒演出のように、重心方向の押し出しだけでは倒れない物体へ回転を与えたい時に使う。
		void ApplyTorqueImpulse(BodyId id, const DirectX::XMFLOAT3& torqueImpulse);
		void SetAngularVelocity(BodyId id, const DirectX::XMFLOAT3& v);
		DirectX::XMFLOAT3 GetAngularVelocity(BodyId id) const;
		void SetFriction(BodyId id, float friction);
		void SetRestitution(BodyId id, float restitution);
		void SetDamping(BodyId id, float linear, float angular);

		void SetLinearFactor(BodyId id, const DirectX::XMFLOAT3& factor);
		void SetAngularFactor(BodyId id, const DirectX::XMFLOAT3& factor);

		void LockTranslation(BodyId id, bool lockX, bool lockY, bool lockZ);
		void LockRotation(BodyId id, bool lockX, bool lockY, bool lockZ);

		bool Raycast(const DirectX::XMFLOAT3& from, const DirectX::XMFLOAT3& to, RaycastHit& out,
			CollisionGroup mask = CollisionGroup::All);

		// CollisionType のビットマスク。
		bool Raycast(const DirectX::XMFLOAT3& from, const DirectX::XMFLOAT3& to, RaycastHit& out,
			CollisionGroup mask, uint32_t typeMask);

		// 自分自身のコライダーなど、特定のuserポインタを無視してレイを飛ばす。
		bool RaycastIgnoringUser(const DirectX::XMFLOAT3& from, const DirectX::XMFLOAT3& to, RaycastHit& out,
			void* ignoredUser, CollisionGroup mask = CollisionGroup::All);

		bool RaycastIgnoringUser(const DirectX::XMFLOAT3& from, const DirectX::XMFLOAT3& to, RaycastHit& out,
			void* ignoredUser, CollisionGroup mask, uint32_t typeMask);

		// 影判定など、相手Collider側のmask設定に左右されたくないRaycast専用。
		// Player側が指定したCollisionGroupとCollisionTypeだけで遮蔽物を選ぶ。
		bool RaycastIgnoringUserByGroupOnly(const DirectX::XMFLOAT3& from, const DirectX::XMFLOAT3& to, RaycastHit& out,
			void* ignoredUser, CollisionGroup mask, uint32_t typeMask);

		// Y軸カプセルを fromCenter から toCenter へ動かした時に、最初に当たる相手を調べる。
		// キャラクター移動用なので、RaycastIgnoringUserByGroupOnly と同じく相手側のmask設定に依存せず、
		// 呼び出し側が指定したCollisionGroup/CollisionTypeだけで対象を選ぶ。
		bool CapsuleCastIgnoringUserByGroupOnly(const DirectX::XMFLOAT3& fromCenter, const DirectX::XMFLOAT3& toCenter,
			float radius, float height, RaycastHit& out, void* ignoredUser, CollisionGroup mask, uint32_t typeMask);

		// CapsuleCastIgnoringUserByGroupOnly の、無視する相手を2つ指定できる版。
		// 動く床・壁が Player を押す時に、自分の Collider と押している動く物の両方を除いて、その先の壁・地形を調べる。
		bool CapsuleCastIgnoringUsersByGroupOnly(const DirectX::XMFLOAT3& fromCenter, const DirectX::XMFLOAT3& toCenter,
			float radius, float height, RaycastHit& out, void* ignoredUser, void* ignoredUser2, CollisionGroup mask, uint32_t typeMask);

		// 一時カプセルが指定Group/Typeの相手へ実際にめり込んでいるかを調べる。
		// Ghost overlapは接触やAABB重なりでもtrueになりやすいため、接地中の誤復帰防止にContactTestを使う。
		bool IsCapsulePenetratingIgnoringUserByGroupOnly(const DirectX::XMFLOAT3& center,
			float radius, float height, void* ignoredUser, CollisionGroup mask, uint32_t typeMask, float allowedPenetration = 0.002f);

		// ContactTestから、指定した法線Y範囲のめり込みだけを押し戻しベクトルとして取得する。
		// キャラクター制御では床の接触を無視し、壁方向だけを安全に戻すために使う。
		bool ComputeCapsuleDepenetrationIgnoringUserByGroupOnly(const DirectX::XMFLOAT3& center,
			float radius, float height, void* ignoredUser, CollisionGroup mask, uint32_t typeMask,
			DirectX::XMFLOAT3& outCorrection, DirectX::XMFLOAT3& outNormal,
			float allowedPenetration = 0.002f, float maxCorrection = 0.25f,
			float minNormalY = -1.0f, float maxNormalY = 1.0f);

		// 指定した user の Collider だけを相手に、一時カプセルのめり込みの押し戻しを求める（相手の Group/Type は問わない）。
		// 動く床・壁が、境界ボックスではなく実際の Collider の形で Player を押すために使う。
		// offset は相手の Collider を仮にずらす量（相手はまだ前の位置にいるので、カプセルを逆へずらして測る）。
		bool ComputeCapsuleDepenetrationAgainstUser(const DirectX::XMFLOAT3& center,
			float radius, float height, void* targetUser, const DirectX::XMFLOAT3& offset,
			DirectX::XMFLOAT3& outCorrection, DirectX::XMFLOAT3& outNormal,
			float allowedPenetration = 0.002f, float maxCorrection = 0.5f);

		std::vector<OverlapHit> OverlapSphere(const DirectX::XMFLOAT3& center, float radius,
			CollisionGroup mask = CollisionGroup::All);

		std::vector<OverlapHit> OverlapSphere(const DirectX::XMFLOAT3& center, float radius,
			CollisionGroup mask, uint32_t typeMask);

		// 静的 Box（AABB）コライダー設定。
		std::vector<OverlapHit> OverlapBox(const DirectX::XMFLOAT3& center, const DirectX::XMFLOAT3& halfExtents,
			CollisionGroup mask = CollisionGroup::All);

		std::vector<OverlapHit> OverlapBox(const DirectX::XMFLOAT3& center, const DirectX::XMFLOAT3& halfExtents,
			CollisionGroup mask, uint32_t typeMask);

		// 静的 Capsule（Y軸）コライダー設定。
		std::vector<OverlapHit> OverlapCapsule(const DirectX::XMFLOAT3& center, float radius, float height,
			CollisionGroup mask = CollisionGroup::All);

		std::vector<OverlapHit> OverlapCapsule(const DirectX::XMFLOAT3& center, float radius, float height,
			CollisionGroup mask, uint32_t typeMask);

		TriggerOverlaps GetTriggerOverlaps(TriggerId id) const;
		TriggerOverlaps GetTriggerOverlaps(TriggerId id, uint32_t typeMask) const;
		// SynchronizeOwnerTransforms() 済みのフレーム内で複数Triggerを読む時用。
		// Collision Cueのように多数問い合わせる箇所では、Triggerごとの全体同期を避ける。
		TriggerOverlaps GetTriggerOverlapsAlreadySynced(TriggerId id, uint32_t typeMask) const;
		bool HasAnyTriggerOverlap(TriggerId id, uint32_t typeMask = static_cast<uint32_t>(CollisionType::All)) const;
		int CountTriggerOverlaps(TriggerId id, uint32_t typeMask = static_cast<uint32_t>(CollisionType::All)) const;

		static bool TestSphereSphere(const DirectX::XMFLOAT3& a, float ar,
			const DirectX::XMFLOAT3& b, float br);

	private:
		PhysicsWorld() = default;
		~PhysicsWorld() = default;
		PhysicsWorld(const PhysicsWorld&) = delete;
		PhysicsWorld& operator=(const PhysicsWorld&) = delete;

		TriggerOverlaps GetTriggerOverlapsImpl(TriggerId id, uint32_t typeMask, bool syncOwnerTransforms) const;

		struct BodyEntry
		{
			BodyId id = 0;
			Transform* owner = nullptr;
			DirectX::SimpleMath::Matrix* ownerMatrix = nullptr;
			bool ownerIsMatrix = false;
#if USE_BULLET_PHYSICS
			btCollisionShape* shape = nullptr;
			btStridingMeshInterface* meshInterface = nullptr;
			btMotionState* motionState = nullptr;
			btRigidBody* body = nullptr;
			DirectX::XMFLOAT3 lastScale{ 1.0f, 1.0f, 1.0f };
			btTransform lastTransform = btTransform::getIdentity();
			bool hasLastTransform = false;
			// owner world が同一なら重い Matrix::Decompose / quaternion 変換を省く。
			DirectX::SimpleMath::Matrix ownerWorldSnapshot = DirectX::SimpleMath::Matrix::Identity;
			bool hasOwnerWorldSnapshot = false;

			// Static/unchanged collider の実形状ワイヤをCPU側へ保持する。
			// 描画結果は同じまま、TriMesh/Compoundの全三角形走査を毎frame行わない。
			std::vector<DebugLineVertex> debugWireVertices;
			const btCollisionShape* debugWireShape = nullptr;
			btVector3 debugWireScale{ 1.0f, 1.0f, 1.0f };
			btTransform debugWireBodyTransform = btTransform::getIdentity();
			DirectX::SimpleMath::Matrix debugWireOwnerWorld = DirectX::SimpleMath::Matrix::Identity;
			bool debugWireHasOwnerWorld = false;
			bool debugWireCacheValid = false;
#else
			ShapeDesc shapeDesc{};
			float mass = 0.0f;
#endif
		};

		struct TriggerEntry
		{
			TriggerId id = 0;
			Transform* owner = nullptr;
			DirectX::SimpleMath::Matrix* ownerMatrix = nullptr;
			bool ownerIsMatrix = false;
#if USE_BULLET_PHYSICS
			btCollisionShape* shape = nullptr;
			btStridingMeshInterface* meshInterface = nullptr;
			btPairCachingGhostObject* ghost = nullptr;
			DirectX::XMFLOAT3 lastScale{ 1.0f, 1.0f, 1.0f };
			btTransform lastTransform = btTransform::getIdentity();
			bool hasLastTransform = false;
			DirectX::SimpleMath::Matrix ownerWorldSnapshot = DirectX::SimpleMath::Matrix::Identity;
			bool hasOwnerWorldSnapshot = false;

			// Trigger wireもworld/shapeが不変ならcached verticesを再利用する。
			std::vector<DebugLineVertex> debugWireVertices;
			const btCollisionShape* debugWireShape = nullptr;
			btVector3 debugWireScale{ 1.0f, 1.0f, 1.0f };
			btTransform debugWireTransform = btTransform::getIdentity();
			DirectX::SimpleMath::Matrix debugWireOwnerWorld = DirectX::SimpleMath::Matrix::Identity;
			bool debugWireHasOwnerWorld = false;
			bool debugWireCacheValid = false;

			// 同一 collision serial / typeMask の contactTest 結果を再利用する。
			mutable uint64_t overlapCacheSerial = 0;
			mutable uint32_t overlapCacheTypeMask = 0u;
			mutable TriggerOverlaps overlapCache{};
#else
			ShapeDesc shapeDesc{};
#endif
		};

		BodyId m_nextBodyId = 1;
		TriggerId m_nextTriggerId = 1;
		uint64_t m_runtimeResetEpoch = 1;

		float m_fixedStepAccumulator = 0.0f;
		// Step / owner移動 / runtime構成変更のたびに進む。Trigger overlap cacheの世代。
		uint64_t m_collisionStateSerial = 1;

		std::vector<BodyEntry> m_bodies;
		std::vector<TriggerEntry> m_triggers;
		// Body/Trigger ID -> dense vector index.
		// 大量Colliderの再生成・破棄で std::find_if を毎回走らせると O(N^2) になるため、
		// swap-pop と組み合わせて ID lookup を O(1) にする。
		std::unordered_map<BodyId, size_t> m_bodyIndex;
		std::unordered_map<TriggerId, size_t> m_triggerIndex;
		// Static/Dynamic bodyを毎frame走査せず、owner同期が必要なKinematicだけ列挙する。
		std::vector<BodyId> m_kinematicBodyIds;
		std::unordered_map<BodyId, size_t> m_kinematicBodyIndex;

#if USE_BULLET_PHYSICS

		void InitDebugDraw();
		void TermDebugDraw();

		struct QueuedDebugLine
		{
			DirectX::XMFLOAT3 from{};
			DirectX::XMFLOAT3 to{};
			DirectX::XMFLOAT4 color{ 1,1,1,1 };
			uint32_t ttl = 0;
		};
		struct DebugRay
		{
			DirectX::XMFLOAT3 from{};
			DirectX::XMFLOAT3 to{};
			bool hit = false;
			DirectX::XMFLOAT3 hitPoint{};
			DirectX::XMFLOAT3 hitNormal{};
			uint32_t ttl = 0;
		};
		struct DebugSphere
		{
			DirectX::XMFLOAT3 center{};
			float radius = 0.0f;
			DirectX::XMFLOAT4 color{ 1,1,0,1 };
			uint32_t ttl = 0;
		};
		struct DebugBox
		{
			DirectX::XMFLOAT3 center{};
			DirectX::XMFLOAT3 halfExtents{};
			DirectX::XMFLOAT4 color{ 1,1,0,1 };
			uint32_t ttl = 0;
		};
		struct DebugCapsule
		{
			DirectX::XMFLOAT3 center{};
			float radius = 0.0f;
			float height = 0.0f;
			DirectX::XMFLOAT4 color{ 1,1,0,1 };
			uint32_t ttl = 0;
		};

		std::vector<QueuedDebugLine> m_queuedDebugLines;
		std::vector<DebugRay> m_dbgRays;
		std::vector<DebugSphere> m_dbgSpheres;
		std::vector<DebugBox> m_dbgBoxes;
		std::vector<DebugCapsule> m_dbgCapsules;

		bool m_debugDrawEnabled = false;
		bool m_suppressDebugRayRecording = false;
		DebugLineRenderer* m_debugLines = nullptr;
		BulletDebugDrawer* m_debugDrawer = nullptr;


		btBroadphaseInterface* m_broadphase = nullptr;
		btDefaultCollisionConfiguration* m_collisionConfig = nullptr;
		btCollisionDispatcher* m_dispatcher = nullptr;
		btSequentialImpulseConstraintSolver* m_solver = nullptr;
		btDiscreteDynamicsWorld* m_world = nullptr;

		btGhostPairCallback* m_ghostPairCallback = nullptr;

		btCollisionShape* CreateBulletShape(const ShapeDesc& desc, btStridingMeshInterface** outMeshInterface);
		static btTransform ToBt(const Transform& t);
		static btTransform ToBt(const DirectX::SimpleMath::Matrix& world);
		// DebugDraw の段階。
		template <class Entry>
		void AppendCachedDebugWire(Entry& entry, const btCollisionShape* shape, btTransform drawWorld,
			btTransform& cachedTransform, const DirectX::XMFLOAT4& color);
		void AppendDebugPrimitives();
		void AppendCollisionObjectWires();
		static DirectX::XMFLOAT3 FromBt(const btVector3& v);
		static DirectX::XMFLOAT3 EulerFromBtQuat(const btQuaternion& q);

		BodyEntry* FindBody(BodyId id);
		const BodyEntry* FindBody(BodyId id) const;
		TriggerEntry* FindTrigger(TriggerId id);
		const TriggerEntry* FindTrigger(TriggerId id) const;
#endif
	};

	// このスコープの間に飛ばしたRayは Debug Draw に線を残さない。
	class ScopedDebugRaySuppression
	{
	public:
		ScopedDebugRaySuppression()
			: m_previous(PhysicsWorld::Instance().IsDebugRayRecordingSuppressed())
		{
			PhysicsWorld::Instance().SetDebugRayRecordingSuppressed(true);
		}
		~ScopedDebugRaySuppression()
		{
			PhysicsWorld::Instance().SetDebugRayRecordingSuppressed(m_previous);
		}
		ScopedDebugRaySuppression(const ScopedDebugRaySuppression&) = delete;
		ScopedDebugRaySuppression& operator=(const ScopedDebugRaySuppression&) = delete;

	private:
		bool m_previous = false;
	};
}
