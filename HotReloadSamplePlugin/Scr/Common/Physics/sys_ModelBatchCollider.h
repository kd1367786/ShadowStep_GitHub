#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Physics/PhysicsWorld.h"
#include "Framework/Physics/ModelColliderBuilder.h"
#include "Scr/Common/Physics/cmp_ModelBatchCollider.h"
#include "Scr/Common/Physics/sys_PhysicsCollider.h"
#include "Scr/Common/Render/cmp_ModelBatchRenderer.h"

#if USE_BULLET_PHYSICS
#include <btBulletDynamicsCommon.h>
#include <BulletCollision/CollisionShapes/btScaledBvhTriangleMeshShape.h>
#endif

namespace ECS
{
	// cmp_ModelBatchRenderer の配置配列を読み、同じ数のBullet Trigger/Bodyを作る。
	// 描画ECSとは別なので、判定が必要なバッチだけに cmp_ModelBatchCollider を追加する。
	class sys_ModelBatchCollider final : public ISystem
	{
	public:
		~sys_ModelBatchCollider() override;

		SystemPhaseMask GetPhaseMask() const override;

		void PostUpdate(World& world, float /*dt*/) override;

		void EditorPreview(World& world, float /*dt*/) override;

		Physics::TriggerId GetTriggerId(Entity batchEntity, uint32_t instanceIndex) const;

		Physics::BodyId GetBodyId(Entity batchEntity, uint32_t instanceIndex) const;

	private:
		struct BatchColliderUserData : public sys_PhysicsCollider::ColliderUserData
		{
			uint32_t instanceIndex = 0;
		};

		struct Proxy
		{
			// vector::resize 後はproxy bufferを動かさないため、Bulletへこのinline Matrixのアドレスを渡せる。
			// 1 Collider = 1 heap allocationだった unique_ptr を無くし、大量生成/破棄のallocator負荷を下げる。
			Math::Matrix world = Math::Matrix::Identity;
			BatchColliderUserData user{};
			Physics::TriggerId triggerId = 0;
			Physics::BodyId bodyId = 0;
			uint64_t physicsEpoch = 0;
		};

		struct EntityRuntime
		{
			std::vector<Proxy> proxies;
			// Static compound使用時は logical instance index -> compound proxy index。
			std::vector<uint32_t> instanceToProxy;
			uint32_t logicalCreatedCount = 0;
			uint32_t lastVersion = 0;
			uint32_t lastCount = 0;
			uint64_t physicsEpoch = 0;
			uint64_t placementRevision = 0;
			uintptr_t modelShapeKey = 0;
			Math::Matrix lastRootWorld = Math::Matrix::Identity;
			bool hasLastRootWorld = false;
			bool usingStaticCompounds = false;
			bool created = false;
			bool waitingForModelShape = false;
		};

		struct BatchSource
		{
			cmp_ModelRenderer* renderer = nullptr;
			ModelBatchPlacement* placement = nullptr;
		};

		std::unordered_map<Entity, EntityRuntime, EntityHash> m_runtime;
		uint64_t m_lastSeenPhysicsResetEpoch = 0;

		// TransformComponent::world は TransformHierarchySystem が Update / EditorPreview で先に更新する。
		// Batch Collider側で全Transformをもう一度収集・階層走査すると、Collider数と無関係にScene全体を
		// 毎フレーム二重走査してしまうため、ここでは既に計算済みのworldをそのまま使う。

		static BatchSource ResolveBatchSource(World& world, Entity e, bool includeDeformable);

		static bool IsModelShape(const cmp_ModelBatchCollider& c);

		static uint32_t ResolveRuntimeLimit(const cmp_ModelBatchCollider& c);

		static Math::Matrix MakeInstanceWorld(const DirectX::XMFLOAT4X4& localWorld, const Math::Matrix& rootWorld);

		static bool MatrixAlmostEqual(const Math::Matrix& a, const Math::Matrix& b, float eps = 1.0e-4f);

		static uintptr_t MixKey(uintptr_t key, uintptr_t value);

		static uintptr_t GetModelShapeKey(const BatchSource& src, const cmp_ModelBatchCollider& c);

#if USE_BULLET_PHYSICS
		struct BuiltRuntimeShape
		{
			btCollisionShape* shape = nullptr;
			btStridingMeshInterface* mesh = nullptr;
			bool waiting = false;
			std::string message;
		};

		static Transform MakeUnitScaleTransformForModelBuild();

		static void DeleteBuiltShape(BuiltRuntimeShape& built);

		static BuiltRuntimeShape BuildModelShape(const BatchSource& src, const cmp_ModelBatchCollider& c);

		class OwnedBatchCompoundShape final : public btCompoundShape
		{
		public:
			explicit OwnedBatchCompoundShape(int childCapacity)
				: btCompoundShape(true, childCapacity)
			{
			}

			void OwnMesh(btStridingMeshInterface* mesh)
			{
				if (mesh) m_ownedMeshes.push_back(mesh);
			}

			void OwnAuxShape(btCollisionShape* shape)
			{
				if (shape) m_ownedAuxShapes.push_back(shape);
			}

			~OwnedBatchCompoundShape() override
			{
				// Scaled wrapper/child -> shared base shape -> triangle mesh の順に破棄する。
				for (int i = 0; i < getNumChildShapes(); ++i)
				{
					delete getChildShape(i);
				}
				for (btCollisionShape* shape : m_ownedAuxShapes)
				{
					delete shape;
				}
				for (btStridingMeshInterface* mesh : m_ownedMeshes)
				{
					delete mesh;
				}
			}

		private:
			std::vector<btCollisionShape*> m_ownedAuxShapes;
			std::vector<btStridingMeshInterface*> m_ownedMeshes;
		};

		static bool IsCompoundPrimitiveShape(const cmp_ModelBatchCollider& c);

		static btCollisionShape* CreateCompoundPrimitiveChild(const Physics::ShapeDesc& shape);

		static bool DecomposeCompoundChildTransform(
			const DirectX::XMFLOAT4X4& localWorld,
			btTransform& outTransform,
			btVector3& outScale);
#endif

		static void DestroyRuntime(Proxy& p);

		static void DestroyRuntime(EntityRuntime& rt);

		void ClearRuntimeObjects();

		static bool CreatePrimitiveRuntime(cmp_ModelBatchCollider& c, Proxy& p);

		static bool CreateModelShapeRuntime(const BatchSource& src, cmp_ModelBatchCollider& c, Proxy& p, bool& waitingForModelShape, std::string& lastMessage);

#if USE_BULLET_PHYSICS
		static bool ShouldUseStaticCompounds(const cmp_ModelBatchCollider& c, uint32_t createCount);

		// Static Compound 生成の準備。配置を staticCompoundChunkSize 個ずつの塊 (Proxy = Bullet Body 1個) に分ける。
		static uint32_t BeginStaticCompoundRuntime(const cmp_ModelBatchCollider& c, EntityRuntime& rt, uint32_t createCount);

		static void InitCompoundProxy(Proxy& p, const TransformComponent& tr, Entity e, sys_PhysicsCollider* physicsSys, uint32_t firstInstance);

		// 子形状を詰めた Compound を静的 Body にし、含めた配置をこの Proxy へ対応付ける。
		// 子が無い・Body を作れなかった時は Compound を破棄して false。
		static bool RegisterCompoundProxyBody(Proxy& p, OwnedBatchCompoundShape* compound, const cmp_ModelBatchCollider& c,
			EntityRuntime& rt, uint32_t proxyIndex, const std::vector<uint32_t>& childInstanceIndices);

		static void FinishStaticCompoundRuntime(cmp_ModelBatchCollider& c, EntityRuntime& rt, const char* kindLabel,
			uint32_t createdBodies, uint32_t createCount, bool waitingForModelShape, const std::string& lastMessage);

		static bool CreateStaticCompoundRuntime(
			Entity e,
			cmp_ModelBatchCollider& c,
			const TransformComponent& tr,
			EntityRuntime& rt,
			const std::vector<DirectX::XMFLOAT4X4>& localWorlds,
			uint32_t createCount,
			sys_PhysicsCollider* physicsSys);

		// Static TriMesh は同じモデルのBVHをinstance数ぶん複製しない。
		// Chunkごとに基底BVHを1個だけ作って Compound に持たせ、各配置は軽量なScaled wrapperから共有する。
		// 作れなかった時は nullptr (waiting / lastMessage に理由)。
		static btBvhTriangleMeshShape* BuildSharedCompoundTriMesh(const BatchSource& src, const cmp_ModelBatchCollider& c,
			OwnedBatchCompoundShape& compound, bool& waitingForModelShape, std::string& lastMessage);

		// 1配置ぶんのモデル形状を Compound へ足す。共有 TriMesh があれば Scaled wrapper、無ければ形状を個別に作る。
		static bool AddCompoundModelChild(const BatchSource& src, const cmp_ModelBatchCollider& c, OwnedBatchCompoundShape& compound,
			btBvhTriangleMeshShape* sharedTriMeshShape, const btTransform& childTransform, const btVector3& childScale,
			bool& waitingForModelShape, std::string& lastMessage);

		static bool CreateStaticModelCompoundRuntime(
			const BatchSource& src,
			Entity e,
			cmp_ModelBatchCollider& c,
			const TransformComponent& tr,
			EntityRuntime& rt,
			const std::vector<DirectX::XMFLOAT4X4>& localWorlds,
			uint32_t createCount,
			sys_PhysicsCollider* physicsSys);
#endif

		static void SetNoRuntimeStatus(cmp_ModelBatchCollider& c, const char* message);

		static void UpdateWorldMatrices(const std::vector<DirectX::XMFLOAT4X4>& localWorlds,
			const Math::Matrix& rootWorld,
			EntityRuntime& rt,
			uint32_t count);

		bool RebuildRuntime(World& world,
			Entity e,
			cmp_ModelBatchCollider& c,
			const BatchSource& src,
			const TransformComponent& tr,
			EntityRuntime& rt,
			const std::vector<DirectX::XMFLOAT4X4>& localWorlds,
			uint32_t desiredCount,
			uintptr_t modelShapeKey,
			uint64_t placementRevision);

		// TransformComponent が無ければ付け、その場の行列で初期化する。
		static TransformComponent* EnsureBatchTransform(World& world, Entity e);

		// 再構築しなかったフレームの表示用状態。
		static void ReportBatchColliderSyncStatus(cmp_ModelBatchCollider& c, const EntityRuntime& rt, uint32_t desiredCount, uint32_t createCount);

		// 1 Entity 分の同期。設定・配置が変わっていれば作り直し、動く Body は行列だけ更新する。
		// Bullet 側の owner 行列を反映する必要がある時に true。
		bool SyncBatchColliderEntity(World& world, Entity e, cmp_ModelBatchCollider& c, bool physicsResetChanged, uint64_t physicsEpoch);

		void SyncRuntimeObjects(World& world);
	};
}

