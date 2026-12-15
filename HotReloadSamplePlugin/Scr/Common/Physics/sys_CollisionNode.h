#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Physics/PhysicsWorld.h"
#include "Scr/Common/Physics/cmp_CollisionNode.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"

namespace ECS
{
	struct cmp_Collider;
	class sys_PhysicsCollider;
	// cmp_CollisionNodeのCollision CueをPhysicsWorldの一時Triggerへ変換する。
	// cmp_Colliderとは分離し、常時判定を壊さずに攻撃判定だけをON/OFFできるようにする。
	class sys_CollisionNode final : public ISystem
	{
	public:
		// 自動巻き戻し中もPlayerの現在位置に合わせてTriggerを同期する。
		bool RunsDuringTimeRewind() const override { return true; }

		~sys_CollisionNode() override
		{
			ClearRuntimeObjects();
		}

		SystemPhaseMask GetPhaseMask() const override
		{
			// cmp_Collider と同じく EditorPreview にも参加させる。
			// これが無いと停止中にCollision CueのTriggerが生成されず、Physics Debug Wireframeに出ない。
			return PhaseBit(SystemPhase::PostUpdate) | PhaseBit(SystemPhase::EditorPreview);
		}

		void PostUpdate(World& world, float dt) override;
		void EditorPreview(World& world, float dt) override;

		struct CollisionNodeUserData
		{
			static constexpr uint32_t kMagic = 0xEC5110DE;
			uint32_t magic = kMagic;
			const sys_CollisionNode* ownerSystem = nullptr;
			Entity entity{};
			std::string cueName;
		};

		static Entity DecodeEntity(void* userPtr)
		{
			if (!userPtr) return {};
			auto* u = reinterpret_cast<CollisionNodeUserData*>(userPtr);
			if (u->magic != CollisionNodeUserData::kMagic) return {};
			return u->entity;
		}

	private:
		struct CollisionTarget
		{
			Entity entity{};
			std::string cueName;
			bool fromCollisionCue = false;
		};
		struct CueRuntime
		{
			std::unique_ptr<Math::Matrix> world;
			CollisionNodeUserData user{};
			Physics::TriggerId triggerId = 0;
			uint64_t physicsEpoch = 0;
			uint32_t lastVersion = 0;
			std::unordered_set<uint64_t> previousHits;
			std::unordered_set<uint64_t> hitHistory;
		};

		struct EntityRuntime
		{
			std::unordered_map<std::string, CueRuntime> cues;
		};

		struct ColliderEventRuntime
		{
			std::unordered_set<uint64_t> previousHits;
			std::unordered_set<uint64_t> hitHistory;
		};

		static uint64_t EntityKey(Entity e)
		{
			return (static_cast<uint64_t>(e.generation) << 32) ^ static_cast<uint64_t>(e.index);
		}

		static bool DecodeCollisionTarget(void* userPtr, CollisionTarget& out);
		static uint64_t TargetKey(const CollisionTarget& target);
		static std::string TargetLabel(const CollisionTarget& target);

		static void DestroyRuntime(CueRuntime& rt);
		static Math::Matrix BuildCueWorld(World& world, Entity entity, const TransformComponent& transform, const cmp_CollisionNode::CollisionCue& cue);
		static void EmitCueSignal(World& world, Entity entity, const cmp_CollisionNode::CollisionCue& cue, const char* suffix, const char* displaySuffix, const char* description);
		static void EmitColliderSignal(World& world, Entity entity, const std::string& eventName, const char* suffix, const char* displaySuffix, const char* description);

		void ClearRuntimeObjects();
		void SyncRuntimeObjects(World& world, float dt, bool emitEvents);
		void UpdateCue(World& world, Entity entity, cmp_CollisionNode& component, cmp_CollisionNode::CollisionCue& cue, CueRuntime& runtime, const TransformComponent& transform, float dt, uint64_t physicsEpoch, bool emitEvents);
		void CollectAndEmitHits(World& world, Entity entity, cmp_CollisionNode::CollisionCue& cue, CueRuntime& runtime);
		void CollectAndEmitColliderEvents(World& world, Entity entity, cmp_Collider& collider, sys_PhysicsCollider& physicsCollider, ColliderEventRuntime& runtime);

		std::unordered_map<Entity, EntityRuntime, EntityHash> m_runtime;
		std::unordered_map<Entity, ColliderEventRuntime, EntityHash> m_colliderEventRuntime;
		uint64_t m_lastSeenPhysicsResetEpoch = 0;
	};
}

