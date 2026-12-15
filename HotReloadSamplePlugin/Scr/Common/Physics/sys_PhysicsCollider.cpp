#include "Pch.h"
#include "Scr/Common/Physics/sys_PhysicsCollider.h"

#include "Framework/Runtime/EditorRuntimeState.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Render/Terrain/cmp_TerrainRenderer.h"
#include "ImGuizmo.h"

// System実装。ヘッダー側は宣言と型定義のみを保持する。
namespace ECS
{

// -----------------------------------------------------------------------------
// Systemのライフサイクル
// -----------------------------------------------------------------------------
sys_PhysicsCollider::~sys_PhysicsCollider()
{
	ClearRuntimeObjects();
}

bool sys_PhysicsCollider::RunsDuringTimeRewind() const
{ return true; }

SystemPhaseMask sys_PhysicsCollider::GetPhaseMask() const
{
	// Edit中はSceneManagerがPostUpdateを止めるため、Colliderを追加・変更しても
	// Bullet側のRuntimeが作られず、PlayするまでPhysics Debug Wireframeに出ない。
	// EditorPreviewでも同じ同期だけを行い、物理Stepは進めずに配置確認だけできるようにする。
	return PhaseBit(SystemPhase::PreUpdate) | PhaseBit(SystemPhase::PostUpdate) | PhaseBit(SystemPhase::EditorPreview);
}

void sys_PhysicsCollider::PreUpdate(World& world, float /*dt*/)
{
	// Edit Preview→Play、またはPhysicsWorldリセット後は、Dynamic bodyの位置を
	// ECSへ書き戻す前にRuntimeを同期する。以前は原点で作られたPreview bodyが
	// 保存済みTransformを先に上書きし、Playerが原点へ移動することがあった。
	const uint64_t physicsResetEpoch = Physics::PhysicsWorld::Instance().GetRuntimeResetEpoch();
	const bool physicsWorldWasReset = (m_lastSeenPhysicsResetEpoch != physicsResetEpoch);
	const bool needsRuntimeWarmup = physicsWorldWasReset ||
		(EditorRuntimeState::ShouldRunGameSimulation()
			&& (!m_hasSyncPhase || m_lastSyncWasEditorPreview));
	if (needsRuntimeWarmup)
	{
		SyncRuntimeObjects(world, false);
		Physics::PhysicsWorld::Instance().ResetSimulationClock(true);
	}

	// 前フレームの PhysicsWorld::Step で Dynamic body が書き戻した Matrix を、
	// TransformHierarchySystem が走る前に ECS Transform へ戻す。
	// ただし、エディタや別システムがTransformを編集してdirtyになっている場合は、
	// ここで上書きせず、PostUpdateでDynamic bodyをその位置へワープさせる。
	for (auto& kv : m_proxy)
	{
		const Entity e = kv.first;
		// m_proxyの直接走査はWorld::Viewの更新マスク判定を通らないため、
		// PreUpdateを停止したEntityへ物理Transformを書き戻さないよう明示的に判定する。
		if (!world.ShouldRunEntity(e, SystemPhase::PreUpdate)) continue;

		Proxy& p = kv.second;
		if (!p.enabled || p.bodyId == 0 || p.runtimeMode != ColliderBodyMode::Dynamic || !p.world)
			continue;
		// ClearAll後の古いProxyはIDが別物へ再利用される可能性がある。
		// 現在epochへ同期済みのbodyだけをECSへ書き戻す。
		if (p.physicsEpoch != physicsResetEpoch) continue;

		TransformComponent* tr = world.Get<TransformComponent>(e);
		if (!tr) continue;

		if (tr->dirty)
		{
			p.externalTransformEditPending = true;
			continue;
		}

		tr->transform.SetWorldMatrix(*p.world);
		tr->world = *p.world;
		tr->dirty = true;
	}
}

void sys_PhysicsCollider::PostUpdate(World& world, float /*dt*/)
{
	SyncRuntimeObjects(world, false);
}

void sys_PhysicsCollider::EditorPreview(World& world, float /*dt*/)
{
	// Edit中はゲームUpdate/PhysicsStepを進めないが、Colliderの可視化に必要な
	// Runtime生成・破棄・形状変更反映だけは行う。
	// これでCollider追加直後や形状変更直後にDebugWireを確認できる。
	SyncRuntimeObjects(world, true);
}

bool sys_PhysicsCollider::ColliderSyncFrame::CanBuildAnotherHeavyMesh() const
{
	if (!transitionMeshWarmup) return true;
	if (heavyMeshBuilds >= 1) return false;
	return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - warmupBegin).count() < 2.5;
}

// -----------------------------------------------------------------------------
// PhysicsWorldへのRuntime同期
// -----------------------------------------------------------------------------
void sys_PhysicsCollider::SyncRuntimeObjects(World& world, bool editorPreview)
{
	// Preview RuntimeはPlayへ安全に再利用する。Staticモデル形状のキーにはworld行列が含まれるため、
	// 実際にTransform/モデル/設定が変わったColliderだけを再生成できる。
	// Play開始ごとの全メッシュ再構築を避け、F5直後の停止時間を抑える。
	ColliderSyncFrame frame{};
	frame.editorPreview = editorPreview;
	frame.enteringPlayFromEditorPreview = m_hasSyncPhase && m_lastSyncWasEditorPreview && !editorPreview;
	m_hasSyncPhase = true;
	m_lastSyncWasEditorPreview = editorPreview;
	frame.physicsResetEpoch = Physics::PhysicsWorld::Instance().GetRuntimeResetEpoch();
	frame.physicsResetChanged = (m_lastSeenPhysicsResetEpoch != frame.physicsResetEpoch);
	m_lastSeenPhysicsResetEpoch = frame.physicsResetEpoch;
	frame.transitionMeshWarmup = !editorPreview && SceneManager::Instance().IsSwitching();
	frame.warmupBegin = std::chrono::steady_clock::now();

	world.View<cmp_Collider>([&](Entity e, cmp_Collider& col) { SyncColliderEntity(world, e, col, frame); });

	// Trigger/Kinematicが実際に動いたフレームだけBullet全体同期を行う。
	// 変更無しでも毎回走査すると、Static Body/Batch Colliderが大量なSceneで同じvectorを
	// PhysicsWorld::Step前とここで二重走査するため、不要な同期は完全に省く。
	if (frame.requiresOwnerSync) Physics::PhysicsWorld::Instance().SynchronizeOwnerTransforms(true);

	// Collider が外れた / Entity が消えた Proxy を片付ける。
	for (auto it = m_proxy.begin(); it != m_proxy.end();)
	{
		if (world.IsAlive(it->first) && world.Has<cmp_Collider>(it->first))
		{
			++it;
			continue;
		}
		DestroyRuntime(it->second);
		it = m_proxy.erase(it);
	}
}

Physics::TriggerId sys_PhysicsCollider::GetTriggerId(Entity e) const
{
	auto it = m_proxy.find(e);
	if (it == m_proxy.end()) return 0;
	return it->second.triggerId;
}

Physics::BodyId sys_PhysicsCollider::GetBodyId(Entity e) const
{
	auto it = m_proxy.find(e);
	if (it == m_proxy.end()) return 0;
	return it->second.bodyId;
}

bool sys_PhysicsCollider::TryGetRuntimeBodyMode(Entity e, ColliderBodyMode& outMode) const
{
	auto it = m_proxy.find(e);
	if (it == m_proxy.end() || !it->second.enabled) return false;
	outMode = it->second.runtimeMode;
	return true;
}

bool sys_PhysicsCollider::ApplyRewindTransform(Entity e, const Math::Matrix& worldMatrix, const DirectX::XMFLOAT3* linearVelocity)
{
	auto it = m_proxy.find(e);
	if (it == m_proxy.end()) return false;
	Proxy& p = it->second;
	if (!p.world) p.world = std::make_unique<Math::Matrix>(worldMatrix);
	else *p.world = worldMatrix;
	p.externalTransformEditPending = false;

	if (p.bodyId != 0)
	{
		Physics::PhysicsWorld::Instance().SetRigidBodyWorldTransform(p.bodyId, worldMatrix, true);
		if (linearVelocity) Physics::PhysicsWorld::Instance().SetLinearVelocity(p.bodyId, *linearVelocity);
	}
	// 全Rewind対象を反映したあとsys_TimeControl側で1回だけ全体同期する。
	// EntityごとにSynchronizeOwnerTransforms(true)を呼ぶと、対象数×全Body走査になり重い。
	return true;
}

bool sys_PhysicsCollider::SyncMovedTransformNow(Entity e, const Math::Matrix& worldMatrix)
{
	auto it = m_proxy.find(e);
	if (it == m_proxy.end()) return false;
	Proxy& p = it->second;
	if (!p.enabled || !p.world) return false;
	if (p.physicsEpoch != Physics::PhysicsWorld::Instance().GetRuntimeResetEpoch()) return false;
	if (p.runtimeMode == ColliderBodyMode::Dynamic) return false;
	if (p.worldBakedStaticMesh) return false;

	*p.world = worldMatrix;
	if (p.runtimeMode == ColliderBodyMode::Static && p.bodyId != 0)
	{
		return Physics::PhysicsWorld::Instance().SetRigidBodyWorldTransform(p.bodyId, worldMatrix, true);
	}
	// Kinematic / Trigger はowner行列を読むので、次のSynchronizeOwnerTransformsで追従する。
	return true;
}

void* sys_PhysicsCollider::GetColliderUserPointer(Entity e)
{
	auto it = m_proxy.find(e);
	if (it == m_proxy.end()) return nullptr;
	return &it->second.user;
}

Entity sys_PhysicsCollider::DecodeOwnedEntity(void* userPtr) const
{
	if (!userPtr) return {};
	auto* u = reinterpret_cast<ColliderUserData*>(userPtr);
	if (u->magic != ColliderUserData::kMagic) return {};
	if (u->ownerSystem != this) return {};
	return u->entity;
}

Entity sys_PhysicsCollider::DecodeEntity(void* userPtr)
{
	if (!userPtr) return {};
	auto* u = reinterpret_cast<ColliderUserData*>(userPtr);
	if (u->magic != ColliderUserData::kMagic) return {};
	return u->entity;
}

bool sys_PhysicsCollider::HasAnyOverlappingEntity(Entity e, uint32_t typeMask) const
{
	const Physics::TriggerId id = GetTriggerId(e);
	if (id == 0) return false;

	const Physics::TriggerOverlaps ov = Physics::PhysicsWorld::Instance().GetTriggerOverlaps(id, typeMask);
	for (void* u : ov.users)
	{
		const Entity other = DecodeOwnedEntity(u);
		if (!other.IsValid())
			continue;
		if (other.index == e.index && other.generation == e.generation)
			continue;
		return true;
	}
	return false;
}

int sys_PhysicsCollider::CountOverlappingEntitiesFast(Entity e, uint32_t typeMask) const
{
	const Physics::TriggerId id = GetTriggerId(e);
	if (id == 0) return 0;

	int count = 0;
	const Physics::TriggerOverlaps ov = Physics::PhysicsWorld::Instance().GetTriggerOverlaps(id, typeMask);
	for (void* u : ov.users)
	{
		const Entity other = DecodeOwnedEntity(u);
		if (!other.IsValid())
			continue;
		if (other.index == e.index && other.generation == e.generation)
			continue;
		++count;
	}
	return count;
}

std::vector<Entity> sys_PhysicsCollider::GetOverlappingEntities(Entity e, uint32_t typeMask) const
{
	std::vector<Entity> out;
	const Physics::TriggerId id = GetTriggerId(e);
	if (id == 0) return out;

	const Physics::TriggerOverlaps ov = Physics::PhysicsWorld::Instance().GetTriggerOverlaps(id, typeMask);
	out.reserve(ov.users.size());
	for (void* u : ov.users)
	{
		Entity other = DecodeOwnedEntity(u);
		if (!other.IsValid()) continue;
		if (other.index == e.index && other.generation == e.generation) continue;
		out.push_back(other);
	}
	return out;
}

TransformComponent* sys_PhysicsCollider::EnsureColliderTransform(World& world, Entity e)
{
	if (TransformComponent* tr = world.Get<TransformComponent>(e)) return tr;
	TransformComponent* tr = world.Emplace<TransformComponent>(e);
	if (!tr) return nullptr;
	tr->transform.MarkDirty();
	tr->world = tr->transform.GetLocalMatrixSM();
	tr->prevWorld = tr->world;
	tr->hasPrevWorld = true;
	tr->dirty = false;
	return tr;
}

void sys_PhysicsCollider::DisableColliderRuntime(Proxy& p, cmp_Collider& col, uint32_t version, const char* status)
{
	DestroyRuntime(p);
	p.enabled = false;
	p.lastVersion = version;
	col.runtimeCreated = false;
	col.runtimeUsingModelShape = false;
	col.runtimeWaitingForModelShape = false;
	col.runtimeStatus = status;
}

void sys_PhysicsCollider::SyncProxyOwnerTransform(Proxy& p, const TransformComponent& tr, ColliderSyncFrame& frame)
{
	// Dynamic はPlay中だけBulletを正とする。EditorPreview中、およびPreview→Playの
	// 切替フレームは保存済みECS Transformを正としてbodyへワープする。
	// これにより、Sceneロード初期化時にIdentityで作られたbodyがPlayerを原点へ戻さない。
	if (p.enabled && p.bodyId != 0 && p.runtimeMode == ColliderBodyMode::Dynamic)
	{
		const bool ecsTransformIsAuthoritative = frame.editorPreview || frame.enteringPlayFromEditorPreview || p.externalTransformEditPending;
		if (!frame.physicsResetChanged && ecsTransformIsAuthoritative)
		{
			*p.world = tr.world;
			Physics::PhysicsWorld::Instance().SetRigidBodyWorldTransform(p.bodyId, *p.world, true);
			p.externalTransformEditPending = false;
		}
		return;
	}

	const bool ownerChanged = !MatrixAlmostEqual(*p.world, tr.world);
	*p.world = tr.world;
	if (!ownerChanged || !p.enabled) return;
	if (p.runtimeMode == ColliderBodyMode::Trigger || p.runtimeMode == ColliderBodyMode::Kinematic)
	{
		frame.requiresOwnerSync = true;
	}
	else if (p.runtimeMode == ColliderBodyMode::Static && p.bodyId != 0 && !p.worldBakedStaticMesh)
	{
		// Convex/Primitive Staticは形状を作り直さず、bodyだけ追従させる。
		// World2の建物をGizmoで動かすたびにモデル全頂点/BVHを再生成して固まるのを防ぐ。
		Physics::PhysicsWorld::Instance().SetRigidBodyWorldTransform(p.bodyId, *p.world, true);
	}
}

void sys_PhysicsCollider::ForgetRuntimeAfterPhysicsReset(Proxy& p, const TransformComponent& tr, uint64_t epoch)
{
	p.triggerId = 0;
	p.bodyId = 0;
	p.physicsEpoch = epoch;
	p.enabled = false;
	p.rebuildRetryFrames = 0;
	p.animatedBodyShape = nullptr;
	p.animatedTriggerShape = nullptr;
	p.animatedBodyParts.clear();
	p.animatedTriggerParts.clear();
	*p.world = tr.world;
}

// -----------------------------------------------------------------------------
// Entityごとの物理状態更新
// -----------------------------------------------------------------------------
void sys_PhysicsCollider::SyncColliderEntity(World& world, Entity e, cmp_Collider& col, ColliderSyncFrame& frame)
{
	TransformComponent* tr = EnsureColliderTransform(world, e);
	Proxy& p = m_proxy[e];
	p.user.entity = e;
	p.user.ownerSystem = this;
	if (!tr)
	{
		DisableColliderRuntime(p, col, 0, "TransformComponentを作成できないため、物理Runtimeを生成していません。");
		return;
	}
	if (!p.world) p.world = std::make_unique<Math::Matrix>(tr->world);
	SyncProxyOwnerTransform(p, *tr, frame);

	if (!col.enabled)
	{
		DisableColliderRuntime(p, col, col.version, "Colliderが無効です。");
		return;
	}
	if (frame.physicsResetChanged) ForgetRuntimeAfterPhysicsReset(p, *tr, frame.physicsResetEpoch);

	const uintptr_t modelShapeKey = GetModelShapeKey(world, e, col);
	const bool versionOrModeChanged = (p.lastVersion != col.version) || (p.runtimeMode != col.bodyMode);
	const bool modelShapeChanged = (p.modelShapeKey != modelShapeKey);
	const bool runtimeConfigChanged = versionOrModeChanged || modelShapeChanged;

	// Static model shapeはTriMeshのworld焼き込みやConvexのScale変更で再構築が必要になる。
	// Gizmoドラッグ中に毎フレーム再構築すると大きい建物/地形でEditorが数秒～数十秒固まる。
	// 操作中は古いRuntimeを保持し、マウスを離した次フレームに1回だけ再生成する。
	// Inspectorでshape設定を変えた場合は遅延しない。
	if (frame.editorPreview && ImGuizmo::IsUsing() && p.enabled &&
		col.bodyMode == ColliderBodyMode::Static && !versionOrModeChanged && modelShapeChanged)
	{
		col.runtimeStatus = "Gizmo操作中: 重いStatic Mesh Collider再構築を操作終了まで保留中。";
		return;
	}

	// モデルCPU頂点のロード待ち/生成失敗時に、同じMesh Colliderを毎フレーム全再構築しない。
	// model pointer・設定が変わった場合は即再試行し、同じ状態なら短い間隔でだけ再試行する。
	if (!p.enabled && !runtimeConfigChanged && p.rebuildRetryFrames > 0) --p.rebuildRetryFrames;
	const bool retryDue = !p.enabled && p.rebuildRetryFrames == 0;
	if (runtimeConfigChanged || retryDue)
	{
		const bool heavyStaticMesh = col.bodyMode == ColliderBodyMode::Static &&
			(col.shape.type == Physics::ShapeType::TriMesh || col.shape.type == Physics::ShapeType::ConvexHull);
		if (heavyStaticMesh && frame.transitionMeshWarmup)
		{
			if (!frame.CanBuildAnotherHeavyMesh())
			{
				col.runtimeStatus = "Scene transition: heavy mesh collider build is spread across frames.";
				p.rebuildRetryFrames = 0;
				return;
			}
			++frame.heavyMeshBuilds;
		}

		DestroyRuntime(p);
		*p.world = tr->world;
		const bool created = CreateRuntime(world, e, col, *tr, p);
		p.enabled = created;
		p.runtimeMode = col.bodyMode;
		p.lastVersion = col.version;
		p.modelShapeKey = modelShapeKey;
		p.rebuildRetryFrames = created ? 0 : static_cast<uint16_t>(col.runtimeWaitingForModelShape ? 15 : 60);
	}

	// 形はそのまま、ポーズだけを今のアニメーションへ合わせる。
	// sys_ModelAnimator(Update) の後、PhysicsWorld::Step の前に入るので、
	// このフレームの見た目と同じ形で衝突が解かれる。
	UpdateAnimatedColliderPose(world, e, col, p);
}

void sys_PhysicsCollider::ClearRuntimeObjects()
{
	for (auto& kv : m_proxy)
	{
		DestroyRuntime(kv.second);
	}
	m_proxy.clear();
}

bool sys_PhysicsCollider::MatrixAlmostEqual(const Math::Matrix& a, const Math::Matrix& b, float eps)
{
	for (int row = 0; row < 4; ++row)
	{
		for (int column = 0; column < 4; ++column)
		{
			if (std::fabs(a.m[row][column] - b.m[row][column]) > eps) return false;
		}
	}
	return true;
}

void sys_PhysicsCollider::DestroyRuntime(Proxy& p)
{
	// PhysicsWorld::ClearAll() 後はIDが再利用されるため、古いIDでDestroyすると
	// 新しいシーンのBody/Triggerを消してしまう可能性がある。
	// 作成時と同じepochの時だけ個別破棄し、古いepochのIDは単に破棄済みとして忘れる。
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
	p.enabled = false;
	p.externalTransformEditPending = false;
	p.worldBakedStaticMesh = false;
	p.modelShapeKey = 0;
	p.rebuildRetryFrames = 0;
	// 形状本体は PhysicsWorld が消す。こちらは参照を残さない。
	p.animatedBodyShape = nullptr;
	p.animatedTriggerShape = nullptr;
	p.animatedBodyParts.clear();
	p.animatedTriggerParts.clear();
	p.animatedDroppedParts = 0;
}

void sys_PhysicsCollider::ApplyBodySettings(const cmp_Collider& c, Physics::BodyId bodyId)
{
	if (bodyId == 0) return;
	Physics::PhysicsWorld::Instance().SetFriction(bodyId, c.friction);
	Physics::PhysicsWorld::Instance().SetRestitution(bodyId, c.restitution);
	Physics::PhysicsWorld::Instance().SetDamping(bodyId, c.linearDamping, c.angularDamping);
	Physics::PhysicsWorld::Instance().LockTranslation(bodyId, c.lockMoveX, c.lockMoveY, c.lockMoveZ);
	Physics::PhysicsWorld::Instance().LockRotation(bodyId, c.lockRotX, c.lockRotY, c.lockRotZ);
}

bool sys_PhysicsCollider::WantsModelShape(const cmp_Collider& c)
{
	return c.shape.type == Physics::ShapeType::TriMesh || c.shape.type == Physics::ShapeType::ConvexHull;
}

sys_PhysicsCollider::ModelGeometryStats sys_PhysicsCollider::CollectModelGeometryStats(const ModelWork& model, bool includeSkinned)
{
	ModelGeometryStats stats{};
	const auto& parts = model.GetMeshParts();
	for (const auto& part : parts)
	{
		if (!includeSkinned && part.skinned) continue;
		const auto& vtx = part.mesh.GetCpuVertices();
		if (vtx.empty()) continue;

		stats.vertexCount += vtx.size();
		const auto& idx = part.mesh.GetCpuIndices();
		if (!idx.empty()) stats.triangleCount += idx.size() / 3;
		else              stats.triangleCount += vtx.size() / 3;
	}
	return stats;
}

sys_PhysicsCollider::ModelGeometryStats sys_PhysicsCollider::CollectModelGeometryStats(const std::shared_ptr<ModelData>& data, bool includeSkinned)
{
	if (!data) return {};

	// 同じModelDataを持つStatic Colliderが数十個あるSceneで、Colliderごとに
	// ModelWorkを構築してUpdate(0)し、全MeshPartのCPU vertex/index数を再走査していた。
	// Geometryの可否判定に必要なのは個数だけなのでModelData単位で共有する。
	struct CachedStats
	{
		std::weak_ptr<ModelData> owner;
		ModelGeometryStats withSkinned{};
		ModelGeometryStats withoutSkinned{};
		bool hasWithSkinned = false;
		bool hasWithoutSkinned = false;
	};
	static std::mutex s_mutex;
	static std::unordered_map<const ModelData*, CachedStats> s_cache;
	{
		std::lock_guard<std::mutex> lock(s_mutex);
		auto it = s_cache.find(data.get());
		if (it != s_cache.end())
		{
			auto owner = it->second.owner.lock();
			if (owner && owner.get() == data.get())
			{
				if (includeSkinned && it->second.hasWithSkinned) return it->second.withSkinned;
				if (!includeSkinned && it->second.hasWithoutSkinned) return it->second.withoutSkinned;
			}
			else
			{
				s_cache.erase(it);
			}
		}
	}

	ModelWork tmp(data);
	tmp.Update(0.0f);
	const ModelGeometryStats computed = CollectModelGeometryStats(tmp, includeSkinned);
	{
		std::lock_guard<std::mutex> lock(s_mutex);
		auto& entry = s_cache[data.get()];
		entry.owner = data;
		if (includeSkinned)
		{
			entry.withSkinned = computed;
			entry.hasWithSkinned = true;
		}
		else
		{
			entry.withoutSkinned = computed;
			entry.hasWithoutSkinned = true;
		}
	}
	return computed;
}

bool sys_PhysicsCollider::StatsAreUsableForShape(const ModelGeometryStats& stats, Physics::ShapeType shapeType)
{
	if (shapeType == Physics::ShapeType::TriMesh) return stats.HasMeshTriangles();
	if (shapeType == Physics::ShapeType::ConvexHull) return stats.HasHullVertices();
	return true;
}

uintptr_t sys_PhysicsCollider::MixKey(uintptr_t key, uintptr_t value)
{
	return key ^ (value + static_cast<uintptr_t>(0x9e3779b97f4a7c15ull) + (key << 6) + (key >> 2));
}

uintptr_t sys_PhysicsCollider::QuantizedMatrixValueKey(float value)
{
	if (!std::isfinite(value)) return static_cast<uintptr_t>(0x7ff80000u);
	// ギズモ操作中の極小な浮動小数誤差では再構築せず、見た目に影響する1e-4単位で判定する。
	const std::int64_t quantized = static_cast<std::int64_t>(std::llround(static_cast<double>(value) * 10000.0));
	return static_cast<uintptr_t>(static_cast<std::uint64_t>(quantized));
}

uintptr_t sys_PhysicsCollider::MixWorldMatrixKey(uintptr_t key, const Math::Matrix& worldMatrix)
{
	for (int row = 0; row < 4; ++row)
	{
		for (int column = 0; column < 4; ++column)
		{
			key = MixKey(key, QuantizedMatrixValueKey(worldMatrix.m[row][column]));
		}
	}
	return key;
}

uintptr_t sys_PhysicsCollider::MixWorldScaleKey(uintptr_t key, const Math::Matrix& worldMatrix)
{
	// Bullet body Transformは平行移動/回転だけを持ち、Scaleはshape localScalingへ入る。
	// Convex等は位置/回転では再構築不要だがScale変更時だけshapeを作り直す。
	const float sx = std::sqrt(worldMatrix._11 * worldMatrix._11 + worldMatrix._12 * worldMatrix._12 + worldMatrix._13 * worldMatrix._13);
	const float sy = std::sqrt(worldMatrix._21 * worldMatrix._21 + worldMatrix._22 * worldMatrix._22 + worldMatrix._23 * worldMatrix._23);
	const float sz = std::sqrt(worldMatrix._31 * worldMatrix._31 + worldMatrix._32 * worldMatrix._32 + worldMatrix._33 * worldMatrix._33);
	key = MixKey(key, QuantizedMatrixValueKey(sx));
	key = MixKey(key, QuantizedMatrixValueKey(sy));
	key = MixKey(key, QuantizedMatrixValueKey(sz));
	return key;
}

bool sys_PhysicsCollider::WorldMatrixNeedsStaticMeshBake(const Math::Matrix& m)
{
	// A normal TRS matrix can be represented by Bullet body rotation/translation plus
	// collision-shape localScaling. Only genuine shear (usually non-uniform parent scale +
	// rotated child) or reflection needs per-Entity world-baked vertices/BVH.
	const DirectX::SimpleMath::Vector3 x{ m._11, m._12, m._13 };
	const DirectX::SimpleMath::Vector3 y{ m._21, m._22, m._23 };
	const DirectX::SimpleMath::Vector3 z{ m._31, m._32, m._33 };
	const float lx = x.Length();
	const float ly = y.Length();
	const float lz = z.Length();
	if (!std::isfinite(lx) || !std::isfinite(ly) || !std::isfinite(lz) ||
		lx <= 1.0e-6f || ly <= 1.0e-6f || lz <= 1.0e-6f) return true;

	const float xy = std::fabs(x.Dot(y) / (lx * ly));
	const float xz = std::fabs(x.Dot(z) / (lx * lz));
	const float yz = std::fabs(y.Dot(z) / (ly * lz));
	if (xy > 1.0e-4f || xz > 1.0e-4f || yz > 1.0e-4f) return true;

	const float det =
		m._11 * (m._22 * m._33 - m._23 * m._32) -
		m._12 * (m._21 * m._33 - m._23 * m._31) +
		m._13 * (m._21 * m._32 - m._22 * m._31);
	return !std::isfinite(det) || det < 0.0f;
}

bool sys_PhysicsCollider::ShouldAutoConvexForDynamicMesh(const cmp_Collider& c, ColliderBodyMode mode, bool forTriggerShape)
{
	// すり抜け対策:
	// Trigger形状まで自動ConvexHull化すると、当たり判定用メッシュが大きく変わったり、
	// 生成失敗時に未生成扱いになって「通り抜けた」ように見える。
	// そのため自動簡略化は、押し返しを持つ Dynamic/Kinematic の本体だけに限定する。
	const bool movingSolidBody = !forTriggerShape &&
		(mode == ColliderBodyMode::Dynamic || mode == ColliderBodyMode::Kinematic);
	return c.shape.type == Physics::ShapeType::TriMesh && movingSolidBody && !c.allowDynamicMeshCollider;
}

// -----------------------------------------------------------------------------
// モデル形状キーと生成準備
// -----------------------------------------------------------------------------
uintptr_t sys_PhysicsCollider::GetModelShapeKey(World& world, Entity e, const cmp_Collider& c)
{
	if (!WantsModelShape(c)) return 0;

	uintptr_t key = 0;
	if (c.shape.type == Physics::ShapeType::TriMesh)
	{
		if (auto* terrain = world.Get<cmp_TerrainRenderer>(e))
		{
			// Geometry変更はCollider versionでまとめて反映するためrevisionはキーへ混ぜない。
			// TerrainポインタとEditor/Playモードだけを使い、ブラシ中の毎フレーム再生成を防ぐ。
			// Playへ切り替えた際はEditor用33x33簡略Colliderから設定値へ確実に戻す。
			key = reinterpret_cast<uintptr_t>(terrain);
			key = MixKey(
				key,
				EditorRuntimeState::ShouldRunGameSimulation()
					? static_cast<uintptr_t>(0x504C4159u)
					: static_cast<uintptr_t>(0x45444954u));
		}
	}

	if (key == 0)
	{
		auto* renderer = world.Get<cmp_ModelRenderer>(e);
		if (!renderer) return 0;
		if (auto work = renderer->GetModelWorkShared())
		{
			key = reinterpret_cast<uintptr_t>(work.get());
		}
		else if (auto data = renderer->GetModelDataShared())
		{
			key = reinterpret_cast<uintptr_t>(data.get());
		}
	}

	if (key == 0)
		return 0;

	Physics::ShapeType effectiveShapeType = c.shape.type;
	if (ShouldAutoConvexForDynamicMesh(c, c.bodyMode, false))
	{
		effectiveShapeType = Physics::ShapeType::ConvexHull;
	}

	// キー作成だけのためにCPU頂点/Indexを毎フレーム全走査しない。
	// 実際に形状を作る時だけ BuildModelShapeIfNeeded 側で頂点数を確認する。
	key = MixKey(key, static_cast<uintptr_t>(effectiveShapeType));
	key = MixKey(key, static_cast<uintptr_t>(c.allowDynamicMeshCollider ? 1u : 0u));
	key = MixKey(key, static_cast<uintptr_t>(c.shape.mesh.useGImpact ? 1u : 0u));
	key = MixKey(key, static_cast<uintptr_t>(c.meshFollowAnimation ? 1u : 0u));
	if (c.meshFollowAnimation)
	{
		key = MixKey(key, static_cast<uintptr_t>(c.meshAnimationMaxParts));
		key = MixKey(key, static_cast<uintptr_t>(
			static_cast<unsigned>(std::lround(c.meshAnimationMinBoneWeight * 1000.0f))));
	}
	key = MixKey(key, static_cast<uintptr_t>(c.bodyMode));
	key = MixKey(key, static_cast<uintptr_t>(c.createContactSensor ? 1u : 0u));

	// world行列を頂点へ焼き込むStatic TriMeshだけTransformをshape keyへ含める。
	// Terrainは簡略格子生成時に常にworldへ焼き込むため、通常TRSでもworld全体が必要。
	// 通常Model TriMeshはshear/reflection時だけworld bakeし、それ以外はScaleだけで共有BVHを再利用する。
	if (c.bodyMode == ColliderBodyMode::Static)
	{
		if (const auto* transform = world.Get<TransformComponent>(e))
		{
			const bool terrainTriMesh =
				effectiveShapeType == Physics::ShapeType::TriMesh &&
				world.Get<cmp_TerrainRenderer>(e) != nullptr;
			if (effectiveShapeType == Physics::ShapeType::TriMesh &&
				(terrainTriMesh || WorldMatrixNeedsStaticMeshBake(transform->world)))
				key = MixWorldMatrixKey(key, transform->world);
			else
				key = MixWorldScaleKey(key, transform->world);
		}
	}
	return key;
}

#if USE_BULLET_PHYSICS
Transform sys_PhysicsCollider::MakeUnitScaleTransformForModelBuild()
{
	// ModelColliderBuilder 側では ownerTransform.scale を localScaling に入れる。
	// ECSでは PhysicsWorld が ownerWorld の Scale を毎フレーム反映するため、
	// ここで Scale を渡すと二重拡大になる。モデル形状は単位Scaleで作る。
	Transform t{};
	t.scale = { 1.0f, 1.0f, 1.0f };
	return t;
}

sys_PhysicsCollider::BuiltRuntimeShape sys_PhysicsCollider::WaitingForModelShape(std::string message)
{
	BuiltRuntimeShape out{};
	out.waitingForModel = true;
	out.message = std::move(message);
	return out;
}

// -----------------------------------------------------------------------------
// モデル形状の構築（Bullet有効時）
// -----------------------------------------------------------------------------
sys_PhysicsCollider::BuiltRuntimeShape sys_PhysicsCollider::BuildModelShapeIfNeeded(World& world, Entity e, const cmp_Collider& c, ColliderBodyMode mode, bool forTrigger)
{
	if (!WantsModelShape(c)) return BuiltRuntimeShape{};

	// Terrainは描画解像度の全三角形からColliderを作ると、257x257でBVH生成が重くなる。
	// 専用の簡略格子を直接Bulletへ渡し、見た目の細かさと物理の細かさを分離する。
	if (c.shape.type == Physics::ShapeType::TriMesh && (mode == ColliderBodyMode::Static || forTrigger))
	{
		if (const auto* terrain = world.Get<cmp_TerrainRenderer>(e))
			return BuildTerrainGridShape(world, e, *terrain, mode, forTrigger);
	}

	const auto* renderer = world.Get<cmp_ModelRenderer>(e);
	if (!renderer)
		return WaitingForModelShape("メッシュ/凸包コライダーには同じEntityの ModelRenderer が必要です。");

	constexpr bool kIncludeSkinnedMeshes = true;
	std::shared_ptr<ModelWork> work = renderer->GetModelWorkShared();
	std::shared_ptr<ModelData> data = work ? work->GetData() : renderer->GetModelDataShared();
	if (!data && !work)
		return WaitingForModelShape("ModelRendererにモデルが設定されていないため、コライダー生成を待機しています。");
	const ModelGeometryStats stats = data
		? CollectModelGeometryStats(data, kIncludeSkinnedMeshes)
		: CollectModelGeometryStats(*work, kIncludeSkinnedMeshes);

	const bool autoConvexForDynamicMesh = ShouldAutoConvexForDynamicMesh(c, mode, forTrigger);
	const Physics::ShapeType effectiveShapeType = autoConvexForDynamicMesh
		? Physics::ShapeType::ConvexHull
		: c.shape.type;
	if (!StatsAreUsableForShape(stats, effectiveShapeType))
	{
		return WaitingForModelShape((effectiveShapeType == Physics::ShapeType::TriMesh)
			? "モデルのCPU三角形がまだ取得できないため、メッシュコライダー生成を待機しています。"
			: "モデルのCPU頂点が不足しているため、凸包コライダー生成を待機しています。");
	}

	// アニメーション追従。ノード / ボーンごとの凸包を並べた1つの形状を作る。
	// 形の作り直しはここだけで、毎フレームは子の姿勢を差し替えるだけになる。
	bool followAnimationUnavailable = false;
	if (c.meshFollowAnimation)
	{
		// 共有 ModelData だけでは「今のポーズ」が分からない。Entity 固有の ModelWork を待つ。
		if (!work)
			return WaitingForModelShape("アニメーション追従にはEntityごとのModelWorkが必要です。ModelRendererの読み込みを待っています。");
		if (Physics::ModelCanFollowAnimationCollider(*work))
			return BuildAnimatedModelShape(c, *work);
		// スキンもノードアニメーションも無いモデル。従来どおりの形状で十分なので落とす。
		followAnimationUnavailable = true;
	}

	const Transform unit = MakeUnitScaleTransformForModelBuild();
	if (effectiveShapeType == Physics::ShapeType::ConvexHull)
	{
		BuiltRuntimeShape out{};
		out.shape = work
			? Physics::BuildConvexHullShapeFromModel(*work, unit, kIncludeSkinnedMeshes)
			: Physics::BuildConvexHullShapeFromModelData(data, unit, kIncludeSkinnedMeshes);
		if (out.shape)
		{
			out.fromModel = true;
			out.message = autoConvexForDynamicMesh
				? "動的TriMeshは重いため、モデル頂点からConvexHullへ自動変換しました。"
				: "モデル頂点から凸包コライダーを生成しました。";
			return out;
		}
		// 自動ConvexHullが失敗した時に未生成のままにすると、すり抜けに直結する。
		// その場合だけ、重くてもGImpactへフォールバックして「当たること」を優先する。
		if (!autoConvexForDynamicMesh)
			return WaitingForModelShape("凸包コライダーの生成に失敗しました。");
	}

	return BuildTriangleModelShape(world, e, c, mode, forTrigger, work, data, unit,
		effectiveShapeType, autoConvexForDynamicMesh, followAnimationUnavailable);
}

sys_PhysicsCollider::BuiltRuntimeShape sys_PhysicsCollider::BuildTerrainGridShape(World& world, Entity e, const cmp_TerrainRenderer& terrain, ColliderBodyMode mode, bool forTrigger)
{
	int sampleLimit = std::clamp(terrain.colliderSampleLimit, 3, 257);
	// Editor sculpt中は見た目のMeshよりCollider再生成が大きな停止要因になる。
	// 広いTerrainだけEditor用Colliderを33x33へ自動簡略化し、Play開始時は
	// Inspectorで指定した本来の解像度へ戻す。
	const size_t terrainSampleCount =
		static_cast<size_t>(std::max(terrain.resolutionX, 0)) *
		static_cast<size_t>(std::max(terrain.resolutionZ, 0));
	if (!EditorRuntimeState::ShouldRunGameSimulation() && terrainSampleCount >= 20000u)
	{
		sampleLimit = std::min(sampleLimit, 33);
	}
	const int samplesX = std::clamp(std::min(terrain.resolutionX, sampleLimit), 3, 257);
	const int samplesZ = std::clamp(std::min(terrain.resolutionZ, sampleLimit), 3, 257);
	const bool exactHeightGrid =
		samplesX == terrain.resolutionX &&
		samplesZ == terrain.resolutionZ &&
		terrain.heights.size() == static_cast<size_t>(terrain.resolutionX) * static_cast<size_t>(terrain.resolutionZ);

	const bool worldBake = !forTrigger && mode == ColliderBodyMode::Static;
	DirectX::XMMATRIX ownerWorld = DirectX::XMMatrixIdentity();
	if (worldBake)
	{
		const auto* transform = world.Get<TransformComponent>(e);
		if (!transform)
			return WaitingForModelShape("Terrain Colliderのworld行列を取得できないため生成を待機しています。");
		ownerWorld = static_cast<DirectX::XMMATRIX>(transform->world);
	}

	const float halfX = terrain.sizeX * 0.5f;
	const float halfZ = terrain.sizeZ * 0.5f;
	std::vector<btVector3> points(static_cast<size_t>(samplesX) * static_cast<size_t>(samplesZ));
	for (int z = 0; z < samplesZ; ++z)
	{
		const float v = static_cast<float>(z) / static_cast<float>(samplesZ - 1);
		const float localZ = v * terrain.sizeZ - halfZ;
		for (int x = 0; x < samplesX; ++x)
		{
			const float u = static_cast<float>(x) / static_cast<float>(samplesX - 1);
			const float localX = u * terrain.sizeX - halfX;
			const float localY = exactHeightGrid
				? terrain.heights[static_cast<size_t>(z) * static_cast<size_t>(terrain.resolutionX) + static_cast<size_t>(x)]
				: terrain.SampleHeight(localX, localZ);
			DirectX::XMVECTOR point = DirectX::XMVectorSet(localX, localY, localZ, 1.0f);
			if (worldBake) point = DirectX::XMVector3TransformCoord(point, ownerWorld);
			DirectX::XMFLOAT3 stored{};
			DirectX::XMStoreFloat3(&stored, point);
			points[static_cast<size_t>(z) * samplesX + x] = btVector3(stored.x, stored.y, stored.z);
		}
	}

	auto* triangleMesh = new btTriangleMesh(true, false);
	const auto at = [&](int px, int pz) -> const btVector3& { return points[static_cast<size_t>(pz) * samplesX + px]; };
	for (int z = 0; z < samplesZ - 1; ++z)
	{
		for (int x = 0; x < samplesX - 1; ++x)
		{
			triangleMesh->addTriangle(at(x, z), at(x, z + 1), at(x + 1, z + 1), false);
			triangleMesh->addTriangle(at(x, z), at(x + 1, z + 1), at(x + 1, z), false);
		}
	}

	auto* shape = new btBvhTriangleMeshShape(triangleMesh, true, true);
	shape->setMargin(0.02f);
	BuiltRuntimeShape out{};
	out.shape = shape;
	out.mesh = triangleMesh;
	out.fromModel = true;
	out.worldBakedStaticMesh = worldBake;
	const std::string samples = std::to_string(samplesX) + " x " + std::to_string(samplesZ) + " samples)。";
	out.message = exactHeightGrid
		? "Terrainの編集頂点と一致するColliderを生成しました (" + samples
		: "Terrain専用の簡略Colliderを生成しました (" + samples;
	return out;
}

sys_PhysicsCollider::BuiltRuntimeShape sys_PhysicsCollider::BuildAnimatedModelShape(const cmp_Collider& c, ModelWork& work)
{
	Physics::BuiltAnimatedShape animated = Physics::BuildAnimatedCompoundShapeFromModel(
		work, c.meshAnimationMaxParts, c.meshAnimationMinBoneWeight);
	if (!animated.shape)
		return WaitingForModelShape("アニメーション追従コライダーの生成に失敗しました。モデルのCPU頂点を待っています。");
	BuiltRuntimeShape out{};
	out.shape = animated.shape;
	out.animatedShape = animated.shape;
	out.animatedParts = std::move(animated.parts);
	out.animatedDroppedParts = animated.droppedPartCount;
	out.fromModel = true;
	out.message = "アニメーションに追従する当たり判定を生成しました（" +
		std::to_string(out.animatedParts.size()) + " パーツ）。";
	return out;
}

sys_PhysicsCollider::BuiltRuntimeShape sys_PhysicsCollider::BuildTriangleModelShape(
			World& world, Entity e, const cmp_Collider& c, ColliderBodyMode mode, bool forTrigger,
			const std::shared_ptr<ModelWork>& work, const std::shared_ptr<ModelData>& data, const Transform& unit,
			Physics::ShapeType effectiveShapeType, bool autoConvexForDynamicMesh, bool followAnimationUnavailable)
{
	constexpr bool kIncludeSkinnedMeshes = true;
	// Static TriMesh は最終world行列を頂点へ一度だけ焼き込む。
	// 非等方親Scale + 子Rotationで生じるshearをBulletのTRS分解で失わず、描画とColliderを一致させる。
	// Trigger / Dynamic / Kinematic は従来どおりGImpact/Convexを使う。
	const bool movingBody = mode == ColliderBodyMode::Dynamic || mode == ColliderBodyMode::Kinematic;
	const bool useGImpact = forTrigger || movingBody || c.shape.mesh.useGImpact;
	const bool staticTriMesh = !useGImpact && mode == ColliderBodyMode::Static &&
		effectiveShapeType == Physics::ShapeType::TriMesh;
	const auto* staticTransform = staticTriMesh ? world.Get<TransformComponent>(e) : nullptr;
	const bool worldBakeStaticMesh = staticTransform && WorldMatrixNeedsStaticMeshBake(staticTransform->world);

	Physics::BuiltMeshShape built{};
	if (worldBakeStaticMesh)
	{
		DirectX::XMFLOAT4X4 ownerWorld{};
		DirectX::XMStoreFloat4x4(&ownerWorld, static_cast<DirectX::XMMATRIX>(staticTransform->world));
		built = work
			? Physics::BuildStaticTriangleMeshShapeFromModelWorldBaked(*work, ownerWorld, kIncludeSkinnedMeshes)
			: Physics::BuildStaticTriangleMeshShapeFromModelDataWorldBaked(data, ownerWorld, kIncludeSkinnedMeshes);
	}
	else if (staticTriMesh && !work && data)
	{
		// Shared immutable ModelData: build local triangles/BVH once, then use a tiny per-Entity
		// btScaledBvhTriangleMeshShape wrapper. PhysicsWorld applies this Entity's world scale
		// to the wrapper and body transform supplies rotation/translation.
		//
		// Scene transition中は、未生成のBullet BVHをMain Threadで作らない。
		// 大きなWorldのStatic TriMeshを同期生成するとIris演出も入力も数十秒止まる。
		// cache済みならwrapperだけ即生成し、未cacheなら低優先度workerへ依頼して
		// このColliderは次フレーム以降に再試行する。
		const bool runtimeNonBlocking =
			SceneManager::Instance().IsSwitching() ||
			EditorRuntimeState::ShouldRunGameSimulation();
		if (runtimeNonBlocking)
		{
			built.shape = Physics::TryGetCachedStaticTriangleMeshShapeFromModelData(data, kIncludeSkinnedMeshes);
			if (!built.shape)
			{
				const bool groundPriority =
					(c.typeMask & static_cast<uint32_t>(Physics::CollisionType::Ground)) != 0u;
				SceneManager::Instance().RequestStaticColliderWarmup(data, groundPriority);
				return WaitingForModelShape(groundPriority
					? "Ground Static Mesh Collider cacheを優先して非同期生成しています。"
					: "Static Mesh Collider cacheを非同期生成しています。");
			}
		}
		else
		{
			built.shape = Physics::BuildCachedStaticTriangleMeshShapeFromModelData(data, kIncludeSkinnedMeshes);
		}
		built.triangleMesh = nullptr; // base triangle mesh is owned by the EngineCore cache.
	}
	else if (work)
	{
		built = useGImpact
			? Physics::BuildDynamicTriangleMeshShapeFromModelGImpact(*work, unit, kIncludeSkinnedMeshes)
			: Physics::BuildStaticTriangleMeshShapeFromModel(*work, unit, kIncludeSkinnedMeshes);
	}
	else
	{
		built = useGImpact
			? Physics::BuildDynamicTriangleMeshShapeFromModelDataGImpact(data, unit, kIncludeSkinnedMeshes)
			: Physics::BuildStaticTriangleMeshShapeFromModelData(data, unit, kIncludeSkinnedMeshes);
	}

	BuiltRuntimeShape out{};
	out.shape = built.shape;
	out.mesh = built.triangleMesh;
	out.fromModel = (out.shape != nullptr);
	out.waitingForModel = !out.fromModel;
	out.worldBakedStaticMesh = out.fromModel && worldBakeStaticMesh;
	if (followAnimationUnavailable)
		out.message = "このモデルはスキンもノードアニメーションも持たないため、追従なしの形状を作りました。";
	else if (!out.fromModel)
		out.message = "メッシュコライダーの生成に失敗しました。";
	else if (autoConvexForDynamicMesh)
		out.message = "ConvexHull生成に失敗したため、すり抜け防止でGImpactメッシュへフォールバックしました。";
	else if (worldBakeStaticMesh)
		out.message = "描画world行列を焼き込んだStatic Mesh Colliderを生成しました。";
	else
		out.message = useGImpact ? "モデル三角形からGImpactメッシュコライダーを生成しました。" : "モデル三角形からStaticメッシュコライダーを生成しました。";
	return out;
}

#endif // if USE_BULLET_PHYSICS
sys_PhysicsCollider::TriggerCreateResult sys_PhysicsCollider::CreateTriggerRuntimeShape(World& world, Entity e, const cmp_Collider& c, Proxy& p, Physics::CollisionGroup group)
{
	TriggerCreateResult result{};
#if USE_BULLET_PHYSICS
	if (WantsModelShape(c))
	{
		BuiltRuntimeShape built = BuildModelShapeIfNeeded(world, e, c, c.bodyMode, true);
		if (built.fromModel && built.shape)
		{
			result.id = Physics::PhysicsWorld::Instance().CreateTriggerWithBulletShape(
				p.world.get(), built.shape, built.mesh, group, c.mask, &p.user, c.typeMask);
			result.usedModelShape = (result.id != 0);
			if (result.id != 0)
			{
				result.animatedShape = built.animatedShape;
				result.animatedParts = std::move(built.animatedParts);
				result.animatedDroppedParts = built.animatedDroppedParts;
			}
			result.message = built.message;
			return result;
		}

		result.waitingForModelShape = built.waitingForModel;
		result.message = built.message.empty() ? "モデル形状コライダーの生成待ちです。" : built.message;
		return result;
	}
#else
	(void)world; (void)e;
#endif
	result.id = Physics::PhysicsWorld::Instance().CreateTrigger(
		p.world.get(), c.shape, group, c.mask, &p.user, c.typeMask);
	result.message = (result.id != 0) ? "プリミティブTriggerを生成しました。" : "Trigger生成に失敗しました。";
	return result;
}

sys_PhysicsCollider::BodyCreateResult sys_PhysicsCollider::CreateBodyRuntimeShape(World& world, Entity e, const cmp_Collider& c, Proxy& p, float mass, bool kinematic)
{
	BodyCreateResult result{};
#if USE_BULLET_PHYSICS
	if (WantsModelShape(c))
	{
		BuiltRuntimeShape built = BuildModelShapeIfNeeded(world, e, c, c.bodyMode, false);
		if (built.fromModel && built.shape)
		{
			if (built.worldBakedStaticMesh)
			{
				result.id = Physics::PhysicsWorld::Instance().CreateStaticRigidBodyWithWorldBakedBulletShape(
					built.shape, built.mesh, c.group, c.mask, &p.user, c.typeMask);
			}
			else
			{
				result.id = Physics::PhysicsWorld::Instance().CreateRigidBodyWithBulletShape(
					p.world.get(), built.shape, built.mesh, mass, c.group, c.mask, kinematic, &p.user, c.typeMask);
			}
			result.usedModelShape = (result.id != 0);
			result.worldBakedStaticMesh = built.worldBakedStaticMesh && result.id != 0;
			if (result.id != 0)
			{
				result.animatedShape = built.animatedShape;
				result.animatedParts = std::move(built.animatedParts);
				result.animatedDroppedParts = built.animatedDroppedParts;
			}
			result.message = built.message;
			return result;
		}

		result.waitingForModelShape = built.waitingForModel;
		result.message = built.message.empty() ? "モデル形状コライダーの生成待ちです。" : built.message;
		return result;
	}
#else
	(void)world; (void)e;
#endif
	result.id = Physics::PhysicsWorld::Instance().CreateRigidBody(
		p.world.get(), c.shape, mass, c.group, c.mask, kinematic, &p.user, c.typeMask);
	result.message = (result.id != 0) ? "プリミティブRigidBodyを生成しました。" : "RigidBody生成に失敗しました。";
	return result;
}

void sys_PhysicsCollider::SetRuntimeStatus(cmp_Collider& c, bool created, bool usingModelShape, bool waitingForModelShape, const std::string& message)
{
	c.runtimeCreated = created;
	c.runtimeUsingModelShape = usingModelShape;
	c.runtimeWaitingForModelShape = waitingForModelShape;
	c.runtimeStatus = message.empty() ? (created ? "生成済み" : "未生成") : message;
}

// -----------------------------------------------------------------------------
// Runtime生成と状態反映
// -----------------------------------------------------------------------------
bool sys_PhysicsCollider::CreateRuntime(World& world, Entity e, cmp_Collider& c, const TransformComponent& tr, Proxy& p)
{
	(void)tr;
	if (!p.world)
	{
		SetRuntimeStatus(c, false, false, false, "Transformのworld行列が無いため生成できません。");
		return false;
	}
	p.physicsEpoch = Physics::PhysicsWorld::Instance().GetRuntimeResetEpoch();

	if (c.bodyMode == ColliderBodyMode::Trigger)
	{
		TriggerCreateResult trigger = CreateTriggerRuntimeShape(world, e, c, p, c.group);
		p.triggerId = trigger.id;
		p.worldBakedStaticMesh = false;
		p.animatedTriggerShape = trigger.animatedShape;
		p.animatedTriggerParts = std::move(trigger.animatedParts);
		p.animatedDroppedParts = trigger.animatedDroppedParts;
		SetAnimationRuntimeStatus(c, p);
		SetRuntimeStatus(c, trigger.id != 0, trigger.usedModelShape, trigger.waitingForModelShape, trigger.message);
		return (trigger.id != 0);
	}

	const bool dynamic = (c.bodyMode == ColliderBodyMode::Dynamic);
	const bool kinematic = (c.bodyMode == ColliderBodyMode::Kinematic);
	const float mass = dynamic ? (std::max)(0.01f, c.mass) : 0.0f;

	BodyCreateResult body = CreateBodyRuntimeShape(world, e, c, p, mass, kinematic);
	p.bodyId = body.id;
	p.worldBakedStaticMesh = body.worldBakedStaticMesh;
	p.animatedBodyShape = body.animatedShape;
	p.animatedBodyParts = std::move(body.animatedParts);
	p.animatedDroppedParts = body.animatedDroppedParts;
	if (p.bodyId == 0)
	{
		SetRuntimeStatus(c, false, body.usedModelShape, body.waitingForModelShape, body.message);
		return false;
	}

	ApplyBodySettings(c, p.bodyId);

	// 色変更や接触イベント用のセンサー。
	// 複雑なStaticメッシュでは同じメッシュ形状をもう1つ作るだけで重くなるため、必要な時だけ生成する。
	TriggerCreateResult trigger{};
	if (c.createContactSensor)
	{
		trigger = CreateTriggerRuntimeShape(world, e, c, p, Physics::CollisionGroup::Trigger);
		p.triggerId = trigger.id;
		p.animatedTriggerShape = trigger.animatedShape;
		p.animatedTriggerParts = std::move(trigger.animatedParts);
	}
	else
	{
		p.triggerId = 0;
	}

	const bool usedModel = body.usedModelShape || trigger.usedModelShape;
	const bool waiting = body.waitingForModelShape || trigger.waitingForModelShape;
	std::string message = body.message;
	if (c.createContactSensor)
	{
		if (p.triggerId == 0)
		{
			message += " / 接触センサー生成に失敗したため、色変更などの接触イベントは使えません。";
		}
	}
	else
	{
		message += " / 接触イベント用TriggerはOFFです。";
	}
	SetAnimationRuntimeStatus(c, p);
	SetRuntimeStatus(c, true, usedModel, waiting, message);
	return true;
}

void sys_PhysicsCollider::SetAnimationRuntimeStatus(cmp_Collider& c, const Proxy& p)
{
	const size_t partCount = (std::max)(p.animatedBodyParts.size(), p.animatedTriggerParts.size());
	c.runtimeFollowingAnimation = (p.animatedBodyShape != nullptr) || (p.animatedTriggerShape != nullptr);
	c.runtimeAnimationPartCount = static_cast<int>(partCount);
	c.runtimeAnimationDroppedParts = c.runtimeFollowingAnimation ? p.animatedDroppedParts : 0;
	if (!c.runtimeFollowingAnimation) c.runtimeAnimationNonUniformScale = false;
}

// -----------------------------------------------------------------------------
// アニメーション追従形状の更新
// -----------------------------------------------------------------------------
void sys_PhysicsCollider::UpdateAnimatedColliderPose(World& world, Entity e, cmp_Collider& c, Proxy& p)
{
#if USE_BULLET_PHYSICS
	if (!p.enabled) return;
	if (!p.animatedBodyShape && !p.animatedTriggerShape) return;

	// 非等方 Scale は CompoundShape では表せない。Inspector で気付けるようにする。
	if (const btCompoundShape* scaleSource = p.animatedBodyShape ? p.animatedBodyShape : p.animatedTriggerShape)
	{
		const btVector3 s = scaleSource->getLocalScaling();
		const float sx = std::fabs(s.x());
		const float sy = std::fabs(s.y());
		const float sz = std::fabs(s.z());
		const float largest = (std::max)(sx, (std::max)(sy, sz));
		const float smallest = (std::min)(sx, (std::min)(sy, sz));
		c.runtimeAnimationNonUniformScale = (largest > smallest * 1.02f + 1.0e-5f);
	}

	auto* renderer = world.Get<cmp_ModelRenderer>(e);
	if (!renderer) return;
	const std::shared_ptr<ModelWork> work = renderer->GetModelWorkShared();
	if (!work) return;

	if (p.animatedBodyShape && p.bodyId != 0 &&
		Physics::UpdateAnimatedCompoundShape(p.animatedBodyShape, p.animatedBodyParts, *work))
	{
		Physics::PhysicsWorld::Instance().RefreshBodyShapeBounds(p.bodyId);
	}
	if (p.animatedTriggerShape && p.triggerId != 0 &&
		Physics::UpdateAnimatedCompoundShape(p.animatedTriggerShape, p.animatedTriggerParts, *work))
	{
		Physics::PhysicsWorld::Instance().RefreshTriggerShapeBounds(p.triggerId);
	}
#else
	(void)world; (void)e; (void)c; (void)p;
#endif
}

} // namespace ECS

namespace HRGen_sys_PhysicsCollider
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_PhysicsCollider);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_PhysicsCollider>();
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

void Register_sys_PhysicsCollider(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_PhysicsCollider, 200, &HRGen_sys_PhysicsCollider::InstallFeature);
	}


	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_PhysicsCollider, &HRGen_sys_PhysicsCollider::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_PhysicsCollider::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_PhysicsCollider::kTypeKey);
		host.Log(message.c_str());
	}
}
