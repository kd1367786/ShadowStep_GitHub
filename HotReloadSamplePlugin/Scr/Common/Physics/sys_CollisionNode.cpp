#include "Pch.h"
#include "Scr/Common/Physics/sys_CollisionNode.h"

#include "Scr/Common/Physics/sys_PhysicsCollider.h"
#include "Scr/Common/Node/cmp_NodeGraph.h"
#include "Scr/Common/Physics/cmp_Collider.h"

namespace
{
	static std::string BuildCollisionSignalKey(const std::string& cueName, const char* suffix)
	{
		std::string key = "CollisionCue.";
		key += cueName.empty() ? "Unnamed" : cueName;
		key += ".";
		key += suffix ? suffix : "Event";
		return key;
	}

	static std::string BuildCollisionSignalDisplay(const std::string& cueName, const char* suffix)
	{
		std::string display = cueName.empty() ? "Collision Cue" : cueName;
		display += " ";
		display += suffix ? suffix : "Event";
		return display;
	}
}


bool ECS::sys_CollisionNode::DecodeCollisionTarget(void* userPtr, CollisionTarget& out)
{
	out = {};
	if (!userPtr) return false;

	const uint32_t magic = *reinterpret_cast<const uint32_t*>(userPtr);
	if (magic == sys_PhysicsCollider::ColliderUserData::kMagic)
	{
		const Entity entity = sys_PhysicsCollider::DecodeEntity(userPtr);
		if (!entity.IsValid()) return false;
		out.entity = entity;
		out.fromCollisionCue = false;
		return true;
	}

	if (magic == CollisionNodeUserData::kMagic)
	{
		const auto* user = reinterpret_cast<const CollisionNodeUserData*>(userPtr);
		if (!user->entity.IsValid()) return false;
		out.entity = user->entity;
		out.cueName = user->cueName;
		out.fromCollisionCue = true;
		return true;
	}

	return false;
}

uint64_t ECS::sys_CollisionNode::TargetKey(const CollisionTarget& target)
{
	uint64_t hash = 1469598103934665603ull;
	auto mixByte = [&](unsigned char b)
	{
		hash ^= static_cast<uint64_t>(b);
		hash *= 1099511628211ull;
	};

	const uint64_t entityKey = EntityKey(target.entity);
	for (int i = 0; i < 8; ++i)
	{
		mixByte(static_cast<unsigned char>((entityKey >> (i * 8)) & 0xFFu));
	}
	mixByte(target.fromCollisionCue ? 1u : 0u);
	for (char c : target.cueName)
	{
		mixByte(static_cast<unsigned char>(c));
	}
	return hash;
}

std::string ECS::sys_CollisionNode::TargetLabel(const CollisionTarget& target)
{
	std::string label = target.fromCollisionCue ? "CollisionCue" : "ProgramCollider";
	label += " Entity(";
	label += std::to_string(target.entity.index);
	label += ":";
	label += std::to_string(target.entity.generation);
	label += ")";
	if (target.fromCollisionCue && !target.cueName.empty())
	{
		label += ".";
		label += target.cueName;
	}
	return label;
}

void ECS::sys_CollisionNode::DestroyRuntime(CueRuntime& rt)
{
	const uint64_t currentEpoch = Physics::PhysicsWorld::Instance().GetRuntimeResetEpoch();
	const bool idsStillBelongToThisPhysicsWorld = (rt.physicsEpoch != 0 && rt.physicsEpoch == currentEpoch);

	if (idsStillBelongToThisPhysicsWorld && rt.triggerId != 0)
	{
		Physics::PhysicsWorld::Instance().DestroyTrigger(rt.triggerId);
	}
	rt.triggerId = 0;
	rt.physicsEpoch = currentEpoch;
	rt.lastVersion = 0;
	rt.previousHits.clear();
}

void ECS::sys_CollisionNode::ClearRuntimeObjects()
{
	for (auto& kv : m_runtime)
	{
		for (auto& cueKv : kv.second.cues)
		{
			DestroyRuntime(cueKv.second);
		}
	}
	m_runtime.clear();
	m_colliderEventRuntime.clear();
}

Math::Matrix ECS::sys_CollisionNode::BuildCueWorld(World& world, Entity entity, const TransformComponent& transform, const cmp_CollisionNode::CollisionCue& cue)
{
	Math::Matrix baseWorld = transform.world;

	if (cue.followModelNode && !cue.modelNodeName.empty())
	{
		if (auto* renderer = world.Get<cmp_ModelRenderer>(entity))
		{
			if (auto work = renderer->GetModelWorkShared())
			{
				const int nodeIndex = work->FindNode(cue.modelNodeName);
				if (nodeIndex >= 0)
				{
					const DirectX::XMFLOAT4X4 nodeF = work->GetNodeWorld(nodeIndex);
					const Math::Matrix nodeWorld(DirectX::XMLoadFloat4x4(&nodeF));
					baseWorld = nodeWorld * transform.world;
				}
			}
		}
	}

	const Math::Matrix scale = Math::Matrix::CreateScale(cue.localScale.x, cue.localScale.y, cue.localScale.z);
	const Math::Matrix rot = Math::Matrix::CreateFromYawPitchRoll(cue.localEuler.y, cue.localEuler.x, cue.localEuler.z);
	const Math::Matrix trans = Math::Matrix::CreateTranslation(cue.localOffset.x, cue.localOffset.y, cue.localOffset.z);
	return scale * rot * trans * baseWorld;
}

void ECS::sys_CollisionNode::EmitCueSignal(World& world, Entity entity, const cmp_CollisionNode::CollisionCue& cue, const char* suffix, const char* displaySuffix, const char* description)
{
	if (!cue.emitSignals) return;
	const std::string genericKey = std::string("CollisionCue.") + (suffix ? suffix : "Event");
	const std::string genericDisplay = std::string("Collision Cue ") + (displaySuffix ? displaySuffix : (suffix ? suffix : "Event"));
	Debug::NodeGraph::EmitProgramSignal(world,
		entity,
		genericKey,
		genericDisplay,
		"Collision",
		description ? description : "Collision Cue event.",
		"cmp_NodeGraph",
		__FILE__,
		__LINE__);

	const std::string key = BuildCollisionSignalKey(cue.name, suffix);
	const std::string display = BuildCollisionSignalDisplay(cue.name, displaySuffix ? displaySuffix : suffix);
	Debug::NodeGraph::EmitProgramSignal(world,
		entity,
		key,
		display,
		"Collision",
		description ? description : "Collision Cue event.",
		"cmp_NodeGraph",
		__FILE__,
		__LINE__);
}

void ECS::sys_CollisionNode::EmitColliderSignal(World& world, Entity entity, const std::string& eventName, const char* suffix, const char* displaySuffix, const char* description)
{
	const std::string genericKey = std::string("CollisionCue.") + (suffix ? suffix : "Event");
	const std::string genericDisplay = std::string("Collision Cue ") + (displaySuffix ? displaySuffix : (suffix ? suffix : "Event"));
	Debug::NodeGraph::EmitProgramSignal(world,
		entity,
		genericKey,
		genericDisplay,
		"Collision",
		description ? description : "Collider collision event.",
		"cmp_NodeGraph",
		__FILE__,
		__LINE__);

	const std::string key = BuildCollisionSignalKey(eventName.empty() ? std::string("Collider") : eventName, suffix);
	const std::string display = BuildCollisionSignalDisplay(eventName.empty() ? std::string("Collider") : eventName, displaySuffix ? displaySuffix : suffix);
	Debug::NodeGraph::EmitProgramSignal(world,
		entity,
		key,
		display,
		"Collision",
		description ? description : "Collider collision event.",
		"cmp_NodeGraph",
		__FILE__,
		__LINE__);
}

void ECS::sys_CollisionNode::UpdateCue(World& world,
	Entity entity,
	cmp_CollisionNode& component,
	cmp_CollisionNode::CollisionCue& cue,
	CueRuntime& runtime,
	const TransformComponent& transform,
	float dt,
	uint64_t physicsEpoch,
	bool emitEvents)
{
	if (!runtime.world)
	{
		runtime.world = std::make_unique<Math::Matrix>(Math::Matrix::Identity);
	}
	runtime.user.magic = CollisionNodeUserData::kMagic;
	runtime.user.ownerSystem = this;
	runtime.user.entity = entity;
	runtime.user.cueName = cue.name;

	auto clearCueOverlapRuntime = [&cue]()
	{
		cue.runtimeOverlapCount = 0;
		cue.runtimeOverlapping = false;
		cue.runtimeOverlaps.clear();
		cue.runtimeOverlapLabels.clear();
	};

	if (cue.runtimeCooldown > 0.0f)
	{
		cue.runtimeCooldown = std::max(0.0f, cue.runtimeCooldown - dt);
	}

	if (!component.enabled || !cue.enabled)
	{
		if (cue.active)
		{
			if (emitEvents) EmitCueSignal(world, entity, cue, "Finished", "Finished", "Collision Cue stopped because it was disabled.");
		}
		cue.active = false;
		clearCueOverlapRuntime();
		cue.requestStart = false;
		cue.requestStop = false;
		DestroyRuntime(runtime);
		return;
	}

	if (physicsEpoch != runtime.physicsEpoch && runtime.triggerId != 0)
	{
		runtime.triggerId = 0;
		runtime.physicsEpoch = physicsEpoch;
		runtime.lastVersion = 0;
		runtime.previousHits.clear();
	}

	if (cue.requestClearHitHistory)
	{
		runtime.hitHistory.clear();
		runtime.previousHits.clear();
		cue.requestClearHitHistory = false;
	}

	if (cue.requestStop)
	{
		cue.requestStop = false;
		if (cue.active)
		{
			if (emitEvents) EmitCueSignal(world, entity, cue, "Finished", "Finished", "Collision Cue stopped.");
		}
		cue.active = false;
		cue.runtimeRemaining = 0.0f;
		clearCueOverlapRuntime();
		DestroyRuntime(runtime);
	}

	if (cue.requestStart)
	{
		cue.requestStart = false;
		if (cue.runtimeCooldown <= 0.0f)
		{
			cue.active = true;
			const float duration = (cue.runtimeStartDurationOverride > 0.0f) ? cue.runtimeStartDurationOverride : cue.durationSeconds;
			cue.runtimeRemaining = std::max(0.0f, duration);
			cue.runtimeCooldown = std::max(0.0f, cue.cooldownSeconds);
			cue.runtimeHitCount = 0;
			clearCueOverlapRuntime();
			runtime.previousHits.clear();
			runtime.hitHistory.clear();
			if (emitEvents) EmitCueSignal(world, entity, cue, "Started", "Started", "Collision Cue started.");
		}
		cue.runtimeStartDurationOverride = -1.0f;
	}

	const bool previewDrawOnly = (!emitEvents && cue.debugDraw);
	if (!cue.active && !previewDrawOnly)
	{
		clearCueOverlapRuntime();
		DestroyRuntime(runtime);
		return;
	}

	if (cue.active && cue.runtimeRemaining > 0.0f)
	{
		cue.runtimeRemaining = std::max(0.0f, cue.runtimeRemaining - dt);
		if (cue.runtimeRemaining <= 0.0f)
		{
			cue.active = false;
			clearCueOverlapRuntime();
			if (emitEvents) EmitCueSignal(world, entity, cue, "Finished", "Finished", "Collision Cue finished by duration.");
			DestroyRuntime(runtime);
			return;
		}
	}

	*runtime.world = BuildCueWorld(world, entity, transform, cue);

	const bool needRecreate = (runtime.triggerId == 0) || (runtime.lastVersion != cue.version) || (runtime.physicsEpoch != physicsEpoch);
	if (needRecreate)
	{
		DestroyRuntime(runtime);
		runtime.physicsEpoch = physicsEpoch;
		runtime.triggerId = Physics::PhysicsWorld::Instance().CreateTrigger(
			runtime.world.get(),
			cue.shape,
			cue.group,
			cue.mask,
			&runtime.user,
			cue.typeMask);
		runtime.lastVersion = cue.version;
	}

	if (runtime.triggerId == 0)
	{
		clearCueOverlapRuntime();
		component.runtimeStatus = "Collision Cue Triggerの生成に失敗しました。";
		return;
	}
}

void ECS::sys_CollisionNode::CollectAndEmitColliderEvents(World& world, Entity entity, cmp_Collider& collider, sys_PhysicsCollider& physicsCollider, ColliderEventRuntime& runtime)
{
	if (!collider.enabled || !collider.emitNodeCollisionEvents)
	{
		runtime.previousHits.clear();
		return;
	}

	const Physics::TriggerId triggerId = physicsCollider.GetTriggerId(entity);
	if (triggerId == 0)
	{
		runtime.previousHits.clear();
		return;
	}

	const Physics::TriggerOverlaps overlaps = Physics::PhysicsWorld::Instance().GetTriggerOverlapsAlreadySynced(triggerId, collider.nodeEventTargetTypeMask);
	std::unordered_set<uint64_t> currentHits;
	currentHits.reserve(overlaps.users.size());

	for (void* user : overlaps.users)
	{
		CollisionTarget target{};
		if (!DecodeCollisionTarget(user, target)) continue;
		if (!target.entity.IsValid()) continue;
		if (target.entity == entity) continue;

		const uint64_t key = TargetKey(target);
		currentHits.insert(key);

		const bool firstThisActivation = runtime.previousHits.find(key) == runtime.previousHits.end();
		const bool firstEver = runtime.hitHistory.find(key) == runtime.hitHistory.end();
		if (collider.nodeEventRepeatHit || firstEver)
		{
			if (firstThisActivation)
			{
				runtime.hitHistory.insert(key);
				EmitColliderSignal(world, entity, collider.nodeEventName, "Hit", "Hit",
					target.fromCollisionCue
					? "Collider event trigger hit a Collision Cue."
					: "Collider event trigger hit a program collider.");
			}
		}
	}

	for (uint64_t prev : runtime.previousHits)
	{
		if (currentHits.find(prev) == currentHits.end())
		{
			EmitColliderSignal(world, entity, collider.nodeEventName, "HitEnd", "Hit End", "Collider event trigger target left.");
			break;
		}
	}

	runtime.previousHits = std::move(currentHits);
}

void ECS::sys_CollisionNode::CollectAndEmitHits(World& world, Entity entity, cmp_CollisionNode::CollisionCue& cue, CueRuntime& runtime)
{
	cue.runtimeOverlaps.clear();
	cue.runtimeOverlapLabels.clear();

	if (runtime.triggerId == 0)
	{
		cue.runtimeOverlapCount = 0;
		cue.runtimeOverlapping = false;
		return;
	}

	const Physics::TriggerOverlaps overlaps = Physics::PhysicsWorld::Instance().GetTriggerOverlapsAlreadySynced(runtime.triggerId, cue.targetTypeMask);
	std::unordered_set<uint64_t> currentHits;
	currentHits.reserve(overlaps.users.size());
	cue.runtimeOverlaps.reserve(overlaps.users.size());
	cue.runtimeOverlapLabels.reserve(overlaps.users.size());

	for (void* user : overlaps.users)
	{
		CollisionTarget target{};
		if (!DecodeCollisionTarget(user, target)) continue;
		if (!target.entity.IsValid()) continue;
		if (target.entity == entity) continue;
		if (target.fromCollisionCue && !cue.hitCollisionCues) continue;
		if (!target.fromCollisionCue && !cue.hitProgramColliders) continue;

		const uint64_t key = TargetKey(target);
		currentHits.insert(key);
		cue.runtimeOverlaps.push_back(target.entity);
		cue.runtimeOverlapLabels.push_back(TargetLabel(target));

		const bool firstThisActivation = runtime.previousHits.find(key) == runtime.previousHits.end();
		const bool firstEver = runtime.hitHistory.find(key) == runtime.hitHistory.end();
		if (cue.repeatHit || firstEver)
		{
			if (firstThisActivation)
			{
				++cue.runtimeHitCount;
				runtime.hitHistory.insert(key);
				EmitCueSignal(world, entity, cue, "Hit", "Hit",
					target.fromCollisionCue
					? "Collision Cue hit another Collision Cue."
					: "Collision Cue hit a program collider.");
			}
		}
	}

	cue.runtimeOverlapCount = static_cast<int>(currentHits.size());
	cue.runtimeOverlapping = !currentHits.empty();

	for (uint64_t prev : runtime.previousHits)
	{
		if (currentHits.find(prev) == currentHits.end())
		{
			EmitCueSignal(world, entity, cue, "HitEnd", "Hit End", "Collision Cue target left.");
			break;
		}
	}

	runtime.previousHits = std::move(currentHits);
}

void ECS::sys_CollisionNode::SyncRuntimeObjects(World& world, float dt, bool emitEvents)
{
	if (dt < 0.0f) dt = 0.0f;

	const uint64_t physicsEpoch = Physics::PhysicsWorld::Instance().GetRuntimeResetEpoch();
	const bool physicsResetChanged = (m_lastSeenPhysicsResetEpoch != physicsEpoch);
	m_lastSeenPhysicsResetEpoch = physicsEpoch;
	if (physicsResetChanged)
	{
		for (auto& kv : m_runtime)
		{
			for (auto& cueKv : kv.second.cues)
			{
				cueKv.second.triggerId = 0;
				cueKv.second.physicsEpoch = physicsEpoch;
				cueKv.second.lastVersion = 0;
				cueKv.second.previousHits.clear();
			}
		}
		m_colliderEventRuntime.clear();
	}

	world.View<cmp_CollisionNode>([&](Entity entity, cmp_CollisionNode& component)
		{
			TransformComponent* transform = world.Get<TransformComponent>(entity);
			if (!transform)
			{
				transform = world.Emplace<TransformComponent>(entity);
				if (!transform)
				{
					component.runtimeStatus = "TransformComponentを作成できないためCollisionNodeを実行できません。";
					return;
				}
				transform->transform.MarkDirty();
				transform->dirty = true;
				transform->world = transform->transform.GetLocalMatrixSM();
			}

			EntityRuntime& entityRuntime = m_runtime[entity];
			int entityActiveCount = 0;
			for (auto& cue : component.cues)
			{
				CueRuntime& runtime = entityRuntime.cues[cue.name];
				UpdateCue(world, entity, component, cue, runtime, *transform, dt, physicsEpoch, emitEvents);
				if (cue.active)
				{
					++entityActiveCount;
				}
			}

			for (auto it = entityRuntime.cues.begin(); it != entityRuntime.cues.end();)
			{
				const bool exists = component.FindCue(it->first) != nullptr;
				if (!exists)
				{
					DestroyRuntime(it->second);
					it = entityRuntime.cues.erase(it);
				}
				else
				{
					++it;
				}
			}

			component.runtimeStatus = "Active Collision Cues: " + std::to_string(entityActiveCount);
		});

	// Collision Cue が多い時に、GetTriggerOverlapsごとに全Trigger/Kinematicを同期すると重い。
	// 先に一度だけBulletへ同期し、その後の問い合わせは AlreadySynced API を使う。
	Physics::PhysicsWorld::Instance().SynchronizeOwnerTransforms(true);

	if (emitEvents)
	{
		world.View<cmp_CollisionNode>([&](Entity entity, cmp_CollisionNode& component)
			{
				auto entityRuntimeIt = m_runtime.find(entity);
				if (entityRuntimeIt == m_runtime.end()) return;
				EntityRuntime& entityRuntime = entityRuntimeIt->second;

				for (auto& cue : component.cues)
				{
					if (!component.enabled || !cue.enabled || !cue.active) continue;
					auto cueRuntimeIt = entityRuntime.cues.find(cue.name);
					if (cueRuntimeIt == entityRuntime.cues.end()) continue;
					CollectAndEmitHits(world, entity, cue, cueRuntimeIt->second);
				}
			});

		if (auto* physicsCollider = world.GetSystem<sys_PhysicsCollider>())
		{
			world.View<cmp_Collider>([&](Entity entity, cmp_Collider& collider)
				{
					if (!collider.emitNodeCollisionEvents) return;
					if (!world.Has<cmp_NodeGraph>(entity)) return;
					CollectAndEmitColliderEvents(world, entity, collider, *physicsCollider, m_colliderEventRuntime[entity]);
				});
		}
	}

	for (auto it = m_runtime.begin(); it != m_runtime.end();)
	{
		const Entity entity = it->first;
		const bool alive = world.IsAlive(entity);
		const bool has = alive && world.Has<cmp_CollisionNode>(entity);
		if (!has)
		{
			for (auto& cueKv : it->second.cues)
			{
				DestroyRuntime(cueKv.second);
			}
			it = m_runtime.erase(it);
		}
		else
		{
			++it;
		}
	}

	for (auto it = m_colliderEventRuntime.begin(); it != m_colliderEventRuntime.end();)
	{
		const Entity entity = it->first;
		const bool alive = world.IsAlive(entity);
		const bool has = alive && world.Has<cmp_Collider>(entity);
		if (!has) it = m_colliderEventRuntime.erase(it);
		else ++it;
	}
}

void ECS::sys_CollisionNode::PostUpdate(World& world, float dt)
{
	SyncRuntimeObjects(world, dt, true);
}

void ECS::sys_CollisionNode::EditorPreview(World& world, float dt)
{
	// エディタ停止中はCollision CueのRuntime Triggerだけ作って、NodeGraphイベントは出さない。
	// Physics Debug Wireframe / Collider PreviewをONにすると、cmp_Colliderと同じ感覚で確認できる。
	SyncRuntimeObjects(world, 0.0f, false);
}

namespace HRGen_sys_CollisionNode
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_CollisionNode);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_CollisionNode>();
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

void Register_sys_CollisionNode(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_CollisionNode, 250, &HRGen_sys_CollisionNode::InstallFeature);
	}


	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_CollisionNode, &HRGen_sys_CollisionNode::Cmd_Rebuild);

	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	auto& signalRegistry = Debug::NodeGraph::NodeGraphSignalRegistry::Instance();
	signalRegistry.RegisterRaw("CollisionCue.Started", "Collision Cue Started", "Collision", "いずれかのCollision Cueが開始した時に発火します。", "cmp_NodeGraph", 10, ownerId, __FILE__, __LINE__);
	signalRegistry.RegisterRaw("CollisionCue.Hit", "Collision Cue Hit", "Collision", "いずれかのCollision Cueが他のCollision Cue、またはPlayerなどプログラム側Colliderに当たった時に発火します。", "cmp_NodeGraph", 20, ownerId, __FILE__, __LINE__);
	signalRegistry.RegisterRaw("CollisionCue.HitEnd", "Collision Cue Hit End", "Collision", "Collision Cueの対象が判定から離れた時に発火します。Cue同士にもプログラム側Colliderにも対応します。", "cmp_NodeGraph", 30, ownerId, __FILE__, __LINE__);
	signalRegistry.RegisterRaw("CollisionCue.Finished", "Collision Cue Finished", "Collision", "いずれかのCollision Cueが終了した時に発火します。", "cmp_NodeGraph", 40, ownerId, __FILE__, __LINE__);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_CollisionNode::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_CollisionNode::kTypeKey);
		host.Log(message.c_str());
	}
}
