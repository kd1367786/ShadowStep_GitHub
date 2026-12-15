#include "Pch.h"
#include "Scr/Game/Gimmick/sys_TimePhasePlatform.h"
#include "Framework/Core/ExceptionDiagnostics.h"
#include "Framework/Core/AppMath.h"
#include "Scr/Game/Shared/GameUpdateLimits.h"

#include "Framework/Debug/CpuScopeProfiler.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Scr/Game/Player/cmp_Player.h"
#include "Scr/Common/Physics/cmp_Collider.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Move/EntityTransformUtility.h"
#include "Scr/Game/Gimmick/MoverRiderUtility.h"
#include "Scr/Game/Gimmick/TimePhasePlatformFacing.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Scr/Game/Shared/GameSharedState.h"
#include "Framework/Runtime/EditorRuntimeState.h"

namespace
{
	constexpr float kPi = kAppPi;

	bool ShouldRunGameSimulationSafe()
	{
		try
		{
			return EditorRuntimeState::ShouldRunGameSimulation();
		}
		catch (...)
		{
			return false;
		}
	}

	// 巻き戻し中は ECS の dt が 0、早送り中は伸びるので、見た目は実時間で進める。
	float RealDeltaSeconds()
	{
		float dt = 1.0f / 60.0f;
		try { dt = static_cast<float>(FpsCounter::Instance().GetDeltaSeconds()); }
		catch (...)
		{
			static std::atomic_flag s_exceptionReported = ATOMIC_FLAG_INIT;
			Debug::LogCaughtExceptionOnceNoThrow(s_exceptionReported, "sys_TimePhasePlatform", "フレーム計測値の取得（既定値を使用）");
		}
		if (!std::isfinite(dt) || dt < 0.0f) dt = 0.0f;
		return (std::min)(dt, GameUpdateLimits::kMaxDeltaSeconds);
	}

	std::shared_ptr<ModelData> LoadModelShared(const std::string& path)
	{
		if (path.empty()) return {};
		const std::string normalized = ECS::cmp_ModelRenderer::MakePortableAssetPathForStore(path);
		const std::string resolved = ECS::cmp_ModelRenderer::ResolveAssetPathForLoad(normalized);
		return AssetsDX12::Instance().LoadModel(Win32PathUtils::Utf8ToFsPath(resolved.empty() ? normalized : resolved));
	}

	// 同じモデルなら何もしない。
	void ShowModel(ECS::cmp_ModelRenderer& renderer, const std::string& path)
	{
		if (path.empty()) return;
		const std::string next = ECS::cmp_ModelRenderer::NormalizeSlashes(ECS::cmp_ModelRenderer::MakePortableAssetPathForStore(path));
		if (renderer.HasModel() && ECS::cmp_ModelRenderer::NormalizeSlashes(renderer.path) == next) return;
		renderer.LoadModelFromPath(next);
	}

	std::string ComparablePath(const std::string& path)
	{
		return ECS::cmp_ModelRenderer::NormalizeSlashes(ECS::cmp_ModelRenderer::MakePortableAssetPathForStore(path));
	}

	// 標準の実体モデルなら、矢印なしの本体（Base）と中央の矢印（Arrow）のモデルを返す。
	bool ResolveSplitModels(const std::string& solidPath, std::string& outBase, std::string& outArrow)
	{
		const std::string solid = ComparablePath(solidPath);
		if (solid.empty()) return false;
		if (solid == ComparablePath(cmp_TimePhasePlatform::kFastForwardSolidModel))
		{
			outBase = cmp_TimePhasePlatform::kFastForwardBaseModel;
			outArrow = cmp_TimePhasePlatform::kFastForwardArrowModel;
			return true;
		}
		if (solid == ComparablePath(cmp_TimePhasePlatform::kRewindSolidModel))
		{
			outBase = cmp_TimePhasePlatform::kRewindBaseModel;
			outArrow = cmp_TimePhasePlatform::kRewindArrowModel;
			return true;
		}
		return false;
	}

	bool IsArrowModelPath(const std::string& path)
	{
		const std::string p = ComparablePath(path);
		return !p.empty() &&
			(p == ComparablePath(cmp_TimePhasePlatform::kFastForwardArrowModel) ||
			 p == ComparablePath(cmp_TimePhasePlatform::kRewindArrowModel));
	}

	// owner の子で、矢印のモデルを描いている Entity か。
	bool IsArrowChildOf(ECS::World& world, ECS::Entity arrow, ECS::Entity owner)
	{
		if (!world.IsAlive(arrow)) return false;
		const auto* transform = world.Get<ECS::TransformComponent>(arrow);
		const auto* renderer = world.Get<ECS::cmp_ModelRenderer>(arrow);
		return transform && renderer && transform->hasParent && transform->parent == owner && IsArrowModelPath(renderer->path);
	}

	void WriteVisualPose(ECS::cmp_ModelRenderer& renderer, const Math::Matrix& pose, bool active)
	{
		if (!active)
		{
			renderer.m_runtimeVisualPoseActive = false;
			return;
		}
		renderer.m_runtimeVisualPrevPose = renderer.m_runtimeVisualPoseActive ? renderer.m_runtimeVisualPose : pose;
		renderer.m_runtimeVisualPose = pose;
		renderer.m_runtimeVisualPoseActive = true;
	}

	float EaseOutBack(float t)
	{
		t = std::clamp(t, 0.0f, 1.0f);
		constexpr float c1 = 1.70158f;
		constexpr float c3 = c1 + 1.0f;
		const float u = t - 1.0f;
		return 1.0f + c3 * u * u * u + c1 * u * u;
	}

	// Collider の Box を world 行列で置いた箱。
	bool BuildColliderBox(const ECS::cmp_Collider& collider, const Math::Matrix& worldMatrix, MoverRider::MoverBox& out)
	{
		using namespace DirectX;
		const XMMATRIX m = static_cast<XMMATRIX>(worldMatrix);
		XMStoreFloat3(&out.center, m.r[3]);
		const float extents[3]{ collider.shape.halfExtents.x, collider.shape.halfExtents.y, collider.shape.halfExtents.z };
		for (int i = 0; i < 3; ++i)
		{
			const float length = XMVectorGetX(XMVector3Length(m.r[i]));
			if (!std::isfinite(length) || length <= 1.0e-6f) return false;
			XMStoreFloat3(&out.axis[i], XMVectorScale(m.r[i], 1.0f / length));
			out.half[i] = (std::max)(extents[i], 0.0f) * length;
		}
		return true;
	}

	// 現れた瞬間に重なっている Player を、足場の上へ押し出して乗せる。
	// 足場より下にいる Player（頭の上に現れた）は押さない。地面へ押し込むことになるため。
	void LiftOverlappingPlayers(ECS::World& world, const MoverRider::MoverBox& box)
	{
		using namespace DirectX;
		const XMVECTOR up = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
		const float boxBottom = box.center.y - MoverRider::BoxExtentAlong(box, up);
		world.View<cmp_Player, ECS::TransformComponent>(
			[&](ECS::Entity playerEntity, cmp_Player& player, ECS::TransformComponent& playerTransform)
			{
				if (player.m_goal) return; // ゴール演出中は演出が姿勢を決める（押し上げると揺れる）
				const MoverRider::PlayerCapsule capsule = MoverRider::ResolvePlayerCapsule(player);
				const Math::Vector3 p =ECS::EntityTransformUtility::BuildFreshWorld(world, playerEntity).Translation();
				const XMVECTOR position = XMVectorSet(p.x, p.y, p.z, 1.0f);
				if (!MoverRider::CapsuleOverlapsBox(box, capsule, position)) return;
				const float feet = p.y + capsule.centerOffsetY - capsule.halfHeight - capsule.radius;
				if (feet < boxBottom - 0.05f) return;

				const float search = MoverRider::BoxExtentAlong(box, up) * 2.0f + (capsule.radius + capsule.halfHeight) * 2.0f;
				const float push = MoverRider::FindSeparationDistance(box, capsule, position, up, search);
				MoverRider::WritePlayerWorldPosition(world, playerEntity, playerTransform, Math::Vector3(p.x, p.y + push, p.z));
				if (player.m_verticalVelocity < 0.0f) player.m_verticalVelocity = 0.0f;
				player.m_stableGroundYValid = false;
				// 押し上げた先で壁に入っていれば、Controller が入力なしでも押し出す。
				player.m_runtimeMovedByMover = true;
			});
	}
	// 時間操作中は乗れる。やめた後も猶予の間だけ残す。現れた瞬間なら true。
	bool AdvancePlatformSolidity(cmp_TimePhasePlatform& platform, bool phaseActive, float step)
	{
		bool appearedNow = false;
		if (phaseActive)
		{
			if (!platform.m_runtimeSolid)
			{
				platform.m_runtimeSolid = true;
				platform.m_runtimeAppear = 0.0f;
				appearedNow = true;
			}
			platform.m_runtimeGrace = platform.m_graceSeconds;
		}
		else if (platform.m_runtimeSolid)
		{
			platform.m_runtimeGrace -= step;
			if (platform.m_runtimeGrace <= 0.0f)
			{
				platform.m_runtimeSolid = false;
				platform.m_runtimeGrace = 0.0f;
			}
		}
		if (platform.m_runtimeSolid) platform.m_runtimeAppear += step;
		return appearedNow;
	}

	// 見た目だけの姿勢。現れる時のふくらみ（縦は少し行き過ぎて戻る）は本体と矢印の両方に、
	// 見る人へ向ける回転は中央の矢印（arrow）だけに掛ける。本体の向きと当たり判定は置いたまま。
	// 矢印を分けていない足場（arrow == nullptr）は、ふくらみだけで回さない。
	void ApplyPlatformVisualPose(const cmp_TimePhasePlatform& platform, ECS::cmp_ModelRenderer& renderer,
		ECS::cmp_ModelRenderer* arrow)
	{
		Math::Matrix scale = Math::Matrix::Identity;
		bool scaling = false;
		if (platform.m_runtimeSolid)
		{
			const float t = platform.m_appearSeconds > 0.0f ? std::clamp(platform.m_runtimeAppear / platform.m_appearSeconds, 0.0f, 1.0f) : 1.0f;
			const float sy = (std::max)(0.05f, EaseOutBack(t));
			const float sxz = 0.9f + 0.1f * std::clamp(t * 1.4f, 0.0f, 1.0f);
			scale = Math::Matrix::CreateScale(sxz, sy, sxz);
			scaling = t < 1.0f;
		}

		WriteVisualPose(renderer, scale, scaling);
		if (!arrow) return;

		const bool facing = platform.m_faceViewer && std::fabs(platform.m_runtimeFacingYaw) > 1.0e-5f;
		WriteVisualPose(*arrow, scale * TimePhasePlatformFacing::CurrentRotation(platform), scaling || facing);
	}

	const char* ResolvePlatformStatus(const cmp_TimePhasePlatform& platform, bool hasCollider, bool hasRenderer, bool phaseActive)
	{
		if (!platform.m_enabled) return "無効";
		if (!hasCollider) return "cmp_Collider（Box）がありません";
		if (!hasRenderer) return "cmp_ModelRenderer がありません";
		if (phaseActive) return "乗れる";
		if (platform.m_runtimeSolid) return "まもなく消える";
		return platform.GetPhase() == cmp_TimePhasePlatform::Phase::FastForward ? "早送りを待っている" : "巻き戻しを待っている";
	}
}

void ECS::sys_TimePhasePlatform::PreUpdate(World& world, float /*dt*/)
{
	if (!ShouldRunGameSimulationSafe()) return;
	// Esc のメニューや F3 の一時停止中は、そのまま止める。
	if (GamePauseState::IsStopPaused() || GamePauseState::IsEditorPlayPaused() || GamePauseState::IsEditorTimeOnly()) return;

	const float step = RealDeltaSeconds();
	m_time += step;

	const bool manipulating = GameSharedState::IsTimeManipulationActive();
	const GamePauseState::TimeFlowMode flow = GamePauseState::GetTimeFlowMode();
	const bool fastForward = manipulating && flow == GamePauseState::TimeFlowMode::FastForward;
	const bool rewind = manipulating && flow == GamePauseState::TimeFlowMode::Rewind;

	// 矢印を向ける相手。足場ごとに引かず、1フレームに1回だけ集める。
	const TimePhasePlatformFacing::Viewer viewer = TimePhasePlatformFacing::CollectViewer(world);

	int solidCount[2]{ 0, 0 };
	world.View<cmp_TimePhasePlatform, TransformComponent>([&](Entity entity, cmp_TimePhasePlatform& platform, TransformComponent& transform)
	{
		platform.SanitizeValues();
		Runtime& rt = m_runtime[entity.index];
		auto* collider = world.Get<cmp_Collider>(entity);
		auto* renderer = world.Get<cmp_ModelRenderer>(entity);
		if (!platform.m_runtimeInitialized || rt.owner != entity) InitializePlatformRuntime(entity, platform, rt, collider, renderer);

		const bool phaseActive = platform.m_enabled &&
			(platform.GetPhase() == cmp_TimePhasePlatform::Phase::FastForward ? fastForward : rewind);
		const bool appearedNow = AdvancePlatformSolidity(platform, phaseActive, step);
		if (collider && collider->enabled != platform.m_runtimeSolid) collider->enabled = platform.m_runtimeSolid;
		if (appearedNow && collider && collider->shape.type == Physics::ShapeType::Box)
		{
			MoverRider::MoverBox box{};
			if (BuildColliderBox(*collider, ECS::EntityTransformUtility::BuildFreshWorld(world, entity), box)) LiftOverlappingPlayers(world, box);
		}
		TimePhasePlatformFacing::Advance(platform, transform.world, viewer, step, appearedNow);
		if (renderer) UpdatePlatformVisual(world, platform, rt, *renderer, phaseActive);

		if (platform.m_runtimeSolid) ++solidCount[platform.m_phase == 1 ? 1 : 0];
		platform.m_runtimeStatus = ResolvePlatformStatus(platform, collider != nullptr, renderer != nullptr, phaseActive);
	});

	DestroyStaleRuntimes(world);
	FlushArrowRequests(world);

	// 自動計測（PROJECT1_BENCH_PROBE=PhasePlatform/）用。
	if (!m_runtime.empty())
	{
		Debug::CpuScopeProfiler::Record("PhasePlatform/solid fast forward", static_cast<double>(solidCount[0]));
		Debug::CpuScopeProfiler::Record("PhasePlatform/solid rewind", static_cast<double>(solidCount[1]));
		world.ViewAll<cmp_Player>([&](Entity playerEntity, cmp_Player&)
		{
			const Math::Vector3 p = ECS::EntityTransformUtility::BuildFreshWorld(world, playerEntity).Translation();
			Debug::CpuScopeProfiler::Record("PhasePlatform/player y (x100, +500)", static_cast<double>(p.y) * 100.0 + 500.0);
		});
	}
}

// 置いた時の状態を覚え、実体・枠のモデルを先に読んでおく。
void ECS::sys_TimePhasePlatform::InitializePlatformRuntime(Entity entity, cmp_TimePhasePlatform& platform, Runtime& rt,
	cmp_Collider* collider, cmp_ModelRenderer* renderer)
{
	// 前の控え（同じ番号の別の足場や、読み直す前の足場）の矢印は、View を回し終えてから消す。
	if (rt.arrowEntity.IsValid()) m_pendingArrowDestroy.emplace_back(rt.owner, rt.arrowEntity);

	rt = Runtime{};
	rt.owner = entity;
	rt.colliderEnabled = collider ? collider->enabled : true;
	if (renderer)
	{
		rt.originalModelPath = renderer->path;
		rt.rendererEnabled = renderer->enabled;
		rt.originalDrawPhase = renderer->drawPhase;
		rt.castsShadowWhenSolid = renderer->HasPhase(DrawPhase3D::Shadow);
	}
	rt.solidModel = LoadModelShared(platform.m_solidModelPath);
	rt.frameModel = LoadModelShared(platform.m_frameModelPath);
	rt.showingSolid = true;   // 最初のフレームで必ず枠へ切り替える

	// 標準の実体モデルなら、本体と矢印に分けたモデルも先に読んでおき、矢印の子 Entity を作る。
	// 見る人へ向けない設定でも分けておく（回転が 0 なら見た目は Body と同じ。Play 中に切り替えても効く）。
	if (renderer && ResolveSplitModels(platform.m_solidModelPath, rt.baseModelPath, rt.arrowModelPath))
	{
		rt.baseModel = LoadModelShared(rt.baseModelPath);
		rt.arrowModel = LoadModelShared(rt.arrowModelPath);
		if (rt.baseModel && rt.arrowModel) m_pendingArrowCreate.push_back(entity);
	}

	platform.m_runtimeSolid = false;
	platform.m_runtimeAppear = 0.0f;
	platform.m_runtimeGrace = 0.0f;
	platform.m_runtimeInitialized = true;
}

// 乗れる間は実体、乗れない間は枠のモデル。猶予の間は点滅し、実体の間だけ影を落とす。
void ECS::sys_TimePhasePlatform::UpdatePlatformVisual(World& world, const cmp_TimePhasePlatform& platform, Runtime& rt, cmp_ModelRenderer& renderer, bool phaseActive)
{
	// 矢印の子 Entity が消されていたら（エディタで消した等）、分けずに Body 全体で見せる。
	cmp_ModelRenderer* arrow = nullptr;
	if (rt.splitArrow)
	{
		if (IsArrowChildOf(world, rt.arrowEntity, rt.owner)) arrow = world.Get<cmp_ModelRenderer>(rt.arrowEntity);
		if (!arrow)
		{
			rt.splitArrow = false;
			rt.arrowEntity = {};
		}
	}

	// 実体の間は、分けていれば矢印なしの本体（Base）、分けていなければ Body 全体。
	if (platform.m_runtimeSolid != rt.showingSolid || (rt.showingSolid && rt.shownSplit != rt.splitArrow))
	{
		const std::string& solidPath = rt.splitArrow ? rt.baseModelPath : platform.m_solidModelPath;
		ShowModel(renderer, platform.m_runtimeSolid ? solidPath : platform.m_frameModelPath);
		rt.showingSolid = platform.m_runtimeSolid;
		rt.shownSplit = rt.splitArrow;
	}

	// やめた後の猶予の間は点滅し、終わりに近いほど速く点滅する。
	bool visible = true;
	if (platform.m_runtimeSolid && !phaseActive && platform.m_graceSeconds > 0.0f)
	{
		const float left = std::clamp(platform.m_runtimeGrace / platform.m_graceSeconds, 0.0f, 1.0f);
		const float hz = 6.0f + (1.0f - left) * 10.0f;
		visible = std::sin(m_time * hz * 2.0f * kPi) > -0.35f;
	}
	renderer.enabled = rt.rendererEnabled && visible;

	// 影を落とす指定の足場は、実体の間だけ影を落とす（枠の間は落とさない）。
	if (rt.castsShadowWhenSolid)
	{
		const auto noShadow = static_cast<DrawPhase3D>(
			static_cast<std::uint32_t>(rt.originalDrawPhase) & ~static_cast<std::uint32_t>(DrawPhase3D::Shadow));
		renderer.drawPhase = platform.m_runtimeSolid ? rt.originalDrawPhase : noShadow;
	}

	// 矢印は実体の本体と一緒に出し入れ・点滅する（枠のモデルには矢印が無い）。
	if (arrow) arrow->enabled = renderer.enabled && rt.showingSolid;
	ApplyPlatformVisualPose(platform, renderer, arrow);
}

void ECS::sys_TimePhasePlatform::CreateArrowEntity(World& world, Entity owner, Runtime& rt, const cmp_ModelRenderer& renderer)
{
	// renderer は cmp_ModelRenderer の格納配列（std::vector）の中を指している。
	// 下の Destroy（swap-delete で要素が動く）や Emplace<cmp_ModelRenderer>（配列の再確保）の後では
	// 壊れた場所を指すことがあるので、使う値は最初に写しておく。
	// （以前は再確保が起きる最初の1枚だけ、矢印の色が壊れて発光しなかった）
	const bool ownerReceiveShadow = renderer.receiveShadow;
	const auto ownerColor = renderer.color;

	// HotReload やシーンの読み直しで控えを失い、残っていた古い矢印を先に片付ける。
	std::vector<Entity> leftovers;
	world.View<TransformComponent, cmp_ModelRenderer>([&](Entity e, TransformComponent& transform, cmp_ModelRenderer& model)
	{
		if (transform.hasParent && transform.parent == owner && IsArrowModelPath(model.path)) leftovers.push_back(e);
	});
	for (const Entity e : leftovers) world.Destroy(e);

	const Entity arrow = world.Create();
	auto* transform = world.Emplace<TransformComponent>(arrow);
	auto* model = world.Emplace<cmp_ModelRenderer>(arrow);
	if (!transform || !model)
	{
		world.Destroy(arrow);
		return;
	}

	// 足場の子にして、位置・向き・大きさをそのまま受ける（ローカルは単位）。回転は見た目の姿勢で掛ける。
	transform->parent = owner;
	transform->hasParent = true;
	transform->dirty = true;

	// 天面に貼り付いた平らな模様なので影は落とさない。影の受け方と色は本体に合わせる。
	const auto noShadow = static_cast<DrawPhase3D>(
		static_cast<std::uint32_t>(rt.originalDrawPhase) & ~static_cast<std::uint32_t>(DrawPhase3D::Shadow));
	model->drawPhase = noShadow == DrawPhase3D::None ? DrawPhase3D::Lit : noShadow;
	model->receiveShadow = ownerReceiveShadow;
	model->color = ownerColor;
	if (!model->LoadModelFromPath(rt.arrowModelPath))
	{
		world.Destroy(arrow);
		return;
	}
	model->enabled = false;

	rt.arrowEntity = arrow;
	rt.splitArrow = true;
}

void ECS::sys_TimePhasePlatform::DestroyArrowEntity(World& world, Entity owner, Entity arrow)
{
	if (IsArrowChildOf(world, arrow, owner)) world.Destroy(arrow);
}

void ECS::sys_TimePhasePlatform::FlushArrowRequests(World& world)
{
	for (const auto& [owner, arrow] : m_pendingArrowDestroy) DestroyArrowEntity(world, owner, arrow);
	m_pendingArrowDestroy.clear();

	for (const Entity owner : m_pendingArrowCreate)
	{
		auto it = m_runtime.find(owner.index);
		if (it == m_runtime.end() || it->second.owner != owner || it->second.splitArrow) continue;
		const auto* renderer = world.Get<cmp_ModelRenderer>(owner);
		if (!renderer || !world.Has<cmp_TimePhasePlatform>(owner)) continue;
		CreateArrowEntity(world, owner, it->second, *renderer);
	}
	m_pendingArrowCreate.clear();
}

void ECS::sys_TimePhasePlatform::DestroyStaleRuntimes(World& world)
{
	for (auto it = m_runtime.begin(); it != m_runtime.end();)
	{
		const Entity owner = it->second.owner;
		if (world.IsAlive(owner) && world.Has<cmp_TimePhasePlatform>(owner))
		{
			++it;
			continue;
		}
		if (it->second.arrowEntity.IsValid()) m_pendingArrowDestroy.emplace_back(owner, it->second.arrowEntity);
		it = m_runtime.erase(it);
	}
}

void ECS::sys_TimePhasePlatform::EditorPreview(World& world, float /*dt*/)
{
	if (ShouldRunGameSimulationSafe()) return;

	world.View<cmp_TimePhasePlatform>(
		[&](Entity entity, cmp_TimePhasePlatform& platform)
		{
			// Inspector でモデル・現れる時を変えたら、置いてあるモデルへすぐ反映する。
			if (platform.m_editorApplyModelRequest && !platform.m_runtimeInitialized)
			{
				platform.m_editorApplyModelRequest = false;
				if (auto* renderer = world.Get<cmp_ModelRenderer>(entity)) ShowModel(*renderer, platform.m_solidModelPath);
			}

			// Play を止めた直後の1回だけ、置いた状態へ戻す。
			if (!platform.m_runtimeInitialized) return;
			auto it = m_runtime.find(entity.index);
			if (it != m_runtime.end() && it->second.owner == entity)
			{
				Runtime& rt = it->second;
				if (auto* collider = world.Get<cmp_Collider>(entity)) collider->enabled = rt.colliderEnabled;
				if (auto* renderer = world.Get<cmp_ModelRenderer>(entity))
				{
					if (!rt.originalModelPath.empty()) ShowModel(*renderer, rt.originalModelPath);
					renderer->enabled = rt.rendererEnabled;
					if (rt.castsShadowWhenSolid) renderer->drawPhase = rt.originalDrawPhase;
					renderer->m_runtimeVisualPoseActive = false;
				}
				if (rt.arrowEntity.IsValid()) m_pendingArrowDestroy.emplace_back(rt.owner, rt.arrowEntity);
				m_runtime.erase(it);
			}
			platform.ResetRuntimeState();
		});

	// Play 中だけの矢印の子 Entity を消す。足場ごと消えた控えも、ここで片付ける。
	m_pendingArrowCreate.clear();
	DestroyStaleRuntimes(world);
	for (const auto& [owner, arrow] : m_pendingArrowDestroy) DestroyArrowEntity(world, owner, arrow);
	m_pendingArrowDestroy.clear();
}

namespace HRGen_sys_TimePhasePlatform
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_TimePhasePlatform);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_TimePhasePlatform>();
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

void Register_sys_TimePhasePlatform(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		// TransformHierarchySystem(0) より前（sys_TreeGrowth の -15 の次）。
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(
			host, "Default", sys_TimePhasePlatform, -14, &HRGen_sys_TimePhasePlatform::InstallFeature);
	}

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_TimePhasePlatform, &HRGen_sys_TimePhasePlatform::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_TimePhasePlatform::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_TimePhasePlatform::kTypeKey);
		host.Log(message.c_str());
	}
}
