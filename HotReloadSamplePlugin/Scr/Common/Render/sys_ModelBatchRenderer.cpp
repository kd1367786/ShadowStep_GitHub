#include "Pch.h"
#include "Scr/Common/Render/sys_ModelBatchRenderer.h"

// ECS::TransformComponent の完全定義が必要。
// sys_ModelBatchRenderer.h は宣言のみに保ち、実装で直接 include する。
// PCH/Framework.h の間接 include には依存しない。
#include "Framework/ECS/Components/Move/TransformComponent.h"

// Pch.h/Framework.h で直接読み込むエンジン共通ヘッダーは再includeしない。
// Component固有の完全型、描画のレイ判定、EditorBridgeは実装側で直接includeする。
#include "Scr/Common/Render/cmp_ModelBatchRenderer.h"
#include "Scr/Common/Render/cmp_DeformableModelBatchRenderer.h"
#include "Framework/Graphics/Geometry/ModelRaycast.h"
#include "Framework/Runtime/EditorBridge.h"

#include <type_traits>
#include <variant>

namespace ECS
{

// ネスト型の静的インスタンスはクラス定義の外で初期化する（C++20互換）。
sys_ModelBatchRenderer::BatchGizmoEditState sys_ModelBatchRenderer::s_batchGizmoUndo{};

bool sys_ModelBatchRenderer::PendingRange::TryExtend(uint32_t rangeStart, uint32_t rangeCount)
{
	if (!active || static_cast<uint64_t>(start) + static_cast<uint64_t>(count) != rangeStart) return false;
	count += rangeCount;
	return true;
}


void sys_ModelBatchRenderer::PendingRange::Begin(uint32_t rangeStart, uint32_t rangeCount)
{
	start = rangeStart;
	count = rangeCount;
	active = true;
}


template<class Submit>
bool sys_ModelBatchRenderer::PendingRange::Flush(Submit&& submit)
{
	if (!active) return true;
	const bool keepDrawing = submit(start, count);
	start = 0;
	count = 0;
	active = false;
	return keepDrawing;
}


bool sys_ModelBatchRenderer::BatchDrawSubmitter::SubmitRange(uint32_t start, uint32_t count)
{
	if (start >= totalInstances || count == 0) return remainingFrame != 0;
	count = std::min<uint32_t>(count, totalInstances - start);
	uint32_t offset = 0;
	while (offset < count)
	{
		if (batchGuard && remainingFrame == 0) return false;

		uint32_t drawCount = std::min<uint32_t>(count - offset, maxPerDraw);
		if (batchGuard) drawCount = std::min<uint32_t>(drawCount, remainingFrame);
		if (drawCount == 0) return false;

		shader.DrawModelInstances(
			model,
			(DirectX::XMMATRIX)tr.world,
			(DirectX::XMMATRIX)prevRoot,
			localWorlds.data(),
			totalInstances,
			start + offset,
			drawCount,
			drawColor,
			placementRevision);

		offset += drawCount;
		if (batchGuard) remainingFrame -= drawCount;
	}
	return true;
}


bool sys_ModelBatchRenderer::BatchDrawSubmitter::IsInstanceVisible(uint32_t instanceIndex) const
{
	if (instanceIndex >= instanceSpheres->size()) return false;
	const DirectX::XMFLOAT4& sphere = (*instanceSpheres)[instanceIndex];
	if (!std::isfinite(sphere.x) || !std::isfinite(sphere.y) ||
		!std::isfinite(sphere.z) || !std::isfinite(sphere.w) || sphere.w <= 0.0f)
	{
		return false;
	}
	const DirectX::XMFLOAT3 worldCenter(sphere.x, sphere.y, sphere.z);
	if (!IsSphereWithinBatchDistance(worldCenter, sphere.w, cullContext)) return false;
	return shader.IsWorldSphereVisible(worldCenter, sphere.w);
}


bool sys_ModelBatchRenderer::BatchDrawSubmitter::DrawRange(uint32_t start, uint32_t count)
{
	if (!instanceSpheres) return SubmitRange(start, count);
	if (start >= totalInstances || count == 0) return remainingFrame != 0;

	const uint32_t end = std::min<uint32_t>(totalInstances, start + count);
	PendingRange visible;
	auto submit = [&](uint32_t s, uint32_t c) { return SubmitRange(s, c); };
	for (uint32_t i = start; i < end; ++i)
	{
		if (!IsInstanceVisible(i))
		{
			if (!visible.Flush(submit)) return false;
			continue;
		}
		if (!visible.TryExtend(i, 1u)) visible.Begin(i, 1u);
	}
	return visible.Flush(submit);
}


void sys_ModelBatchRenderer::RefreshTransformWorldForDraw(World& world)
{
	std::vector<Entity> entities;
	entities.reserve(256);

	world.View<TransformComponent>(
		[&](Entity e, TransformComponent&)
		{
			entities.push_back(e);
		});

	std::unordered_map<Entity, std::vector<Entity>, EntityHash> children;
	children.reserve(entities.size());
	std::vector<Entity> roots;
	roots.reserve(entities.size());

	for (Entity e : entities)
	{
		auto* tr = world.Get<TransformComponent>(e);
		if (!tr) continue;

		const bool hasValidParent =
			tr->hasParent &&
			tr->parent.IsValid() &&
			world.IsAlive(tr->parent) &&
			world.Has<TransformComponent>(tr->parent);

		if (hasValidParent)
			children[tr->parent].push_back(e);
		else
			roots.push_back(e);
	}

	auto updateNode = [&](auto&& self, Entity e, const Math::Matrix& parentWorld, int depth) -> void
	{
		if (depth > 64) return;

		auto* tr = world.Get<TransformComponent>(e);
		if (!tr) return;

		const Math::Matrix local = tr->transform.GetLocalMatrixSM();
		tr->world = local * parentWorld;
		tr->dirty = false;
		if (!tr->hasPrevWorld)
		{
			tr->prevWorld = tr->world;
			tr->hasPrevWorld = true;
		}

		auto it = children.find(e);
		if (it == children.end()) return;
		for (Entity child : it->second)
		{
			self(self, child, tr->world, depth + 1);
		}
	};

	for (Entity root : roots)
	{
		updateNode(updateNode, root, Math::Matrix::Identity, 0);
	}
}


template<class TBatchRenderer>
float sys_ModelBatchRenderer::CalcBatchCameraDistance(TBatchRenderer& mr, const TransformComponent& tr)
{
	auto& shader = ShaderManager::Instance().Standard();
	DirectX::XMFLOAT3 cameraPos{};
	if (!shader.TryGetSceneCameraPosition(cameraPos))
	{
		return 0.0f;
	}

	const DirectX::XMFLOAT3 localCenter = mr.GetLocalBatchCenter();
	const DirectX::XMVECTOR c = DirectX::XMVectorSet(localCenter.x, localCenter.y, localCenter.z, 1.0f);
	const DirectX::XMVECTOR wc = DirectX::XMVector3TransformCoord(c, (DirectX::XMMATRIX)tr.world);
	DirectX::XMFLOAT3 center{};
	DirectX::XMStoreFloat3(&center, wc);

	const float dx = center.x - cameraPos.x;
	const float dy = center.y - cameraPos.y;
	const float dz = center.z - cameraPos.z;
	return std::sqrt(dx * dx + dy * dy + dz * dz);
}


bool sys_ModelBatchRenderer::IsFiniteFloat3(const DirectX::XMFLOAT3& v) noexcept
{
	return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}


float sys_ModelBatchRenderer::CalcWorldMaxScale(const TransformComponent& tr)
{
	using namespace DirectX;
	const XMMATRIX w = (DirectX::XMMATRIX)tr.world;
	const XMVECTOR r0 = XMVectorSetW(w.r[0], 0.0f);
	const XMVECTOR r1 = XMVectorSetW(w.r[1], 0.0f);
	const XMVECTOR r2 = XMVectorSetW(w.r[2], 0.0f);
	const float sx = XMVectorGetX(XMVector3Length(r0));
	const float sy = XMVectorGetX(XMVector3Length(r1));
	const float sz = XMVectorGetX(XMVector3Length(r2));
	if (!std::isfinite(sx) || !std::isfinite(sy) || !std::isfinite(sz)) return -1.0f;
	return std::clamp(std::max(0.0001f, std::max(sx, std::max(sy, sz))), 0.0001f, 1000.0f);
}


float sys_ModelBatchRenderer::CalcMatrixMaxScale(const DirectX::XMMATRIX& w)
{
	using namespace DirectX;
	const XMVECTOR r0 = XMVectorSetW(w.r[0], 0.0f);
	const XMVECTOR r1 = XMVectorSetW(w.r[1], 0.0f);
	const XMVECTOR r2 = XMVectorSetW(w.r[2], 0.0f);
	const float sx = XMVectorGetX(XMVector3Length(r0));
	const float sy = XMVectorGetX(XMVector3Length(r1));
	const float sz = XMVectorGetX(XMVector3Length(r2));
	if (!std::isfinite(sx) || !std::isfinite(sy) || !std::isfinite(sz)) return -1.0f;
	return std::clamp(std::max(0.0001f, std::max(sx, std::max(sy, sz))), 0.0001f, 1000000.0f);
}


bool sys_ModelBatchRenderer::IsHeavyBatch(const ModelBatchPlacement& placement, uint32_t instanceCount) noexcept
{
	const uint32_t threshold = static_cast<uint32_t>(std::clamp(placement.heavyBatchThreshold, 1, 200000));
	return instanceCount >= threshold;
}


uint32_t sys_ModelBatchRenderer::GetLargestPartIndexCountCached(const ModelData& model)
{
	// ModelData はScene中ほぼ不変。mesh part全走査をShadow/Lit/Velocityと各Batchで繰り返さない。
	static std::unordered_map<const ModelData*, uint32_t> s_cache;
	if (const auto it = s_cache.find(&model); it != s_cache.end())
	{
		return it->second;
	}

	uint32_t largest = 0;
	for (const auto& part : model.GetMeshParts())
	{
		largest = std::max<uint32_t>(largest, part.mesh.GetIndexCount());
	}

	if (s_cache.size() >= 1024u)
	{
		s_cache.clear();
	}
	s_cache.emplace(&model, largest);
	return largest;
}


bool sys_ModelBatchRenderer::IsHeavyBatchWorkload(const ModelBatchPlacement& placement,
	uint32_t instanceCount,
	const ModelData& model) noexcept
{
	if (IsHeavyBatch(placement, instanceCount)) return true;

	// 個数だけでは437個の高poly岩などを軽いBatchと誤判定する。
	// 最大part index数 × instance数をGPU workloadの簡易指標として使う。
	const uint64_t indexWork =
		static_cast<uint64_t>(instanceCount) *
		static_cast<uint64_t>(GetLargestPartIndexCountCached(model));
	return indexWork >= 2'000'000ull;
}


bool sys_ModelBatchRenderer::ShouldUseBatchGuard(const ModelBatchPlacement& placement, uint32_t instanceCount) noexcept
{
	return placement.runtimeFreezeGuard && IsHeavyBatch(placement, instanceCount);
}


bool sys_ModelBatchRenderer::ShouldUseBatchGuard(const ModelBatchPlacement& placement,
	uint32_t instanceCount,
	const ModelData& model) noexcept
{
	return placement.runtimeFreezeGuard && IsHeavyBatchWorkload(placement, instanceCount, model);
}


bool sys_ModelBatchRenderer::ShouldSkipHeavyPass(const ModelBatchPlacement& placement, uint32_t instanceCount, DrawPhase3D pass)
{
	if (!ShouldUseBatchGuard(placement, instanceCount)) return false;

	auto& shader = ShaderManager::Instance().Standard();
	if (placement.skipShadowPassWhenHeavy && (pass == Shadow || shader.IsShadowPass()))
	{
		return true;
	}
	if (placement.skipVelocityPassWhenHeavy && shader.IsVelocityPass())
	{
		return true;
	}
	return false;
}


bool sys_ModelBatchRenderer::ShouldSkipHeavyPass(const ModelBatchPlacement& placement,
	uint32_t instanceCount,
	DrawPhase3D pass,
	const ModelData& model)
{
	auto& shader = ShaderManager::Instance().Standard();

	// Shadow の省略条件は JSON/ImGui の heavyBatchThreshold の意味を維持する。
	// 高polyという理由だけで閾値未満の岩Batchまで Shadow を丸ごと消さない。
	if (placement.skipShadowPassWhenHeavy &&
		(pass == Shadow || shader.IsShadowPass()) &&
		ShouldUseBatchGuard(placement, instanceCount))
	{
		return true;
	}

	// Velocity は見た目のShadow生成とは独立しているため、index workloadを含む
	// 拡張Heavy判定を使い、重い静的Batchの不要なMV準備を省略する。
	if (placement.skipVelocityPassWhenHeavy &&
		shader.IsVelocityPass() &&
		ShouldUseBatchGuard(placement, instanceCount, model))
	{
		return true;
	}
	return false;
}


sys_ModelBatchRenderer::BatchCullContext sys_ModelBatchRenderer::BuildBatchCullContext(const TransformComponent& tr,
	const ModelData& model,
	const ModelBatchPlacement& placement,
	float extraLocalRadius)
{
	BatchCullContext out{};
	out.maxRootScale = CalcWorldMaxScale(tr);
	if (out.maxRootScale <= 0.0f || !std::isfinite(out.maxRootScale)) return out;

	out.modelRadius = (model.HasBounds() && std::isfinite(model.GetBoundsRadius()) && model.GetBoundsRadius() > 0.0f)
		? model.GetBoundsRadius()
		: 1.0f;
	out.instanceScale = placement.GetCachedMaxInstanceScale();
	out.instanceScale = std::isfinite(out.instanceScale)
		? std::clamp(out.instanceScale, 0.0001f, 1000.0f)
		: 1.0f;
	out.extraLocalRadius = std::isfinite(extraLocalRadius)
		? std::clamp(std::max(0.0f, extraLocalRadius), 0.0f, 1024.0f)
		: 0.0f;

	auto& shader = ShaderManager::Instance().Standard();
	out.hasCamera = shader.TryGetSceneCameraPosition(out.cameraPos) && IsFiniteFloat3(out.cameraPos);
	out.distanceCulling = placement.enableDistanceCulling && out.hasCamera;
	if (out.distanceCulling)
	{
		const float scaledRadius =
			(out.modelRadius + out.extraLocalRadius) * out.instanceScale * out.maxRootScale;
		if (placement.maxDrawDistance > 0.0f && std::isfinite(placement.maxDrawDistance))
		{
			out.maxDrawDistance = std::clamp(placement.maxDrawDistance, 1.0f, 1000000.0f);
		}
		else
		{
			// 小物は早め、木や大きな岩は遠くまで残す。モデルサイズに応じた保守的な自動距離。
			out.maxDrawDistance = std::clamp(320.0f + scaledRadius * 64.0f, 320.0f, 1600.0f);
		}
	}

	out.valid = true;
	return out;
}


bool sys_ModelBatchRenderer::IsSphereWithinBatchDistance(const DirectX::XMFLOAT3& worldCenter,
	float worldRadius,
	const BatchCullContext& context)
{
	if (!context.distanceCulling || context.maxDrawDistance <= 0.0f) return true;

	// Shadowは画面外casterが画面内へ影を落とすため、StandardShader側のshadow caster distanceへ任せる。
	auto& shader = ShaderManager::Instance().Standard();
	if (shader.IsShadowPass()) return true;

	const float dx = worldCenter.x - context.cameraPos.x;
	const float dy = worldCenter.y - context.cameraPos.y;
	const float dz = worldCenter.z - context.cameraPos.z;
	const float distSq = dx * dx + dy * dy + dz * dz;
	const float limit = context.maxDrawDistance + std::max(0.0f, worldRadius);
	if (!std::isfinite(distSq) || !std::isfinite(limit) || limit <= 0.0f) return false;
	return distSq <= limit * limit;
}


bool sys_ModelBatchRenderer::IsChunkVisible(const TransformComponent& tr,
	const ModelBatchPlacement::Chunk& chunk,
	const BatchCullContext& context)
{
	if (!context.valid) return false;

	auto& shader = ShaderManager::Instance().Standard();
	using namespace DirectX;
	const XMVECTOR local = XMLoadFloat3(&chunk.center);
	const XMVECTOR worldC = XMVector3TransformCoord(local, (XMMATRIX)tr.world);
	XMFLOAT3 worldCenter{};
	XMStoreFloat3(&worldCenter, worldC);
	if (!IsFiniteFloat3(worldCenter)) return false;

	const float safeChunkRadius = (std::isfinite(chunk.radius) && chunk.radius > 0.0f) ? chunk.radius : 0.0f;
	const float worldRadius =
		(safeChunkRadius + (context.modelRadius + context.extraLocalRadius) * context.instanceScale) *
		context.maxRootScale;
	if (!std::isfinite(worldRadius) || worldRadius <= 0.0f) return false;
	if (!IsSphereWithinBatchDistance(worldCenter, worldRadius, context)) return false;
	return shader.IsWorldSphereVisible(worldCenter, worldRadius);
}


bool sys_ModelBatchRenderer::IsChunkVisible(const TransformComponent& tr,
	const ModelBatchPlacement::Chunk& chunk,
	const ModelData& model,
	const ModelBatchPlacement& placement,
	float extraLocalRadius)
{
	if (!placement.enableChunkCulling) return true;
	return IsChunkVisible(tr, chunk, BuildBatchCullContext(tr, model, placement, extraLocalRadius));
}


uint32_t sys_ModelBatchRenderer::ResolveRuntimeDrawSlice(const ModelData& model, uint32_t configuredMax, bool deformableBatch)
{
	const uint32_t largestIndices = GetLargestPartIndexCountCached(model);
	uint32_t autoMax = deformableBatch ? 512u : 1024u;

	// 1回のDrawIndexedInstancedが巨大すぎると、GPU側で長時間戻らず
	// エラーなしのフリーズ/TDR待ちのように見える。
	// 総描画数は減らさず、重いメッシュほど1回のDrawだけ小さくする。
	if (largestIndices >= 120000u)
	{
		autoMax = deformableBatch ? 32u : 64u;
	}
	else if (largestIndices >= 60000u)
	{
		autoMax = deformableBatch ? 64u : 128u;
	}
	else if (largestIndices >= 24000u)
	{
		autoMax = deformableBatch ? 128u : 256u;
	}
	else if (largestIndices >= 8000u)
	{
		autoMax = deformableBatch ? 256u : 512u;
	}

	uint32_t result = autoMax;
	if (configuredMax > 0)
	{
		result = std::min<uint32_t>(configuredMax, autoMax);
	}
	return std::clamp<uint32_t>(result, 16u, 8192u);
}


template<class TBatchRenderer>
void sys_ModelBatchRenderer::ResolveBatchDrawBudget(const TBatchRenderer& mr, const ModelData& model, uint32_t totalInstances,
	uint32_t& outRemainingFrame, uint32_t& outMaxPerDraw)
{
	outRemainingFrame = totalInstances;
	int frameLimit = 0;
	if (EditorRuntimeState::IsPlayMode())
	{
		frameLimit = mr.batch.runtimeMaxInstancesPerFrame;
	}
	else if (mr.batch.editorPreviewLimitEnabled)
	{
		frameLimit = mr.batch.editorMaxInstancesPerFrame;
	}
	if (frameLimit > 0)
	{
		frameLimit = std::clamp(frameLimit, 1, 200000);
		outRemainingFrame = static_cast<uint32_t>(std::min<int>(frameLimit, static_cast<int>(std::min<uint32_t>(totalInstances, 200000u))));
	}

	uint32_t configuredMaxPerDraw = 0;
	if (mr.batch.runtimeMaxInstancesPerDraw > 0)
	{
		configuredMaxPerDraw = static_cast<uint32_t>(std::clamp(mr.batch.runtimeMaxInstancesPerDraw, 1, 8192));
	}
	using BatchType = std::remove_cv_t<std::remove_reference_t<TBatchRenderer>>;
	constexpr bool deformableBatch = std::is_same_v<BatchType, cmp_DeformableModelBatchRenderer>;
	outMaxPerDraw = ResolveRuntimeDrawSlice(model, configuredMaxPerDraw, deformableBatch);
}


const std::vector<DirectX::XMFLOAT4>& sys_ModelBatchRenderer::GetInstanceCullSpheres(
	const std::vector<DirectX::XMFLOAT4X4>& localWorlds,
	const ModelData& model,
	uint32_t totalInstances,
	const TransformComponent& tr,
	const BatchCullContext& cullContext,
	uint64_t placementRevision)
{
	struct CacheKey
	{
		const DirectX::XMFLOAT4X4* localWorlds = nullptr;
		const ModelData* model = nullptr;
		uint32_t count = 0;

		bool operator==(const CacheKey& rhs) const noexcept
		{
			return localWorlds == rhs.localWorlds && model == rhs.model && count == rhs.count;
		}
	};
	struct CacheKeyHash
	{
		size_t operator()(const CacheKey& key) const noexcept
		{
			size_t h = std::hash<const DirectX::XMFLOAT4X4*>{}(key.localWorlds);
			auto mix = [&](size_t value)
			{
				h ^= value + static_cast<size_t>(0x9e3779b97f4a7c15ull) + (h << 6u) + (h >> 2u);
			};
			mix(std::hash<const ModelData*>{}(key.model));
			mix(std::hash<uint32_t>{}(key.count));
			return h;
		}
	};
	struct CacheEntry
	{
		uint64_t placementRevision = 0u;
		DirectX::XMFLOAT4X4 rootWorld{};
		DirectX::XMFLOAT3 modelCenter{};
		float localRadius = 0.0f;
		std::vector<DirectX::XMFLOAT4> spheres;
	};
	static uint64_t s_sceneSerial = std::numeric_limits<uint64_t>::max();
	static std::unordered_map<CacheKey, CacheEntry, CacheKeyHash> s_cache;

	// Scene が変わったら全部捨てる。配置 pointer が蓄積し続けないよう件数にも上限を持つ。
	const uint64_t sceneSerial = SceneManager::Instance().GetSceneChangeSerial();
	if (s_sceneSerial != sceneSerial)
	{
		s_cache.clear();
		s_sceneSerial = sceneSerial;
	}
	const CacheKey key{ localWorlds.data(), &model, totalInstances };
	auto it = s_cache.find(key);
	bool inserted = false;
	if (it == s_cache.end())
	{
		if (s_cache.size() >= 128u) s_cache.clear();
		auto insertedPair = s_cache.try_emplace(key);
		it = insertedPair.first;
		inserted = insertedPair.second;
	}
	CacheEntry& cache = it->second;

	DirectX::XMFLOAT4X4 rootWorldF{};
	DirectX::XMStoreFloat4x4(&rootWorldF, (DirectX::XMMATRIX)tr.world);
	const DirectX::XMFLOAT3 modelCenter = model.GetBoundsCenter();
	const float localRadius = cullContext.modelRadius + cullContext.extraLocalRadius;
	const bool cacheValid =
		!inserted &&
		cache.placementRevision == placementRevision &&
		cache.spheres.size() == totalInstances &&
		std::memcmp(&cache.rootWorld, &rootWorldF, sizeof(rootWorldF)) == 0 &&
		std::memcmp(&cache.modelCenter, &modelCenter, sizeof(modelCenter)) == 0 &&
		cache.localRadius == localRadius;
	if (cacheValid) return cache.spheres;

	cache.placementRevision = placementRevision;
	cache.rootWorld = rootWorldF;
	cache.modelCenter = modelCenter;
	cache.localRadius = localRadius;
	cache.spheres.resize(totalInstances);

	// 再構築はplacement/root変更時だけ。ここでworker dispatchを増やすと
	// reroll/親移動時に一時的なjob集中を作るため、安定性優先で連続ループにする。
	using namespace DirectX;
	const XMMATRIX rootWorld = XMLoadFloat4x4(&rootWorldF);
	const XMVECTOR localCenter = XMLoadFloat3(&modelCenter);
	for (uint32_t i = 0; i < totalInstances; ++i)
	{
		XMFLOAT4& sphere = cache.spheres[i];
		sphere = XMFLOAT4(0.0f, 0.0f, 0.0f, -1.0f);

		const XMMATRIX world = XMLoadFloat4x4(&localWorlds[i]) * rootWorld;
		const float maxScale = CalcMatrixMaxScale(world);
		if (maxScale <= 0.0f || !std::isfinite(maxScale)) continue;

		XMFLOAT3 worldCenter{};
		XMStoreFloat3(&worldCenter, XMVector3TransformCoord(localCenter, world));
		if (!IsFiniteFloat3(worldCenter)) continue;

		const float worldRadius = localRadius * maxScale;
		if (!std::isfinite(worldRadius) || worldRadius <= 0.0f) continue;
		sphere = XMFLOAT4(worldCenter.x, worldCenter.y, worldCenter.z, worldRadius);
	}
	return cache.spheres;
}


template<class TBatchRenderer>
void sys_ModelBatchRenderer::DrawVisibleChunks(TBatchRenderer& mr,
	const TransformComponent& tr,
	const ModelData& model,
	const DirectX::XMFLOAT4& drawColor,
	float extraLocalRadius)
{
	const auto& localWorlds = mr.EnsureLocalWorlds();
	if (localWorlds.empty()) return;

	const auto& chunks = mr.batch.EnsureChunks();
	const uint32_t totalInstances = static_cast<uint32_t>(std::min<size_t>(localWorlds.size(), std::numeric_limits<uint32_t>::max()));
	const BatchCullContext cullContext = BuildBatchCullContext(tr, model, mr.batch, extraLocalRadius);

	BatchDrawSubmitter submitter{
		ShaderManager::Instance().Standard(), model, tr,
		tr.hasPrevWorld ? tr.prevWorld : tr.world,
		localWorlds, cullContext };
	submitter.drawColor = drawColor;
	submitter.placementRevision = mr.batch.GetRuntimeRevision();
	submitter.totalInstances = totalInstances;
	submitter.batchGuard = mr.batch.runtimeFreezeGuard && IsHeavyBatchWorkload(mr.batch, totalInstances, model);
	submitter.remainingFrame = totalInstances;
	submitter.maxPerDraw = totalInstances;
	if (submitter.batchGuard)
	{
		ResolveBatchDrawBudget(mr, model, totalInstances, submitter.remainingFrame, submitter.maxPerDraw);
	}

	// Chunk sphereが視界端へ触れた時も、その中の各InstanceをModel bounds sphereで追加判定する。
	// 以前はheavyBatchかつ256個以上に限定していたため、GameSceneの297～437個級Batchが
	// workload判定次第で個別カリング対象から外れていた。64個以上なら常時対象にする。
	if (mr.batch.enableChunkCulling && cullContext.valid && model.HasBounds() && totalInstances >= 64u)
	{
		submitter.instanceSpheres = &GetInstanceCullSpheres(localWorlds, model, totalInstances, tr, cullContext, submitter.placementRevision);
	}

	if (!mr.batch.enableChunkCulling || chunks.empty())
	{
		submitter.DrawRange(0u, totalInstances);
		return;
	}

	// 空間順に並んだ隣接visible chunkを1つのrangeへまとめる。
	// chunk=128 / maxPerDraw=512 のような場合、4 chunkを1回のDrawへ束ねられるため
	// frustum cullingの細かさを保ったままDrawCall数だけ減らせる。
	PendingRange pending;
	auto drawRange = [&](uint32_t start, uint32_t count) { return submitter.DrawRange(start, count); };
	for (const auto& chunk : chunks)
	{
		uint32_t safeStart = 0;
		uint32_t safeCount = 0;
		bool visible = false;
		if (chunk.count != 0 && chunk.start < localWorlds.size())
		{
			safeStart = static_cast<uint32_t>(chunk.start);
			safeCount = std::min<uint32_t>(chunk.count, static_cast<uint32_t>(localWorlds.size() - chunk.start));
			visible = safeCount != 0 && IsChunkVisible(tr, chunk, cullContext);
		}

		if (!visible)
		{
			if (!pending.Flush(drawRange)) return;
			continue;
		}
		if (pending.TryExtend(safeStart, safeCount)) continue;
		if (!pending.Flush(drawRange)) return;
		pending.Begin(safeStart, safeCount);
	}
	pending.Flush(drawRange);
}


std::shared_ptr<ModelData> sys_ModelBatchRenderer::ResolveModelData(const cmp_ModelRenderer::ModelHandle& handle)
{
	return std::visit([](auto&& m) -> std::shared_ptr<ModelData>
	{
		using T = std::decay_t<decltype(m)>;
		if constexpr (std::is_same_v<T, std::shared_ptr<ModelData>>)
		{
			return m;
		}
		else if constexpr (std::is_same_v<T, std::shared_ptr<ModelWork>>)
		{
			return m ? m->GetData() : std::shared_ptr<ModelData>{};
		}
		else
		{
			return {};
		}
	}, handle);
}


void sys_ModelBatchRenderer::UpdateModelWorkVariant(cmp_ModelRenderer::ModelHandle& handle, float dt)
{
	std::visit([dt](auto&& m)
	{
		using T = std::decay_t<decltype(m)>;
		if constexpr (std::is_same_v<T, std::shared_ptr<ModelWork>>)
		{
			if (m) m->Update(dt);
		}
	}, handle);
}


bool sys_ModelBatchRenderer::IsHeavyDeformableBatch(const cmp_DeformableModelBatchRenderer& mr)
{
	return mr.batchOptimizeForManyInstances &&
		mr.GetInstanceCount() >= std::max<uint32_t>(1u, mr.batchHeavyInstanceThreshold);
}


float sys_ModelBatchRenderer::ResolveDeformUpdateDt(Entity e, cmp_DeformableModelBatchRenderer& mr, float dt)
{
	// 数百instanceの変形batchも毎フレーム同時更新するとGameSceneで周期的な山になる。
	// Shadow省略などの「heavy」判定は既存設定を維持し、更新頻度だけ256instanceから抑える。
	const uint32_t updateThrottleThreshold = (std::min)(
		std::max<uint32_t>(1u, mr.batchHeavyInstanceThreshold),
		256u);
	const bool shouldThrottle = mr.batchOptimizeForManyInstances &&
		mr.GetInstanceCount() >= updateThrottleThreshold;
	if (!shouldThrottle)
	{
		mr.m_batchUpdateAccumulator = 0.0f;
		mr.m_batchUpdatePhaseInitialized = false;
		return dt;
	}

	const float rate = std::clamp(mr.batchDeformUpdateRate, 0.0f, 120.0f);
	if (rate <= 0.0f)
	{
		return 0.0f;
	}

	const float step = 1.0f / rate;
	if (!mr.m_batchUpdatePhaseInitialized)
	{
		// Entityごとに位相をずらし、複数の木/草batchが同じframeで一斉更新されるのを避ける。
		uint32_t hash = e.index * 1664525u + e.generation * 1013904223u;
		hash ^= hash >> 16;
		const float phase = static_cast<float>(hash & 1023u) / 1024.0f;
		mr.m_batchUpdateAccumulator = -phase * step;
		mr.m_batchUpdatePhaseInitialized = true;
	}

	mr.m_batchUpdateAccumulator += std::max(0.0f, dt);
	if (mr.m_batchUpdateAccumulator < step)
	{
		return 0.0f;
	}

	const float updateDt = mr.m_batchUpdateAccumulator;
	mr.m_batchUpdateAccumulator = std::fmod(mr.m_batchUpdateAccumulator, step);
	return updateDt;
}


void sys_ModelBatchRenderer::UpdateNormalBatch(World& world, float dt)
{
	world.View<cmp_ModelBatchRenderer>([dt](Entity, cmp_ModelBatchRenderer& mr)
	{
		mr.UpdateMotionCues(dt);
		sys_ModelBatchRenderer::UpdateModelWorkVariant(mr.model, dt);
	});
}


void sys_ModelBatchRenderer::UpdateDeformableBatch(World& world, float dt, bool editorPreview)
{
	if (editorPreview)
	{
		world.View<cmp_DeformableModelBatchRenderer>([dt](Entity e, cmp_DeformableModelBatchRenderer& mr)
		{
			const float updateDt = sys_ModelBatchRenderer::ResolveDeformUpdateDt(e, mr, dt);
			if (updateDt <= 0.0f)
			{
				return;
			}

			mr.UpdateEditorDebugPreview(updateDt);
			if (mr.debugPreviewPlaying)
			{
				const float previewDt = std::max(0.0f, updateDt) * std::clamp(mr.debugPreviewSpeed, 0.0f, 16.0f);
				mr.UpdateMotionCues(previewDt);
				sys_ModelBatchRenderer::UpdateModelWorkVariant(mr.model, previewDt);
			}
		});
		return;
	}

	world.ViewAll<cmp_DeformableModelBatchRenderer>([&world, dt](Entity e, cmp_DeformableModelBatchRenderer& mr)
	{
		const bool entityUpdateAllowed = world.ShouldRunEntity(e, SystemPhase::Update);
		if (!entityUpdateAllowed && !mr.ShouldAdvanceRuntimeDeformWhenStopped())
		{
			return;
		}

		const float updateDt = sys_ModelBatchRenderer::ResolveDeformUpdateDt(e, mr, dt);
		if (updateDt <= 0.0f)
		{
			return;
		}

		// 実行中はDraw内で分割メッシュを作らず、Update側で一度だけ安全に処理する。
		if (entityUpdateAllowed)
		{
			mr.EnsureSplitMeshCurrentForRuntime();
		}
		mr.UpdateDeform(updateDt);
		if (entityUpdateAllowed)
		{
			mr.UpdateMotionCues(updateDt);
			sys_ModelBatchRenderer::UpdateModelWorkVariant(mr.model, updateDt);
		}
	});
}


bool sys_ModelBatchRenderer::HasRootTransformVelocity(const TransformComponent& tr) noexcept
{
	if (!tr.hasPrevWorld) return false;
	return std::memcmp(&tr.world, &tr.prevWorld, sizeof(Math::Matrix)) != 0;
}


bool sys_ModelBatchRenderer::ShouldDrawBatch(const cmp_ModelRenderer& mr, const ModelBatchPlacement& batch, DrawPhase3D pass)
{
	if (!mr.enabled) return false;
	if (!batch.drawInEditor && !EditorRuntimeState::IsPlayMode()) return false;
	if (!mr.HasModel()) return false;
	if ((mr.drawPhase & pass) == None) return false;
	return true;
}


void sys_ModelBatchRenderer::DrawNormalBatch(World& world, DrawPhase3D pass)
{
	auto& shader = ShaderManager::Instance().Standard();

	world.View<cmp_ModelBatchRenderer, TransformComponent>(
		[&](Entity, cmp_ModelBatchRenderer& mr, TransformComponent& tr)
		{
			if (!ShouldDrawBatch(mr, mr.batch, pass)) return;
			const uint32_t instanceCount = mr.GetInstanceCount();
			if (ShouldSkipHeavyPass(mr.batch, instanceCount, pass)) return;
			if (shader.IsVelocityPass() && !HasRootTransformVelocity(tr))
			{
				// Normal batches use immutable ModelData + local instance matrices.
				// With an unchanged root, StandardShader's direct batch path rejects every
				// mesh part in Velocity anyway; skip chunk culling, LOD and ObjectData prep here.
				return;
			}

			const auto& localWorlds = mr.EnsureLocalWorlds();
			if (localWorlds.empty()) return;

			const float cameraDistance = CalcBatchCameraDistance(mr, tr);
			const bool shadowPass = shader.IsShadowPass();
			const auto& selected = mr.SelectModelForDraw(cameraDistance, shadowPass, shader);
			auto data = ResolveModelData(selected);
			if (!data)
			{
				shader.ClearMeshShaderLodSelectionForNextDraw();
				return;
			}
			if (ShouldSkipHeavyPass(mr.batch, instanceCount, pass, *data))
			{
				shader.ClearMeshShaderLodSelectionForNextDraw();
				return;
			}

			const bool visualPass = !shadowPass && !shader.IsVelocityPass();
			const DirectX::XMFLOAT4 drawColor = mr.GetCurrentLodDrawColor(mr.color, visualPass);

			// 通常バッチでは SetMeshDeformParams を呼ばない。
			// さらに PendingInstance ソート経路を通さず、StandardShader の direct batch fast path へ渡す。
			const bool applyReceiveShadowOverride = !shader.IsShadowPass() && !shader.IsVelocityPass();
			if (applyReceiveShadowOverride) shader.SetReceiveShadowStrength(mr.receiveShadow ? 1.0f : 0.0f);
			DrawVisibleChunks(mr, tr, *data, drawColor);
			if (applyReceiveShadowOverride) shader.SetReceiveShadowStrength(1.0f);

			shader.ClearMeshShaderLodSelectionForNextDraw();
		});
}


void sys_ModelBatchRenderer::DrawDeformableBatch(World& world, DrawPhase3D pass)
{
	auto& shader = ShaderManager::Instance().Standard();

	world.View<cmp_DeformableModelBatchRenderer, TransformComponent>(
		[&](Entity, cmp_DeformableModelBatchRenderer& mr, TransformComponent& tr)
		{
			if (!ShouldDrawBatch(mr, mr.batch, pass)) return;
			const uint32_t instanceCount = mr.GetInstanceCount();
			if (ShouldSkipHeavyPass(mr.batch, instanceCount, pass)) return;
			if (shader.IsVelocityPass() && mr.runtimeGpuSafeMode && mr.runtimeSkipVelocityPass) return;
			if (pass == Shadow && mr.batchSkipShadowPassWhenHeavy && IsHeavyDeformableBatch(mr)) return;

			DirectX::XMFLOAT4 deform0 = mr.GetMeshDeform0ForDraw();
			if (shader.IsVelocityPass() && !HasRootTransformVelocity(tr))
			{
				// Wind/Grassは頂点を周期変形するが現在のVelocity shaderはWave(mode=2)だけをMV対象にする。
				// 最終的に捨てるWind batchは、可視判定・LOD・ObjectData準備へ入る前に抜く。
				const int deformMode = (deform0.x > 0.5f)
					? static_cast<int>(deform0.y + 0.5f)
					: 0;
				if (deformMode != 2) return;
			}

			const auto& localWorlds = mr.EnsureLocalWorlds();
			if (localWorlds.empty()) return;

			const float cameraDistance = CalcBatchCameraDistance(mr, tr);
			mr.PrepareDistanceLodForDraw(cameraDistance);
			const bool shadowPass = shader.IsShadowPass();
			// Draw中には分割メッシュを絶対に作らない。
			// バッチはインスタンス数が多いため、ここで再構築するとエディタ/実行の両方で固まりやすい。


			const auto& selected = mr.SelectModelForDraw(cameraDistance, shadowPass, shader);
			auto data = ResolveModelData(selected);
			if (!data)
			{
				shader.ClearMeshShaderLodSelectionForNextDraw();
				return;
			}
			if (ShouldSkipHeavyPass(mr.batch, instanceCount, pass, *data))
			{
				shader.ClearMeshShaderLodSelectionForNextDraw();
				return;
			}

			const bool visualPass = !shadowPass && !shader.IsVelocityPass();
			const DirectX::XMFLOAT4 drawColor = mr.GetCurrentLodDrawColor(mr.color, visualPass);

			const bool suppressVelocity = mr.runtimeGpuSafeMode && mr.runtimeSkipVelocityPass;
			const bool suppressDxr = mr.runtimeGpuSafeMode && mr.runtimeSuppressDxrRegistration;
			if (suppressVelocity || suppressDxr) shader.PushDrawStateOverride(suppressVelocity, suppressDxr);

			const bool heavyRuntimeDeformBatch = EditorRuntimeState::IsPlayMode() && IsHeavyDeformableBatch(mr);
			if (heavyRuntimeDeformBatch && deform0.x > 0.5f)
			{
				// 大量の草/葉を同時に動かす場合でも完全停止はさせず、
				// 実行中だけ振幅・周波数を少し安全側に丸めてGPU負荷と巨大AABB化を抑える。
				deform0.z = std::clamp(deform0.z, -0.85f, 0.85f);
				deform0.w = std::clamp(std::fabs(deform0.w), 0.0001f, 18.0f);
			}

			shader.SetMeshDeformParams(
				deform0,
				mr.GetMeshDeform1(),
				mr.GetMeshDeform2(),
				mr.GetMeshDeform3(),
				mr.GetMeshDeform4(),
				mr.GetMeshDeform5(),
				mr.GetMeshDeformWindMask(),
				mr.deformTargetPart,
				mr.GetDeformTargetPartMaskForShader());

			float deformExtraLocalRadius = 0.0f;
			if (deform0.x > 0.5f && std::isfinite(deform0.z))
			{
				deformExtraLocalRadius = std::clamp(std::fabs(deform0.z) * 2.0f, 0.0f, 1024.0f);
			}

			// 変形バッチもチャンク単位で視界外を捨ててから、direct batch fast path へ渡す。
			// 変形振幅ぶんだけチャンク半径を広げ、波/風で動いた頂点が視界端で暴れないようにする。
			const bool applyReceiveShadowOverride = !shader.IsShadowPass() && !shader.IsVelocityPass();
			if (applyReceiveShadowOverride) shader.SetReceiveShadowStrength(mr.receiveShadow ? 1.0f : 0.0f);
			DrawVisibleChunks(mr, tr, *data, drawColor, deformExtraLocalRadius);
			if (applyReceiveShadowOverride) shader.SetReceiveShadowStrength(1.0f);

			shader.ClearMeshDeformParams();
			if (suppressVelocity || suppressDxr) shader.PopDrawStateOverride(suppressVelocity, suppressDxr);
			shader.ClearMeshShaderLodSelectionForNextDraw();
		});
}


void sys_ModelBatchRenderer::CopyMatrixToFloatArray(const Math::Matrix& m, float out[16])
{
	out[0] = m._11;  out[1] = m._12;  out[2] = m._13;  out[3] = m._14;
	out[4] = m._21;  out[5] = m._22;  out[6] = m._23;  out[7] = m._24;
	out[8] = m._31;  out[9] = m._32;  out[10] = m._33; out[11] = m._34;
	out[12] = m._41; out[13] = m._42; out[14] = m._43; out[15] = m._44;
}


Math::Matrix sys_ModelBatchRenderer::MatrixFromFloatArray(const float in[16])
{
	return Math::Matrix(
		in[0], in[1], in[2], in[3],
		in[4], in[5], in[6], in[7],
		in[8], in[9], in[10], in[11],
		in[12], in[13], in[14], in[15]);
}


float sys_ModelBatchRenderer::MaxWorldScaleFromMatrix(const Math::Matrix& world)
{
	const Math::Vector3 row0(world._11, world._12, world._13);
	const Math::Vector3 row1(world._21, world._22, world._23);
	const Math::Vector3 row2(world._31, world._32, world._33);
	float s = std::max(row0.Length(), std::max(row1.Length(), row2.Length()));
	if (!std::isfinite(s) || s <= 0.0001f) s = 1.0f;
	return s;
}


float sys_ModelBatchRenderer::MaxLocalScaleFromXMFLOAT4X4(const DirectX::XMFLOAT4X4& m)
{
	const float sx = std::sqrt(m._11 * m._11 + m._12 * m._12 + m._13 * m._13);
	const float sy = std::sqrt(m._21 * m._21 + m._22 * m._22 + m._23 * m._23);
	const float sz = std::sqrt(m._31 * m._31 + m._32 * m._32 + m._33 * m._33);
	float s = std::max(sx, std::max(sy, sz));
	if (!std::isfinite(s) || s <= 0.0001f) s = 1.0f;
	return s;
}


sys_ModelBatchRenderer::BatchRay sys_ModelBatchRenderer::BuildBatchRay(const EditorRuntimeState::GameViewport& viewport)
{
	BatchRay out{};
	const Camera* camera = Camera::GetActiveCamera();
	if (!camera) return out;
	if (!viewport.valid || viewport.width <= 1.0f || viewport.height <= 1.0f) return out;

	const ImVec2 mouse = ImGui::GetIO().MousePos;
	const float vx = mouse.x - viewport.x;
	const float vy = mouse.y - viewport.y;
	if (!std::isfinite(vx) || !std::isfinite(vy)) return out;
	if (vx < 0.0f || vy < 0.0f || vx > viewport.width || vy > viewport.height) return out;

	const DirectX::XMMATRIX view = static_cast<DirectX::XMMATRIX>(camera->GetCameraViewMatrix());
	const DirectX::XMMATRIX proj = static_cast<DirectX::XMMATRIX>(camera->GetProjMatrix());
	const DirectX::XMMATRIX world = DirectX::XMMatrixIdentity();
	const DirectX::XMVECTOR nearPoint = DirectX::XMVector3Unproject(
		DirectX::XMVectorSet(vx, vy, 0.0f, 1.0f),
		0.0f, 0.0f, viewport.width, viewport.height, 0.0f, 1.0f, proj, view, world);
	const DirectX::XMVECTOR farPoint = DirectX::XMVector3Unproject(
		DirectX::XMVectorSet(vx, vy, 1.0f, 1.0f),
		0.0f, 0.0f, viewport.width, viewport.height, 0.0f, 1.0f, proj, view, world);

	DirectX::XMVECTOR dir = DirectX::XMVectorSubtract(farPoint, nearPoint);
	const float lenSq = DirectX::XMVectorGetX(DirectX::XMVector3LengthSq(dir));
	if (!std::isfinite(lenSq) || lenSq <= 1.0e-8f) return out;
	out.origin = nearPoint;
	out.direction = DirectX::XMVector3Normalize(dir);
	out.valid = true;
	return out;
}


bool sys_ModelBatchRenderer::IntersectRaySphere(const BatchRay& ray, DirectX::XMVECTOR center, float radius, float& outDistance)
{
	if (!ray.valid) return false;
	if (!std::isfinite(radius) || radius <= 0.0001f) radius = 0.5f;
	const DirectX::XMVECTOR m = DirectX::XMVectorSubtract(ray.origin, center);
	const float b = DirectX::XMVectorGetX(DirectX::XMVector3Dot(m, ray.direction));
	const float c = DirectX::XMVectorGetX(DirectX::XMVector3Dot(m, m)) - radius * radius;
	if (c > 0.0f && b > 0.0f) return false;
	const float disc = b * b - c;
	if (!std::isfinite(disc) || disc < 0.0f) return false;
	float t = -b - std::sqrt(disc);
	if (t < 0.0f) t = 0.0f;
	outDistance = t;
	return std::isfinite(outDistance);
}


sys_ModelBatchRenderer::BatchModelPickBounds sys_ModelBatchRenderer::BuildBatchModelPickBounds(const ModelData& model)
{
	using namespace DirectX;

	struct PartSphere
	{
		XMFLOAT3 center{};
		float radius = 0.0f;
	};

	const auto& nodes = model.GetNodes();
	const auto& parts = model.GetMeshParts();
	std::vector<XMMATRIX> absWorld(nodes.size(), XMMatrixIdentity());
	std::vector<uint8_t> state(nodes.size(), 0);
	for (size_t i = 0; i < nodes.size(); ++i)
	{
		ModelRaycast::ResolveNodeAbsolute(nodes, static_cast<int>(i), state, absWorld);
	}

	std::vector<PartSphere> spheres;
	spheres.reserve(parts.size());
	const float maxFloat = std::numeric_limits<float>::max();
	XMFLOAT3 minPoint(maxFloat, maxFloat, maxFloat);
	XMFLOAT3 maxPoint(-maxFloat, -maxFloat, -maxFloat);

	for (const auto& part : parts)
	{
		if (!part.mesh.HasBounds()) continue;

		XMMATRIX partLocal = XMMatrixIdentity();
		if (part.nodeIndex >= 0 && part.nodeIndex < static_cast<int>(absWorld.size()))
		{
			partLocal = absWorld[static_cast<size_t>(part.nodeIndex)];
		}
		if (!ModelRaycast::IsFiniteMatrix(partLocal)) continue;

		const XMFLOAT3& meshCenter = part.mesh.GetBoundsCenter();
		const XMVECTOR centerV = XMVector3TransformCoord(XMLoadFloat3(&meshCenter), partLocal);
		XMFLOAT3 center{};
		XMStoreFloat3(&center, centerV);

		float radius = part.mesh.GetBoundsRadius() * ModelRaycast::MaxScale(partLocal);
		if (!std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(center.z) ||
			!std::isfinite(radius) || radius <= 0.0f)
		{
			continue;
		}

		radius = std::max(0.001f, radius);
		spheres.push_back(PartSphere{ center, radius });
		minPoint.x = std::min(minPoint.x, center.x - radius);
		minPoint.y = std::min(minPoint.y, center.y - radius);
		minPoint.z = std::min(minPoint.z, center.z - radius);
		maxPoint.x = std::max(maxPoint.x, center.x + radius);
		maxPoint.y = std::max(maxPoint.y, center.y + radius);
		maxPoint.z = std::max(maxPoint.z, center.z + radius);
	}

	BatchModelPickBounds out{};
	if (spheres.empty())
	{
		if (!model.HasBounds()) return out;
		out.center = model.GetBoundsCenter();
		out.radius = std::max(0.05f, model.GetBoundsRadius());
		out.valid = std::isfinite(out.center.x) && std::isfinite(out.center.y) &&
			std::isfinite(out.center.z) && std::isfinite(out.radius);
		return out;
	}

	out.center = XMFLOAT3(
		(minPoint.x + maxPoint.x) * 0.5f,
		(minPoint.y + maxPoint.y) * 0.5f,
		(minPoint.z + maxPoint.z) * 0.5f);

	const XMVECTOR aggregateCenter = XMLoadFloat3(&out.center);
	float aggregateRadius = 0.0f;
	for (const PartSphere& sphere : spheres)
	{
		const float centerDistance = XMVectorGetX(XMVector3Length(
			XMVectorSubtract(XMLoadFloat3(&sphere.center), aggregateCenter)));
		if (std::isfinite(centerDistance))
		{
			aggregateRadius = std::max(aggregateRadius, centerDistance + sphere.radius);
		}
	}

	out.radius = std::max(0.05f, aggregateRadius);
	out.valid = std::isfinite(out.center.x) && std::isfinite(out.center.y) &&
		std::isfinite(out.center.z) && std::isfinite(out.radius);
	return out;
}


Math::Vector3 sys_ModelBatchRenderer::QuaternionToEulerRadians(const Math::Quaternion& q)
{
	const float qw = q.w;
	const float qx = q.x;
	const float qy = q.y;
	const float qz = q.z;

	const float sinp = 2.0f * (qw * qx - qy * qz);
	float pitch = 0.0f;
	if (std::fabs(sinp) >= 1.0f) pitch = std::copysign(DirectX::XM_PIDIV2, sinp);
	else pitch = std::asin(sinp);

	const float siny_cosp = 2.0f * (qw * qy + qx * qz);
	const float cosy_cosp = 1.0f - 2.0f * (qx * qx + qy * qy);
	const float yaw = std::atan2(siny_cosp, cosy_cosp);

	const float sinr_cosp = 2.0f * (qw * qz + qx * qy);
	const float cosr_cosp = 1.0f - 2.0f * (qx * qx + qz * qz);
	const float roll = std::atan2(sinr_cosp, cosr_cosp);
	return Math::Vector3(pitch, yaw, roll);
}


template<class TBatchRenderer>
bool sys_ModelBatchRenderer::SelectBatchInstance(World& world, Entity e, TBatchRenderer& mr, uint32_t index)
{
	if (!e.IsValid() || !world.IsAlive(e)) return false;
	const auto& localWorlds = mr.EnsureLocalWorlds();
	if (index >= localWorlds.size()) return false;

	mr.batch.m_editorSelected = static_cast<int>(index);
	EditorBridge::Selection::SelectEcsBatchInstance(e, static_cast<int>(index));
	s_batchEditStatus = "Selected batch instance. Generated placement mode is preserved.";
	return true;
}


template<class TBatchRenderer>
void sys_ModelBatchRenderer::TryPickBatchRenderer(World& world, Entity e, TBatchRenderer& mr, TransformComponent& tr,
	const BatchRay& ray, BatchPickResult& best, bool deformable)
{
	if (!s_batchInstancePickEnabled) return;
	if (!mr.enabled || !mr.HasModel()) return;
	if (!mr.batch.drawInEditor && !EditorRuntimeState::IsPlayMode()) return;
	const auto data = ResolveModelData(mr.model);
	if (!data) return;

	const auto& localWorlds = mr.EnsureLocalWorlds();
	if (localWorlds.empty()) return;
	const uint32_t totalInstances = static_cast<uint32_t>(
		std::min<size_t>(localWorlds.size(), std::numeric_limits<uint32_t>::max()));
	const BatchModelPickBounds pickBounds = BuildBatchModelPickBounds(*data);
	if (!pickBounds.valid) return;
	const float baseLocalRadius = pickBounds.radius;
	const DirectX::XMFLOAT3 localCenter = pickBounds.center;
	const DirectX::XMMATRIX rootWorld = static_cast<DirectX::XMMATRIX>(tr.world);
	const float rootScale = MaxWorldScaleFromMatrix(tr.world);

	// Editor preview guardで描画されていないinstanceをクリック選択しない。
	// DrawVisibleChunksと同じ「visible chunkから順にframe budgetを消費」する。
	const bool batchGuard = mr.batch.runtimeFreezeGuard && IsHeavyBatch(mr.batch, totalInstances);
	uint32_t remainingPick = totalInstances;
	if (batchGuard && mr.batch.editorPreviewLimitEnabled && mr.batch.editorMaxInstancesPerFrame > 0)
	{
		const int frameLimit = std::clamp(mr.batch.editorMaxInstancesPerFrame, 1, 200000);
		remainingPick = static_cast<uint32_t>(std::min<int>(
			frameLimit, static_cast<int>(std::min<uint32_t>(totalInstances, 200000u))));
	}

	float deformExtraLocalRadius = 0.0f;
	using BatchType = std::remove_cv_t<std::remove_reference_t<TBatchRenderer>>;
	if constexpr (std::is_same_v<BatchType, cmp_DeformableModelBatchRenderer>)
	{
		const DirectX::XMFLOAT4 deform0 = mr.GetMeshDeform0ForDraw();
		if (deform0.x > 0.5f && std::isfinite(deform0.z))
		{
			deformExtraLocalRadius = std::clamp(std::fabs(deform0.z) * 2.0f, 0.0f, 1024.0f);
		}
	}

	auto testInstanceRange = [&](uint32_t start, uint32_t count)
	{
		if (start >= totalInstances || count == 0) return;
		const uint32_t end = std::min<uint32_t>(totalInstances, start + count);
		for (uint32_t i = start; i < end; ++i)
		{
			const DirectX::XMMATRIX local = DirectX::XMLoadFloat4x4(&localWorlds[i]);
			const DirectX::XMMATRIX world = local * rootWorld;
			const DirectX::XMVECTOR center = DirectX::XMVector3TransformCoord(DirectX::XMLoadFloat3(&localCenter), world);
			const float radius = std::max(0.15f, (baseLocalRadius + deformExtraLocalRadius) * rootScale * MaxLocalScaleFromXMFLOAT4X4(localWorlds[i]) * std::max(0.1f, s_batchPickRadiusScale));

			float sphereT = 0.0f;
			if (!IntersectRaySphere(ray, center, radius, sphereT)) continue;

			float exactT = 0.0f;
			const bool exactHit = ModelRaycast::RaycastExact(
				*data, world, ray.origin, ray.direction, exactT);

			// Deformable batches move vertices on the GPU, so the undeformed CPU
			// mesh can miss. Only those batches keep the sphere as a fallback.
			const bool hit = exactHit || deformable;
			const float t = exactHit ? exactT : sphereT;
			if (hit && t < best.distance)
			{
				best.distance = t;
				best.entity = e;
				best.instanceIndex = i;
				best.deformable = deformable;
			}
		}
	};

	const auto& chunks = mr.batch.EnsureChunks();
	if (!mr.batch.enableChunkCulling || chunks.empty())
	{
		testInstanceRange(0u, remainingPick);
		return;
	}

	for (const auto& chunk : chunks)
	{
		if (batchGuard && remainingPick == 0) break;
		if (chunk.count == 0 || chunk.start >= localWorlds.size()) continue;

		const uint32_t safeCount = std::min<uint32_t>(
			chunk.count, static_cast<uint32_t>(localWorlds.size() - chunk.start));
		if (safeCount == 0) continue;
		if (!IsChunkVisible(tr, chunk, *data, mr.batch, deformExtraLocalRadius)) continue;

		uint32_t visibleCount = safeCount;
		if (batchGuard)
		{
			visibleCount = std::min<uint32_t>(visibleCount, remainingPick);
		}
		if (visibleCount == 0) break;

		const DirectX::XMVECTOR chunkCenterLocal = DirectX::XMVectorSet(chunk.center.x, chunk.center.y, chunk.center.z, 1.0f);
		const DirectX::XMVECTOR chunkCenterWorld = DirectX::XMVector3TransformCoord(chunkCenterLocal, rootWorld);
		const float chunkRadius = (chunk.radius + (baseLocalRadius + deformExtraLocalRadius) * mr.batch.GetCachedMaxInstanceScale())
			* rootScale * std::max(0.1f, s_batchPickRadiusScale);
		float chunkT = 0.0f;
		if (IntersectRaySphere(ray, chunkCenterWorld, std::max(0.25f, chunkRadius), chunkT))
		{
			testInstanceRange(chunk.start, visibleCount);
		}

		if (batchGuard)
		{
			remainingPick -= visibleCount;
		}
	}
}


void sys_ModelBatchRenderer::UpdateBatchInstanceClickPick(World& world)
{
	if (!s_batchInstancePickEnabled) return;
	// Terrain brush owns viewport clicks. Do not spend CPU scanning batch instances
	// for a pick that EditorSelection will discard at the end of the frame.
	if (EditorBridge::Selection::IsTransformGizmoSuppressed()) return;
	if (!ImGui::GetCurrentContext()) return;
	if (!EditorRuntimeState::IsEditorUiFrameVisible()) return;
	if (EditorRuntimeState::IsPlayMode()) return;
	if (ImGui::IsAnyItemActive() || ImGuizmo::IsUsing()) return;
	const bool leftClick = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
	const bool rightClick = s_batchRightClickPickEnabled &&
		ImGui::IsMouseClicked(ImGuiMouseButton_Right);
	if (!leftClick && !rightClick) return;

	const EditorRuntimeState::GameViewport gameViewport = EditorRuntimeState::GetGameViewport();
	if (!gameViewport.IsValid()) return;
	const auto& viewport = gameViewport;
	if (!viewport.hovered) return;

	BatchRay ray = BuildBatchRay(viewport);
	if (!ray.valid) return;

	EditorBridge::Selection::NotifyViewportPickClick(false, rightClick);
	BatchPickResult best{};
	world.ViewAll<cmp_ModelBatchRenderer, TransformComponent>([&](Entity e, cmp_ModelBatchRenderer& mr, TransformComponent& tr)
	{
		TryPickBatchRenderer(world, e, mr, tr, ray, best, false);
	});
	world.ViewAll<cmp_DeformableModelBatchRenderer, TransformComponent>([&](Entity e, cmp_DeformableModelBatchRenderer& mr, TransformComponent& tr)
	{
		TryPickBatchRenderer(world, e, mr, tr, ray, best, true);
	});

	if (!best.entity.IsValid()) return;
	EditorBridge::Selection::SubmitEcsBatchWorldPick(
		best.entity, static_cast<int>(best.instanceIndex), best.distance);
}


template<class TBatchRenderer>
bool sys_ModelBatchRenderer::DeleteBatchInstanceFromRenderer(TBatchRenderer& mr, int instanceIndex)
{
	if (instanceIndex < 0) return false;

	const auto& localWorlds = mr.EnsureLocalWorlds();
	const uint32_t index = static_cast<uint32_t>(instanceIndex);
	if (index >= localWorlds.size()) return false;

	const bool generatedPlacement = mr.batch.mode != ModelBatchPlacement::Mode::Manual;
	if (!mr.batch.RemoveCachedInstance(index)) return false;
	mr.batch.m_editorSelected = -1;
	s_batchGizmoUndo = {};
	s_batchEditStatus = generatedPlacement
		? "Selected generated batch instance was hidden individually. Placement mode and density settings were preserved."
		: "Selected manual batch instance was deleted.";
	return true;
}


bool sys_ModelBatchRenderer::DeleteSelectedBatchInstance(World& world, Entity e, int instanceIndex)
{
	if (!e.IsValid() || !world.IsAlive(e) || instanceIndex < 0) return false;

	if (auto* normal = world.Get<cmp_ModelBatchRenderer>(e))
	{
		return DeleteBatchInstanceFromRenderer(*normal, instanceIndex);
	}
	if (auto* deform = world.Get<cmp_DeformableModelBatchRenderer>(e))
	{
		return DeleteBatchInstanceFromRenderer(*deform, instanceIndex);
	}
	return false;
}


void sys_ModelBatchRenderer::BeginBatchGizmoUndoIfNeeded(Entity e)
{
	// HotReloadSamplePlugin is a separate DLL. Calling EditorUndoRedo directly from here
	// creates unresolved externals on projects where the editor undo singleton is not exported.
	// Keep a lightweight edit state only; the edited manual instance is still saved normally
	// through the batch component data.
	if (s_batchGizmoUndo.active) return;
	if (!e.IsValid()) return;

	s_batchGizmoUndo = {};
	s_batchGizmoUndo.active = true;
	s_batchGizmoUndo.entity = e;
}


void sys_ModelBatchRenderer::CommitBatchGizmoUndoIfFinished()
{
	if (!s_batchGizmoUndo.active || ImGuizmo::IsUsing()) return;
	s_batchGizmoUndo = {};
}


template<class TBatchRenderer>
bool sys_ModelBatchRenderer::ResolveSelectedBatch(World& world, Entity e, TBatchRenderer*& outRenderer, TransformComponent*& outTransform, uint32_t& outIndex)
{
	outRenderer = nullptr;
	outTransform = nullptr;
	outIndex = 0;
	if (!e.IsValid() || !world.IsAlive(e)) return false;
	auto* mr = world.Get<TBatchRenderer>(e);
	auto* tr = world.Get<TransformComponent>(e);
	if (!mr || !tr) return false;

	const int index = EditorBridge::Selection::GetEcsBatchInstanceIndex();
	if (index < 0) return false;
	const auto& localWorlds = mr->EnsureLocalWorlds();
	if (static_cast<size_t>(index) >= localWorlds.size()) return false;

	mr->batch.m_editorSelected = index;
	outRenderer = mr;
	outTransform = tr;
	outIndex = static_cast<uint32_t>(index);
	return true;
}


bool sys_ModelBatchRenderer::BuildSelectedBatchInstanceWorld(World& world, Entity e, Math::Matrix& outWorld, bool& outDeformable)
{
	outWorld = Math::Matrix::Identity;
	outDeformable = false;
	cmp_ModelBatchRenderer* normal = nullptr;
	cmp_DeformableModelBatchRenderer* deform = nullptr;
	TransformComponent* tr = nullptr;
	uint32_t index = 0;

	if (ResolveSelectedBatch(world, e, normal, tr, index))
	{
		const auto& inst = normal->batch.GetCachedInstances()[index];
		outWorld = Math::Matrix(ModelBatchPlacement::MakeLocalMatrix(inst, normal->batch.instanceScale)) * tr->world;
		outDeformable = false;
		return true;
	}
	if (ResolveSelectedBatch(world, e, deform, tr, index))
	{
		const auto& inst = deform->batch.GetCachedInstances()[index];
		outWorld = Math::Matrix(ModelBatchPlacement::MakeLocalMatrix(inst, deform->batch.instanceScale)) * tr->world;
		outDeformable = true;
		return true;
	}
	return false;
}


bool sys_ModelBatchRenderer::ApplyWorldToBatchInstance(World& world, Entity e, const Math::Matrix& desiredWorld)
{
	cmp_ModelBatchRenderer* normal = nullptr;
	cmp_DeformableModelBatchRenderer* deform = nullptr;
	TransformComponent* tr = nullptr;
	uint32_t index = 0;

	auto apply = [&](auto* mr, TransformComponent* rootTr, uint32_t idx) -> bool
	{
		if (!mr || !rootTr) return false;
		const auto& cached = mr->batch.GetCachedInstances();
		if (idx >= cached.size()) return false;

		Math::Matrix invRoot = rootTr->world;
		invRoot = invRoot.Invert();
		// DirectX::SimpleMath::Matrix::Decompose is non-const in this environment.
		// Keep the decomposed matrix mutable so VS does not try to call it on a const Matrix.
		Math::Matrix local = desiredWorld * invRoot;

		Math::Vector3 scale{};
		Math::Quaternion rotation{};
		Math::Vector3 translation{};
		if (!local.Decompose(scale, rotation, translation)) return false;

		ModelBatchPlacement::Instance inst = cached[idx];
		const float globalScale = std::max(0.0001f, mr->batch.instanceScale);
		inst.position = DirectX::XMFLOAT3(translation.x, translation.y, translation.z);
		const Math::Vector3 euler = QuaternionToEulerRadians(rotation);
		inst.rotationDeg = DirectX::XMFLOAT3(
			DirectX::XMConvertToDegrees(euler.x),
			DirectX::XMConvertToDegrees(euler.y),
			DirectX::XMConvertToDegrees(euler.z));
		inst.scale = DirectX::XMFLOAT3(
			std::max(0.0001f, scale.x / globalScale),
			std::max(0.0001f, scale.y / globalScale),
			std::max(0.0001f, scale.z / globalScale));

		if (!mr->batch.SetCachedInstance(idx, inst)) return false;
		mr->batch.m_editorSelected = static_cast<int>(idx);
		s_batchEditStatus = mr->batch.mode == ModelBatchPlacement::Mode::Manual
			? "Edited selected manual batch instance."
			: "Edited only the selected generated batch instance. Placement mode was preserved.";
		return true;
	};

	if (ResolveSelectedBatch(world, e, normal, tr, index)) return apply(normal, tr, index);
	if (ResolveSelectedBatch(world, e, deform, tr, index)) return apply(deform, tr, index);
	return false;
}


void sys_ModelBatchRenderer::ApplyBatchGizmoShortcuts()
{
	if (!EditorBridge::Selection::HasEcsBatchInstance()) return;
	const ImGuiIO& io = ImGui::GetIO();
	if (io.WantTextInput || ImGui::IsAnyItemActive() || ImGuizmo::IsUsing()) return;
	if (ImGui::IsKeyPressed(ImGuiKey_W)) s_batchGizmoOperation = ImGuizmo::TRANSLATE;
	if (ImGui::IsKeyPressed(ImGuiKey_E)) s_batchGizmoOperation = ImGuizmo::ROTATE;
	if (ImGui::IsKeyPressed(ImGuiKey_R)) s_batchGizmoOperation = ImGuizmo::SCALE;
}


void sys_ModelBatchRenderer::DrawBatchInstanceGizmo(World& world)
{
	if (!s_batchInstanceGizmoEnabled || !EditorBridge::Selection::HasEcsBatchInstance())
	{
		CommitBatchGizmoUndoIfFinished();
		return;
	}
	if (EditorRuntimeState::IsPlayMode())
	{
		CommitBatchGizmoUndoIfFinished();
		return;
	}

	const Camera* camera = Camera::GetActiveCamera();
	if (!camera)
	{
		CommitBatchGizmoUndoIfFinished();
		return;
	}
	const EditorRuntimeState::GameViewport gameViewport = EditorRuntimeState::GetGameViewport();
	if (!gameViewport.IsValid())
	{
		CommitBatchGizmoUndoIfFinished();
		return;
	}

	const Entity e = EditorBridge::Selection::GetEcs();
	if (!e.IsValid() || !world.IsAlive(e))
	{
		EditorBridge::Selection::Clear();
		CommitBatchGizmoUndoIfFinished();
		return;
	}

	Math::Matrix modelWorld = Math::Matrix::Identity;
	bool deformable = false;
	if (!BuildSelectedBatchInstanceWorld(world, e, modelWorld, deformable))
	{
		CommitBatchGizmoUndoIfFinished();
		return;
	}
	(void)deformable;

	const auto& viewport = gameViewport;
	if (!viewport.drawList || !viewport.window)
	{
		CommitBatchGizmoUndoIfFinished();
		return;
	}

	float view[16]{};
	float proj[16]{};
	float model[16]{};
	CopyMatrixToFloatArray(camera->GetCameraViewMatrix(), view);
	CopyMatrixToFloatArray(camera->GetProjMatrix(), proj);
	CopyMatrixToFloatArray(modelWorld, model);

	const float* snap = nullptr;
	if (s_batchGizmoUseSnap)
	{
		switch (s_batchGizmoOperation)
		{
		case ImGuizmo::ROTATE: snap = s_batchSnapRotation; break;
		case ImGuizmo::SCALE:
		case ImGuizmo::SCALEU: snap = s_batchSnapScale; break;
		default: snap = s_batchSnapTranslation; break;
		}
	}

	ImGuizmo::SetDrawlist(viewport.drawList);
	ImGuizmo::SetAlternativeWindow(viewport.window);
	ImGuizmo::SetRect(viewport.x, viewport.y, viewport.width, viewport.height);
	ImGuizmo::SetOrthographic(false);
	ImGuizmo::AllowAxisFlip(false);
	ImGuizmo::Enable(true);

	viewport.drawList->PushClipRect(
		ImVec2(viewport.x, viewport.y),
		ImVec2(viewport.x + viewport.width, viewport.y + viewport.height),
		true);
	const bool manipulated = ImGuizmo::Manipulate(
		view,
		proj,
		s_batchGizmoOperation,
		s_batchGizmoMode,
		model,
		nullptr,
		snap);

	// Batch instance gizmoも通常Transform Gizmoと同じ入力優先順位にする。
	// ハンドルを掴んだ左クリックを、その奥のModel/Texture選択へ流さない。
	if (ImGuizmo::IsOver() || ImGuizmo::IsUsing())
	{
		EditorBridge::Selection::BlockViewportPickForCurrentFrame();
	}

	viewport.drawList->PopClipRect();

	ImGuizmo::SetAlternativeWindow(nullptr);
	ImGuizmo::Enable(true);

	if (manipulated)
	{
		BeginBatchGizmoUndoIfNeeded(e);
		const Math::Matrix desired = MatrixFromFloatArray(model);
		ApplyWorldToBatchInstance(world, e, desired);
	}
	CommitBatchGizmoUndoIfFinished();
}


void sys_ModelBatchRenderer::DrawBatchInstanceDebugWindow(World& world)
{
	if (!EditorRuntimeState::IsEditorUiFrameVisible()) return;
	if (!EditorRuntimeState::IsEditorUiVisible()) return;

	ApplyBatchGizmoShortcuts();
	ImGui::Begin("デバッグ###Debug");
	if (ImGui::CollapsingHeader("バッチインスタンス選択 / ギズモ###Batch Instance Select / Gizmo"))
	{
		ImGui::Checkbox("クリック選択バッチインスタンス###Click Select Batch Instance", &s_batchInstancePickEnabled);
		ImGui::Checkbox("右クリックバッチ選ぶ###Right Click Batch Pick", &s_batchRightClickPickEnabled);
		ImGui::Checkbox("バッチインスタンスギズモ###Batch Instance Gizmo", &s_batchInstanceGizmoEnabled);
		ImGui::TextDisabled("グリッド・ランダム・円配置の生成インスタンスは個別差分で編集するため、Manualベイクは不要です。");
		ImGui::DragFloat("バッチ選ぶ半径拡大率###Batch Pick Radius Scale", &s_batchPickRadiusScale, 0.01f, 0.1f, 5.0f, "%.2f");

		ImGui::Separator();
		ImGui::TextUnformatted("バッチギズモ操作");
		if (ImGui::RadioButton("移動 W##batch", s_batchGizmoOperation == ImGuizmo::TRANSLATE)) s_batchGizmoOperation = ImGuizmo::TRANSLATE;
		ImGui::SameLine();
		if (ImGui::RadioButton("E軸回転##batch", s_batchGizmoOperation == ImGuizmo::ROTATE)) s_batchGizmoOperation = ImGuizmo::ROTATE;
		ImGui::SameLine();
		if (ImGui::RadioButton("拡大率 R##batch", s_batchGizmoOperation == ImGuizmo::SCALE)) s_batchGizmoOperation = ImGuizmo::SCALE;
		ImGui::Checkbox("バッチスナップ###Batch Snap", &s_batchGizmoUseSnap);
		if (s_batchGizmoUseSnap)
		{
			ImGui::DragFloat3("バッチ移動スナップ###Batch Move Snap", s_batchSnapTranslation, 0.1f, 0.0f, 100.0f);
			ImGui::DragFloat3("バッチ回転スナップ###Batch Rotate Snap", s_batchSnapRotation, 1.0f, 0.0f, 180.0f);
			ImGui::DragFloat3("バッチ拡大率スナップ###Batch Scale Snap", s_batchSnapScale, 0.01f, 0.0f, 10.0f);
		}

		if (EditorBridge::Selection::HasEcsBatchInstance())
		{
			const Entity e = EditorBridge::Selection::GetEcs();
			ImGui::Text("選択中のバッチ: Entity(%u,%u) Instance %d", e.index, e.generation, EditorBridge::Selection::GetEcsBatchInstanceIndex());
			if (world.IsAlive(e))
			{
				if (auto* normal = world.Get<cmp_ModelBatchRenderer>(e))
				{
					ImGui::TextDisabled("Normal ModelBatchRenderer / 表示数: %d / 上書き数: %d / 削除数: %d",
						static_cast<int>(normal->EnsureLocalWorlds().size()),
						static_cast<int>(normal->batch.generatedInstanceOverrides.size()),
						static_cast<int>(normal->batch.deletedGeneratedInstanceIndices.size()));
				}
				if (auto* deform = world.Get<cmp_DeformableModelBatchRenderer>(e))
				{
					ImGui::TextDisabled("Deformable ModelBatchRenderer / 表示数: %d / 上書き数: %d / 削除数: %d",
						static_cast<int>(deform->EnsureLocalWorlds().size()),
						static_cast<int>(deform->batch.generatedInstanceOverrides.size()),
						static_cast<int>(deform->batch.deletedGeneratedInstanceIndices.size()));
				}
			}
		}
		else
		{
			ImGui::TextDisabled("選択中のバッチ: なし");
		}

		if (!s_batchEditStatus.empty())
		{
			ImGui::TextWrapped("%s", s_batchEditStatus.c_str());
		}
	}
	ImGui::End();
}


void sys_ModelBatchRenderer::ExportBatchInstanceEditor(World& world)
{
	if (EditorRuntimeState::IsPlayMode()) return;
	if (!EditorRuntimeState::IsEditorUiFrameVisible()) return;
	if (!EditorRuntimeState::IsEditorUiVisible()) return;

	// EngineCore側のDelete shortcutから、plugin固有のBatch componentを直接参照せず
	// 選択instanceだけを削除できるよう現在DLLのhandlerを毎frame登録する。
	EditorBridge::Selection::RegisterEcsBatchInstanceDeleteHandler(&DeleteSelectedBatchInstance);
	UpdateBatchInstanceClickPick(world);
	DrawBatchInstanceGizmo(world);
	DrawBatchInstanceDebugWindow(world);
}


SystemPhaseMask sys_ModelBatchRenderer::GetPhaseMask() const
{
	return PhaseBit(SystemPhase::Update) |
		PhaseBit(SystemPhase::EditorPreview) |
		PhaseBit(SystemPhase::Draw) |
		PhaseBit(SystemPhase::ExportToEditor);
}


void sys_ModelBatchRenderer::Update(World& world, float dt)
{
	UpdateNormalBatch(world, dt);
	UpdateDeformableBatch(world, dt, false);
}


void sys_ModelBatchRenderer::EditorPreview(World& world, float dt)
{
	UpdateNormalBatch(world, dt);
	UpdateDeformableBatch(world, dt, true);
}


void sys_ModelBatchRenderer::ExportToEditor(World& world)
{
	ExportBatchInstanceEditor(world);
}


DrawPhase3D sys_ModelBatchRenderer::CollectActiveDrawPhases(World& world)
{
	DrawPhase3D phases = DrawPhase3D::None;
	const bool playMode = EditorRuntimeState::IsPlayMode();

	world.View<cmp_ModelBatchRenderer>(
		[&](Entity, cmp_ModelBatchRenderer& mr)
		{
			if (!mr.enabled || !mr.HasModel()) return;
			if (!playMode && !mr.batch.drawInEditor) return;
			phases |= mr.drawPhase;
		});

	world.View<cmp_DeformableModelBatchRenderer>(
		[&](Entity, cmp_DeformableModelBatchRenderer& mr)
		{
			if (!mr.enabled || !mr.HasModel()) return;
			if (!playMode && !mr.batch.drawInEditor) return;
			phases |= mr.drawPhase;
		});

	return phases;
}


void sys_ModelBatchRenderer::Draw(World& world)
{
	// sys_RenderTransform(order 500) が同じDrawフェーズでTransform階層を更新する。
	// ここで全Transformをもう一度走査すると、大量配置時にCPUコストが二重になるため更新しない。
	const DrawPhase3D pass = world.GetCurrentDrawPass();

	DrawNormalBatch(world, pass);
	DrawDeformableBatch(world, pass);

	auto& shader = ShaderManager::Instance().Standard();
	shader.ClearMeshDeformParams();
	shader.ClearMeshShaderLodSelectionForNextDraw();
}


} // namespace ECS


namespace HRGen_sys_ModelBatchRenderer
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_ModelBatchRenderer);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_ModelBatchRenderer>();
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

void Register_sys_ModelBatchRenderer(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_ModelBatchRenderer, 505, &HRGen_sys_ModelBatchRenderer::InstallFeature);
	}


	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_ModelBatchRenderer, &HRGen_sys_ModelBatchRenderer::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_ModelBatchRenderer::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_ModelBatchRenderer::kTypeKey);
		host.Log(message.c_str());
	}
}
