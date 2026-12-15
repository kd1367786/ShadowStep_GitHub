#include "Pch.h"
#include "Scr/Common/Physics/sys_ModelBatchCollider.h"

#include <ppl.h>
#include "Framework/Runtime/EditorRuntimeState.h"
#include "ImGuizmo.h"
#include "Scr/Common/Render/cmp_DeformableModelBatchRenderer.h"

// System実装。ヘッダー側は宣言と型定義のみを保持する。
namespace ECS
{

// -----------------------------------------------------------------------------
// Systemのライフサイクル
// -----------------------------------------------------------------------------
sys_ModelBatchCollider::~sys_ModelBatchCollider()
{
	ClearRuntimeObjects();
}

SystemPhaseMask sys_ModelBatchCollider::GetPhaseMask() const
{
	return PhaseBit(SystemPhase::PostUpdate) | PhaseBit(SystemPhase::EditorPreview);
}

void sys_ModelBatchCollider::PostUpdate(World& world, float /*dt*/)
{
	SyncRuntimeObjects(world);
}

void sys_ModelBatchCollider::EditorPreview(World& world, float /*dt*/)
{
	SyncRuntimeObjects(world);
}

Physics::TriggerId sys_ModelBatchCollider::GetTriggerId(Entity batchEntity, uint32_t instanceIndex) const
{
	const auto it = m_runtime.find(batchEntity);
	if (it == m_runtime.end()) return 0;
	const auto& rt = it->second;
	uint32_t proxyIndex = instanceIndex;
	if (!rt.instanceToProxy.empty())
	{
		if (instanceIndex >= rt.instanceToProxy.size()) return 0;
		proxyIndex = rt.instanceToProxy[instanceIndex];
	}
	if (proxyIndex >= rt.proxies.size()) return 0;
	return rt.proxies[proxyIndex].triggerId;
}

Physics::BodyId sys_ModelBatchCollider::GetBodyId(Entity batchEntity, uint32_t instanceIndex) const
{
	const auto it = m_runtime.find(batchEntity);
	if (it == m_runtime.end()) return 0;
	const auto& rt = it->second;
	uint32_t proxyIndex = instanceIndex;
	if (!rt.instanceToProxy.empty())
	{
		if (instanceIndex >= rt.instanceToProxy.size()) return 0;
		proxyIndex = rt.instanceToProxy[instanceIndex];
	}
	if (proxyIndex >= rt.proxies.size()) return 0;
	return rt.proxies[proxyIndex].bodyId;
}

// -----------------------------------------------------------------------------
// Batch描画データの参照・形状キー
// -----------------------------------------------------------------------------
sys_ModelBatchCollider::BatchSource sys_ModelBatchCollider::ResolveBatchSource(World& world, Entity e, bool includeDeformable)
{
	if (auto* normal = world.Get<cmp_ModelBatchRenderer>(e))
	{
		BatchSource src{};
		src.renderer = static_cast<cmp_ModelRenderer*>(normal);
		src.placement = &normal->batch;
		return src;
	}

	if (includeDeformable)
	{
		if (auto* deform = world.Get<cmp_DeformableModelBatchRenderer>(e))
		{
			BatchSource src{};
			src.renderer = static_cast<cmp_ModelRenderer*>(deform);
			src.placement = &deform->batch;
			return src;
		}
	}

	return {};
}

bool sys_ModelBatchCollider::IsModelShape(const cmp_ModelBatchCollider& c)
{
	return cmp_ModelBatchCollider::IsModelShape(c.shape);
}

uint32_t sys_ModelBatchCollider::ResolveRuntimeLimit(const cmp_ModelBatchCollider& c)
{
	const uint32_t generalLimit = static_cast<uint32_t>(std::clamp(c.maxRuntimeColliders, 0, 50000));
	if (!IsModelShape(c)) return generalLimit;
	if (!c.allowModelShapeColliders) return 0;
	const uint32_t meshLimit = static_cast<uint32_t>(std::clamp(c.maxModelShapeColliders, 0, 5000));
	return std::min(generalLimit, meshLimit);
}

Math::Matrix sys_ModelBatchCollider::MakeInstanceWorld(const DirectX::XMFLOAT4X4& localWorld, const Math::Matrix& rootWorld)
{
	using namespace DirectX;
	const XMMATRIX local = XMLoadFloat4x4(&localWorld);
	const XMMATRIX root = (XMMATRIX)rootWorld;
	const XMMATRIX finalWorld = local * root;
	Math::Matrix out = Math::Matrix::Identity;
	XMStoreFloat4x4(&out, finalWorld);
	return out;
}

bool sys_ModelBatchCollider::MatrixAlmostEqual(const Math::Matrix& a, const Math::Matrix& b, float eps)
{
	for (int r = 0; r < 4; ++r)
	{
		for (int c = 0; c < 4; ++c)
		{
			if (std::fabs(a.m[r][c] - b.m[r][c]) > eps) return false;
		}
	}
	return true;
}

uintptr_t sys_ModelBatchCollider::MixKey(uintptr_t key, uintptr_t value)
{
	return key ^ (value + static_cast<uintptr_t>(0x9e3779b97f4a7c15ull) + (key << 6) + (key >> 2));
}

uintptr_t sys_ModelBatchCollider::GetModelShapeKey(const BatchSource& src, const cmp_ModelBatchCollider& c)
{
	if (!IsModelShape(c) || !src.renderer) return 0;

	uintptr_t key = 0;
	if (auto work = src.renderer->GetModelWorkShared())
	{
		key = reinterpret_cast<uintptr_t>(work.get());
	}
	else if (auto data = src.renderer->GetModelDataShared())
	{
		key = reinterpret_cast<uintptr_t>(data.get());
	}

	if (key == 0) return 0;
	key = MixKey(key, static_cast<uintptr_t>(c.shape.type));
	key = MixKey(key, static_cast<uintptr_t>(c.includeDeformableBatchRenderer ? 1u : 0u));
	return key;
}

#if USE_BULLET_PHYSICS
Transform sys_ModelBatchCollider::MakeUnitScaleTransformForModelBuild()
{
	Transform t{};
	t.scale = { 1.0f, 1.0f, 1.0f };
	return t;
}

void sys_ModelBatchCollider::DeleteBuiltShape(BuiltRuntimeShape& built)
{
	delete built.shape;
	delete built.mesh;
	built.shape = nullptr;
	built.mesh = nullptr;
}

// -----------------------------------------------------------------------------
// モデルコライダー形状の生成
// -----------------------------------------------------------------------------
sys_ModelBatchCollider::BuiltRuntimeShape sys_ModelBatchCollider::BuildModelShape(const BatchSource& src, const cmp_ModelBatchCollider& c)
{
	BuiltRuntimeShape out{};
	if (!IsModelShape(c)) return out;

	if (!src.renderer)
	{
		out.waiting = true;
		out.message = "モデル形状には同じEntityのModelBatchRendererが必要です。";
		return out;
	}

	std::shared_ptr<ModelWork> work = src.renderer->GetModelWorkShared();
	std::shared_ptr<ModelData> data = work ? work->GetData() : src.renderer->GetModelDataShared();
	if (!work && !data)
	{
		out.waiting = true;
		out.message = "モデルがまだ設定/ロードされていないため、モデル形状コライダー生成待ちです。";
		return out;
	}

	constexpr bool kIncludeSkinnedMeshes = true;
	const Transform unit = MakeUnitScaleTransformForModelBuild();

	if (c.shape.type == Physics::ShapeType::ConvexHull)
	{
		out.shape = work
			? Physics::BuildConvexHullShapeFromModel(*work, unit, kIncludeSkinnedMeshes)
			: Physics::BuildConvexHullShapeFromModelData(data, unit, kIncludeSkinnedMeshes);
		out.waiting = (out.shape == nullptr);
		out.message = out.shape ? "モデル頂点からConvexHullを生成しました。" : "ConvexHull生成に失敗/待機しています。";
		return out;
	}

	if (c.shape.type == Physics::ShapeType::TriMesh)
	{
		Physics::BuiltMeshShape built{};
		const bool needsDynamicMesh = c.bodyMode == ColliderBodyMode::Trigger || c.bodyMode == ColliderBodyMode::Kinematic;
		if (work)
		{
			built = needsDynamicMesh
				? Physics::BuildDynamicTriangleMeshShapeFromModelGImpact(*work, unit, kIncludeSkinnedMeshes)
				: Physics::BuildStaticTriangleMeshShapeFromModel(*work, unit, kIncludeSkinnedMeshes);
		}
		else
		{
			built = needsDynamicMesh
				? Physics::BuildDynamicTriangleMeshShapeFromModelDataGImpact(data, unit, kIncludeSkinnedMeshes)
				: Physics::BuildStaticTriangleMeshShapeFromModelData(data, unit, kIncludeSkinnedMeshes);
		}

		out.shape = built.shape;
		out.mesh = built.triangleMesh;
		out.waiting = (out.shape == nullptr);
		out.message = out.shape
			? (needsDynamicMesh ? "モデル三角形からGImpactメッシュを生成しました。" : "モデル三角形からStaticメッシュを生成しました。")
			: "TriMesh生成に失敗/待機しています。";
		return out;
	}

	return out;
}

bool sys_ModelBatchCollider::IsCompoundPrimitiveShape(const cmp_ModelBatchCollider& c)
{
	switch (c.shape.type)
	{
	case Physics::ShapeType::Box:
	case Physics::ShapeType::Sphere:
	case Physics::ShapeType::Capsule:
	case Physics::ShapeType::CylinderY:
	case Physics::ShapeType::ConeY:
		return true;
	default:
		return false;
	}
}

btCollisionShape* sys_ModelBatchCollider::CreateCompoundPrimitiveChild(const Physics::ShapeDesc& shape)
{
	constexpr btScalar kMargin = btScalar(0.001f);
	btCollisionShape* child = nullptr;
	switch (shape.type)
	{
	case Physics::ShapeType::Box:
		child = new btBoxShape(btVector3(
			shape.halfExtents.x,
			shape.halfExtents.y,
			shape.halfExtents.z));
		break;
	case Physics::ShapeType::Sphere:
		child = new btSphereShape(shape.radius);
		break;
	case Physics::ShapeType::Capsule:
		child = new btCapsuleShape(shape.radius, shape.height);
		break;
	case Physics::ShapeType::CylinderY:
		child = new btCylinderShape(btVector3(
			shape.radius,
			shape.height * 0.5f,
			shape.radius));
		break;
	case Physics::ShapeType::ConeY:
		child = new btConeShape(shape.radius, shape.height);
		break;
	default:
		return nullptr;
	}

	if (child)
	{
		child->setMargin(shape.type == Physics::ShapeType::Sphere ? btScalar(0.0f) : kMargin);
	}
	return child;
}

bool sys_ModelBatchCollider::DecomposeCompoundChildTransform(
			const DirectX::XMFLOAT4X4& localWorld,
			btTransform& outTransform,
			btVector3& outScale)
{
	using namespace DirectX;
	const XMMATRIX m = XMLoadFloat4x4(&localWorld);
	XMVECTOR scale{};
	XMVECTOR rotation{};
	XMVECTOR translation{};
	if (!XMMatrixDecompose(&scale, &rotation, &translation, m))
	{
		return false;
	}

	XMFLOAT3 s{};
	XMFLOAT3 t{};
	XMFLOAT4 q{};
	XMStoreFloat3(&s, scale);
	XMStoreFloat3(&t, translation);
	rotation = XMQuaternionNormalize(rotation);
	XMStoreFloat4(&q, rotation);

	auto safeScale = [](float v) -> btScalar
	{
		if (!std::isfinite(v)) return btScalar(1.0f);
		v = std::fabs(v);
		return btScalar(std::max(0.0001f, v));
	};
	if (!std::isfinite(t.x) || !std::isfinite(t.y) || !std::isfinite(t.z) ||
		!std::isfinite(q.x) || !std::isfinite(q.y) || !std::isfinite(q.z) || !std::isfinite(q.w))
	{
		return false;
	}

	outScale = btVector3(safeScale(s.x), safeScale(s.y), safeScale(s.z));
	outTransform.setIdentity();
	outTransform.setOrigin(btVector3(t.x, t.y, t.z));
	outTransform.setRotation(btQuaternion(q.x, q.y, q.z, q.w));
	return true;
}

#endif // if USE_BULLET_PHYSICS
void sys_ModelBatchCollider::DestroyRuntime(Proxy& p)
{
	const uint64_t currentEpoch = Physics::PhysicsWorld::Instance().GetRuntimeResetEpoch();
	const bool idsStillBelongToThisPhysicsWorld = (p.physicsEpoch != 0 && p.physicsEpoch == currentEpoch);

	if (idsStillBelongToThisPhysicsWorld && p.triggerId != 0)
	{
		Physics::PhysicsWorld::Instance().DestroyTrigger(p.triggerId);
	}
	if (idsStillBelongToThisPhysicsWorld && p.bodyId != 0)
	{
		Physics::PhysicsWorld::Instance().DestroyRigidBody(p.bodyId);
	}

	p.triggerId = 0;
	p.bodyId = 0;
	p.physicsEpoch = currentEpoch;
}

void sys_ModelBatchCollider::DestroyRuntime(EntityRuntime& rt)
{
	for (auto& p : rt.proxies)
	{
		DestroyRuntime(p);
	}
	rt.proxies.clear();
	rt.instanceToProxy.clear();
	rt.logicalCreatedCount = 0;
	rt.usingStaticCompounds = false;
	rt.created = false;
	rt.lastCount = 0;
	rt.lastVersion = 0;
	rt.physicsEpoch = Physics::PhysicsWorld::Instance().GetRuntimeResetEpoch();
	rt.placementRevision = 0;
	rt.modelShapeKey = 0;
	rt.lastRootWorld = Math::Matrix::Identity;
	rt.hasLastRootWorld = false;
	rt.waitingForModelShape = false;
}

void sys_ModelBatchCollider::ClearRuntimeObjects()
{
	for (auto& kv : m_runtime)
	{
		DestroyRuntime(kv.second);
	}
	m_runtime.clear();
}

bool sys_ModelBatchCollider::CreatePrimitiveRuntime(cmp_ModelBatchCollider& c, Proxy& p)
{
	p.physicsEpoch = Physics::PhysicsWorld::Instance().GetRuntimeResetEpoch();

	if (c.bodyMode == ColliderBodyMode::Trigger)
	{
		p.triggerId = Physics::PhysicsWorld::Instance().CreateTrigger(
			&p.world, c.shape, c.group, c.mask, &p.user, c.typeMask);
		return p.triggerId != 0;
	}

	const bool kinematic = (c.bodyMode == ColliderBodyMode::Kinematic);
	p.bodyId = Physics::PhysicsWorld::Instance().CreateRigidBody(
		&p.world, c.shape, 0.0f, c.group, c.mask, kinematic, &p.user, c.typeMask);
	return p.bodyId != 0;
}

bool sys_ModelBatchCollider::CreateModelShapeRuntime(const BatchSource& src, cmp_ModelBatchCollider& c, Proxy& p, bool& waitingForModelShape, std::string& lastMessage)
{
#if USE_BULLET_PHYSICS
	BuiltRuntimeShape built = BuildModelShape(src, c);
	waitingForModelShape = waitingForModelShape || built.waiting;
	if (!built.message.empty()) lastMessage = built.message;
	if (!built.shape)
	{
		DeleteBuiltShape(built);
		return false;
	}

	p.physicsEpoch = Physics::PhysicsWorld::Instance().GetRuntimeResetEpoch();
	if (c.bodyMode == ColliderBodyMode::Trigger)
	{
		p.triggerId = Physics::PhysicsWorld::Instance().CreateTriggerWithBulletShape(
			&p.world, built.shape, built.mesh, c.group, c.mask, &p.user, c.typeMask);
		const bool ok = p.triggerId != 0;
		if (!ok) DeleteBuiltShape(built);
		return ok;
	}

	const bool kinematic = (c.bodyMode == ColliderBodyMode::Kinematic);
	p.bodyId = Physics::PhysicsWorld::Instance().CreateRigidBodyWithBulletShape(
		&p.world, built.shape, built.mesh, 0.0f, c.group, c.mask, kinematic, &p.user, c.typeMask);
	const bool ok = p.bodyId != 0;
	if (!ok) DeleteBuiltShape(built);
	return ok;
#else
	waitingForModelShape = true;
	lastMessage = "USE_BULLET_PHYSICS=0 のため、モデル形状コライダーは生成できません。";
	(void)src; (void)c; (void)p;
	return false;
#endif
}

#if USE_BULLET_PHYSICS
bool sys_ModelBatchCollider::ShouldUseStaticCompounds(const cmp_ModelBatchCollider& c, uint32_t createCount)
{
	if (c.bodyMode != ColliderBodyMode::Static) return false;
	if (!c.mergeStaticPrimitiveColliders) return false;
	if (!IsCompoundPrimitiveShape(c) && !IsModelShape(c)) return false;
	const uint32_t threshold = static_cast<uint32_t>(std::clamp(c.staticCompoundThreshold, 2, 20000));
	return createCount >= threshold;
}

uint32_t sys_ModelBatchCollider::BeginStaticCompoundRuntime(const cmp_ModelBatchCollider& c, EntityRuntime& rt, uint32_t createCount)
{
	const uint32_t compoundChunkSize = static_cast<uint32_t>(std::clamp(c.staticCompoundChunkSize, 8, 512));
	const uint32_t proxyCount = (createCount + compoundChunkSize - 1u) / compoundChunkSize;
	Physics::PhysicsWorld::Instance().ReserveBodyCapacity(proxyCount);
	rt.proxies.clear();
	rt.proxies.resize(proxyCount);
	rt.instanceToProxy.assign(createCount, std::numeric_limits<uint32_t>::max());
	rt.usingStaticCompounds = true;
	rt.logicalCreatedCount = 0;
	return compoundChunkSize;
}

void sys_ModelBatchCollider::InitCompoundProxy(Proxy& p, const TransformComponent& tr, Entity e, sys_PhysicsCollider* physicsSys, uint32_t firstInstance)
{
	p.world = tr.world;
	p.user.magic = sys_PhysicsCollider::ColliderUserData::kMagic;
	p.user.ownerSystem = physicsSys;
	p.user.entity = e;
	p.user.instanceIndex = firstInstance;
	p.physicsEpoch = Physics::PhysicsWorld::Instance().GetRuntimeResetEpoch();
}

bool sys_ModelBatchCollider::RegisterCompoundProxyBody(Proxy& p, OwnedBatchCompoundShape* compound, const cmp_ModelBatchCollider& c,
			EntityRuntime& rt, uint32_t proxyIndex, const std::vector<uint32_t>& childInstanceIndices)
{
	if (compound->getNumChildShapes() == 0)
	{
		delete compound;
		return false;
	}
	p.bodyId = Physics::PhysicsWorld::Instance().CreateRigidBodyWithBulletShape(
		&p.world, compound, nullptr, 0.0f, c.group, c.mask, false, &p.user, c.typeMask);
	if (p.bodyId == 0)
	{
		delete compound;
		return false;
	}
	rt.logicalCreatedCount += static_cast<uint32_t>(childInstanceIndices.size());
	for (const uint32_t instanceIndex : childInstanceIndices) rt.instanceToProxy[instanceIndex] = proxyIndex;
	return true;
}

void sys_ModelBatchCollider::FinishStaticCompoundRuntime(cmp_ModelBatchCollider& c, EntityRuntime& rt, const char* kindLabel,
			uint32_t createdBodies, uint32_t createCount, bool waitingForModelShape, const std::string& lastMessage)
{
	rt.created = createdBodies > 0;
	c.runtimeCreated = rt.created;
	c.runtimeCreatedCount = rt.logicalCreatedCount;
	c.runtimeWaitingForModelShape = waitingForModelShape;
	if (!rt.created)
	{
		c.runtimeStatus = waitingForModelShape
			? std::string(kindLabel) + "生成待ちです。"
			: std::string(kindLabel) + "の生成に失敗しました。";
		return;
	}
	c.runtimeStatus = std::string(kindLabel) + "統合: " +
		std::to_string(rt.logicalCreatedCount) + " Collider / " +
		std::to_string(createdBodies) + " Bullet Body";
	if (createCount < c.runtimeDesiredCount) c.runtimeStatus += "  ※上限により一部だけ生成";
	if (!lastMessage.empty()) c.runtimeStatus += " / " + lastMessage;
}

// -----------------------------------------------------------------------------
// Static Compound最適化
// -----------------------------------------------------------------------------
bool sys_ModelBatchCollider::CreateStaticCompoundRuntime(
			Entity e,
			cmp_ModelBatchCollider& c,
			const TransformComponent& tr,
			EntityRuntime& rt,
			const std::vector<DirectX::XMFLOAT4X4>& localWorlds,
			uint32_t createCount,
			sys_PhysicsCollider* physicsSys)
{
	if (createCount == 0 || localWorlds.empty()) return false;

	const uint32_t compoundChunkSize = BeginStaticCompoundRuntime(c, rt, createCount);
	uint32_t createdBodies = 0;
	for (uint32_t proxyIndex = 0; proxyIndex < static_cast<uint32_t>(rt.proxies.size()); ++proxyIndex)
	{
		const uint32_t begin = proxyIndex * compoundChunkSize;
		const uint32_t end = std::min<uint32_t>(createCount, begin + compoundChunkSize);
		if (begin >= end) continue;

		Proxy& p = rt.proxies[proxyIndex];
		InitCompoundProxy(p, tr, e, physicsSys, begin);
		auto* compound = new OwnedBatchCompoundShape(static_cast<int>(end - begin));
		std::vector<uint32_t> childInstanceIndices;
		childInstanceIndices.reserve(end - begin);
		for (uint32_t instanceIndex = begin; instanceIndex < end; ++instanceIndex)
		{
			btTransform childTransform;
			btVector3 childScale(1.0f, 1.0f, 1.0f);
			if (!DecomposeCompoundChildTransform(localWorlds[instanceIndex], childTransform, childScale)) continue;
			btCollisionShape* child = CreateCompoundPrimitiveChild(c.shape);
			if (!child) continue;
			child->setLocalScaling(childScale);
			compound->addChildShape(childTransform, child);
			childInstanceIndices.push_back(instanceIndex);
		}
		if (RegisterCompoundProxyBody(p, compound, c, rt, proxyIndex, childInstanceIndices)) ++createdBodies;
	}

	FinishStaticCompoundRuntime(c, rt, "Static Primitive Compound", createdBodies, createCount, false, std::string{});
	return rt.created;
}

btBvhTriangleMeshShape* sys_ModelBatchCollider::BuildSharedCompoundTriMesh(const BatchSource& src, const cmp_ModelBatchCollider& c,
			OwnedBatchCompoundShape& compound, bool& waitingForModelShape, std::string& lastMessage)
{
	BuiltRuntimeShape sharedBuilt = BuildModelShape(src, c);
	if (!sharedBuilt.shape)
	{
		waitingForModelShape = waitingForModelShape || sharedBuilt.waiting;
		if (!sharedBuilt.message.empty()) lastMessage = sharedBuilt.message;
		DeleteBuiltShape(sharedBuilt);
		return nullptr;
	}
	if (sharedBuilt.shape->getShapeType() != TRIANGLE_MESH_SHAPE_PROXYTYPE)
	{
		lastMessage = "Static TriMesh共有形状の型が不正なため、Compound生成を中止しました。";
		DeleteBuiltShape(sharedBuilt);
		return nullptr;
	}
	auto* shared = static_cast<btBvhTriangleMeshShape*>(sharedBuilt.shape);
	compound.OwnAuxShape(sharedBuilt.shape);
	compound.OwnMesh(sharedBuilt.mesh);
	return shared;
}

bool sys_ModelBatchCollider::AddCompoundModelChild(const BatchSource& src, const cmp_ModelBatchCollider& c, OwnedBatchCompoundShape& compound,
			btBvhTriangleMeshShape* sharedTriMeshShape, const btTransform& childTransform, const btVector3& childScale,
			bool& waitingForModelShape, std::string& lastMessage)
{
	if (sharedTriMeshShape)
	{
		compound.addChildShape(childTransform, new btScaledBvhTriangleMeshShape(sharedTriMeshShape, childScale));
		return true;
	}
	BuiltRuntimeShape built = BuildModelShape(src, c);
	if (!built.shape)
	{
		waitingForModelShape = waitingForModelShape || built.waiting;
		if (!built.message.empty()) lastMessage = built.message;
		DeleteBuiltShape(built);
		return false;
	}
	built.shape->setLocalScaling(childScale);
	compound.addChildShape(childTransform, built.shape);
	compound.OwnMesh(built.mesh);
	return true;
}

bool sys_ModelBatchCollider::CreateStaticModelCompoundRuntime(
			const BatchSource& src,
			Entity e,
			cmp_ModelBatchCollider& c,
			const TransformComponent& tr,
			EntityRuntime& rt,
			const std::vector<DirectX::XMFLOAT4X4>& localWorlds,
			uint32_t createCount,
			sys_PhysicsCollider* physicsSys)
{
	if (createCount == 0 || localWorlds.empty()) return false;

	const uint32_t compoundChunkSize = BeginStaticCompoundRuntime(c, rt, createCount);
	uint32_t createdBodies = 0;
	bool waitingForModelShape = false;
	std::string lastMessage;
	for (uint32_t proxyIndex = 0; proxyIndex < static_cast<uint32_t>(rt.proxies.size()); ++proxyIndex)
	{
		const uint32_t begin = proxyIndex * compoundChunkSize;
		const uint32_t end = std::min<uint32_t>(createCount, begin + compoundChunkSize);
		if (begin >= end) continue;

		Proxy& p = rt.proxies[proxyIndex];
		InitCompoundProxy(p, tr, e, physicsSys, begin);
		auto* compound = new OwnedBatchCompoundShape(static_cast<int>(end - begin));
		std::vector<uint32_t> childInstanceIndices;
		childInstanceIndices.reserve(end - begin);

		btBvhTriangleMeshShape* sharedTriMeshShape = nullptr;
		if (c.shape.type == Physics::ShapeType::TriMesh)
		{
			sharedTriMeshShape = BuildSharedCompoundTriMesh(src, c, *compound, waitingForModelShape, lastMessage);
			if (!sharedTriMeshShape)
			{
				delete compound;
				if (waitingForModelShape) break;
				continue;
			}
		}

		for (uint32_t instanceIndex = begin; instanceIndex < end; ++instanceIndex)
		{
			btTransform childTransform;
			btVector3 childScale(1.0f, 1.0f, 1.0f);
			if (!DecomposeCompoundChildTransform(localWorlds[instanceIndex], childTransform, childScale)) continue;
			if (AddCompoundModelChild(src, c, *compound, sharedTriMeshShape, childTransform, childScale, waitingForModelShape, lastMessage))
			{
				childInstanceIndices.push_back(instanceIndex);
			}
			else if (waitingForModelShape)
			{
				break;
			}
		}

		// Body を作れなかった塊は飛ばして次へ。子が1つも無かった時と作れた時は、形状待ちならそこで止める。
		const bool hadChildren = !childInstanceIndices.empty();
		if (RegisterCompoundProxyBody(p, compound, c, rt, proxyIndex, childInstanceIndices)) ++createdBodies;
		else if (hadChildren) continue;
		if (waitingForModelShape) break;
	}

	rt.waitingForModelShape = waitingForModelShape;
	FinishStaticCompoundRuntime(c, rt, "Static Model Compound", createdBodies, createCount, waitingForModelShape, lastMessage);
	return rt.created;
}

#endif // if USE_BULLET_PHYSICS
void sys_ModelBatchCollider::SetNoRuntimeStatus(cmp_ModelBatchCollider& c, const char* message)
{
	c.runtimeCreated = false;
	c.runtimeWaitingForRenderer = false;
	c.runtimeWaitingForModelShape = false;
	c.runtimeDesiredCount = 0;
	c.runtimeCreatedCount = 0;
	c.runtimeStatus = message ? message : "未生成";
}

void sys_ModelBatchCollider::UpdateWorldMatrices(const std::vector<DirectX::XMFLOAT4X4>& localWorlds,
			const Math::Matrix& rootWorld,
			EntityRuntime& rt,
			uint32_t count)
{
	const uint32_t safeCount = std::min<uint32_t>(
		count,
		std::min<uint32_t>(
			static_cast<uint32_t>(rt.proxies.size()),
			static_cast<uint32_t>(std::min<size_t>(localWorlds.size(), std::numeric_limits<uint32_t>::max()))));
	if (safeCount == 0) return;

	auto updateOne = [&](uint32_t i)
	{
		rt.proxies[i].world = MakeInstanceWorld(localWorlds[i], rootWorld);
	};

	// Matrix合成はBullet APIに触れない純CPU処理。大量配置時だけPPL thread poolへ分散し、
	// main threadが数千～数万個のMatrixを直列合成する時間を減らす。
	if (safeCount >= 512u)
	{
		Concurrency::parallel_for<uint32_t>(0u, safeCount, updateOne);
	}
	else
	{
		for (uint32_t i = 0; i < safeCount; ++i) updateOne(i);
	}
}

// -----------------------------------------------------------------------------
// Runtime再構築・同期
// -----------------------------------------------------------------------------
bool sys_ModelBatchCollider::RebuildRuntime(World& world,
			Entity e,
			cmp_ModelBatchCollider& c,
			const BatchSource& src,
			const TransformComponent& tr,
			EntityRuntime& rt,
			const std::vector<DirectX::XMFLOAT4X4>& localWorlds,
			uint32_t desiredCount,
			uintptr_t modelShapeKey,
			uint64_t placementRevision)
{
	DestroyRuntime(rt);

	if (!c.enabled)
	{
		SetNoRuntimeStatus(c, "ModelBatchColliderが無効です。");
		return false;
	}

	const uint32_t runtimeLimit = ResolveRuntimeLimit(c);
	const uint32_t createCount = std::min<uint32_t>(desiredCount, runtimeLimit);
	c.runtimeDesiredCount = desiredCount;
	c.runtimeCreatedCount = 0;
	c.runtimeWaitingForRenderer = false;
	c.runtimeWaitingForModelShape = false;

	if (desiredCount == 0)
	{
		c.runtimeStatus = "配置数が0のため、Runtime Colliderは作成していません。";
		return false;
	}

	if (runtimeLimit == 0)
	{
		c.runtimeStatus = IsModelShape(c)
			? "モデル形状コライダーが許可されていない、または上限が0です。"
			: "Runtime Collider上限が0です。";
		return false;
	}

	if (IsModelShape(c) && modelShapeKey == 0)
	{
		rt.waitingForModelShape = true;
		c.runtimeWaitingForModelShape = true;
		c.runtimeCreated = false;
		c.runtimeCreatedCount = 0;
		c.runtimeStatus = "モデル形状に必要なModelBatchRendererのモデル/CPU頂点がまだ取得できないため、生成待ちです。";
		return false;
	}

	auto* physicsSys = world.GetSystem<sys_PhysicsCollider>();

	rt.lastVersion = c.version;
	rt.lastCount = createCount;
	rt.physicsEpoch = Physics::PhysicsWorld::Instance().GetRuntimeResetEpoch();
	rt.placementRevision = placementRevision;
	rt.modelShapeKey = modelShapeKey;
	rt.lastRootWorld = tr.world;
	rt.hasLastRootWorld = true;
	rt.created = false;
	rt.waitingForModelShape = false;
	rt.logicalCreatedCount = 0;
	rt.instanceToProxy.clear();
	rt.usingStaticCompounds = false;

#if USE_BULLET_PHYSICS
	if (ShouldUseStaticCompounds(c, createCount))
	{
		if (IsModelShape(c))
		{
			return CreateStaticModelCompoundRuntime(src, e, c, tr, rt, localWorlds, createCount, physicsSys);
		}
		return CreateStaticCompoundRuntime(e, c, tr, rt, localWorlds, createCount, physicsSys);
	}
#endif

	if (c.bodyMode == ColliderBodyMode::Trigger)
		Physics::PhysicsWorld::Instance().ReserveTriggerCapacity(createCount);
	else
		Physics::PhysicsWorld::Instance().ReserveBodyCapacity(createCount);

	rt.proxies.clear();
	rt.proxies.resize(createCount);
	UpdateWorldMatrices(localWorlds, tr.world, rt, createCount);

	uint32_t created = 0;
	std::string lastMessage;
	bool waitingForModelShape = false;

	for (uint32_t i = 0; i < createCount; ++i)
	{
		Proxy& p = rt.proxies[i];
		p.user.magic = sys_PhysicsCollider::ColliderUserData::kMagic;
		p.user.ownerSystem = physicsSys;
		p.user.entity = e;
		p.user.instanceIndex = i;

		const bool modelShape = IsModelShape(c);
		const bool ok = modelShape
			? CreateModelShapeRuntime(src, c, p, waitingForModelShape, lastMessage)
			: CreatePrimitiveRuntime(c, p);
		if (ok) ++created;

		// モデル形状の生成失敗は全インスタンスで同じ原因になりやすい。
		// ここで続行すると、同じ重いメッシュ構築を上限数ぶん繰り返して固まりやすい。
		if (modelShape && !ok && waitingForModelShape)
		{
			break;
		}
	}

	rt.logicalCreatedCount = created;
	c.runtimeCreatedCount = rt.logicalCreatedCount;
	c.runtimeWaitingForModelShape = waitingForModelShape;
	rt.waitingForModelShape = waitingForModelShape;
	rt.created = (created > 0);

	std::string status;
	if (created == 0)
	{
		status = waitingForModelShape ? "モデル形状コライダー生成待ちです。" : "Runtime Colliderの生成に失敗しました。";
	}
	else
	{
		status = "Runtime Colliderを生成しました: " + std::to_string(created) + " / " + std::to_string(desiredCount);
		if (createCount < desiredCount)
		{
			status += "  ※上限により一部だけ生成";
		}
	}
	if (!lastMessage.empty())
	{
		status += " / ";
		status += lastMessage;
	}
	if (!physicsSys)
	{
		status += " / sys_PhysicsColliderが見つからないため、通常Collider側の重なり数取得には反映されない可能性があります。";
	}
	c.runtimeCreated = rt.created;
	c.runtimeStatus = status;
	return rt.created;
}

TransformComponent* sys_ModelBatchCollider::EnsureBatchTransform(World& world, Entity e)
{
	if (auto* tr = world.Get<TransformComponent>(e)) return tr;
	auto* tr = world.Emplace<TransformComponent>(e);
	if (!tr) return nullptr;
	tr->transform.MarkDirty();
	tr->world = tr->transform.GetLocalMatrixSM();
	tr->prevWorld = tr->world;
	tr->hasPrevWorld = true;
	tr->dirty = false;
	return tr;
}

void sys_ModelBatchCollider::ReportBatchColliderSyncStatus(cmp_ModelBatchCollider& c, const EntityRuntime& rt, uint32_t desiredCount, uint32_t createCount)
{
	c.runtimeCreated = rt.created;
	c.runtimeCreatedCount = rt.logicalCreatedCount;
	c.runtimeWaitingForModelShape = rt.waitingForModelShape;
	if (!rt.created) return;
	if (rt.usingStaticCompounds)
	{
		c.runtimeStatus = "Static Primitive Compound同期中: " +
			std::to_string(c.runtimeCreatedCount) + " Collider / " +
			std::to_string(rt.proxies.size()) + " Bullet Body";
	}
	else
	{
		c.runtimeStatus = "Runtime Collider同期中: " +
			std::to_string(c.runtimeCreatedCount) + " / " + std::to_string(desiredCount);
	}
	if (createCount < desiredCount) c.runtimeStatus += "  ※上限により一部だけ生成";
}

bool sys_ModelBatchCollider::SyncBatchColliderEntity(World& world, Entity e, cmp_ModelBatchCollider& c, bool physicsResetChanged, uint64_t physicsEpoch)
{
	TransformComponent* tr = EnsureBatchTransform(world, e);
	EntityRuntime& rt = m_runtime[e];
	if (!tr)
	{
		DestroyRuntime(rt);
		SetNoRuntimeStatus(c, "TransformComponentを作成できないため、生成していません。");
		return false;
	}
	if (!c.enabled)
	{
		DestroyRuntime(rt);
		SetNoRuntimeStatus(c, "ModelBatchColliderが無効です。");
		return false;
	}

	BatchSource src = ResolveBatchSource(world, e, c.includeDeformableBatchRenderer);
	if (!src.placement || !src.renderer)
	{
		DestroyRuntime(rt);
		SetNoRuntimeStatus(c, "同じEntityにModelBatchRendererが無いため、Batch Colliderを生成できません。");
		c.runtimeWaitingForRenderer = true;
		return false;
	}

	const auto& localWorlds = src.placement->EnsureLocalWorlds();
	const uint32_t desiredCount = static_cast<uint32_t>(std::min<size_t>(localWorlds.size(), 200000u));
	const uint32_t createCount = std::min<uint32_t>(desiredCount, ResolveRuntimeLimit(c));
	const uintptr_t modelShapeKey = GetModelShapeKey(src, c);
	const uint64_t placementRevision = src.placement->GetRuntimeRevision();
	const bool placementChanged = rt.placementRevision != placementRevision;
	const bool rootChanged = !rt.hasLastRootWorld || !MatrixAlmostEqual(rt.lastRootWorld, tr->world);
	const bool isStatic = c.bodyMode == ColliderBodyMode::Static;
	const bool staticPlacementChanged = isStatic && placementChanged;
	const bool staticRootMoved = isStatic && c.rebuildStaticWhenMoved && rootChanged;

	c.runtimeWaitingForRenderer = false;
	c.runtimeDesiredCount = desiredCount;

	const bool configChanged =
		physicsResetChanged ||
		!rt.created ||
		rt.waitingForModelShape ||
		rt.lastVersion != c.version ||
		rt.lastCount != createCount ||
		rt.physicsEpoch != physicsEpoch ||
		rt.modelShapeKey != modelShapeKey;

	// Batch instance/root Gizmo中にStatic compoundを毎フレーム全破棄・再生成すると、
	// World2の柵/壁/木のような複数配置EntityでEditorが固まる。
	// 設定変更ではなく配置Transformだけが動いている場合は操作終了まで古い判定を保持し、
	// マウスを離した次フレームに1回だけ再構築する。
	const bool deferStaticPlacementRebuildForGizmo =
		!EditorRuntimeState::ShouldRunGameSimulation() &&
		ImGuizmo::IsUsing() &&
		isStatic && rt.created && !configChanged &&
		(staticPlacementChanged || staticRootMoved);
	if (deferStaticPlacementRebuildForGizmo)
	{
		c.runtimeCreated = rt.created;
		c.runtimeCreatedCount = rt.logicalCreatedCount;
		c.runtimeWaitingForModelShape = false;
		c.runtimeStatus = "Gizmo操作中: Batch Collider再構築を操作終了まで保留中。";
		return false;
	}

	if (configChanged || staticPlacementChanged || staticRootMoved)
	{
		const bool created = RebuildRuntime(world, e, c, src, *tr, rt, localWorlds, desiredCount, modelShapeKey, placementRevision);
		return created && !isStatic;
	}

	// 配置/rootが変わっていない通常フレームは、数千個のinstance worldを一切触らない。
	// Trigger/Kinematicだけ、実際に変更された時にまとめてworld Matrixを更新する。
	bool requiresOwnerSync = false;
	if (!isStatic && (placementChanged || rootChanged))
	{
		UpdateWorldMatrices(localWorlds, tr->world, rt, createCount);
		requiresOwnerSync = true;
	}
	rt.placementRevision = placementRevision;
	rt.lastRootWorld = tr->world;
	rt.hasLastRootWorld = true;
	ReportBatchColliderSyncStatus(c, rt, desiredCount, createCount);
	return requiresOwnerSync;
}

// -----------------------------------------------------------------------------
// System全体の同期
// -----------------------------------------------------------------------------
void sys_ModelBatchCollider::SyncRuntimeObjects(World& world)
{
	const uint64_t physicsEpoch = Physics::PhysicsWorld::Instance().GetRuntimeResetEpoch();
	const bool physicsResetChanged = (m_lastSeenPhysicsResetEpoch != physicsEpoch);
	m_lastSeenPhysicsResetEpoch = physicsEpoch;
	bool requiresOwnerSync = false;
	world.View<cmp_ModelBatchCollider>([&](Entity e, cmp_ModelBatchCollider& c)
	{
		if (SyncBatchColliderEntity(world, e, c, physicsResetChanged, physicsEpoch)) requiresOwnerSync = true;
	});

	// 変更が無いフレームにPhysicsWorld内の全Trigger/Kinematicを再走査しない。
	// Batchのowner Matrixを更新/再生成した時だけBulletへ即時反映する。
	if (requiresOwnerSync) Physics::PhysicsWorld::Instance().SynchronizeOwnerTransforms(true);

	// Component が外れた / Entity が消えた分の Runtime を片付ける。
	for (auto it = m_runtime.begin(); it != m_runtime.end();)
	{
		const Entity e = it->first;
		if (world.IsAlive(e) && world.Has<cmp_ModelBatchCollider>(e))
		{
			++it;
			continue;
		}
		DestroyRuntime(it->second);
		it = m_runtime.erase(it);
	}
}

} // namespace ECS

namespace HRGen_sys_ModelBatchCollider
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_ModelBatchCollider);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_ModelBatchCollider>();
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

void Register_sys_ModelBatchCollider(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_ModelBatchCollider, 205, &HRGen_sys_ModelBatchCollider::InstallFeature);
	}


	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_ModelBatchCollider, &HRGen_sys_ModelBatchCollider::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_ModelBatchCollider::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_ModelBatchCollider::kTypeKey);
		host.Log(message.c_str());
	}
}
