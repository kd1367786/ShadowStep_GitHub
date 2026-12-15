#pragma once
#include <cstdint>
#include <memory>
#include <unordered_map>

#include <SimpleMath.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"
#include "Framework/Physics/PhysicsWorld.h"
#include "Scr/Common/Physics/sys_PhysicsCollider.h"

namespace ECS { struct cmp_Player; }
using cmp_Player = ECS::cmp_Player;

namespace ECS
{
class sys_Player final : public ECS::ISystem
{
public:
	~sys_Player() override;

	bool RunsDuringTimePause() const override { return true; }
	bool RunsDuringTimeRewind() const override { return true; }

	ECS::SystemPhaseMask GetPhaseMask() const override
	{
		return ECS::PhaseBit(ECS::SystemPhase::Update);
	}

	void Update(ECS::World& world, float dt) override;

private:
	struct NodeCollisionProxy
	{
		std::unique_ptr<DirectX::SimpleMath::Matrix> world;
		ECS::sys_PhysicsCollider::ColliderUserData user{};
		Physics::TriggerId triggerId = 0;
		uint64_t physicsEpoch = 0;
		uint32_t lastVersion = 0;
		bool enabled = false;
	};

	static uint32_t BuildNodeCollisionVersion(const cmp_Player& player);
	static void DestroyNodeCollisionProxy(NodeCollisionProxy& proxy);
	void SyncNodeCollisionProxy(ECS::World& world, ECS::Entity entity, cmp_Player& player);
	void ClearNodeCollisionProxies();

	std::unordered_map<ECS::Entity, NodeCollisionProxy, ECS::EntityHash> m_nodeCollisionProxies;
};
} // namespace ECS

// 旧コードとの互換名。HotReload の登録キーと公開APIを維持します。
using sys_Player = ECS::sys_Player;

void Register_sys_Player(HotReload::HostContext& host, HotReload::SceneContext& scene);
