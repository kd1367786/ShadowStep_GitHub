#include "Pch.h"
#include "Scr/Game/Gimmick/KeyChainShared.h"

#include "Scr/Common/Audio/cmp_SoundEmitter.h"
#include "Scr/Common/Effect/cmp_EffectEmitter.h"
#include "Scr/Common/Node/cmp_NodeGraph.h"
#include "Scr/Game/Gimmick/cmp_ChainLock.h"
#include "Scr/Game/Gimmick/cmp_KeyItem.h"
#include "Scr/Game/Player/cmp_Player.h"
#include "Scr/Game/Presentation/GameSe.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"

namespace KeyChainShared
{
	DirectX::XMFLOAT3 WorldPositionOf(const ECS::TransformComponent& transform)
	{
		const Math::Vector3 p = transform.world.Translation();
		return DirectX::XMFLOAT3(p.x, p.y, p.z);
	}

	float DistanceSq(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b)
	{
		const float dx = a.x - b.x;
		const float dy = a.y - b.y;
		const float dz = a.z - b.z;
		return dx * dx + dy * dy + dz * dz;
	}

	std::vector<PlayerRef> CollectPlayers(ECS::World& world)
	{
		std::vector<PlayerRef> players;
		players.reserve(4);
		world.View<cmp_Player, ECS::TransformComponent>(
			[&](ECS::Entity entity, cmp_Player&, ECS::TransformComponent& transform)
			{
				players.push_back({ entity, WorldPositionOf(transform) });
			});
		return players;
	}

	// 中心からの距離で測ると、12mある壁では端に立っても外せない。
	// 箱の面から測れば「近づいた場所で外れる」ので、壁の長さに関係なく同じ感覚で遊べる。
	DirectX::XMFLOAT3 ClosestPointOnChainBox(const ECS::cmp_ChainLock& chain,
		const Math::Matrix& worldMatrix, const DirectX::XMFLOAT3& point)
	{
		const DirectX::XMMATRIX world = static_cast<DirectX::XMMATRIX>(worldMatrix);
		DirectX::XMVECTOR determinant = DirectX::XMVectorZero();
		const DirectX::XMMATRIX inverse = DirectX::XMMatrixInverse(&determinant, world);
		// 潰れた行列（スケール0など）では逆行列を作れない。箱の中心を返して逃がす。
		if (DirectX::XMVector4Equal(determinant, DirectX::XMVectorZero()))
		{
			return ChainBoxCenterWorld(chain, worldMatrix);
		}

		DirectX::XMFLOAT3 local{};
		DirectX::XMStoreFloat3(&local, DirectX::XMVector3Transform(
			DirectX::XMVectorSet(point.x, point.y, point.z, 1.0f), inverse));

		const DirectX::XMFLOAT3& c = chain.m_runtimeCenter;
		const DirectX::XMFLOAT3& h = chain.m_runtimeHalfExtents;
		const DirectX::XMFLOAT3 clamped(
			std::clamp(local.x, c.x - h.x, c.x + h.x),
			std::clamp(local.y, c.y - h.y, c.y + h.y),
			std::clamp(local.z, c.z - h.z, c.z + h.z));

		DirectX::XMFLOAT3 out{};
		DirectX::XMStoreFloat3(&out, DirectX::XMVector3Transform(
			DirectX::XMVectorSet(clamped.x, clamped.y, clamped.z, 1.0f), world));
		return out;
	}

	DirectX::XMFLOAT3 ChainBoxCenterWorld(const ECS::cmp_ChainLock& chain, const Math::Matrix& worldMatrix)
	{
		DirectX::XMFLOAT3 center{};
		DirectX::XMStoreFloat3(&center, DirectX::XMVector3Transform(
			DirectX::XMVectorSet(chain.m_runtimeCenter.x, chain.m_runtimeCenter.y, chain.m_runtimeCenter.z, 1.0f),
			static_cast<DirectX::XMMATRIX>(worldMatrix)));
		return center;
	}

	ECS::cmp_KeyItem* FindBestHeldKey(ECS::World& world, ECS::Entity holder, const std::string& requiredKeyId)
	{
		ECS::cmp_KeyItem* matchedKey = nullptr;
		int matchedScore = 0;
		world.View<ECS::cmp_KeyItem>(
			[&](ECS::Entity, ECS::cmp_KeyItem& key)
			{
				if (!key.m_enabled || !key.IsHeld()) return;
				if (key.m_runtimeHolder != holder) return;
				const int score = key.KeyMatchScore(requiredKeyId);
				if (score <= 0) return;
				if (score > matchedScore ||
					(score == matchedScore && key.m_runtimePickupOrder < matchedKey->m_runtimePickupOrder))
				{
					matchedKey = &key;
					matchedScore = score;
				}
			});
		return matchedKey;
	}

	// ノードを1本も引かなくても演出が出るようにするための最短経路。
	void PlayCues(ECS::World& world, ECS::Entity entity,
		const std::string& effectCue, const std::string& soundCue)
	{
		if (!effectCue.empty())
		{
			if (auto* emitter = world.Get<cmp_EffectEmitter>(entity)) emitter->RequestPlay(effectCue);
		}
		auto* sound = soundCue.empty() ? nullptr : world.Get<cmp_SoundEmitter>(entity);
		if (sound) sound->RequestPlay(soundCue);
	}

	bool HasConnectedNodeReceiver(ECS::World& world, ECS::Entity entity, std::string_view signalKey)
	{
		if (signalKey.empty() || !world.IsAlive(entity)) return false;
		const auto* graphComponent = world.Get<cmp_NodeGraph>(entity);
		if (!graphComponent || !graphComponent->graph.enabled) return false;
		for (const auto& node : graphComponent->graph.nodes)
		{
			if (!node.enabled) continue;
			if (node.kind != Debug::NodeGraph::NodeKind::ProgramSignal) continue;
			if (node.signalKey != signalKey) continue;
			// 受信ノードを置いただけで何もつないでいない時は、音が消えないよう従来の経路で鳴らす。
			if (node.nextId >= 0) return true;
		}
		return false;
	}

	void PlayCuesUnlessNodeHandles(ECS::World& world, ECS::Entity entity, std::string_view signalKey,
		const std::string& effectCue, const std::string& soundCue)
	{
		if (HasConnectedNodeReceiver(world, entity, signalKey)) return;
		PlayCues(world, entity, effectCue, soundCue);
	}

	ECS::Entity ResolveNamedEntity(ECS::World& world, ECS::Entity self, const std::string& name)
	{
		if (name.empty() || name == "self" || name == "Self" || name == "this" || name == "This")
		{
			return self;
		}
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene || &scene->GetECS() != &world) return {};
		for (auto& obj : scene->GetECSGameObjects())
		{
			if (!obj.IsValid()) continue;
			const ECS::Entity entity = obj.Handle();
			if (!world.IsAlive(entity)) continue;
			if (obj.GetName() == name) return entity;
		}
		return {};
	}
}
