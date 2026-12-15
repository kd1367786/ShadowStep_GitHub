#include "Pch.h"
#include "Scr/Game/Gimmick/ChainUnlockZoneLogic.h"

#include "Scr/Game/Gimmick/cmp_ChainLock.h"
#include "Scr/Game/Gimmick/cmp_ChainUnlockZone.h"
#include "Scr/Game/Gimmick/cmp_KeyItem.h"
#include "Scr/Game/Presentation/GameSe.h"
#include "Framework/Debug/CpuScopeProfiler.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Physics/PhysicsWorld.h"
#include "Framework/Runtime/RuntimeGroundIndicators.h"

NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(
	ChainUnlockZoneActivated, cmp_ChainUnlockZone, "ChainUnlockZone.Activated", "解放ゾーンが起動した", "Chain Lock",
	"合う鍵を持ったプレイヤーが解放ゾーンの円に入った瞬間に発火します。この少し後で鎖が外れます。")

NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(
	ChainUnlockZoneDenied, cmp_ChainUnlockZone, "ChainUnlockZone.Denied", "解放ゾーンで鍵が足りない", "Chain Lock",
	"合う鍵を持たないまま解放ゾーンの円に入った瞬間に発火します。ヒント表示に使えます。")

namespace
{
	using KeyChainShared::PlayerRef;

	// 鍵が足りない時に輪を赤くしておく秒数。
	constexpr float kDeniedSeconds = 0.60f;
	// 起動の波が中心から外周まで走る秒数。
	constexpr float kBurstSeconds = 0.80f;
	// 起動の明るさが寄る速さ。
	constexpr float kActivationSmoothing = 8.0f;
	// 地面の円は全体で8個までなので、他の表示（視界コーン・攻撃予告など）の分を残す。
	constexpr size_t kMaxZoneIndicators = 4;

	float Saturate(float v) { return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f; }

	DirectX::XMFLOAT3 Lerp3(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b, float t)
	{
		return { a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t };
	}

	// 対象の鎖を名前から引く。名前が変わった時と、引いた Entity が消えた時だけ引き直す。
	void ResolveTarget(ECS::World& world, cmp_ChainUnlockZone& zone)
	{
		const bool cacheValid =
			zone.m_runtimeResolvedName == zone.m_targetChainName &&
			zone.m_runtimeTarget.IsValid() &&
			world.IsAlive(zone.m_runtimeTarget) &&
			world.Has<cmp_ChainLock>(zone.m_runtimeTarget);
		if (cacheValid)
		{
			zone.m_runtimeTargetFound = true;
			return;
		}

		zone.m_runtimeResolvedName = zone.m_targetChainName;
		zone.m_runtimeTarget = {};
		zone.m_runtimeTargetFound = false;
		// 空欄を「自分自身」として解釈させない。ゾーンは鎖とは別の場所に置くのが基本なので。
		if (zone.m_targetChainName.empty()) return;

		const ECS::Entity found = KeyChainShared::ResolveNamedEntity(world, ECS::Entity{}, zone.m_targetChainName);
		if (!found.IsValid() || !world.IsAlive(found) || !world.Has<cmp_ChainLock>(found)) return;
		zone.m_runtimeTarget = found;
		zone.m_runtimeTargetFound = true;
	}

	cmp_ChainLock* TargetChain(ECS::World& world, const cmp_ChainUnlockZone& zone)
	{
		if (!zone.m_runtimeTargetFound || !world.IsAlive(zone.m_runtimeTarget)) return nullptr;
		return world.Get<cmp_ChainLock>(zone.m_runtimeTarget);
	}

	// 前のフレームで立った合図をここで1回だけ流す（鎖・鍵と同じ流儀）。
	// 自動の解除スポット（Entity を持たない）は、鎖の Entity へゾーンの合図を送る。
	void FlushZoneEvents(ECS::World& world, ECS::Entity entity, cmp_ChainUnlockZone& zone, bool emitNodeSignals)
	{
		(void)emitNodeSignals; // 自動の解除スポットでも鎖の Entity へ合図を送るので、今は区別しない
		if (zone.m_runtimeActivatedThisFrame)
		{
			zone.m_runtimeActivatedThisFrame = false;
			// ゾーンの受信ノードがつながっていれば、音・エフェクトはノード側で出す。
			KeyChainShared::PlayCuesUnlessNodeHandles(world, entity, ChainUnlockZoneActivated.key,
				zone.m_activateEffectCue, zone.m_activateSoundCue);
			NODEGRAPH_SIGNAL(world, entity, ChainUnlockZoneActivated);
		}
		if (zone.m_runtimeDeniedThisFrame)
		{
			zone.m_runtimeDeniedThisFrame = false;
			KeyChainShared::PlayCuesUnlessNodeHandles(world, entity, ChainUnlockZoneDenied.key,
				std::string{}, zone.m_deniedSoundCue);
			NODEGRAPH_SIGNAL(world, entity, ChainUnlockZoneDenied);
		}
	}

	// 円の中にいるプレイヤーを探す。横（XZ）は半径、縦は許容高さで見る。
	// 球で判定すると、足元に原点があるプレイヤーと地面の円との高さの差で半径を食われる。
	const PlayerRef* FindPlayerInside(const cmp_ChainUnlockZone& zone, const DirectX::XMFLOAT3& center,
		const std::vector<PlayerRef>& players)
	{
		const float radiusSq = zone.m_radius * zone.m_radius;
		for (const PlayerRef& p : players)
		{
			const float dx = p.position.x - center.x;
			const float dz = p.position.z - center.z;
			if (dx * dx + dz * dz > radiusSq) continue;
			if (std::fabs(p.position.y - center.y) > zone.m_heightRange) continue;
			return &p;
		}
		return nullptr;
	}

	// 待機中: 合う鍵を持って入ってきたら起動する。足りなければ拒否の合図を出す。
	void UpdateWaiting(ECS::World& world, cmp_ChainUnlockZone& zone, cmp_ChainLock& chain,
		const DirectX::XMFLOAT3& center, const PlayerRef* inside, bool wasInside)
	{
		if (!chain.IsLocked())
		{
			// ノードや連動グループなど、ゾーン以外の手段で外れた。
			zone.SetState(cmp_ChainUnlockZone::State::Done);
			zone.m_runtimeStatus = "解除済み（ゾーン以外で外れた）";
			return;
		}
		if (!inside)
		{
			zone.m_runtimeStatus = "待機中 / プレイヤーは円の外";
			return;
		}

		cmp_KeyItem* key = chain.m_unlockWithoutKey
			? nullptr
			: KeyChainShared::FindBestHeldKey(world, inside->entity, chain.m_requiredKeyId);
		if (!key && !chain.m_unlockWithoutKey)
		{
			zone.m_runtimeStatus = "待機中 / 合う鍵を持っていない";
			// 入った瞬間だけ知らせる。円の中で足踏みしている間ずっと鳴り続けないように。
			if (!wasInside)
			{
				zone.m_runtimeDeniedTimer = kDeniedSeconds;
				zone.m_runtimeDeniedThisFrame = true;
				chain.RequestKeyMissingShake();
				if (Debug::CpuScopeProfiler::IsEnabled())
					Debug::CpuScopeProfiler::Record("Event/Unlock zone without key", 1.0, chain.m_requiredKeyId.c_str());
			}
			return;
		}

		// 鍵は鎖の箱の、ゾーンに一番近い面へ飛んでいく。円と鎖のつながりが目で追える。
		DirectX::XMFLOAT3 absorbPoint = center;
		if (const auto* chainTransform = world.Get<ECS::TransformComponent>(zone.m_runtimeTarget))
		{
			absorbPoint = KeyChainShared::ClosestPointOnChainBox(chain, chainTransform->world, center);
		}
		if (key) key->ConsumeForUnlock(&absorbPoint);
		chain.m_runtimeKeyReady = true;

		zone.SetState(cmp_ChainUnlockZone::State::Activating);
		zone.m_runtimeActivateTimer = 0.0f;
		zone.m_runtimeBurst01 = 0.0f;
		zone.m_runtimeActivatedThisFrame = true;
		zone.m_runtimeStatus = "起動 / 鍵が鎖へ向かっている";
		if (Debug::CpuScopeProfiler::IsEnabled())
			Debug::CpuScopeProfiler::Record("Event/Unlock zone activated", 1.0, chain.m_requiredKeyId.c_str());
	}

	// 起動中: 鍵が鎖へ届く頃に鎖を外す。
	void UpdateActivating(cmp_ChainUnlockZone& zone, cmp_ChainLock& chain,
		std::vector<std::string>& unlockedGroups, float step)
	{
		zone.m_runtimeActivateTimer += step;
		if (zone.m_runtimeActivateTimer < zone.m_activateDelaySeconds) return;

		if (chain.IsLocked())
		{
			chain.Unlock();
			if (!chain.m_groupId.empty()) unlockedGroups.push_back(chain.m_groupId);
		}
		zone.SetState(cmp_ChainUnlockZone::State::Done);
		zone.m_runtimeStatus = "解除済み";
	}

	// 解除済み: 円を消していく。鎖が掛け直されたら（ノードの Lock Chain など）待機へ戻る。
	void UpdateDone(cmp_ChainUnlockZone& zone, const cmp_ChainLock* chain, float step)
	{
		if (chain && chain->IsLocked() && chain->m_runtimeVisibility >= 1.0f)
		{
			zone.ResetRuntime();
			zone.m_runtimeStatus = "鎖が掛け直されたので待機へ戻った";
			return;
		}
		if (zone.m_hideAfterUnlock)
		{
			const float total = (std::max)(zone.m_fadeOutSeconds, 1.0e-4f);
			zone.m_runtimeVisibility = (std::max)(0.0f, zone.m_runtimeVisibility - step / total);
		}
	}

	void AdvanceTimers(cmp_ChainUnlockZone& zone, float step)
	{
		zone.m_runtimeTimeSeconds += step;
		zone.m_runtimeDeniedTimer = (std::max)(0.0f, zone.m_runtimeDeniedTimer - step);
		if (zone.m_runtimeBurst01 >= 0.0f)
		{
			zone.m_runtimeBurst01 += step / kBurstSeconds;
			if (zone.m_runtimeBurst01 >= 1.0f) zone.m_runtimeBurst01 = -1.0f;
		}

		const float target = (zone.m_runtimePlayerInside || !zone.IsWaiting()) ? 1.0f : 0.0f;
		zone.m_runtimeActivation += (target - zone.m_runtimeActivation) * (1.0f - std::exp(-kActivationSmoothing * step));
	}

	RuntimeGroundIndicators::Indicator BuildIndicator(const cmp_ChainUnlockZone& zone, const DirectX::XMFLOAT3& center)
	{
		const float vis = Saturate(zone.m_runtimeVisibility);
		const DirectX::XMFLOAT3 color(zone.m_color.x, zone.m_color.y, zone.m_color.z);

		// 鍵が足りない時は輪を拒否色へ。最初は速く点滅させ、すっと元の色へ戻す。
		const float denied01 = Saturate(zone.m_runtimeDeniedTimer / kDeniedSeconds);
		const float flicker = 0.75f + 0.25f * std::sin(zone.m_runtimeTimeSeconds * 38.0f);
		const DirectX::XMFLOAT3 rimColor = Lerp3(color, zone.m_deniedColor, Saturate(denied01 * 1.4f) * flicker);
		// 起動の波は白寄りにして、Bloom で強く光らせる。
		const DirectX::XMFLOAT3 burstColor = Lerp3(color, DirectX::XMFLOAT3(1.0f, 1.0f, 1.0f), 0.55f);

		RuntimeGroundIndicators::Indicator ind{};
		ind.kind = RuntimeGroundIndicators::Kind::UnlockZone;
		ind.origin = center;
		ind.range = zone.m_radius;
		ind.innerRadius = 0.0f;
		ind.arcDegrees = 360.0f;
		ind.baseColor = DirectX::XMFLOAT4(color.x, color.y, color.z, zone.m_color.w * vis);
		ind.accentColor = DirectX::XMFLOAT4(rimColor.x, rimColor.y, rimColor.z, vis);
		ind.edgeColor = DirectX::XMFLOAT4(burstColor.x, burstColor.y, burstColor.z, vis);
		ind.progress01 = Saturate(zone.m_runtimeActivation);
		ind.alert = zone.m_runtimeBurst01 >= 0.0f ? Saturate(zone.m_runtimeBurst01) : 0.0f;
		ind.time = zone.m_runtimeTimeSeconds;
		ind.scanStrength = zone.m_dashStrength;
		ind.rimStrength = zone.m_rimStrength;
		ind.ringThickness = zone.RimThickness();
		// 坂や段差には乗せたいが、壁や鎖の扉まで塗らないよう低めにする。
		ind.verticalFalloff = 1.0f;
		return ind;
	}
}

// ---- ゾーン1つぶんの更新と、自動の解除スポット ----
namespace
{
	// 解除スポットの円の縁と、鎖の箱の面との隙間（m）。扉の目の前から円が始まるようにする。
	constexpr float kAutoSpotGap = 0.15f;
	// 解除スポットの足元の床を探す範囲。鎖の箱の底から上下にこの距離（m）。
	constexpr float kAutoSpotGroundProbeUp = 1.0f;
	constexpr float kAutoSpotGroundProbeDown = 3.0f;
	// 箱の真上に基準がある時など、向きが決まらない時に使う遠くの点までの距離（m）。
	constexpr float kFarProbeDistance = 1000.0f;

	// 置いたゾーンと自動の解除スポットで共通の、1つぶんの更新。
	// eventEntity は音・演出 Cue を鳴らす Entity（置いたゾーンなら自分、自動なら鎖）。
	void UpdateOneZone(ECS::World& world, ECS::Entity eventEntity, bool emitNodeSignals,
		cmp_ChainUnlockZone& zone, const DirectX::XMFLOAT3& center,
		const std::vector<PlayerRef>& players, std::vector<std::string>& unlockedGroups, float step)
	{
		zone.SanitizeValues();
		FlushZoneEvents(world, eventEntity, zone, emitNodeSignals);
		if (!zone.m_enabled)
		{
			zone.m_runtimePlayerInside = false;
			return;
		}

		const PlayerRef* inside = FindPlayerInside(zone, center, players);
		const bool wasInside = zone.m_runtimePlayerInside;
		zone.m_runtimePlayerInside = inside != nullptr;

		cmp_ChainLock* chain = TargetChain(world, zone);
		if (!chain)
		{
			zone.m_runtimeStatus = zone.m_targetChainName.empty()
				? "対象の鎖が未設定"
				: "対象の鎖が見つからない: " + zone.m_targetChainName;
		}
		else if (!chain->m_enabled)
		{
			zone.m_runtimeStatus = "対象の鎖が無効";
		}
		else
		{
			switch (zone.GetState())
			{
			case cmp_ChainUnlockZone::State::Waiting:
				UpdateWaiting(world, zone, *chain, center, inside, wasInside);
				break;
			case cmp_ChainUnlockZone::State::Activating:
				UpdateActivating(zone, *chain, unlockedGroups, step);
				break;
			case cmp_ChainUnlockZone::State::Done:
				UpdateDone(zone, chain, step);
				break;
			default:
				break;
			}
		}

		AdvanceTimers(zone, step);
	}

	// まだ置かれている（拾われていない）合う鍵の位置。一番ふさわしい鍵を選ぶ。
	bool FindIdleKeyPosition(ECS::World& world, const cmp_ChainLock& chain, DirectX::XMFLOAT3& out)
	{
		int bestScore = 0;
		world.View<cmp_KeyItem, ECS::TransformComponent>(
			[&](ECS::Entity, cmp_KeyItem& key, ECS::TransformComponent& transform)
			{
				if (!key.m_enabled || !key.IsIdle()) return;
				const int score = key.KeyMatchScore(chain.m_requiredKeyId);
				if (score <= bestScore) return;
				bestScore = score;
				out = KeyChainShared::WorldPositionOf(transform);
			});
		return bestScore > 0;
	}

	// (x, z) の真下の床を fromY から toY へ向けて探す。見つかれば outY に高さを入れて true。
	bool RaycastGroundY(float x, float z, float fromY, float toY, float& outY)
	{
		const DirectX::XMFLOAT3 from(x, fromY, z);
		const DirectX::XMFLOAT3 to(x, toY, z);
		const Physics::CollisionGroup mask = Physics::CollisionGroup::Default | Physics::CollisionGroup::Static;
		const uint32_t typeMask =
			Physics::ToTypeMask(Physics::CollisionType::Default) |
			Physics::ToTypeMask(Physics::CollisionType::Ground) |
			Physics::ToTypeMask(Physics::CollisionType::Bump);
		Physics::RaycastHit hit{};
		if (!Physics::PhysicsWorld::Instance().RaycastIgnoringUserByGroupOnly(from, to, hit, nullptr, mask, typeMask))
			return false;
		if (!std::isfinite(hit.point.y)) return false;
		outY = hit.point.y;
		return true;
	}

	// 真下の床の高さ。床が見つからなければ fallbackY（鎖の箱の底）を返す。
	float FindGroundY(float x, float z, float fallbackY)
	{
		float y = fallbackY;
		RaycastGroundY(x, z, fallbackY + kAutoSpotGroundProbeUp, fallbackY - kAutoSpotGroundProbeDown, y);
		return y;
	}

	// 置いたゾーンの床探しの範囲。置いた位置から上下にこの距離（m）。
	// 下を長めにしてあるので、Entity を床より少し浮かせて置いても円は床に付く。
	constexpr float kZoneGroundProbeUp = 0.75f;
	constexpr float kZoneGroundProbeDown = 8.0f;
	// 置いた位置がこれ以上動いたら床を探し直す（m）。
	constexpr float kZoneResnapDistance = 0.01f;

	// 置いたゾーンの円の中心。「真下の床に合わせる」なら床の高さへ下ろす。
	// レイは置いた位置が動いた時だけ飛ばす。床が見つからない間は置いた位置を使い、毎フレーム探し直す
	// （シーンを読んだ直後は当たり判定がまだ無いことがあるため）。
	DirectX::XMFLOAT3 ResolveZoneCenter(cmp_ChainUnlockZone& zone, const DirectX::XMFLOAT3& placed)
	{
		if (!zone.m_snapToGround)
		{
			zone.m_runtimeCenter = placed;
			zone.m_runtimeCenterValid = true;
			zone.m_runtimeCenterSnapped = false;
			return placed;
		}
		const bool moved = KeyChainShared::DistanceSq(placed, zone.m_runtimeCenterSource) >
			kZoneResnapDistance * kZoneResnapDistance;
		if (zone.m_runtimeCenterValid && zone.m_runtimeCenterSnapped && !moved) return zone.m_runtimeCenter;

		zone.m_runtimeCenterSource = placed;
		zone.m_runtimeCenter = placed;
		zone.m_runtimeCenterValid = true;
		float groundY = placed.y;
		zone.m_runtimeCenterSnapped = RaycastGroundY(placed.x, placed.z,
			placed.y + kZoneGroundProbeUp, placed.y - kZoneGroundProbeDown, groundY);
		if (zone.m_runtimeCenterSnapped) zone.m_runtimeCenter.y = groundY;
		return zone.m_runtimeCenter;
	}

	// 解除スポットの中心を決める。鎖の箱の、基準点（鍵 or プレイヤー）に一番近い面のすぐ外。
	DirectX::XMFLOAT3 ComputeAutoSpotCenter(const cmp_ChainLock& chain, const Math::Matrix& chainWorld,
		const DirectX::XMFLOAT3& reference)
	{
		DirectX::XMFLOAT3 edge = KeyChainShared::ClosestPointOnChainBox(chain, chainWorld, reference);
		float dx = reference.x - edge.x;
		float dz = reference.z - edge.z;
		float len = std::sqrt(dx * dx + dz * dz);
		if (len < 1.0e-3f)
		{
			// 基準が箱の真上や中にある: 箱の中心から見た向きの側面を使う。
			const DirectX::XMFLOAT3 c = KeyChainShared::ChainBoxCenterWorld(chain, chainWorld);
			dx = reference.x - c.x;
			dz = reference.z - c.z;
			len = std::sqrt(dx * dx + dz * dz);
			if (len < 1.0e-3f)
			{
				// それでも決まらなければ鎖の正面（ローカル -Z）。
				dx = -chainWorld._31;
				dz = -chainWorld._33;
				len = (std::max)(std::sqrt(dx * dx + dz * dz), 1.0e-3f);
			}
			const DirectX::XMFLOAT3 farPoint(c.x + dx / len * kFarProbeDistance, c.y, c.z + dz / len * kFarProbeDistance);
			edge = KeyChainShared::ClosestPointOnChainBox(chain, chainWorld, farPoint);
		}

		const float offset = chain.m_autoUnlockSpotRadius + kAutoSpotGap;
		DirectX::XMFLOAT3 center(edge.x + dx / len * offset, edge.y, edge.z + dz / len * offset);
		// 高さ: 扉は地面に立っているので、箱の底を目安に真下の床を探す。
		const DirectX::XMFLOAT3 below(center.x, edge.y - kFarProbeDistance, center.z);
		const float boxBottomY = KeyChainShared::ClosestPointOnChainBox(chain, chainWorld, below).y;
		center.y = FindGroundY(center.x, center.z, boxBottomY);
		return center;
	}

	// 解除スポットの場所を決め直す。
	// 鍵がまだ置かれている間は毎フレーム決め直し（扉が動く・Edit 中に置き直す時も追従）、
	// 拾われた後は最後の場所に固定する。鍵が無い鎖は、最初に見つけたプレイヤーの側に固定する。
	void UpdateAutoSpotPlacement(ECS::World& world, cmp_ChainLock& chain, const ECS::TransformComponent& transform,
		const std::vector<PlayerRef>& players)
	{
		DirectX::XMFLOAT3 reference{};
		const bool fromKey = FindIdleKeyPosition(world, chain, reference);
		if (!fromKey)
		{
			if (chain.m_runtimeAutoSpotPlaced || players.empty()) return;
			reference = players.front().position;
		}
		chain.m_runtimeAutoSpotCenter = ComputeAutoSpotCenter(chain, transform.world, reference);
		chain.m_runtimeAutoSpotPlaced = true;
	}

	// 自動の解除スポットに、鎖側の設定と対象（自分）を写す。
	void SyncAutoSpot(ECS::Entity chainEntity, cmp_ChainLock& chain)
	{
		cmp_ChainUnlockZone& spot = chain.m_runtimeAutoSpot;
		spot.m_enabled = true;
		spot.m_radius = chain.m_autoUnlockSpotRadius;
		spot.m_runtimeTarget = chainEntity;
		spot.m_runtimeTargetFound = true;
	}

	// どの鎖が自動の解除スポットを出すかを決める。
	// 置いたゾーンがある鎖は出さない。連動グループは先頭の1本だけが出し、残りはその円に任せる。
	void AssignAutoSpots(ECS::World& world)
	{
		std::vector<std::string> hostedGroups;
		world.View<cmp_ChainLock>(
			[&](ECS::Entity, cmp_ChainLock& chain)
			{
				chain.m_runtimeAutoSpotHost = false;
				chain.m_runtimeAutoSpotByGroup = false;
				if (!chain.m_enabled || !chain.m_autoUnlockSpot || chain.m_runtimeUnlockZoneCount > 0) return;
				if (!chain.m_groupId.empty())
				{
					if (std::find(hostedGroups.begin(), hostedGroups.end(), chain.m_groupId) != hostedGroups.end())
					{
						chain.m_runtimeAutoSpotByGroup = true;
						return;
					}
					hostedGroups.push_back(chain.m_groupId);
				}
				chain.m_runtimeAutoSpotHost = true;
			});
	}

	// 自動の解除スポットを持つ鎖をまわす。
	template<class Fn>
	void ForEachAutoSpot(ECS::World& world, Fn&& fn)
	{
		world.View<cmp_ChainLock, ECS::TransformComponent>(
			[&](ECS::Entity entity, cmp_ChainLock& chain, ECS::TransformComponent& transform)
			{
				if (chain.m_runtimeAutoSpotHost) fn(entity, chain, transform);
			});
	}
}

namespace ChainUnlockZoneLogic
{
	void CountZonesPerChain(ECS::World& world)
	{
		world.View<cmp_ChainLock>([](ECS::Entity, cmp_ChainLock& chain) { chain.m_runtimeUnlockZoneCount = 0; });

		std::vector<std::string> zoneGroups;
		world.View<cmp_ChainUnlockZone>(
			[&](ECS::Entity, cmp_ChainUnlockZone& zone)
			{
				ResolveTarget(world, zone);
				if (!zone.m_enabled) return;
				cmp_ChainLock* chain = TargetChain(world, zone);
				if (!chain) return;
				++chain->m_runtimeUnlockZoneCount;
				if (!chain->m_groupId.empty()) zoneGroups.push_back(chain->m_groupId);
			});

		// 同じ連動グループの鎖もゾーン任せにする。
		// そうしないと、門の片側だけ近づくと外れて円の意味がなくなる。
		if (!zoneGroups.empty())
		{
			world.View<cmp_ChainLock>(
				[&](ECS::Entity, cmp_ChainLock& chain)
				{
					if (chain.m_runtimeUnlockZoneCount > 0 || chain.m_groupId.empty()) return;
					if (std::find(zoneGroups.begin(), zoneGroups.end(), chain.m_groupId) != zoneGroups.end())
						chain.m_runtimeUnlockZoneCount = 1;
				});
		}

		// 置いたゾーンが無い鎖には、自動の解除スポットを出す。
		AssignAutoSpots(world);
	}

	void UpdateZones(ECS::World& world, const std::vector<PlayerRef>& players,
		std::vector<std::string>& unlockedGroups, float step)
	{
		world.View<cmp_ChainUnlockZone, ECS::TransformComponent>(
			[&](ECS::Entity entity, cmp_ChainUnlockZone& zone, ECS::TransformComponent& transform)
			{
				UpdateOneZone(world, entity, true, zone, ResolveZoneCenter(zone, KeyChainShared::WorldPositionOf(transform)),
					players, unlockedGroups, step);
			});

		ForEachAutoSpot(world,
			[&](ECS::Entity entity, cmp_ChainLock& chain, ECS::TransformComponent& transform)
			{
				SyncAutoSpot(entity, chain);
				UpdateAutoSpotPlacement(world, chain, transform, players);
				if (!chain.m_runtimeAutoSpotPlaced) return;
				UpdateOneZone(world, entity, false, chain.m_runtimeAutoSpot, chain.m_runtimeAutoSpotCenter,
					players, unlockedGroups, step);
			});
	}

	void PushGroundIndicators(ECS::World& world)
	{
		struct Candidate
		{
			const cmp_ChainUnlockZone* zone;
			DirectX::XMFLOAT3 center;
			float cameraDistanceSq;
		};

		DirectX::XMFLOAT3 cameraPosition{};
		const Camera* camera = Camera::GetActiveCamera();
		if (camera)
		{
			const auto& cm = camera->GetCameraMatrix();
			cameraPosition = DirectX::XMFLOAT3(cm._41, cm._42, cm._43);
		}

		std::vector<Candidate> candidates;
		auto addCandidate = [&](const cmp_ChainUnlockZone& zone, const DirectX::XMFLOAT3& center)
		{
			if (!zone.IsVisible()) return;
			candidates.push_back({ &zone, center,
				camera ? KeyChainShared::DistanceSq(center, cameraPosition) : 0.0f });
		};
		world.View<cmp_ChainUnlockZone, ECS::TransformComponent>(
			[&](ECS::Entity, cmp_ChainUnlockZone& zone, ECS::TransformComponent& transform)
			{
				addCandidate(zone, ResolveZoneCenter(zone, KeyChainShared::WorldPositionOf(transform)));
			});
		ForEachAutoSpot(world,
			[&](ECS::Entity, cmp_ChainLock& chain, ECS::TransformComponent&)
			{
				if (chain.m_runtimeAutoSpotPlaced) addCandidate(chain.m_runtimeAutoSpot, chain.m_runtimeAutoSpotCenter);
			});
		if (candidates.empty()) return;

		// 円の数には上限があるので、カメラに近いものから出す。
		std::sort(candidates.begin(), candidates.end(),
			[](const Candidate& a, const Candidate& b) { return a.cameraDistanceSq < b.cameraDistanceSq; });
		const size_t count = (std::min)(candidates.size(), kMaxZoneIndicators);
		for (size_t i = 0; i < count; ++i)
		{
			RuntimeGroundIndicators::Push(BuildIndicator(*candidates[i].zone, candidates[i].center));
		}
	}

	void ResetForEdit(ECS::World& world, float step)
	{
		world.View<cmp_ChainUnlockZone, ECS::TransformComponent>(
			[&](ECS::Entity, cmp_ChainUnlockZone& zone, ECS::TransformComponent& transform)
			{
				zone.SanitizeValues();
				// Edit 中に床を作り直した時も追従させる。動かした時だけでなく毎回探し直す（Edit 中だけなので軽い）。
				zone.m_runtimeCenterValid = false;
				ResolveZoneCenter(zone, KeyChainShared::WorldPositionOf(transform));
				if (!zone.IsWaiting() || zone.m_runtimeVisibility < 1.0f || zone.m_runtimePlayerInside)
				{
					zone.ResetRuntime();
				}
				// Edit 中も破線や流れ込む波は動かしておく。置いた時の見た目をそのまま確かめられる。
				zone.m_runtimeTimeSeconds += step;
				zone.m_runtimeStatus = !zone.m_targetChainName.empty() && zone.m_runtimeTargetFound
					? "Edit中 / 対象: " + zone.m_targetChainName
					: "Edit中 / 対象の鎖を選んでください";
			});

		// 自動の解除スポットも Edit 中に出す。鍵や扉を動かすと円も付いてくる。
		const std::vector<PlayerRef> players = KeyChainShared::CollectPlayers(world);
		ForEachAutoSpot(world,
			[&](ECS::Entity entity, cmp_ChainLock& chain, ECS::TransformComponent& transform)
			{
				cmp_ChainUnlockZone& spot = chain.m_runtimeAutoSpot;
				if (!spot.IsWaiting() || spot.m_runtimeVisibility < 1.0f || spot.m_runtimePlayerInside)
				{
					spot.ResetRuntime();
				}
				chain.m_runtimeAutoSpotPlaced = false;
				SyncAutoSpot(entity, chain);
				UpdateAutoSpotPlacement(world, chain, transform, players);
				spot.SanitizeValues();
				spot.m_runtimeTimeSeconds += step;
			});
	}
}
