#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Physics/PhysicsWorld.h"
#include "Framework/Physics/ModelColliderBuilder.h"
#include "Scr/Common/Physics/cmp_Collider.h"

class ModelWork;
class ModelData;
class btCompoundShape;
class btCollisionShape;
class btStridingMeshInterface;

namespace ECS { struct cmp_TerrainRenderer; }

namespace ECS
{
	// PhysicsWorld と ECS::cmp_Collider / TransformComponent を同期する。
	//
	// - Trigger は btGhostObject を作る。
	// - Static / Dynamic / Kinematic は RigidBody を作る。
	// - 接触イベントが必要な時だけ、別途センサー Trigger を追加生成する。
	//   複雑な固定メッシュに常時センサーを作ると同じ形状が二重生成されて重くなるため既定OFF。
	class sys_PhysicsCollider final : public ISystem
	{
	public:
		~sys_PhysicsCollider() override;

		bool RunsDuringTimeRewind() const override;

		SystemPhaseMask GetPhaseMask() const override;

		void PreUpdate(World& world, float /*dt*/) override;

		void PostUpdate(World& world, float /*dt*/) override;

		void EditorPreview(World& world, float /*dt*/) override;

		// SyncRuntimeObjects 1回分で共有する状態。
		struct ColliderSyncFrame
		{
			bool editorPreview = false;
			bool enteringPlayFromEditorPreview = false;
			bool physicsResetChanged = false;
			uint64_t physicsResetEpoch = 0;
			// Scene切替直後にStatic TriMeshを20個以上1フレームでBVH化すると、
			// Iris演出そのものが止まって見える。遷移中だけ重い形状生成を数フレームへ分散する。
			// Primitive/Dynamic/Triggerはゲーム開始に必要なので従来通り即時生成する。
			bool transitionMeshWarmup = false;
			std::chrono::steady_clock::time_point warmupBegin{};
			int heavyMeshBuilds = 0;
			// TransformHierarchySystemがUpdate / EditorPreviewでworldを先に更新済み。
			// Collider側でScene全Transformを再走査すると、Collider数とは無関係に階層計算が二重になる。
			bool requiresOwnerSync = false;

			bool CanBuildAnotherHeavyMesh() const;
		};

		void SyncRuntimeObjects(World& world, bool editorPreview);

		struct ColliderUserData
		{
			static constexpr uint32_t kMagic = 0xEC5C011D;
			uint32_t magic = kMagic;
			const sys_PhysicsCollider* ownerSystem = nullptr;
			Entity entity{};
		};

		Physics::TriggerId GetTriggerId(Entity e) const;

		Physics::BodyId GetBodyId(Entity e) const;

		// 実際にBulletへ生成済みのモード。cmp_Collider::bodyModeを書き換えても
		// 再生成は次のSyncRuntimeObjectsまで遅れるため、
		// 「Dynamicへ切り替わった後にインパルスを与える」ような処理はこちらを見る。
		bool TryGetRuntimeBodyMode(Entity e, ColliderBodyMode& outMode) const;

		// Time Rewind用。ECS Transformとsys_PhysicsColliderが保持するowner matrix、Bullet本体を同時に合わせる。
		bool ApplyRewindTransform(Entity e, const Math::Matrix& worldMatrix, const DirectX::XMFLOAT3* linearVelocity);

		// PreUpdateで別Systemが動かしたStatic / Kinematic / Triggerを、PostUpdateを待たずにBulletへ反映する。
		// 待つと同じフレームのsys_Playerが1フレーム古い位置の床・壁を相手に判定してしまう。
		// 頂点へworld行列を焼き込んだStatic TriMeshは形状の作り直しが要るので、ここでは触らず通常同期に任せる。
		bool SyncMovedTransformNow(Entity e, const Math::Matrix& worldMatrix);

		void* GetColliderUserPointer(Entity e);

		Entity DecodeOwnedEntity(void* userPtr) const;

		static Entity DecodeEntity(void* userPtr);

		bool HasAnyOverlappingEntity(Entity e, uint32_t typeMask = static_cast<uint32_t>(Physics::CollisionType::All)) const;

		int CountOverlappingEntitiesFast(Entity e, uint32_t typeMask = static_cast<uint32_t>(Physics::CollisionType::All)) const;

		std::vector<Entity> GetOverlappingEntities(Entity e, uint32_t typeMask = static_cast<uint32_t>(Physics::CollisionType::All)) const;

	private:
		struct Proxy
		{
			std::unique_ptr<Math::Matrix> world;
			ColliderUserData user{};

			Physics::TriggerId triggerId = 0;
			Physics::BodyId bodyId = 0;
			uint64_t physicsEpoch = 0;
			ColliderBodyMode runtimeMode = ColliderBodyMode::Trigger;
			bool enabled = false;
			bool externalTransformEditPending = false;
			// Static TriMeshだけはworld座標を頂点へ焼き込むため、Transform変更時に再構築が必要。
			// Convex/Primitive等はBullet bodyのTransform更新だけで追従できる。
			bool worldBakedStaticMesh = false;
			uint32_t lastVersion = 0;
			uintptr_t modelShapeKey = 0;
			uint16_t rebuildRetryFrames = 0;

			// アニメーション追従コライダー。形状の所有は PhysicsWorld 側なので、
			// ここは参照だけを持ち、Destroy 時に必ず捨てる。
			btCompoundShape* animatedBodyShape = nullptr;
			btCompoundShape* animatedTriggerShape = nullptr;
			std::vector<Physics::AnimatedColliderPart> animatedBodyParts;
			std::vector<Physics::AnimatedColliderPart> animatedTriggerParts;
			int animatedDroppedParts = 0;
		};

		// Collider だけ付いていて Transform が無い Entity には、その場で Transform を足す。
		static TransformComponent* EnsureColliderTransform(World& world, Entity e);

		void DisableColliderRuntime(Proxy& p, cmp_Collider& col, uint32_t version, const char* status);

		// Owner の world 行列を Proxy と Bullet body へ反映する。
		void SyncProxyOwnerTransform(Proxy& p, const TransformComponent& tr, ColliderSyncFrame& frame);

		// PhysicsWorld::ClearAll / Term / Init 後は古いIDが無効になる。ClearAllで形状ごと消えているので古いcompoundも触らない。
		static void ForgetRuntimeAfterPhysicsReset(Proxy& p, const TransformComponent& tr, uint64_t epoch);

		void SyncColliderEntity(World& world, Entity e, cmp_Collider& col, ColliderSyncFrame& frame);

		void ClearRuntimeObjects();

		static bool MatrixAlmostEqual(const Math::Matrix& a, const Math::Matrix& b, float eps = 1.0e-4f);

		static void DestroyRuntime(Proxy& p);

		static void ApplyBodySettings(const cmp_Collider& c, Physics::BodyId bodyId);

		static bool WantsModelShape(const cmp_Collider& c);

		struct ModelGeometryStats
		{
			size_t vertexCount = 0;
			size_t triangleCount = 0;

			bool HasMeshTriangles() const { return triangleCount > 0; }
			bool HasHullVertices() const { return vertexCount >= 4; }
		};

		static ModelGeometryStats CollectModelGeometryStats(const ModelWork& model, bool includeSkinned);

		static ModelGeometryStats CollectModelGeometryStats(const std::shared_ptr<ModelData>& data, bool includeSkinned);

		static bool StatsAreUsableForShape(const ModelGeometryStats& stats, Physics::ShapeType shapeType);

		static uintptr_t MixKey(uintptr_t key, uintptr_t value);

		static uintptr_t QuantizedMatrixValueKey(float value);

		static uintptr_t MixWorldMatrixKey(uintptr_t key, const Math::Matrix& worldMatrix);

		static uintptr_t MixWorldScaleKey(uintptr_t key, const Math::Matrix& worldMatrix);

		static bool WorldMatrixNeedsStaticMeshBake(const Math::Matrix& m);

		static bool ShouldAutoConvexForDynamicMesh(const cmp_Collider& c, ColliderBodyMode mode, bool forTriggerShape);

		static uintptr_t GetModelShapeKey(World& world, Entity e, const cmp_Collider& c);

#if USE_BULLET_PHYSICS
		struct BuiltRuntimeShape
		{
			btCollisionShape* shape = nullptr;
			btStridingMeshInterface* mesh = nullptr;
			bool fromModel = false;
			bool waitingForModel = false;
			bool worldBakedStaticMesh = false;
			// アニメーション追従コライダー。shape と同じものを指す（所有は PhysicsWorld）。
			btCompoundShape* animatedShape = nullptr;
			std::vector<Physics::AnimatedColliderPart> animatedParts;
			int animatedDroppedParts = 0;
			std::string message;
		};

		static Transform MakeUnitScaleTransformForModelBuild();

		static BuiltRuntimeShape WaitingForModelShape(std::string message);

		static BuiltRuntimeShape BuildModelShapeIfNeeded(World& world, Entity e, const cmp_Collider& c, ColliderBodyMode mode, bool forTrigger);

		// Terrain の高さを簡略格子で直接 btTriangleMesh にする。
		static BuiltRuntimeShape BuildTerrainGridShape(World& world, Entity e, const cmp_TerrainRenderer& terrain, ColliderBodyMode mode, bool forTrigger);

		static BuiltRuntimeShape BuildAnimatedModelShape(const cmp_Collider& c, ModelWork& work);

		// TriMesh (Static BVH / world焼き込み / 共有cache) と GImpact の三角形コライダー。
		static BuiltRuntimeShape BuildTriangleModelShape(
			World& world, Entity e, const cmp_Collider& c, ColliderBodyMode mode, bool forTrigger,
			const std::shared_ptr<ModelWork>& work, const std::shared_ptr<ModelData>& data, const Transform& unit,
			Physics::ShapeType effectiveShapeType, bool autoConvexForDynamicMesh, bool followAnimationUnavailable);
#endif

		struct TriggerCreateResult
		{
			Physics::TriggerId id = 0;
			bool usedModelShape = false;
			bool waitingForModelShape = false;
			btCompoundShape* animatedShape = nullptr;
			std::vector<Physics::AnimatedColliderPart> animatedParts;
			int animatedDroppedParts = 0;
			std::string message;
		};

		struct BodyCreateResult
		{
			Physics::BodyId id = 0;
			bool usedModelShape = false;
			bool waitingForModelShape = false;
			bool worldBakedStaticMesh = false;
			btCompoundShape* animatedShape = nullptr;
			std::vector<Physics::AnimatedColliderPart> animatedParts;
			int animatedDroppedParts = 0;
			std::string message;
		};

		static TriggerCreateResult CreateTriggerRuntimeShape(World& world, Entity e, const cmp_Collider& c, Proxy& p, Physics::CollisionGroup group);

		static BodyCreateResult CreateBodyRuntimeShape(World& world, Entity e, const cmp_Collider& c, Proxy& p, float mass, bool kinematic);

		static void SetRuntimeStatus(cmp_Collider& c, bool created, bool usingModelShape, bool waitingForModelShape, const std::string& message);

		static bool CreateRuntime(World& world, Entity e, cmp_Collider& c, const TransformComponent& tr, Proxy& p);

		// Inspector 表示用。追従しているパーツ数と、上限で捨てた数を出す。
		static void SetAnimationRuntimeStatus(cmp_Collider& c, const Proxy& p);

		// 毎フレーム、子パーツの姿勢をモデルの「今の」ポーズへ合わせる。
		// 形そのものは作り直さないので、ボーン数ぶんの行列更新だけで済む。
		static void UpdateAnimatedColliderPose(World& world, Entity e, cmp_Collider& c, Proxy& p);

		std::unordered_map<Entity, Proxy, EntityHash> m_proxy;
		uint64_t m_lastSeenPhysicsResetEpoch = 0;
		bool m_hasSyncPhase = false;
		bool m_lastSyncWasEditorPreview = false;
	};
}
