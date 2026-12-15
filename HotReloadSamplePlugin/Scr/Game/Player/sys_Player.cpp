#include "Pch.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Framework/Scene/SceneManager.h"
#include "Scr/Game/Shared/GameSharedState.h"
#include "Framework/Debug/CpuScopeProfiler.h"
#include "Framework/Runtime/RuntimeShadowQuery.h"
#include "Framework/Runtime/RuntimeGroundIndicators.h"
#include "sys_Player.h"
#include "Scr/Game/Player/PlayerCommon.h"
#include "Scr/Game/Player/PlayerActionState.h"
#include "Scr/Game/Player/Movement/PlayerCharacterController.h"
#include "Scr/Game/Player/Lighting/PlayerLightingZone.h"
#include "Scr/Game/Player/Editor/PlayerNodeFunctions.h"
#include "Scr/Game/Player/PlayerSignals.h"

using namespace PlayerRuntime;
using namespace PlayerSignals;

#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include "Scr/Game/Player/cmp_Player.h"
#include "Scr/Game/TimeControl/cmp_TimeController.h"
#include "Scr/Common/Move/cmp_ModelNodeFollower.h"
#include "Scr/Common/Move/EntityTransformUtility.h"
#include "Scr/Common/Move/sys_ModelNodeFollower.h"
#include "Scr/Game/LightZone/cmp_GameLightEmitter.h"
#include "Scr/Game/LightZone/cmp_ShadowZone.h"
#include "Scr/Game/LightZone/ShadowJudgeUtility.h"
#include "Scr/Game/Player/cmp_PlayerCamera.h"
#include "Scr/Game/Stage/cmp_StageViewCamera.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Render/cmp_SphereMorphEffect.h"
#include "Scr/Common/Physics/sys_PhysicsCollider.h"
#include "Scr/Common/Physics/cmp_Collider.h"
#include "Scr/Common/Physics/cmp_ModelBatchCollider.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Scr/Game/Presentation/GameSe.h"
#include "Framework/Platform/Win32PathUtils.h"

namespace HRGen_sys_Player
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_Player);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<sys_Player>();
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


ECS::sys_Player::~sys_Player()
{
	ClearNodeCollisionProxies();
}

uint32_t ECS::sys_Player::BuildNodeCollisionVersion(const cmp_Player& player)
{
	uint32_t h = 2166136261u;
	auto mix = [&h](uint32_t v)
	{
		h ^= v;
		h *= 16777619u;
	};
	auto mixFloat = [&mix](float v)
	{
		const int scaled = static_cast<int>(std::round(v * 10000.0f));
		mix(static_cast<uint32_t>(scaled));
	};

	mixFloat(player.m_capsuleRadius);
	mixFloat(player.m_capsuleHeight);
	mix(player.m_registerNodeCollider ? 1u : 0u);
	mix(static_cast<uint32_t>(player.m_nodeCollisionGroup));
	mix(static_cast<uint32_t>(player.m_nodeCollisionMask));
	mix(player.m_nodeCollisionTypeMask);
	return h == 0u ? 1u : h;
}

void ECS::sys_Player::DestroyNodeCollisionProxy(NodeCollisionProxy& proxy)
{
	const uint64_t currentEpoch = Physics::PhysicsWorld::Instance().GetRuntimeResetEpoch();
	const bool idsStillBelongToThisPhysicsWorld = (proxy.physicsEpoch != 0 && proxy.physicsEpoch == currentEpoch);
	if (idsStillBelongToThisPhysicsWorld && proxy.triggerId != 0)
	{
		Physics::PhysicsWorld::Instance().DestroyTrigger(proxy.triggerId);
	}
	proxy.triggerId = 0;
	proxy.physicsEpoch = currentEpoch;
	proxy.enabled = false;
	proxy.lastVersion = 0;
}

void ECS::sys_Player::ClearNodeCollisionProxies()
{
	for (auto& kv : m_nodeCollisionProxies)
	{
		DestroyNodeCollisionProxy(kv.second);
	}
	m_nodeCollisionProxies.clear();
}

void ECS::sys_Player::SyncNodeCollisionProxy(ECS::World& world, ECS::Entity entity, cmp_Player& player)
{
	NodeCollisionProxy& proxy = m_nodeCollisionProxies[entity];
	proxy.user.magic = ECS::sys_PhysicsCollider::ColliderUserData::kMagic;
	proxy.user.ownerSystem = nullptr;
	proxy.user.entity = entity;

	auto* transform = world.Get<ECS::TransformComponent>(entity);
	if (!player.m_registerNodeCollider || !transform)
	{
		DestroyNodeCollisionProxy(proxy);
		return;
	}

	SanitizeCharacterController(player);
	const MathVector3 capsuleCenter = GetCapsuleCenter(
		player,
		GetTransformWorldPosition(world, entity, *transform));
	if (!proxy.world)
	{
		proxy.world = std::make_unique<DirectX::SimpleMath::Matrix>(DirectX::SimpleMath::Matrix::Identity);
	}
	*proxy.world = DirectX::SimpleMath::Matrix::CreateTranslation(capsuleCenter.x, capsuleCenter.y, capsuleCenter.z);

	const uint64_t physicsEpoch = Physics::PhysicsWorld::Instance().GetRuntimeResetEpoch();
	if (proxy.physicsEpoch != physicsEpoch && proxy.triggerId != 0)
	{
		proxy.triggerId = 0;
		proxy.physicsEpoch = physicsEpoch;
		proxy.enabled = false;
		proxy.lastVersion = 0;
	}

	const uint32_t version = BuildNodeCollisionVersion(player);
	if (proxy.triggerId == 0 || proxy.lastVersion != version || proxy.physicsEpoch != physicsEpoch)
	{
		DestroyNodeCollisionProxy(proxy);
		proxy.physicsEpoch = physicsEpoch;
		proxy.triggerId = Physics::PhysicsWorld::Instance().CreateTrigger(
			proxy.world.get(),
			Physics::ShapeDesc::MakeCapsule((std::max)(0.001f, player.m_capsuleRadius), (std::max)(0.001f, player.m_capsuleHeight)),
			static_cast<Physics::CollisionGroup>(player.m_nodeCollisionGroup),
			static_cast<Physics::CollisionGroup>(player.m_nodeCollisionMask),
			&proxy.user,
			player.m_nodeCollisionTypeMask);
		proxy.lastVersion = version;
		proxy.enabled = (proxy.triggerId != 0);
	}
}


namespace
{
	bool AdvancePlayerSunExposure(ECS::World& world, ECS::Entity e, cmp_Player& player, float dt)
	{
		player.m_nightDamageAppliedThisFrame = false;
		if (GameSharedState::IsDebugPlayerInvincible())
		{
			player.m_disappearanceGauge = 0.0f;
			player.m_gameOver = false;
			return false;
		}
		if (GameSharedState::ConsumeDebugPlayerGameOverRequest())
		{
			// 自動計測用。日向で消え切った時と同じ状態・同じSignalにして、演出を本番と同じ順で流す。
			player.m_disappearanceGauge = 1.0f;
			player.m_gameOver = true;
			if (Debug::CpuScopeProfiler::IsEnabled()) Debug::CpuScopeProfiler::Record("Event/Player GameOver: debug request", 1.0);
			NODEGRAPH_SIGNAL(world, e, GameOver);
			return true;
		}
		if (!std::isfinite(dt) || dt <= 0.0f) return false;

		if (!player.m_shadow)
		{
			// 時間操作中（つまみUI・自動の巻き戻し/加速）は、日向のダメージを倍にする。
			constexpr float kTimeManipulationSunDamageScale = 2.0f;
			const float sunDamageScale = GameSharedState::IsTimeManipulationActive() ? kTimeManipulationSunDamageScale : 1.0f;
			const float damageSpeed = player.m_nightDangerActive
				? (std::max)(0.0f, player.m_nightDamageSpeed)
				: player.m_inDangerZone
					? (std::max)(0.0f, player.m_gameLightDamageSpeed)
					: player.m_disappearanceIncreaseSpeed * sunDamageScale;
			const float damageAmount = dt * damageSpeed;
			player.m_disappearanceGauge += damageAmount;
			player.m_nightDamageAppliedThisFrame = player.m_nightDangerActive && damageAmount > 0.0f;
			if (player.m_disappearanceGauge >= 1.0f)
			{
				player.m_disappearanceGauge = 1.0f;
				player.m_gameOver = true;
				if (Debug::CpuScopeProfiler::IsEnabled())
				{
					char info[96];
					std::snprintf(info, sizeof(info), "hour=%.2f night=%d", GamePauseState::GetTimeOfDayHour(), player.m_nightDangerActive ? 1 : 0);
					Debug::CpuScopeProfiler::Record("Event/Player GameOver: sun or night gauge", 1.0, info);
				}
				NODEGRAPH_SIGNAL(world, e, GameOver);
				return true;
			}
		}
		else
		{
			player.m_disappearanceGauge =
				(std::max)(0.0f, player.m_disappearanceGauge - dt * player.m_disappearanceDecreaseSpeed);
		}
		return false;
	}

	// プレイヤーは常に立った姿勢・縦横同じ倍率で始める。
	// 着地やクリア演出のつぶれ・傾きの途中でシーンが保存されると、ステージによって
	// ゴーストが斜めに傾いたり、平たく・細長くなったまま始まるため。
	// 向き（Yaw）と全体の大きさ（体積が同じ倍率）はそのまま残す。
	void NormalizeInitialPlayerPose(ECS::World& world, ECS::Entity e)
	{
		auto* tr = world.Get<ECS::TransformComponent>(e);
		if (!tr) return;
		Math::Vector3& rot = tr->transform.rotation;
		Math::Vector3& sc = tr->transform.scale;
		const float volume = std::fabs(sc.x * sc.y * sc.z);
		const float uniform = (std::isfinite(volume) && volume > 1.0e-6f) ? std::cbrt(volume) : 1.0f;
		const bool tilted = std::fabs(rot.x) > 1.0e-4f || std::fabs(rot.z) > 1.0e-4f;
		const bool uneven = std::fabs(sc.x - uniform) > 1.0e-3f || std::fabs(sc.y - uniform) > 1.0e-3f || std::fabs(sc.z - uniform) > 1.0e-3f;
		if (!tilted && !uneven) return;
		rot.x = 0.0f;
		rot.z = 0.0f;
		sc = Math::Vector3(uniform, uniform, uniform);
		tr->transform.matrixMode = false;
		tr->transform.MarkDirty();
		tr->dirty = true;
	}

	// 自動計測用。ギミックの上へ置いて動きを確かめる（PROJECT1_BENCH のツアーからだけ呼ばれる）。
	void ApplyBenchmarkTeleport(ECS::World& world, ECS::Entity e, cmp_Player& player)
	{
		float tx = 0.0f, ty = 0.0f, tz = 0.0f;
		if (GameSharedState::ConsumeDebugPlayerTeleport(tx, ty, tz))
		{
			if (auto* transform = world.Get<ECS::TransformComponent>(e))
			{
				WriteTransformWorldPosition(world, e, *transform, MathVector3(tx, ty, tz));
				player.m_verticalVelocity = 0.0f;
			}
		}
		if (Debug::CpuScopeProfiler::IsEnabled())
		{
			if (const auto* transform = world.Get<ECS::TransformComponent>(e))
				Debug::CpuScopeProfiler::Record("Player/world y (x100)", static_cast<double>(transform->world.Translation().y) * 100.0);
		}
	}

	// 演出中はCharacterController由来の落下・Jump/Fall Stateだけを抑止する。
	// Entity全体は停止しないので、NodeGraph / ModelAnimator / PlayerCamera は通常どおり更新される。
	void HoldPlayerForPresentation(cmp_Player& player)
	{
		player.m_verticalVelocity = 0.0f;
		player.m_jumpGravityProfileActive = false;
		player.m_jumpAirTimeSeconds = 0.0f;
		player.m_jumpDescendingTimeSeconds = 0.0f;
		player.m_groundRuntimeBallisticFallbackActive = false;
		player.m_hitWall = false;
		player.m_wallContactTimer = 0.0f;
		player.m_debugVerticalSimulationDt = 0.0f;
		player.m_debugVerticalAcceleration = 0.0f;
		player.m_debugVerticalMoveY = 0.0f;
	}

	// 自動計測（自動操縦）用に、Playerの今の様子を知らせる。
	void PublishBenchmarkPlayerState(ECS::World& world)
	{
		GameSharedState::DebugPlayerState state{};
		world.ViewAll<cmp_Player>([&](ECS::Entity e, cmp_Player& player)
			{
				if (state.valid) return;
				const auto* tr = world.Get<ECS::TransformComponent>(e);
				if (!tr) return;
				const auto p = tr->world.Translation();
				state.valid = true;
				state.x = p.x; state.y = p.y; state.z = p.z;
				state.grounded = player.m_grounded;
				state.gameOver = player.m_gameOver;
				state.goal = player.m_goal;
				state.shadow = player.m_shadow;
				state.gauge = player.m_disappearanceGauge;
			});
		GameSharedState::PublishDebugPlayerState(state);
	}
}


void ECS::sys_Player::Update(ECS::World& world, float dt)
{
	if (world.IsInitializationPass())
	{
		world.View<cmp_Player>([&](ECS::Entity e, cmp_Player&) { NormalizeInitialPlayerPose(world, e); });
		return;
	}

	bool automaticTimeOperation = false;
	world.ViewAll<ECS::cmp_TimeController>([&](ECS::Entity, ECS::cmp_TimeController& controller)
		{
			if (controller.enabled && controller.runtimeAutomaticMode != 0) automaticTimeOperation = true;
		});

	const bool explicitTimeManipulation = GameSharedState::IsTimeManipulationInputCaptured();
	const bool otherwiseFrozenByTime = (GamePauseState::IsTimePaused() || GamePauseState::IsTimeRewinding())
		&& !automaticTimeOperation;
	const float unscaledHazardDt = std::clamp(DELTA_TIME, 0.0f, 0.1f);
	const float normalPlayerDt = automaticTimeOperation ? unscaledHazardDt : dt;

	// 鉛直方向の運動は、実際に経過した描画フレーム時間に従わせる。
	// DELTA_TIMEはFpsCounterで安定化されており45〜75fpsを1/60秒へ寄せるため、そのまま重力に使うと
	// 落下が滑るように見える。水平方向は安定化dt、重力は生のQPC経過時間（時間操作の倍率は適用）を使い、
	// Alt+Tabや読み込みで極端に長いフレームになった時だけ安全なdtへ戻す。
	float rawVerticalFrameDt = static_cast<float>(FpsCounter::Instance().GetRawDeltaSeconds());
	if (!std::isfinite(rawVerticalFrameDt) || rawVerticalFrameDt <= 0.0f)
	{
		rawVerticalFrameDt = normalPlayerDt;
	}
	constexpr float kVerticalClockDiscontinuitySeconds = 0.20f;
	if (rawVerticalFrameDt > kVerticalClockDiscontinuitySeconds)
	{
		rawVerticalFrameDt = normalPlayerDt;
	}
	const float scaledRawVerticalDt = automaticTimeOperation
		? rawVerticalFrameDt
		: GamePauseState::ScaleGameplayDelta(rawVerticalFrameDt);
	const float continuousPlayerVerticalDt = std::clamp(scaledRawVerticalDt, 0.0f, kMaxVerticalSimulationDt);
	const float exposureDt = explicitTimeManipulation ? unscaledHazardDt : normalPlayerDt;
	const ECS::NightDangerEvaluation nightDanger = ResolveNightDangerEvaluation(world);
	// NodeGraph Executor(order 30000)はPlayer(order 1000)より後にStageStartを要求する。
	// Input Gateを演出全体の先行Latchとして使い、その1frameを含めてPlayer物理だけを止める。
	const bool stagePresentationLocked = IsStagePresentationInputGateLocked(world);
	// ステージがまだ始まっていない（読み込み画面の裏で、地形・草の配置などを準備している）間は、
	// プレイヤーを開始位置で待たせ、日なたの消えゲージ・影・夜の判定を一切進めない。
	// 以前はこの間も判定が進んでいたため、初回起動のように準備が長引くと、読み込み画面のままダメージの演出が出て、
	// 見えないうちに倒れていた（その後の読み込み直しは切り替え中のため無視され、真っ暗のまま止まっていた）。
	const bool stageNotStartedYet = !SceneManager::Instance().IsCurrentScenePresentationReady(&world);

	world.View<cmp_Player>([&](ECS::Entity e, cmp_Player& player)
		{
			ApplyBenchmarkTeleport(world, e, player);
			if (GameSharedState::IsDebugPlayerInvincible())
			{
				// 他Systemが同Frame内で値を書いても、Playerの既存GameOver入口へ
				// 流れ込まないよう毎Updateで安全状態へ戻す。
				player.m_disappearanceGauge = 0.0f;
				player.m_gameOver = false;
				player.m_nightDamageAppliedThisFrame = false;
			}
			SyncNodeCollisionProxy(world, e, player);

			if (player.m_gameOver)
			{
				// 既に倒れている間に来た計測用のゲームオーバー要求は捨てる。
				// 残すと読み込み直した次のステージで即座に倒れ、もう一度読み込み直してしまう。
				(void)GameSharedState::ConsumeDebugPlayerGameOverRequest();
				NODEGRAPH_SIGNAL(world, e, GameOver);
				return;
			}
			if (player.m_goal)
			{
				// 「Clear.Enter」なので入った1回だけ。毎フレーム出すと、ノードグラフの
				// 「Stage BGM を止める → Goal_Clear を鳴らす」が流れ直し、達成の音が終わるたびに鳴り直していた。
				if (!player.m_runtimeClearSignalSent)
				{
					player.m_runtimeClearSignalSent = true;
					NODEGRAPH_SIGNAL(world, e, GameClear);
				}
				return;
			}
			player.m_runtimeClearSignalSent = false;

			if (stagePresentationLocked || stageNotStartedYet)
			{
				// StageStart が完了してUnlockされるまでは開始位置を保持し、
				// Unlock後の最初の通常frameから重力で自然に落下する。
				HoldPlayerForPresentation(player);
				return;
			}

			if (explicitTimeManipulation)
			{
				// 時間操作UI中も影・夜ダメージ判定は止めない。
				UpdatePlayerShadow(world, e, player, true, nightDanger);
				SyncNodeCollisionProxy(world, e, player);
				AdvancePlayerSunExposure(world, e, player, exposureDt);
				return;
			}

			// Player移動が停止中でも、見た目の夜影が消えているなら夜ダメージだけは止めない。
			if (otherwiseFrozenByTime)
			{
				if (nightDanger.danger)
				{
					UpdatePlayerShadow(world, e, player, true, nightDanger);
					SyncNodeCollisionProxy(world, e, player);
					AdvancePlayerSunExposure(world, e, player, unscaledHazardDt);
				}
				return;
			}

			const bool physicsSynchronizedByController = UpdateCharacterController(
				world, e, player, normalPlayerDt, continuousPlayerVerticalDt, true);
			UpdatePlayerShadow(world, e, player, physicsSynchronizedByController, nightDanger);
			// CollisionNodeのPostUpdateが読む前に、Player登録Triggerも最終位置へ同期する。
			SyncNodeCollisionProxy(world, e, player);
			AdvancePlayerSunExposure(world, e, player, nightDanger.danger ? unscaledHazardDt : normalPlayerDt);
		});

	PublishBenchmarkPlayerState(world);

	for (auto it = m_nodeCollisionProxies.begin(); it != m_nodeCollisionProxies.end();)
	{
		const ECS::Entity entity = it->first;
		const bool alive = world.IsAlive(entity);
		const bool hasPlayer = alive && world.Has<cmp_Player>(entity);
		if (!hasPlayer)
		{
			DestroyNodeCollisionProxy(it->second);
			it = m_nodeCollisionProxies.erase(it);
		}
		else ++it;
	}
}


void Register_sys_Player(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_Player, 1000, &HRGen_sys_Player::InstallFeature);
	}

	PlayerNodeFunctions::RegisterNodeFunctions(ownerId);
	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_Player, &HRGen_sys_Player::Cmd_Rebuild);
	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_Player::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_Player::kTypeKey);
		host.Log(message.c_str());
	}
}
