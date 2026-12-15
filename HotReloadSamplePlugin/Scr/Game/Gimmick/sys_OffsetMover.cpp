#include "Pch.h"
#include "Scr/Game/Gimmick/sys_OffsetMover.h"
#include "Scr/Common/Node/cmp_NodeGraph.h"
#include "Scr/Game/Shared/GameUpdateLimits.h"

#include "Scr/Game/Gimmick/cmp_ChainLock.h"
#include "Scr/Game/Gimmick/cmp_OffsetMover.h"
#include "Scr/Game/Player/cmp_Player.h"
#include "Scr/Game/Gimmick/cmp_TreeGrowth.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Move/EntityTransformUtility.h"
#include "Scr/Game/Gimmick/MoverOffsetUtility.h"
#include "Scr/Game/Gimmick/MoverRiderUtility.h"
#include "Scr/Common/Physics/sys_PhysicsCollider.h"
#include "Framework/Debug/CpuScopeProfiler.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Scr/Game/Presentation/GameSe.h"
#include "Scr/Game/Shared/GameSharedState.h"

NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(
	OffsetMoverReachedEnd,
	cmp_OffsetMover,
	"OffsetMover.ReachedEnd",
	"移動先へ着いた",
	"Offset Mover",
	"移動先へ到達した瞬間に発火します。扉が開ききった時のSEなどをつなぎます。")

NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(
	OffsetMoverReachedStart,
	cmp_OffsetMover,
	"OffsetMover.ReachedStart",
	"開始位置へ戻った",
	"Offset Mover",
	"開始位置へ戻った瞬間に発火します。")

NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(
	OffsetMoverStarted,
	cmp_OffsetMover,
	"OffsetMover.Started",
	"動き出した",
	"Offset Mover",
	"どちらの向きでも、動き始めた瞬間に発火します。動作音をここへつなぎます。")

namespace
{
	// 1フレームで進める上限。ウィンドウドラッグやブレークポイント復帰の
	// 大きなdtで、床がPlayerをすり抜けて反対側へ飛ぶのを防ぐ。

	bool ShouldRunGameSimulationSafe()
	{
		try
		{
			return EditorRuntimeState::ShouldRunGameSimulation();
		}
		catch (...)
		{
			// 判定できない時に Transform を書き換えると配置データを壊すため、
			// 安全側で Edit 中として扱う。
			return false;
		}
	}

	ECS::Entity FindEntityByNameInWorld(ECS::World& world, const std::string& name)
	{
		if (name.empty()) return {};
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene || &scene->GetECS() != &world) return {};
		for (auto& obj : scene->GetECSGameObjects())
		{
			if (!obj.IsValid()) continue;
			const ECS::Entity entity = obj.Handle();
			if (world.IsAlive(entity) && obj.GetName() == name) return entity;
		}
		return {};
	}

	// 成長に合わせて動く時の、追いかける先の進行度（0〜1）。
	// 木が見つからない・まだ初期化されていない間は、今の進行度のまま動かさない。
	float ResolveGrowthTarget01(ECS::World& world, cmp_OffsetMover& mover)
	{
		if (!mover.m_runtimeGrowthEntityResolved || !world.IsAlive(mover.m_runtimeGrowthEntity) ||
			!world.Has<ECS::cmp_TreeGrowth>(mover.m_runtimeGrowthEntity))
		{
			mover.m_runtimeGrowthEntity = FindEntityByNameInWorld(world, mover.m_growthEntityName);
			mover.m_runtimeGrowthEntityResolved = world.IsAlive(mover.m_runtimeGrowthEntity) &&
				world.Has<ECS::cmp_TreeGrowth>(mover.m_runtimeGrowthEntity);
		}
		const auto* tree = mover.m_runtimeGrowthEntityResolved
			? world.Get<ECS::cmp_TreeGrowth>(mover.m_runtimeGrowthEntity) : nullptr;
		if (!tree)
		{
			mover.m_runtimeStatus = "木が見つからない: " + mover.m_growthEntityName;
			return mover.m_runtimeProgress01;
		}
		if (!tree->runtimeInitialized) return mover.m_runtimeProgress01;
		if (Debug::CpuScopeProfiler::IsEnabled())
			Debug::CpuScopeProfiler::Record("OffsetMover/growth tree hours (x100)", static_cast<double>(tree->runtimeAccumulatedHours) * 100.0);

		if (mover.m_growthTrigger == static_cast<int>(cmp_OffsetMover::GrowthTrigger::VisibleStage))
		{
			// 見えているモデルで決める。内部の育ち具合は苗の見た目のうちから増えていくので、
			// それに合わせると「まだ苗なのに床が動く」ことになる。切り替え演出が終わって
			// 木のモデルが見えた時点で動き出し、枯れ木が見えた・苗へ戻った時点で戻る。
			const int displayed = tree->runtimeDisplayedStage;
			if (displayed < 0) return mover.m_runtimeProgress01;
			const int trigger = (mover.m_growthTriggerStage < 0)
				? tree->StageCountSafe() - 1
				: (std::min)(mover.m_growthTriggerStage, tree->StageCountSafe() - 1);
			if (tree->IsWitherStage(displayed)) return mover.m_growthWitherReturns ? 0.0f : 1.0f;
			return displayed >= trigger ? 1.0f : 0.0f;
		}

		const float span = mover.m_growthTo - mover.m_growthFrom;
		float t = (std::fabs(span) < 1.0e-4f)
			? (tree->runtimeProgress >= mover.m_growthTo ? 1.0f : 0.0f)
			: std::clamp((tree->runtimeProgress - mover.m_growthFrom) / span, 0.0f, 1.0f);
		// 枯れ木は実時間ですぐ縮む。その縮み具合に合わせて下ろし、縮みきったら開始位置。
		if (mover.m_growthWitherReturns && tree->runtimeWitherT >= 0.0f)
		{
			t *= 1.0f - std::clamp(tree->runtimeWitherShrink01, 0.0f, 1.0f);
		}
		return std::isfinite(t) ? t : mover.m_runtimeProgress01;
	}

	// 成長に合わせて進行度を動かす。Move To End / Start の代わりにこちらで状態と合図を作る。
	// 合図は普段の Offset Mover と同じ（動き出した / 移動先へ着いた / 開始位置へ戻った）なので、
	// 動作音や着いた時のSEは今までと同じノードでつなげる。
	void UpdateGrowthFollow(ECS::World& world, ECS::Entity entity, cmp_OffsetMover& mover, float step)
	{
		constexpr float kRestEpsilon = 1.0e-4f;
		const float target = ResolveGrowthTarget01(world, mover);
		mover.m_runtimeGrowthTarget01 = target;
		if (!mover.m_runtimeGrowthSnapped)
		{
			const auto* tree = mover.m_runtimeGrowthEntityResolved
				? world.Get<ECS::cmp_TreeGrowth>(mover.m_runtimeGrowthEntity) : nullptr;
			if (tree && tree->runtimeInitialized)
			{
				mover.m_runtimeProgress01 = std::clamp(target, 0.0f, 1.0f);
				mover.m_runtimeGrowthSnapped = true;
			}
		}

		const float before = mover.m_runtimeProgress01;
		const float maxStep = step / (std::max)(mover.m_moveSeconds, 0.01f);
		float next = before;
		if (target > before) next = (std::min)(before + maxStep, target);
		else if (target < before) next = (std::max)(before - maxStep, target);
		mover.m_runtimeProgress01 = std::clamp(next, 0.0f, 1.0f);

		const bool wasMoving = mover.IsMoving();
		if (next > before + 1.0e-6f)
		{
			mover.m_runtimeState = static_cast<int>(cmp_OffsetMover::State::MovingToEnd);
			mover.m_runtimeStatus = "木の成長に合わせて移動先へ";
		}
		else if (next < before - 1.0e-6f)
		{
			mover.m_runtimeState = static_cast<int>(cmp_OffsetMover::State::MovingToStart);
			mover.m_runtimeStatus = "木の成長に合わせて開始位置へ";
		}
		else
		{
			// 途中で止まっている間は「動いている」扱いにしない（地鳴りの演出などが鳴り続けないように）。
			mover.m_runtimeState = static_cast<int>(next >= 0.5f
				? cmp_OffsetMover::State::AtEnd : cmp_OffsetMover::State::AtStart);
			if (mover.m_runtimeStatus.rfind("木が見つからない", 0) != 0)
				mover.m_runtimeStatus = "木の成長に合わせて停止中";
		}

		// 自動計測（PROJECT1_BENCH）の時だけ、進行度を内訳へ残す。上がりきった / 下りたを Play せずに確かめるため。
		if (Debug::CpuScopeProfiler::IsEnabled())
		{
			const std::string entityTag = "entity " + std::to_string(entity.index);
			Debug::CpuScopeProfiler::Record("OffsetMover/growth progress (x1000)", static_cast<double>(mover.m_runtimeProgress01) * 1000.0, entityTag.c_str());
			if (next < before - 1.0e-6f) Debug::CpuScopeProfiler::Record("OffsetMover/growth descending (frames)", 1.0);
			if (next > before + 1.0e-6f) Debug::CpuScopeProfiler::Record("OffsetMover/growth ascending (frames)", 1.0);
		}

		if (!wasMoving && mover.IsMoving()) NODEGRAPH_SIGNAL(world, entity, OffsetMoverStarted);
		if (before < 1.0f - kRestEpsilon && next >= 1.0f - kRestEpsilon) NODEGRAPH_SIGNAL(world, entity, OffsetMoverReachedEnd);
		if (before > kRestEpsilon && next <= kRestEpsilon) NODEGRAPH_SIGNAL(world, entity, OffsetMoverReachedStart);
	}

	// Move Offset（ワールドでの移動量）を、ローカル位置へ足す量へ直す。
	// 親の回転・拡縮を打ち消すので、Inspector の数字どおりの距離・向きに動く（MoverOffsetUtility.h）。
	DirectX::XMFLOAT3 ResolveMoveOffset(ECS::World& world, const cmp_OffsetMover& mover, const ECS::TransformComponent& transform)
	{
		return MoverOffsetUtility::OffsetToLocal(world, transform, mover.m_moveOffset, mover.m_offsetUsesRotation);
	}

	void ApplyLocalPosition(ECS::World& world, ECS::Entity entity, ECS::TransformComponent& transform,
		const DirectX::XMFLOAT3& localPosition)
	{
		// Kinematic Body の同期は world 行列を見るので、位置を書いた後に world も作り直す。
		//
		// 行列モードを崩さずに平行移動だけ差し替える。TRSモードへ戻すと、
		// 回して置いた床や天井（ピッチ±90度付近／非一様スケール＋回転）が
		// Play開始の瞬間に別の姿勢へ化ける。
		transform.transform.SetLocalPositionPreservingMatrix(
			Math::Vector3(localPosition.x, localPosition.y, localPosition.z));
		transform.world = ECS::EntityTransformUtility::BuildFreshWorld(world, entity);
		transform.dirty = true;
	}

}

namespace
{
	// 自動計測（PROJECT1_BENCH_FORCE_MOVERS=1）用。開始時のワールド位置を覚え、
	// 移動先へ着いた時に「実際に動いた量」と Move Offset を並べて記録する。
	bool BenchForceMovers()
	{
		static const bool enabled = []()
		{
			wchar_t v[8]{};
			return ::GetEnvironmentVariableW(L"PROJECT1_BENCH_FORCE_MOVERS", v, 8) > 0 && v[0] == L'1';
		}();
		return enabled;
	}

	std::unordered_map<uint64_t, DirectX::XMFLOAT3>& BenchMoverStartWorld()
	{
		static std::unordered_map<uint64_t, DirectX::XMFLOAT3> starts;
		return starts;
	}

	uint64_t BenchMoverKey(ECS::Entity e)
	{
		return (static_cast<uint64_t>(e.index) << 32) | static_cast<uint64_t>(e.generation);
	}

	void BenchRecordMoverArrival(ECS::World& world, ECS::Entity entity, const DirectX::XMFLOAT3& offset, const char* kind)
	{
		if (!Debug::CpuScopeProfiler::IsEnabled()) return;
		auto& starts = BenchMoverStartWorld();
		const auto it = starts.find(BenchMoverKey(entity));
		if (it == starts.end()) return;
		const Math::Vector3 now = ECS::EntityTransformUtility::BuildFreshWorld(world, entity).Translation();
		std::string name;
		if (BaseScene* scene = SceneManager::Instance().GetCurrentScene())
		{
			for (auto& obj : scene->GetECSGameObjects())
			{
				if (obj.IsValid() && obj.Handle() == entity) { name = obj.GetName(); break; }
			}
		}
		char info[320];
		std::snprintf(info, sizeof(info), "%s %s moved=(%.2f, %.2f, %.2f) offset=(%.2f, %.2f, %.2f)",
			kind, name.c_str(), now.x - it->second.x, now.y - it->second.y, now.z - it->second.z, offset.x, offset.y, offset.z);
		Debug::CpuScopeProfiler::Record("Event/Mover arrived", 1.0, info);
	}
}

void BenchNoteMoverStart(ECS::World& world, ECS::Entity entity)
{
	if (!BenchForceMovers()) return;
	const Math::Vector3 p = ECS::EntityTransformUtility::BuildFreshWorld(world, entity).Translation();
	BenchMoverStartWorld()[BenchMoverKey(entity)] = DirectX::XMFLOAT3(p.x, p.y, p.z);
}

void BenchNoteMoverArrival(ECS::World& world, ECS::Entity entity, const DirectX::XMFLOAT3& offset, const char* kind)
{
	if (!BenchForceMovers()) return;
	BenchRecordMoverArrival(world, entity, offset, kind);
}

namespace
{
	// ---- 自動計測: 動く床に乗ったまま往復させ、めり込み・すり抜けを記録する ----
	//   PROJECT1_BENCH_MOVER_PINGPONG=1 … 合図で動く床を、端に着いて 1.5 秒たったら逆へ動かし続ける
	//   PROJECT1_BENCH_RIDE_MOVER=k     … k 番目（0 始まり）のモデル付き OffsetMover の上へ Player を置く
	//   PROJECT1_BENCH_RIDE_EDGE=fx,fz  … 置く位置を、箱の中心から半幅×fx / ×fz ずらす（縁に立たせる）
	std::string BenchEnvUtf8(const wchar_t* name)
	{
		wchar_t v[128]{};
		const DWORD n = ::GetEnvironmentVariableW(name, v, 128);
		if (n == 0 || n >= 128) return {};
		std::string out;
		for (DWORD i = 0; i < n; ++i) out.push_back(static_cast<char>(v[i]));
		return out;
	}

	bool BenchMoverPingPong()
	{
		static const bool enabled = BenchEnvUtf8(L"PROJECT1_BENCH_MOVER_PINGPONG") == "1";
		return enabled;
	}

	int BenchRideMoverIndex()
	{
		static const int index = []() { const std::string v = BenchEnvUtf8(L"PROJECT1_BENCH_RIDE_MOVER"); return v.empty() ? -1 : std::atoi(v.c_str()); }();
		return index;
	}

	std::string BenchEntityName(ECS::Entity entity)
	{
		if (BaseScene* scene = SceneManager::Instance().GetCurrentScene())
		{
			for (auto& obj : scene->GetECSGameObjects())
			{
				if (obj.IsValid() && obj.Handle() == entity) return obj.GetName();
			}
		}
		return {};
	}

	struct BenchMoverWatch
	{
		bool embedded = false;
		float maxDepth = 0.0f;
		int embeddedFrames = 0;
		bool wasOnTop = false;
		float pingPongTimer = 0.0f;
		bool listed = false;
	};

	std::unordered_map<uint64_t, BenchMoverWatch>& BenchMoverWatches()
	{
		static std::unordered_map<uint64_t, BenchMoverWatch> watches;
		return watches;
	}

	uint32_t g_benchFramesSinceInit = 0;
	bool g_benchRideTeleported = false;

	void BenchPingPong(cmp_OffsetMover& mover, ECS::Entity entity, float step)
	{
		if (!BenchMoverPingPong() || mover.m_followGrowth) return;
		BenchMoverWatch& w = BenchMoverWatches()[BenchMoverKey(entity)];
		const auto state = mover.GetState();
		if (state != cmp_OffsetMover::State::AtEnd && state != cmp_OffsetMover::State::AtStart) { w.pingPongTimer = 0.0f; return; }
		w.pingPongTimer += step;
		if (w.pingPongTimer < 1.5f) return;
		w.pingPongTimer = 0.0f;
		if (state == cmp_OffsetMover::State::AtEnd) mover.MoveToStart();
		else mover.MoveToEnd();
	}

	// 動かす前（= 前フレームの Player の処理が終わった後）の位置関係を見る。
	void BenchWatchMover(ECS::World& world, ECS::Entity moverEntity, int moverIndex)
	{
		if (!Debug::CpuScopeProfiler::IsEnabled() || BenchRideMoverIndex() < 0) return;
		using namespace DirectX;
		const Math::Matrix moverWorld = ECS::EntityTransformUtility::BuildFreshWorld(world, moverEntity);
		MoverRider::MoverBox box{};
		if (!MoverRider::BuildMoverBox(world, moverEntity, moverWorld, 0.0f, box)) return;
		const XMVECTOR up = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
		const float boxTop = box.center.y + MoverRider::BoxExtentAlong(box, up);
		const float boxBottom = box.center.y - MoverRider::BoxExtentAlong(box, up);
		const bool selected = moverIndex == BenchRideMoverIndex();

		world.View<cmp_Player, ECS::TransformComponent>(
			[&](ECS::Entity playerEntity, cmp_Player& player, ECS::TransformComponent&)
			{
				const MoverRider::PlayerCapsule capsule = MoverRider::ResolvePlayerCapsule(player);
				const Math::Vector3 p = ECS::EntityTransformUtility::BuildFreshWorld(world, playerEntity).Translation();
				const XMVECTOR position = XMVectorSet(p.x, p.y, p.z, 1.0f);
				const float footY = p.y + capsule.centerOffsetY - capsule.halfHeight - capsule.radius;
				const float headY = p.y + capsule.centerOffsetY + capsule.halfHeight + capsule.radius;

				// 上から見て箱の範囲内か。
				const XMVECTOR flat = XMVectorSet(p.x, box.center.y, p.z, 1.0f);
				const bool insideFootprint = XMVectorGetX(XMVector3Length(XMVectorSubtract(MoverRider::ClosestPointOnBox(box, flat), flat))) <= 1.0e-3f;

				BenchMoverWatch& w = BenchMoverWatches()[BenchMoverKey(moverEntity)];
				const std::string tag = "mover#" + std::to_string(moverIndex) + " " + BenchEntityName(moverEntity);

				// 0. 置く少し前に、どの番号がどの床かを一覧で残す。
				if (g_benchFramesSinceInit >= 200 && !w.listed)
				{
					w.listed = true;
					const auto* m = world.Get<cmp_OffsetMover>(moverEntity);
					char info[256];
					std::snprintf(info, sizeof(info), "%s center (%.2f, %.2f, %.2f) top %.2f offset (%.2f, %.2f, %.2f) sec %.2f growth %d",
						tag.c_str(), box.center.x, box.center.y, box.center.z, boxTop,
						m ? m->m_moveOffset.x : 0.0f, m ? m->m_moveOffset.y : 0.0f, m ? m->m_moveOffset.z : 0.0f,
						m ? m->m_moveSeconds : 0.0f, m && m->m_followGrowth ? 1 : 0);
					Debug::CpuScopeProfiler::Record("Event/MoverTest list", 1.0, info);
				}

				// 1. 最初の一度だけ、選んだ床の上へ置く（開始演出が終わるのを待つ）。
				if (selected && !g_benchRideTeleported && g_benchFramesSinceInit >= 240)
				{
					g_benchRideTeleported = true;
					float fx = 0.0f, fz = 0.0f;
					const std::string edge = BenchEnvUtf8(L"PROJECT1_BENCH_RIDE_EDGE");
					if (!edge.empty()) sscanf_s(edge.c_str(), "%f,%f", &fx, &fz);
					const float hx = MoverRider::BoxExtentAlong(box, XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f));
					const float hz = MoverRider::BoxExtentAlong(box, XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f));
					const float tx = box.center.x + hx * fx;
					const float tz = box.center.z + hz * fz;
					const float ty = boxTop + 0.05f + (capsule.centerOffsetY > 0.0f ? 0.0f : capsule.halfHeight + capsule.radius);
					GameSharedState::RequestDebugPlayerTeleport(tx, ty, tz);
					char info[256];
					std::snprintf(info, sizeof(info), "%s at (%.2f, %.2f, %.2f) boxTop %.2f half (%.2f, %.2f)", tag.c_str(), tx, ty, tz, boxTop, hx, hz);
					Debug::CpuScopeProfiler::Record("Event/MoverTest teleport", 1.0, info);
					return;
				}

				// 2. めり込み: カプセルが箱の中へ 3cm 以上入っている。
				const float depth = capsule.radius - MoverRider::CapsuleBoxDistance(box, capsule, position);
				const bool embedded = depth > 0.03f;
				if (embedded)
				{
					++w.embeddedFrames;
					if (!w.embedded || depth > w.maxDepth + 0.05f)
					{
						char info[256];
						std::snprintf(info, sizeof(info), "%s depth %.3f foot %.3f top %.3f grounded %d", tag.c_str(), depth, footY, boxTop, player.m_grounded ? 1 : 0);
						Debug::CpuScopeProfiler::Record(w.embedded ? "Event/MoverTest embedded deeper" : "Event/MoverTest embedded", depth * 1000.0, info);
						w.maxDepth = (std::max)(w.maxDepth, depth);
					}
					w.embedded = true;
				}
				else if (w.embedded)
				{
					char info[160];
					std::snprintf(info, sizeof(info), "%s frames %d maxDepth %.3f", tag.c_str(), w.embeddedFrames, w.maxDepth);
					Debug::CpuScopeProfiler::Record("Event/MoverTest embedded end", 1.0, info);
					w.embedded = false;
					w.maxDepth = 0.0f;
					w.embeddedFrames = 0;
				}

				// 3. すり抜け: 前フレームは上に立っていたのに、今は箱より下にいる。
				if (w.wasOnTop && insideFootprint && headY < boxBottom + 0.05f)
				{
					char info[200];
					std::snprintf(info, sizeof(info), "%s foot %.3f bottom %.3f", tag.c_str(), footY, boxBottom);
					Debug::CpuScopeProfiler::Record("Event/MoverTest fell through", 1.0, info);
				}
				w.wasOnTop = insideFootprint && footY >= boxTop - 0.05f && footY <= boxTop + 0.25f;

				if (selected)
				{
					Debug::CpuScopeProfiler::Record("MoverTest/foot-top gap (mm+100000)", static_cast<double>(footY - boxTop) * 1000.0 + 100000.0,
						insideFootprint ? (player.m_grounded ? "inside grounded" : "inside air") : "outside");
				}
			});
	}
}

void ECS::sys_OffsetMover::PreUpdate(World& world, float dt)
{
	if (!ShouldRunGameSimulationSafe()) return;
	if (!std::isfinite(dt)) return;

	const float step = std::clamp(dt, 0.0f, GameUpdateLimits::kMaxDeltaSeconds);
	++g_benchFramesSinceInit;
	int benchMoverIndex = 0;

	world.View<cmp_OffsetMover, TransformComponent>(
		[&](Entity entity, cmp_OffsetMover& mover, TransformComponent& transform)
		{
			mover.SanitizeValues();
			if (BenchRideMoverIndex() >= 0 && world.Has<ECS::cmp_ModelRenderer>(entity))
			{
				BenchWatchMover(world, entity, benchMoverIndex);
				++benchMoverIndex;
			}

			if (!mover.m_runtimeInitialized)
			{
				// Play 開始時のローカル位置が基準。以後この値は動かさない。
				mover.m_runtimeStartPosition = {
					transform.transform.position.x,
					transform.transform.position.y,
					transform.transform.position.z
				};
				mover.m_runtimeInitialized = true;
				if (mover.m_startAtEnd) mover.SnapToEnd();
				else                    mover.SnapToStart();
				mover.m_runtimeStatus = "開始位置を記録";
				BenchNoteMoverStart(world, entity);
				if (BenchForceMovers() && !mover.m_followGrowth && !mover.m_startAtEnd) mover.MoveToEnd();
				// 読み込み直し（リトライ）のたびに、床へ置き直すまでの待ちを数え直す。
				g_benchFramesSinceInit = 0;
				g_benchRideTeleported = false;
				BenchMoverWatches().clear();
			}
			BenchPingPong(mover, entity, step);

			if (!mover.m_enabled)
			{
				mover.m_runtimeStatus = "無効";
				return;
			}

			// 鎖で施錠中はその場で止める。Move To End などの指示は受け付けたまま残すので、
			// 鎖が外れた時点で、日向スイッチ等が出していた向きへ動き出す。
			if (cmp_ChainLock::IsGimmickFrozen(world, entity))
			{
				mover.m_runtimeStatus = "鎖で止められている";
				return;
			}

			// 動き出しの合図は、状態を変えた側が立てて System が1回だけ流す。
			if (mover.m_runtimeStartedThisFrame)
			{
				mover.m_runtimeStartedThisFrame = false;
				// 扉・壁が動き出した（鍵や装置で開いた）。成長に合わせて動く足場（上の経路）では鳴らさない。
				NODEGRAPH_SIGNAL(world, entity, OffsetMoverStarted);
				// 音・演出はこのイベントの受信ノードが出す。
			}

			const float speed = 1.0f / (std::max)(mover.m_moveSeconds, 0.01f);

			if (mover.m_followGrowth) UpdateGrowthFollow(world, entity, mover, step);
			else switch (mover.GetState())
			{
			case cmp_OffsetMover::State::MovingToEnd:
				mover.m_runtimeProgress01 = (std::min)(mover.m_runtimeProgress01 + step * speed, 1.0f);
				mover.m_runtimeStatus = "移動先へ";
				if (mover.m_runtimeProgress01 >= 1.0f)
				{
					mover.m_runtimeState = static_cast<int>(cmp_OffsetMover::State::AtEnd);
					mover.m_runtimeAutoReturnTimer = 0.0f;
					if (mover.m_latchAtEnd) mover.m_runtimeLatched = true;
					mover.m_runtimeStatus = "移動先";
					NODEGRAPH_SIGNAL(world, entity, OffsetMoverReachedEnd);
					// 位置はこの後で書くので、記録は1フレーム後の下（ApplyLocalPosition の後）で行う。
					mover.m_runtimeReachedEndThisFrame = true;
				}
				break;

			case cmp_OffsetMover::State::MovingToStart:
				mover.m_runtimeProgress01 = (std::max)(mover.m_runtimeProgress01 - step * speed, 0.0f);
				mover.m_runtimeStatus = "開始位置へ";
				if (mover.m_runtimeProgress01 <= 0.0f)
				{
					mover.m_runtimeState = static_cast<int>(cmp_OffsetMover::State::AtStart);
					mover.m_runtimeAutoReturnTimer = 0.0f;
					mover.m_runtimeStatus = "開始位置";
					NODEGRAPH_SIGNAL(world, entity, OffsetMoverReachedStart);
				}
				break;

			case cmp_OffsetMover::State::AtEnd:
				// 自動で戻る指定があれば、着いてからの時間を数える。
				if (mover.m_autoReturnSeconds > 0.0f && !(mover.m_latchAtEnd && mover.m_runtimeLatched))
				{
					mover.m_runtimeAutoReturnTimer += step;
					if (mover.m_runtimeAutoReturnTimer >= mover.m_autoReturnSeconds)
					{
						mover.m_runtimeAutoReturnTimer = 0.0f;
						mover.MoveToStart();
					}
				}
				break;

			case cmp_OffsetMover::State::AtStart:
			default:
				break;
			}

			if (!mover.m_followGrowth && Debug::CpuScopeProfiler::IsEnabled())
			{
				const std::string entityTag = "entity " + std::to_string(entity.index);
				Debug::CpuScopeProfiler::Record("OffsetMover/progress (x1000)", static_cast<double>(mover.m_runtimeProgress01) * 1000.0, entityTag.c_str());
			}

			const DirectX::XMFLOAT3 offset = ResolveMoveOffset(world, mover, transform);
			// 育ち具合に合わせて少しずつ動く時は、木の育ち方（イージング済み）そのままの速さで動かす。
			// 速度カーブを重ねると二重に掛かる。段階で動く時は普通の移動と同じく速度カーブを使う。
			const bool continuousGrowth = mover.m_followGrowth &&
				mover.m_growthTrigger == static_cast<int>(cmp_OffsetMover::GrowthTrigger::Continuous);
			const float positionT = continuousGrowth ? mover.m_runtimeProgress01 : -1.0f;
			const DirectX::XMFLOAT3 target = (positionT >= 0.0f)
				? DirectX::XMFLOAT3(
					mover.m_runtimeStartPosition.x + offset.x * positionT,
					mover.m_runtimeStartPosition.y + offset.y * positionT,
					mover.m_runtimeStartPosition.z + offset.z * positionT)
				: mover.ResolveLocalPosition(mover.m_runtimeStartPosition, offset, mover.m_runtimeProgress01);

			const Math::Matrix previousWorld = ECS::EntityTransformUtility::BuildFreshWorld(world, entity);
			ApplyLocalPosition(world, entity, transform, target);
			if (mover.m_runtimeReachedEndThisFrame)
			{
				mover.m_runtimeReachedEndThisFrame = false;
				BenchNoteMoverArrival(world, entity, mover.m_moveOffset, "OffsetMover");
			}

			const Math::Vector3 delta = transform.world.Translation() - previousWorld.Translation();
			if (delta.LengthSquared() <= 1.0e-10f) return;

			// 同じフレームの sys_Player が新しい位置の床・壁を相手に判定できるよう、
			// PostUpdate の同期を待たずに Bullet 側を動かしておく。「すり抜けを防ぐ」が OFF でも行う
			// （OFF の時だけ1フレーム古い位置の床を相手にして、上昇中の床へ足がめり込んでいた）。
			const auto syncMoverBody = [&]()
			{
				if (auto* physics = world.GetSystem<ECS::sys_PhysicsCollider>())
				{
					physics->SyncMovedTransformNow(entity, transform.world);
				}
			};

			if (mover.m_preventTunneling)
			{
				MoverRider::RiderSettings rider{};
				rider.carryRiders = mover.m_carryRiders;
				rider.pushPadding = mover.m_pushPadding;
				rider.maxSubstepDistance = mover.m_maxSubstepDistance;
				// Collider の同期は、運ぶ量を周りの地形で止める処理の途中で行う（MoverRiderUtility.h）。
				MoverRider::ResolvePlayersAgainstMover(world, entity, rider, previousWorld, delta, syncMoverBody);
			}
			else
			{
				syncMoverBody();
			}
		});
}

void ECS::sys_OffsetMover::EditorPreview(World& world, float /*dt*/)
{
	if (ShouldRunGameSimulationSafe()) return;

	// Play を止めた直後の1回だけ、動かした位置を開始位置へ戻す。
	// 毎フレーム書き戻すと Gizmo での配置編集と競合するため、初期化済みフラグで1回に絞る。
	world.View<cmp_OffsetMover, TransformComponent>(
		[&](Entity entity, cmp_OffsetMover& mover, TransformComponent& transform)
		{
			if (!mover.m_runtimeInitialized) return;
			ApplyLocalPosition(world, entity, transform, mover.m_runtimeStartPosition);
			mover.ResetRuntime();
			mover.m_runtimeStatus = "Edit中 / 開始位置へ復元";
		});
}

void ECS::sys_OffsetMover::ExportToEditor(World& world)
{
	// 「移動先マーカーを表示」の線。開始位置 → 移動先を3Dの線と両端の十字で出す。
	// Play中は記録した開始位置、Edit中は今の位置が起点。木の成長で動く床も同じ移動先を出す。
	world.ViewAll<cmp_OffsetMover, TransformComponent>(
		[&](Entity entity, cmp_OffsetMover& mover, TransformComponent& transform)
		{
			if (!mover.m_showDestinationMarker || !mover.m_enabled) return;

			const DirectX::XMFLOAT3 startLocal = mover.m_runtimeInitialized
				? mover.m_runtimeStartPosition
				: DirectX::XMFLOAT3{ transform.transform.position.x, transform.transform.position.y, transform.transform.position.z };
			const DirectX::XMFLOAT3 offset = ResolveMoveOffset(world, mover, transform);
			const DirectX::XMFLOAT3 endLocal{ startLocal.x + offset.x, startLocal.y + offset.y, startLocal.z + offset.z };

			const Math::Matrix parentWorld = MoverOffsetUtility::ResolveParentWorld(world, transform);
			auto toWorld = [&](const DirectX::XMFLOAT3& p)
			{
				DirectX::XMFLOAT3 out{};
				DirectX::XMStoreFloat3(&out, DirectX::XMVector3Transform(
					DirectX::XMVectorSet(p.x, p.y, p.z, 1.0f), static_cast<DirectX::XMMATRIX>(parentWorld)));
				return out;
			};
			const DirectX::XMFLOAT3 from = toWorld(startLocal);
			const DirectX::XMFLOAT3 to = toWorld(endLocal);
			(void)entity;

			// 合図で動く床・扉は緑、木の成長で動く床は黄緑で、cmp_MovingWall（水色）と見分ける。
			const DirectX::XMFLOAT4 color = mover.m_followGrowth
				? DirectX::XMFLOAT4{ 0.70f, 1.00f, 0.25f, 0.85f }
				: DirectX::XMFLOAT4{ 0.25f, 1.00f, 0.55f, 0.85f };
			auto& physics = Physics::PhysicsWorld::Instance();
			physics.QueueDebugLine(from, to, color);
			constexpr float kMarker = 0.35f;
			for (const DirectX::XMFLOAT3& point : { from, to })
			{
				physics.QueueDebugLine({ point.x - kMarker, point.y, point.z }, { point.x + kMarker, point.y, point.z }, color);
				physics.QueueDebugLine({ point.x, point.y - kMarker, point.z }, { point.x, point.y + kMarker, point.z }, color);
				physics.QueueDebugLine({ point.x, point.y, point.z - kMarker }, { point.x, point.y, point.z + kMarker }, color);
			}
		});
}

namespace HRGen_sys_OffsetMover
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_OffsetMover);
	static constexpr const char* kComponentKey = ECS_COMPONENT_TYPE_KEY(cmp_OffsetMover);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_OffsetMover>();
	}

	static BaseScene* CurrentSceneForWorld(ECS::World& world)
	{
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene || &scene->GetECS() != &world) return nullptr;
		return scene;
	}

	static ECS::Entity ResolveNamedEntity(ECS::World& world, ECS::Entity self, const std::string& name)
	{
		if (name.empty() || name == "self" || name == "Self" || name == "this" || name == "This")
		{
			return self;
		}
		if (BaseScene* scene = CurrentSceneForWorld(world))
		{
			for (auto& obj : scene->GetECSGameObjects())
			{
				if (!obj.IsValid()) continue;
				const ECS::Entity entity = obj.Handle();
				if (!world.IsAlive(entity)) continue;
				if (obj.GetName() == name) return entity;
			}
		}
		return {};
	}

	static void ConfigureTargetNode(Debug::NodeGraph::NodeGraphNode& node, const char* title)
	{
		node.title = title;
		node.SetParam("targetName", std::string());
		node.cooldownSeconds = 0.0f;
	}

	static void DrawTargetInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		std::string targetName = context.node->GetParam<std::string>("targetName", std::string());
		ImGui::TextWrapped("cmp_OffsetMover を持つ対象Entityを指定します。空欄ならこのノードのEntityです。");

		ImGui::PushID("OffsetMover Entity");
		const std::string preview = targetName.empty() ? std::string("self / this") : targetName;
		if (ImGui::BeginCombo("オフセット Mover Entity###Offset Mover Entity", preview.c_str()))
		{
			const bool selfSelected = targetName.empty() || targetName == "self" || targetName == "this";
			if (ImGui::Selectable("自分自身###self / this", selfSelected)) targetName.clear();
			if (context.world)
			{
				if (BaseScene* scene = CurrentSceneForWorld(*context.world))
				{
					for (auto& obj : scene->GetECSGameObjects())
					{
						if (!obj.IsValid()) continue;
						const std::string& objectName = obj.GetName();
						if (objectName.empty()) continue;
						const bool selected = targetName == objectName;
						if (ImGui::Selectable(objectName.c_str(), selected)) targetName = objectName;
					}
				}
			}
			ImGui::EndCombo();
		}
		ImGui::PopID();

		context.node->SetParam("targetName", targetName);
	}

	static cmp_OffsetMover* ResolveMover(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.world || !context.node) return nullptr;
		const std::string targetName = context.node->GetParam<std::string>("targetName", std::string());
		const ECS::Entity entity = ResolveNamedEntity(*context.world, context.entity, targetName);
		if (!entity.IsValid() || !context.world->IsAlive(entity)) return nullptr;
		return context.world->Get<cmp_OffsetMover>(entity);
	}

	static void ConfigureMoveToEnd(Debug::NodeGraph::NodeGraphNode& n) { ConfigureTargetNode(n, "Move To End"); }
	static void ConfigureMoveToStart(Debug::NodeGraph::NodeGraphNode& n) { ConfigureTargetNode(n, "Move To Start"); }
	static void ConfigureToggle(Debug::NodeGraph::NodeGraphNode& n) { ConfigureTargetNode(n, "Toggle Offset Mover"); }
	static void ConfigureSnapToStart(Debug::NodeGraph::NodeGraphNode& n) { ConfigureTargetNode(n, "Snap Offset Mover To Start"); }
	static void ConfigureReleaseLatch(Debug::NodeGraph::NodeGraphNode& n) { ConfigureTargetNode(n, "Release Offset Mover Latch"); }
	static void ConfigureRequireAtEnd(Debug::NodeGraph::NodeGraphNode& n) { ConfigureTargetNode(n, "If Offset Mover At End"); n.conditionInvert = false; }
	static void ConfigureRequireAtStart(Debug::NodeGraph::NodeGraphNode& n) { ConfigureTargetNode(n, "If Offset Mover At Start"); n.conditionInvert = false; }

	static void ExecuteMoveToEnd(Debug::NodeGraph::FunctionContext& context)
	{
		if (auto* mover = ResolveMover(context)) mover->MoveToEnd();
	}

	static void ExecuteMoveToStart(Debug::NodeGraph::FunctionContext& context)
	{
		if (auto* mover = ResolveMover(context)) mover->MoveToStart();
	}

	static void ExecuteToggle(Debug::NodeGraph::FunctionContext& context)
	{
		if (auto* mover = ResolveMover(context)) mover->Toggle();
	}

	static void ExecuteSnapToStart(Debug::NodeGraph::FunctionContext& context)
	{
		if (auto* mover = ResolveMover(context)) mover->SnapToStart();
	}

	static void ExecuteReleaseLatch(Debug::NodeGraph::FunctionContext& context)
	{
		if (auto* mover = ResolveMover(context)) mover->m_runtimeLatched = false;
	}

	static void ExecuteRequire(Debug::NodeGraph::FunctionContext& context, bool requireAtEnd)
	{
		const auto* mover = ResolveMover(context);
		bool pass = mover && (requireAtEnd ? mover->IsAtEnd() : mover->IsAtStart());
		if (context.node && context.node->conditionInvert) pass = !pass;
		if (!pass)
		{
			context.continueExecution = false;
			context.nextOverrideId = -1;
		}
	}

	static void ExecuteRequireAtEnd(Debug::NodeGraph::FunctionContext& context) { ExecuteRequire(context, true); }
	static void ExecuteRequireAtStart(Debug::NodeGraph::FunctionContext& context) { ExecuteRequire(context, false); }

	static void RegisterNodeFunctions(uint64_t ownerId)
	{
		auto& registry = Debug::NodeGraph::NodeGraphFunctionRegistry::Instance();
		registry.RegisterRaw("OffsetMover.MoveToEnd", "Move To End", "Offset Mover",
			"決めた距離だけ移動先へ動かします。日向スイッチや鍵の解除からつなぎます。",
			430, ownerId, &ConfigureMoveToEnd, &DrawTargetInspector, &ExecuteMoveToEnd, nullptr, std::string_view{});
		registry.RegisterRaw("OffsetMover.MoveToStart", "Move To Start", "Offset Mover",
			"開始位置へ戻します。「一度動いたら戻さない」がONのオブジェクトは動きません。",
			431, ownerId, &ConfigureMoveToStart, &DrawTargetInspector, &ExecuteMoveToStart, nullptr, std::string_view{});
		registry.RegisterRaw("OffsetMover.Toggle", "Toggle Offset Mover", "Offset Mover",
			"移動先と開始位置を交互に切り替えます。",
			432, ownerId, &ConfigureToggle, &DrawTargetInspector, &ExecuteToggle, nullptr, std::string_view{});
		registry.RegisterRaw("OffsetMover.SnapToStart", "Snap Offset Mover To Start", "Offset Mover",
			"演出を挟まず開始位置へ戻します。リトライ時の状態合わせに使います。",
			433, ownerId, &ConfigureSnapToStart, &DrawTargetInspector, &ExecuteSnapToStart, nullptr, std::string_view{});
		registry.RegisterRaw("OffsetMover.ReleaseLatch", "Release Offset Mover Latch", "Offset Mover",
			"「一度動いたら戻さない」で固定された状態を解除し、また戻せるようにします。",
			434, ownerId, &ConfigureReleaseLatch, &DrawTargetInspector, &ExecuteReleaseLatch, nullptr, std::string_view{});
		registry.RegisterRaw("OffsetMover.RequireAtEnd", "If Offset Mover At End", "Offset Mover",
			"移動先で止まっている時だけOUTへ通します。",
			435, ownerId, &ConfigureRequireAtEnd, &DrawTargetInspector, &ExecuteRequireAtEnd, nullptr, std::string_view{});
		registry.RegisterRaw("OffsetMover.RequireAtStart", "If Offset Mover At Start", "Offset Mover",
			"開始位置で止まっている時だけOUTへ通します。",
			436, ownerId, &ConfigureRequireAtStart, &DrawTargetInspector, &ExecuteRequireAtStart, nullptr, std::string_view{});
		(void)kComponentKey;
	}

	static void Cmd_Rebuild(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		if (host.RebuildScenePipelines) host.RebuildScenePipelines(scene);
	}
}

void Register_sys_OffsetMover(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	bool registered = false;
	if (host.RegisterEcsInstaller)
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_OffsetMover, 902, &HRGen_sys_OffsetMover::InstallFeature);

	HRGen_sys_OffsetMover::RegisterNodeFunctions(ownerId);
	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_OffsetMover, &HRGen_sys_OffsetMover::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_OffsetMover::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_OffsetMover::kTypeKey);
		host.Log(message.c_str());
	}
	(void)scene;
}
