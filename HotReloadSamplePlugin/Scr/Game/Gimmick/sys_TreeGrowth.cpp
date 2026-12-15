#include "Pch.h"
#include "sys_TreeGrowth.h"
#include "Scr/Common/Node/cmp_NodeGraph.h"
#include "Framework/Core/ExceptionDiagnostics.h"
#include "Framework/Debug/CpuScopeProfiler.h"

#include "Framework/Platform/Win32PathUtils.h"
#include "Scr/Game/Gimmick/cmp_ChainLock.h"
#include "Scr/Game/LightZone/cmp_ShadowZone.h"
#include "Scr/Common/Physics/cmp_Collider.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Render/cmp_SphereMorphEffect.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Scr/Game/Shared/GameSharedState.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/Runtime/EditorBridge.h"
#include "Scr/Common/Shader/FullscreenShader2D/HotReloadFullscreenShader2D.h"
#include "Scr/Game/Presentation/PresentationRuntime.h"
#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"
#include "Scr/Game/Presentation/GameSe.h"

NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(TreeGrowthStageChanged, cmp_TreeGrowth, "TreeGrowth.StageChanged", "木の成長段階が変わった", "Tree Growth", "苗・若木・成木の切り替わりで発火します。SEや葉のエフェクトを接続できます。")
NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(TreeGrowthFull, cmp_TreeGrowth, "TreeGrowth.Full", "木が育ちきった", "Tree Growth", "成長度が1に達した瞬間に発火します。日陰が完成した合図に使えます。")
NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(TreeGrowthWithered, cmp_TreeGrowth, "TreeGrowth.Withered", "木が枯れた", "Tree Growth", "満開から時間が経って枯れ木へ変わった瞬間に発火します。")
NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(TreeGrowthRevived, cmp_TreeGrowth, "TreeGrowth.Revived", "枯れ木が緑の木へ戻った", "Tree Growth", "時間を巻き戻して枯れる前へ戻った瞬間に発火します。")
NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(TreeGrowthShrunkToSeed, cmp_TreeGrowth, "TreeGrowth.ShrunkToSeed", "木が芽まで縮んだ", "Tree Growth", "時間を巻き戻して成長度が0へ戻った瞬間に発火します。")

namespace
{
	using TransitionPhase = ECS::cmp_TreeGrowth::TransitionPhase;

	// 見た目の演出は実時間で進める。時間を止めていても、切り替えの途中で固まらないように。
	float UnscaledDelta()
	{
		float dt = 1.0f / 60.0f;
		try { dt = static_cast<float>(FpsCounter::Instance().GetDeltaSeconds()); }
		catch (...)
		{
			static std::atomic_flag s_exceptionReported = ATOMIC_FLAG_INIT;
			Debug::LogCaughtExceptionOnceNoThrow(s_exceptionReported, "sys_TreeGrowth", "フレーム計測値の取得（既定値を使用）");
		}
		if (!std::isfinite(dt) || dt < 0.0f) return 0.0f;
		return (std::min)(dt, 0.1f);
	}

	// 縮む: 最初に少しふくらんでから、加速して足元へ縮む。
	float PopOutCurve(float t, float overshoot)
	{
		t = std::clamp(t, 0.0f, 1.0f);
		const float c1 = overshoot * 14.0f;
		const float c3 = c1 + 1.0f;
		return 1.0f - (c3 * t * t * t - c1 * t * t);
	}

	// 伸びる: 勢いよく伸びて、少し行き過ぎてから落ち着く。
	float PopInCurve(float t, float overshoot)
	{
		t = std::clamp(t, 0.0f, 1.0f);
		const float c1 = overshoot * 14.0f;
		const float c3 = c1 + 1.0f;
		const float u = t - 1.0f;
		return 1.0f + c3 * u * u * u + c1 * u * u;
	}

	// 途中で向きを変える時に、今の大きさと同じになる時点を探す。
	// 大きさが跳ねないよう、曲線のうち「0 と 1 の間を通る側」だけから一番近い時点を取る。
	float FindPopTime(bool popIn, float scale, float overshoot)
	{
		float best = popIn ? 0.0f : 1.0f;
		float bestError = 1.0e9f;
		for (int i = 0; i <= 64; ++i)
		{
			const float t = static_cast<float>(i) / 64.0f;
			const float v = popIn ? PopInCurve(t, overshoot) : PopOutCurve(t, overshoot);
			// 伸びる曲線は行き過ぎる前まで、縮む曲線はふくらんだ後から。
			if (popIn && v > 1.0f) break;
			if (!popIn && v > 1.0f) continue;
			const float e = std::fabs(v - scale);
			if (e < bestError)
			{
				bestError = e;
				best = t;
			}
		}
		return best;
	}

	DirectX::XMFLOAT3 ToFloat3(const Math::Vector3& v)
	{
		return { v.x, v.y, v.z };
	}

	Math::Vector3 ToMath(const DirectX::XMFLOAT3& v)
	{
		return Math::Vector3(v.x, v.y, v.z);
	}

	bool NearlySameScale(const Math::Vector3& a, const Math::Vector3& b)
	{
		constexpr float kEpsilon = 1.0e-5f;
		return std::fabs(a.x - b.x) < kEpsilon
			&& std::fabs(a.y - b.y) < kEpsilon
			&& std::fabs(a.z - b.z) < kEpsilon;
	}

	void MarkTransformDirty(ECS::TransformComponent& transform)
	{
		transform.transform.matrixMode = false;
		transform.transform.MarkDirty();
		transform.dirty = true;
	}

	void WriteScale(ECS::TransformComponent& transform, const Math::Vector3& scale)
	{
		if (NearlySameScale(transform.transform.scale, scale)) return;
		transform.transform.scale = scale;
		MarkTransformDirty(transform);
	}

	float MaxComponent(const DirectX::XMFLOAT3& v)
	{
		return (std::max)({ std::fabs(v.x), std::fabs(v.y), std::fabs(v.z) });
	}

	float MaxWorldScale(const Math::Matrix& world)
	{
		const float sx = std::sqrt(world._11 * world._11 + world._12 * world._12 + world._13 * world._13);
		const float sy = std::sqrt(world._21 * world._21 + world._22 * world._22 + world._23 * world._23);
		const float sz = std::sqrt(world._31 * world._31 + world._32 * world._32 + world._33 * world._33);
		const float scale = (std::max)({ sx, sy, sz });
		return (std::isfinite(scale) && scale > 0.0001f) ? scale : 1.0f;
	}

	BaseScene* CurrentSceneForWorld(ECS::World& world)
	{
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene || &scene->GetECS() != &world) return nullptr;
		return scene;
	}

	// ログ・計測用の Entity 名。見つからなければ "?"。
	std::string ResolveTreeEntityName(ECS::World& world, ECS::Entity entity)
	{
		if (BaseScene* scene = CurrentSceneForWorld(world))
		{
			for (auto& obj : scene->GetECSGameObjects())
			{
				if (obj.IsValid() && obj.Handle() == entity) return obj.GetName();
			}
		}
		return "?";
	}

	ECS::Entity ResolveNamedEntity(ECS::World& world, const std::string& name)
	{
		if (name.empty()) return {};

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

	// Entities 方式の段階Entity。
	ECS::Entity ResolveStageEntity(ECS::World& world, const ECS::cmp_TreeGrowth& tree, int stage)
	{
		if (stage < 0 || stage >= tree.StageCountSafe()) return {};
		const ECS::Entity entity = ResolveNamedEntity(world, tree.stageEntityNames[static_cast<size_t>(stage)]);
		if (!entity.IsValid() || !world.IsAlive(entity)) return {};
		return entity;
	}

	// その段階を描いているEntity。Models 方式では全段階が持ち主自身。
	ECS::Entity StageTargetEntity(ECS::World& world, ECS::Entity owner, const ECS::cmp_TreeGrowth& tree, int stage)
	{
		if (tree.UsesStageModels()) return owner;
		return ResolveStageEntity(world, tree, stage);
	}

	void SetStageVisible(ECS::World& world, ECS::Entity entity, bool visible)
	{
		if (!entity.IsValid()) return;
		if (auto* model = world.Get<ECS::cmp_ModelRenderer>(entity))
		{
			model->enabled = visible;
		}
	}

	// 段階Entityの頂点モーフ。モデルが無いEntityには意味がないので返さない。
	ECS::cmp_SphereMorphEffect* FindStageMorph(ECS::World& world, ECS::Entity entity)
	{
		if (!entity.IsValid() || !world.IsAlive(entity)) return nullptr;
		if (!world.Has<ECS::cmp_ModelRenderer>(entity)) return nullptr;
		return world.Get<ECS::cmp_SphereMorphEffect>(entity);
	}

	// 時間と半径は木の側の設定で揃える。段階ごとにバラバラだと入れ替えの瞬間に速さが変わって見える。
	void ConfigureMorph(ECS::cmp_SphereMorphEffect& morph, const ECS::cmp_TreeGrowth& tree)
	{
		morph.enabled = true;
		morph.playOnStart = false;
		morph.useUnscaledTime = true;
		morph.autoFitFromModelBounds = true;
		morph.morphToSphereSeconds = tree.morphToSphereSeconds;
		morph.morphFromSphereSeconds = tree.morphFromSphereSeconds;
		morph.sphereRadiusMultiplier = tree.morphSphereRadiusMultiplier;
		morph.easeMode = tree.morphEaseMode;
	}

	// 球へ向かっている途中から、そのまま元の形へ引き返す。
	// PlayFromSphere は量を1から始めるので、途中から呼ぶと一瞬球へ跳ねてしまう。
	void ReturnFromCurrentAmount(ECS::cmp_SphereMorphEffect& morph)
	{
		if (!morph.IsActive()) return;
		morph.state = ECS::cmp_SphereMorphEffect::State::MorphFromSphere;
		morph.stateTime = 0.0f;
		morph.transitionStartAmount = std::clamp(morph.morphAmount, 0.0f, 1.0f);
		morph.waitingForExternalContinue = false;
		morph.runtimeStatus = "Morphing from sphere";
	}

	void SnapAllStageMorphs(ECS::World& world, ECS::Entity owner, const ECS::cmp_TreeGrowth& tree)
	{
		const int count = tree.UsesStageModels() ? 1 : tree.StageCountSafe();
		for (int i = 0; i < count; ++i)
		{
			if (auto* morph = FindStageMorph(world, StageTargetEntity(world, owner, tree, i)))
			{
				if (morph->IsActive()) morph->SnapOriginal();
			}
		}
	}

	std::shared_ptr<ModelData> LoadModelShared(const std::string& path)
	{
		if (path.empty()) return {};
		const std::string normalized = ECS::cmp_ModelRenderer::MakePortableAssetPathForStore(path);
		const std::string resolved = ECS::cmp_ModelRenderer::ResolveAssetPathForLoad(normalized);
		return AssetsDX12::Instance().LoadModel(
			Win32PathUtils::Utf8ToFsPath(resolved.empty() ? normalized : resolved));
	}

	// 段階モデルを先に読み込んでおく。AssetsDX12はパスでキャッシュするので、
	// ここで握っておけば差し替え時の LoadModelFromPath は読み込み待ちにならない。
	void PreloadStageModels(ECS::cmp_TreeGrowth& tree)
	{
		const int count = tree.StageCountSafe();
		for (int i = 0; i < ECS::cmp_TreeGrowth::kMaxStages; ++i)
		{
			const size_t index = static_cast<size_t>(i);
			tree.runtimeStageModels[index] = (i < count) ? LoadModelShared(tree.stageModelPaths[index]) : nullptr;
		}
		tree.runtimeWitherModel = tree.WitherUsable() ? LoadModelShared(tree.witherModelPath) : nullptr;
	}

	// Models 方式: 持ち主のモデルを段階のものへ差し替える。同じなら何もしない。
	void ApplyStageModel(ECS::World& world, ECS::Entity owner, ECS::cmp_TreeGrowth& tree, int stage)
	{
		if (stage < 0 || stage >= tree.DisplayStageCount()) return;
		auto* renderer = world.Get<ECS::cmp_ModelRenderer>(owner);
		if (!renderer) return;

		// 最後の段階の次は枯れ木。
		const std::string& raw = tree.IsWitherStage(stage)
			? tree.witherModelPath
			: tree.stageModelPaths[static_cast<size_t>(stage)];
		if (raw.empty()) return;
		const std::string next = ECS::cmp_ModelRenderer::NormalizeSlashes(
			ECS::cmp_ModelRenderer::MakePortableAssetPathForStore(raw));
		if (renderer->HasModel() && ECS::cmp_ModelRenderer::NormalizeSlashes(renderer->path) == next) return;

		if (!renderer->LoadModelFromPath(next))
		{
			tree.runtimeStatus = "段階モデルの読み込みに失敗: " + raw;
		}
	}

	// 旧段階を縮める球を「足元」に作る。
	// 球の中心をモデルの中心にすると、高い木は空中の一点へ縮んでいくように見えてしまう。
	// 中心の水平位置はEntityの原点、高さはモデルAABBの底（地面）から半径×Ground Lift だけ上。
	void FitGroundSphere(
		ECS::World& world, ECS::Entity owner, ECS::cmp_TreeGrowth& tree,
		int fromStage, int toStage, float progress, ECS::cmp_SphereMorphEffect& morph)
	{
		const ECS::Entity fromEntity = StageTargetEntity(world, owner, tree, fromStage);
		const auto* fromRenderer = fromEntity.IsValid() ? world.Get<ECS::cmp_ModelRenderer>(fromEntity) : nullptr;
		const auto* fromTransform = fromEntity.IsValid() ? world.Get<ECS::TransformComponent>(fromEntity) : nullptr;
		if (!fromRenderer || !fromTransform) return;
		const auto fromData = fromRenderer->GetModelDataShared();
		if (!fromData || !fromData->HasBounds()) return;

		const DirectX::XMMATRIX world4 = static_cast<DirectX::XMMATRIX>(fromTransform->world);
		const DirectX::XMFLOAT3 c = fromData->GetBoundsCenter();
		const DirectX::XMFLOAT3 e = fromData->GetBoundsExtents();

		// AABBの8隅をワールドへ移して、一番低いところを地面とみなす。
		float bottomY = (std::numeric_limits<float>::max)();
		for (int i = 0; i < 8; ++i)
		{
			const DirectX::XMFLOAT3 corner{
				c.x + ((i & 1) ? e.x : -e.x),
				c.y + ((i & 2) ? e.y : -e.y),
				c.z + ((i & 4) ? e.z : -e.z) };
			DirectX::XMFLOAT3 w{};
			DirectX::XMStoreFloat3(&w, DirectX::XMVector3TransformCoord(DirectX::XMLoadFloat3(&corner), world4));
			bottomY = (std::min)(bottomY, w.y);
		}
		if (!std::isfinite(bottomY)) return;

		const float worldScale = MaxWorldScale(fromTransform->world);
		const float fromRadius = fromData->GetBoundsRadius() * worldScale;

		// 行き先の段階の大きさ。小さいほうへ縮めると「地面へ吸い込まれて、そこから生える」形になる。
		float toRadius = 0.0f;
		if (tree.UsesStageModels())
		{
			const bool toWither = tree.IsWitherStage(toStage);
			const auto& toData = toWither
				? tree.runtimeWitherModel
				: tree.runtimeStageModels[static_cast<size_t>(std::clamp(toStage, 0, ECS::cmp_TreeGrowth::kMaxStages - 1))];
			if (toData && toData->HasBounds())
			{
				const DirectX::XMFLOAT3 currentScale = ToFloat3(fromTransform->transform.scale);
				DirectX::XMFLOAT3 nextScale = currentScale;
				if (toWither)
				{
					nextScale = tree.witherStartScale;
				}
				else if (tree.stageUseCustomScale[static_cast<size_t>(std::clamp(toStage, 0, ECS::cmp_TreeGrowth::kMaxStages - 1))])
				{
					nextScale = tree.ResolveStageScale(toStage, progress);
				}
				const float ratio = MaxComponent(nextScale) / (std::max)(MaxComponent(currentScale), 0.0001f);
				toRadius = toData->GetBoundsRadius() * worldScale * ratio;
			}
		}
		else
		{
			const ECS::Entity toEntity = ResolveStageEntity(world, tree, toStage);
			const auto* toRenderer = toEntity.IsValid() ? world.Get<ECS::cmp_ModelRenderer>(toEntity) : nullptr;
			const auto* toTransform = toEntity.IsValid() ? world.Get<ECS::TransformComponent>(toEntity) : nullptr;
			if (toRenderer && toTransform)
			{
				if (const auto toData = toRenderer->GetModelDataShared(); toData && toData->HasBounds())
				{
					toRadius = toData->GetBoundsRadius() * MaxWorldScale(toTransform->world);
				}
			}
		}

		float baseRadius = fromRadius;
		if (tree.morphUseSmallerSphere && toRadius > 0.0f) baseRadius = (std::min)(fromRadius, toRadius);
		const float radius = (std::max)(0.01f, baseRadius * tree.morphSphereRadiusMultiplier);

		morph.resolvedWorldCenter = {
			fromTransform->world._41,
			bottomY + radius * tree.morphSphereGroundLift,
			fromTransform->world._43 };
		morph.resolvedSphereRadius = radius;
		// 固定しておかないと、sys_SphereMorphEffect がモデル中心の球で上書きする。
		morph.sphereFitLocked = true;
	}

	// Play中に Inspector で変えた木の値（cmp_TreeGrowth::RememberPlayEdit）を、停止後の木へ書き戻す。
	// Editor の停止は Play 開始前のスナップショットへ戻すので、何もしないと時間の調整が消える。
	// Undo にも積むので、Ctrl+Z で戻せて、次の F5 も古いスナップショットを使い回さない。
	void ApplyPendingPlayEdits(ECS::World& world)
	{
		BaseScene* scene = CurrentSceneForWorld(world);
		if (!scene) return;

		std::vector<ECS::Entity> entities;
		std::vector<Json> beforeList;
		std::vector<Json> afterList;
		for (auto& obj : scene->GetECSGameObjects())
		{
			if (!obj.IsValid()) continue;
			const ECS::Entity entity = obj.Handle();
			if (!world.IsAlive(entity)) continue;
			auto* tree = world.Get<ECS::cmp_TreeGrowth>(entity);
			if (!tree) continue;

			Json data;
			if (!ECS::cmp_TreeGrowth::TakePlayEdit(obj.GetName(), entity.index, data)) continue;

			Json before = scene->CaptureEditorECSObjectSnapshot(entity);
			tree->LoadData(data);
			Json after = scene->CaptureEditorECSObjectSnapshot(entity);
			if (after == before) continue;
			entities.push_back(entity);
			beforeList.push_back(std::move(before));
			afterList.push_back(std::move(after));
		}
		// 戻し先が見つからなかった控え（Play中に消えたEntity等）は捨てる。
		ECS::cmp_TreeGrowth::ClearPlayEdits();

		if (!entities.empty())
		{
			EditorBridge::Undo::RecordGroupedEcsObjectEdits(scene, entities, beforeList, afterList, "Play中に変えた木の設定を反映");
		}
	}

	// 芽の倍率と満開の倍率の間を、成長度で混ぜる。
	Math::Vector3 BlendScale(
		const DirectX::XMFLOAT3& base,
		const DirectX::XMFLOAT3& seedMultiplier,
		const DirectX::XMFLOAT3& fullMultiplier,
		float progress)
	{
		const float t = std::clamp(progress, 0.0f, 1.0f);
		return Math::Vector3(
			base.x * (seedMultiplier.x + (fullMultiplier.x - seedMultiplier.x) * t),
			base.y * (seedMultiplier.y + (fullMultiplier.y - seedMultiplier.y) * t),
			base.z * (seedMultiplier.z + (fullMultiplier.z - seedMultiplier.z) * t));
	}
}

namespace
{
	// 今のモデルのAABBの一番高いところ（ワールド）。時計はこの上に出す。
	bool ResolveModelWorldTop(const ECS::cmp_ModelRenderer* renderer, const ECS::TransformComponent& transform, float& outTop)
	{
		if (!renderer) return false;
		const auto data = renderer->GetModelDataShared();
		if (!data || !data->HasBounds()) return false;

		const DirectX::XMMATRIX world4 = static_cast<DirectX::XMMATRIX>(transform.world);
		const DirectX::XMFLOAT3 c = data->GetBoundsCenter();
		const DirectX::XMFLOAT3 e = data->GetBoundsExtents();
		float top = -(std::numeric_limits<float>::max)();
		for (int i = 0; i < 8; ++i)
		{
			const DirectX::XMFLOAT3 corner{
				c.x + ((i & 1) ? e.x : -e.x),
				c.y + ((i & 2) ? e.y : -e.y),
				c.z + ((i & 4) ? e.z : -e.z) };
			DirectX::XMFLOAT3 w{};
			DirectX::XMStoreFloat3(&w, DirectX::XMVector3TransformCoord(DirectX::XMLoadFloat3(&corner), world4));
			top = (std::max)(top, w.y);
		}
		if (!std::isfinite(top)) return false;
		outTop = top;
		return true;
	}
}

class ECS::sys_TreeGrowth::ClockRenderer
{
public:
	struct Item
	{
		float x = 0.0f, y = 0.0f, radius = 0.0f, alpha = 0.0f;
		float now01 = 0.0f, arcStart01 = 0.0f, arcLength01 = 0.0f, mode = 0.0f;
		float markers[3]{ -1.0f, -1.0f, -1.0f };
		float days = 0.0f;
		// 巻き戻しで前の姿へ戻る時刻（-1 = 無し）、そこから今までの長さ、戻った先の時期。
		float backMarker01 = -1.0f, backLength01 = 0.0f, backPhase = 0.0f;
	};

	// 1回の描画で描く時計の数。1つにつき float4 x 4 を使う（定数は float4 x 11 で、[9][10] は全体用）。
	static constexpr size_t kPerBatch = 2;

	// 1組目のシェーダーを先に作っておく。読み込み中（遷移の幕の裏）に呼ぶ。
	void Prewarm() { EnsureShaders(1); }

	// flowDir: -1 = 巻き戻し中 / 1 = 早送り中 / 0 = それ以外。巻き戻し中は「戻る側」の印を強調する。
	void Draw(const std::vector<Item>& items, float width, float height, float timeSeconds, float flowDir)
	{
		if (items.empty() || m_failed) return;

		static_assert(sizeof(HRShader::FullscreenShader2D::DrawConstants) == sizeof(DirectX::XMFLOAT4) * 11,
			"時計の定数は float4 x 11 の並びとして詰める");

		const size_t batchCount = (items.size() + kPerBatch - 1) / kPerBatch;
		if (!EnsureShaders(batchCount)) return;

		for (size_t batch = 0; batch < batchCount; ++batch)
		{
			HRShader::FullscreenShader2D::DrawConstants cb{};
			DirectX::XMFLOAT4* slots = &cb.data0;
			const size_t first = batch * kPerBatch;
			const size_t count = (std::min)(items.size() - first, kPerBatch);
			for (size_t k = 0; k < count; ++k)
			{
				const Item& item = items[first + k];
				slots[k * 4 + 0] = { item.x, item.y, item.radius, item.alpha };
				slots[k * 4 + 1] = { item.now01, item.arcStart01, item.arcLength01, item.mode };
				slots[k * 4 + 2] = { item.markers[0], item.markers[1], item.markers[2], item.days };
				slots[k * 4 + 3] = { item.backMarker01, item.backLength01, item.backPhase, 0.0f };
			}
			slots[9] = { width, height, static_cast<float>(count), timeSeconds };
			slots[10] = { flowDir, 0.0f, 0.0f, 0.0f };
			m_shaders[batch]->Draw(cb);
		}
		HRShader::FullscreenShader2D::RestoreSpriteCompatibleState();
	}

	const std::string& GetLastError() const { return m_lastError; }

private:
	bool EnsureShaders(size_t batchCount)
	{
		if (m_failed) return false;
		while (m_shaders.size() < batchCount)
		{
			auto shader = std::make_unique<HRShader::FullscreenShader2D>();
			HRShader::FullscreenShader2D::BuildDesc desc{};
			desc.name = "HotReloadTreeGrowthClock";
			desc.pixelShaderFile = "HotReloadSamplePlugin/Scr/Game/Shader/TreeGrowthClockShader/TreeGrowthClock_PS.hlsl";
			desc.rtvFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
			if (!shader->Init(desc))
			{
				// コンパイルに失敗したら毎フレーム作り直さない。
				m_failed = true;
				m_lastError = shader->GetLastError();
				return false;
			}
			m_shaders.push_back(std::move(shader));
		}
		return true;
	}

	std::vector<std::unique_ptr<HRShader::FullscreenShader2D>> m_shaders;
	bool m_failed = false;
	std::string m_lastError;
};

namespace
{
	// 時計の描画はシーンをまたいで使い回す。シーンごとに作り直すと、ステージ開始・リトライのたびに
	// ルートシグネチャ / PSO / 定数バッファの準備（約20ms）が、ステージが見えた最初のフレームに乗る。
	std::shared_ptr<ECS::sys_TreeGrowth::ClockRenderer> SharedClockRenderer()
	{
		static std::shared_ptr<ECS::sys_TreeGrowth::ClockRenderer> s_renderer =
			std::make_shared<ECS::sys_TreeGrowth::ClockRenderer>();
		return s_renderer;
	}
}

ECS::sys_TreeGrowth::sys_TreeGrowth()
	: m_clockRenderer(SharedClockRenderer())
{
}

ECS::sys_TreeGrowth::~sys_TreeGrowth() = default;

void ECS::sys_TreeGrowth::UpdateClockInfo(World& world, Entity entity, cmp_TreeGrowth& tree, TransformComponent& transform)
{
	const float now = GamePauseState::GetTimeOfDayHour();
	const float acc = tree.runtimeAccumulatedHours;
	const float full = tree.FullGrownHours();
	const float span = (std::max)(tree.growthHours, 0.0001f);

	// 見た目が変わる時点を累計時間で並べる。段階の切り替わりと満開。
	std::array<float, cmp_TreeGrowth::kMaxStages + 1> events{};
	int eventCount = 0;
	if (tree.driveStageEntities)
	{
		const int count = tree.StageCountSafe();
		for (int i = 1; i < count; ++i)
		{
			const float threshold = tree.stageThresholds[static_cast<size_t>(i)];
			if (threshold <= 0.0f || threshold >= 1.0f) continue;
			events[static_cast<size_t>(eventCount++)] = tree.startDelayHours + tree.RawProgressForEased(threshold) * span;
		}
	}
	events[static_cast<size_t>(eventCount++)] = full;
	// 枯れる木は、枯れ始めと縮みきりも「見た目が変わる時点」として時計に出す。
	std::array<float, cmp_TreeGrowth::kMaxStages + 3> allEvents{};
	std::copy(events.begin(), events.begin() + eventCount, allEvents.begin());
	int allCount = eventCount;
	if (tree.WitherUsable())
	{
		allEvents[static_cast<size_t>(allCount++)] = tree.WitherStartHours();
	}
	std::sort(allEvents.begin(), allEvents.begin() + allCount);
	const float lastEvent = allEvents[static_cast<size_t>(allCount - 1)];

	// 累計時間 → 時計の上の位置（0-1）
	auto clockPosition = [&](float eventHours)
	{
		float hour = std::fmod(now + (eventHours - acc), 24.0f);
		if (hour < 0.0f) hour += 24.0f;
		return hour / 24.0f;
	};
	// 「1日と6時間」を「バッジの1 + 6時間の弧」に分ける。バッジ=日数、弧=残りの時間。
	auto splitDays = [](float hours, int& outDays, float& outArc01)
	{
		outDays = (std::min)(static_cast<int>(std::floor(hours / 24.0f + 1.0e-4f)), 99);
		outArc01 = std::clamp((hours - static_cast<float>(outDays) * 24.0f) / 24.0f, 0.0f, 1.0f);
	};

	tree.runtimeClockMarkers.fill(-1.0f);
	tree.runtimeClockBackMarker01 = -1.0f;
	tree.runtimeClockBackLength01 = 0.0f;
	tree.runtimeClockBackPhase = 0;
	// 枯れる木は、満開の後も「枯れるまで」「縮みきるまで」を数える。
	const bool witherTimeline = tree.WitherUsable();
	// 時期: 0 = 成長中 / 1 = 満開（枯れない木）/ 2 = 満開（枯れるまで）/ 3 = 枯れ木
	auto phaseMode = [&]()
	{
		if (!witherTimeline || acc < full - 1.0e-4f) return 0;
		return 2;
	};
	// 宝石（次の変化）をまたいだ先の時期。時計はその時期の色で宝石を光らせる。
	auto nextPhaseAt = [&](float eventHours)
	{
		if (eventHours < full - 1.0e-4f) return 0;                          // 苗 → 木など、まだ成長中
		if (!witherTimeline) return 1;                                       // 満開
		if (eventHours < tree.WitherStartHours() - 1.0e-4f) return 2;       // 満開（枯れるまで）
		return 3;                                                            // 枯れ木
	};

	if (acc < lastEvent - 1.0e-4f)
	{
		float next = lastEvent;
		for (int i = 0; i < allCount; ++i)
		{
			if (allEvents[static_cast<size_t>(i)] > acc + 1.0e-4f)
			{
				next = allEvents[static_cast<size_t>(i)];
				break;
			}
		}
		const float remaining = next - acc;
		tree.runtimeClockMode = phaseMode() + 8 * nextPhaseAt(next);
		tree.runtimeHoursToNextChange = remaining;
		tree.runtimeOverflowHours = 0.0f;
		tree.runtimeClockArcStart01 = now / 24.0f;
		splitDays(remaining, tree.runtimeClockDays, tree.runtimeClockArcLength01);

		// 印は次の変化を先頭に、そこから24時間以内の変化まで。
		int marker = 0;
		for (int i = 0; i < allCount && marker < 3; ++i)
		{
			const float e = allEvents[static_cast<size_t>(i)];
			if (e <= acc + 1.0e-4f) continue;
			if (marker > 0 && e - acc > 24.0f) break;
			tree.runtimeClockMarkers[static_cast<size_t>(marker++)] = clockPosition(e);
		}

		// 巻き戻した時に前の姿へ戻る時刻（直前の変化点）。24時間以内なら時計に出す。
		// 時計の上では「直前の変化点 → 今」の細い弧と、その端の輪で見せる。
		float prev = -1.0e30f;
		for (int i = 0; i < allCount; ++i)
		{
			const float e = allEvents[static_cast<size_t>(i)];
			if (e <= acc + 1.0e-4f) prev = (std::max)(prev, e);
		}
		const float since = acc - prev;
		if (prev > -1.0e29f && since < 24.0f)
		{
			tree.runtimeClockBackMarker01 = clockPosition(prev);
			tree.runtimeClockBackLength01 = std::clamp(since / 24.0f, 0.0f, 1.0f);
			// 戻った先の時期: 枯れ始めを戻ると満開、それ以外（段階・満開）を戻ると成長中。
			tree.runtimeClockBackPhase = (witherTimeline && prev >= tree.WitherStartHours() - 1.0e-4f) ? 2 : 0;
		}
	}
	else
	{
		// 満開の後に進めた分。巻き戻すとこれを戻しきってから縮み始める。
		// 枯れる木は、枯れてから進めた分（ここまで戻すと緑の木へ戻る）。
		const float base = witherTimeline ? tree.WitherStartHours() : full;
		const float overflow = (std::max)(0.0f, acc - base);
		// 超過分の宝石は弧の始まり。そこまで戻すと、満開の木は成長中へ、枯れ木は満開へ戻る。
		tree.runtimeClockMode = witherTimeline ? (3 + 8 * 2) : (1 + 8 * 0);
		tree.runtimeHoursToNextChange = 0.0f;
		tree.runtimeOverflowHours = overflow;
		splitDays(overflow, tree.runtimeClockDays, tree.runtimeClockArcLength01);
		float start = std::fmod(now / 24.0f - tree.runtimeClockArcLength01, 1.0f);
		if (start < 0.0f) start += 1.0f;
		tree.runtimeClockArcStart01 = start;
		tree.runtimeClockMarkers[0] = clockPosition(base);
	}

	float top = 0.0f;
	if (!ResolveModelWorldTop(world.Get<cmp_ModelRenderer>(entity), transform, top))
	{
		top = transform.world._42 + 2.0f;
	}
	tree.runtimeModelTop = top;
	float clockY = top + tree.clockHeightOffset;
	if (tree.clockMaxHeightAboveGround > 0.0f)
	{
		// 満開の木の上端だと真上を向かないと読めないので、根元から一定の高さで止める（目線の少し上）。
		clockY = (std::min)(clockY, transform.world._42 + tree.clockMaxHeightAboveGround);
	}
	tree.runtimeClockAnchor = { transform.world._41, clockY, transform.world._43 };
	tree.runtimeClockReady = true;
}

void ECS::sys_TreeGrowth::DrawSprite2D(World& world)
{
	// 自動計測の切り分け用。PROJECT1_BENCH_SKIP_2D に名前が含まれていれば、この画面効果を描かない。
	static const bool s_benchSkip = []() { wchar_t v[256]{}; const DWORD n = ::GetEnvironmentVariableW(L"PROJECT1_BENCH_SKIP_2D", v, 256); return n > 0 && n < 256 && std::wstring(v).find(L"clock") != std::wstring::npos; }();
	if (s_benchSkip) return;
	if (!m_clockRenderer) return;
	// 開始演出・ポーズ・ゲームオーバーの間は、演出の上に時計を出さない。
	const float presentationAlpha = PresentationRuntime::GameplayFxAlpha(&world);
	if (presentationAlpha <= 0.002f) return;

	const Camera* camera = Camera::GetActiveCamera();
	const float width = Sprite2DCanvas::Width();
	const float height = Sprite2DCanvas::Height();
	// 1080pで設定した大きさを基準に、解像度に合わせて拡縮する。
	const float uiScale = height / 1080.0f;
	const float now01 = GamePauseState::GetTimeOfDayHour() / 24.0f;

	DirectX::XMMATRIX viewProjection = DirectX::XMMatrixIdentity();
	if (camera)
	{
		viewProjection = static_cast<DirectX::XMMATRIX>(camera->GetCameraViewMatrix())
			* static_cast<DirectX::XMMATRIX>(camera->GetProjMatrix());
	}

	// 位置をなめらかに寄せるための実時間の経過。時間停止・巻き戻しに左右されない。
	static const auto s_clockStart = std::chrono::steady_clock::now();
	const float seconds = std::chrono::duration<float>(std::chrono::steady_clock::now() - s_clockStart).count();
	const float frameSeconds = std::clamp(seconds - m_lastClockDrawSeconds, 0.0f, 0.1f);
	m_lastClockDrawSeconds = seconds;
	const float follow = 1.0f - std::exp(-8.0f * frameSeconds);

	std::vector<ClockRenderer::Item> items;
	world.ViewAll<cmp_TreeGrowth>(
		[&](Entity entity, cmp_TreeGrowth& tree)
		{
			if (!camera || !tree.enabled || !tree.showClockUi || !tree.runtimeInitialized || !tree.runtimeClockReady)
			{
				return;
			}

			// 苗→木の切り替わりで上端が一気に変わっても、時計はすっと移動させる。
			// 初回と、大きく離れた時（ワープ等）だけはそのまま合わせる。
			const DirectX::XMFLOAT3& target = tree.runtimeClockAnchor;
			DirectX::XMFLOAT3& shown = tree.runtimeClockAnchorSmoothed;
			const float dx = target.x - shown.x;
			const float dy = target.y - shown.y;
			const float dz = target.z - shown.z;
			if (!tree.runtimeClockAnchorSmoothedValid || dx * dx + dz * dz > 25.0f)
			{
				shown = target;
				tree.runtimeClockAnchorSmoothedValid = true;
			}
			else
			{
				shown.x += dx * follow;
				shown.y += dy * follow;
				shown.z += dz * follow;
			}

			const DirectX::XMVECTOR clip = DirectX::XMVector4Transform(
				DirectX::XMVectorSet(shown.x, shown.y, shown.z, 1.0f),
				viewProjection);
			const float w = DirectX::XMVectorGetW(clip);
			if (!std::isfinite(w) || w < 0.1f || w > tree.clockMaxDistance)
			{
				return;
			}
			const float ndcX = DirectX::XMVectorGetX(clip) / w;
			const float ndcY = DirectX::XMVectorGetY(clip) / w;
			if (std::fabs(ndcX) > 1.2f || std::fabs(ndcY) > 1.2f)
			{
				return;
			}

			// 遠くの2割でフェードアウト。
			const float alpha = std::clamp((tree.clockMaxDistance - w) / (tree.clockMaxDistance * 0.2f), 0.0f, 1.0f);
			const float radius = tree.clockRadiusPixels * uiScale;

			ClockRenderer::Item item{};
			item.x = (ndcX * 0.5f + 0.5f) * width;
			item.y = (0.5f - ndcY * 0.5f) * height;
			item.radius = radius;
			item.alpha = alpha * presentationAlpha;
			item.now01 = now01;
			item.arcStart01 = tree.runtimeClockArcStart01;
			item.arcLength01 = tree.runtimeClockArcLength01;
			item.mode = static_cast<float>(tree.runtimeClockMode);
			for (size_t k = 0; k < 3; ++k) item.markers[k] = tree.runtimeClockMarkers[k];
			item.days = static_cast<float>(tree.runtimeClockDays);
			item.backMarker01 = tree.runtimeClockBackMarker01;
			item.backLength01 = tree.runtimeClockBackLength01;
			item.backPhase = static_cast<float>(tree.runtimeClockBackPhase);
			items.push_back(item);
		});

	float flowDir = 0.0f;
	if (GameSharedState::IsTimeManipulationActive())
	{
		const auto flow = GamePauseState::GetTimeFlowMode();
		if (flow == GamePauseState::TimeFlowMode::Rewind) flowDir = -1.0f;
		else if (flow == GamePauseState::TimeFlowMode::FastForward) flowDir = 1.0f;
	}

	// 変化直前の脈打ちも同じ実時間で動かす。
	m_clockRenderer->Draw(items, width, height, std::fmod(seconds, 3600.0f), flowDir);
}

void ECS::sys_TreeGrowth::CaptureBaseState(World& world, Entity entity, cmp_TreeGrowth& tree, TransformComponent& transform)
{
	// シーンに置いてある大きさ・モデルを基準として控える。
	// Play中/プレビュー中はここを元に書き換えるだけにして、元の値は絶対に上書きしない。
	tree.runtimeBaseScale = ToFloat3(transform.transform.scale);
	tree.runtimeBaseScaleCaptured = true;

	tree.runtimeShadeBaseScaleCaptured = false;
	tree.runtimeShadeZoneCaptured = false;
	if (tree.driveShadeEntity)
	{
		const Entity shade = ResolveNamedEntity(world, tree.shadeEntityName);
		if (shade.IsValid() && world.IsAlive(shade))
		{
			if (auto* shadeTransform = world.Get<TransformComponent>(shade))
			{
				tree.runtimeShadeBaseScale = ToFloat3(shadeTransform->transform.scale);
				tree.runtimeShadeBaseScaleCaptured = true;
			}
			if (auto* zone = world.Get<cmp_ShadowZone>(shade))
			{
				tree.runtimeShadeZoneOriginalEnabled = zone->enabled;
				tree.runtimeShadeZoneCaptured = true;
			}
		}
	}

	tree.runtimeStageBaseScaleCaptured.fill(false);
	tree.runtimeOriginalModelCaptured = false;
	if (!tree.driveStageEntities) return;

	if (tree.UsesStageModels())
	{
		if (auto* renderer = world.Get<cmp_ModelRenderer>(entity))
		{
			tree.runtimeOriginalModelPath = renderer->path;
			tree.runtimeOriginalModelCaptured = true;
		}
		PreloadStageModels(tree);
		return;
	}

	const int count = tree.StageCountSafe();
	for (int i = 0; i < count; ++i)
	{
		const Entity stageEntity = ResolveStageEntity(world, tree, i);
		if (!stageEntity.IsValid()) continue;
		if (auto* stageTransform = world.Get<TransformComponent>(stageEntity))
		{
			const size_t index = static_cast<size_t>(i);
			tree.runtimeStageBaseScale[index] = ToFloat3(stageTransform->transform.scale);
			tree.runtimeStageBaseScaleCaptured[index] = true;
		}
	}
}

void ECS::sys_TreeGrowth::ProcessCaptureRequest(World& world, cmp_TreeGrowth& tree, TransformComponent& transform)
{
	const int stage = tree.editorCaptureStage;
	tree.editorCaptureStage = -1;
	if (stage < 0 || stage >= tree.StageCountSafe()) return;

	const size_t index = static_cast<size_t>(stage);
	DirectX::XMFLOAT3 placed{};
	if (tree.UsesStageModels())
	{
		// 全段階が持ち主自身。プレビュー中は書き換えているので控えた値を使う。
		placed = (tree.runtimeEditorPreviewApplied && tree.runtimeBaseScaleCaptured)
			? tree.runtimeBaseScale
			: ToFloat3(transform.transform.scale);
	}
	else if (tree.runtimeEditorPreviewApplied && tree.runtimeStageBaseScaleCaptured[index])
	{
		placed = tree.runtimeStageBaseScale[index];
	}
	else
	{
		const Entity stageEntity = ResolveStageEntity(world, tree, stage);
		auto* stageTransform = stageEntity.IsValid() ? world.Get<TransformComponent>(stageEntity) : nullptr;
		if (!stageTransform)
		{
			tree.runtimeStatus = "配置Scaleの取り込みに失敗: 段階Entityが見つかりません。";
			return;
		}
		placed = ToFloat3(stageTransform->transform.scale);
	}

	if (tree.editorCaptureToEnd) tree.stageEndScale[index] = placed;
	else tree.stageStartScale[index] = placed;
	tree.runtimeStatus = "配置Scaleを取り込みました。";
}

void ECS::sys_TreeGrowth::EnsureStageMorphs(World& world, Entity entity, cmp_TreeGrowth& tree)
{
	if (!tree.driveStageEntities || !tree.morphOnStageChange) return;

	// Pop で切り替える時は、球の変形は使わない。途中で止まっていた変形だけ元の形へ戻す。
	if (tree.UsesPopTransition())
	{
		SnapAllStageMorphs(world, entity, tree);
		return;
	}

	const int count = tree.UsesStageModels() ? 1 : tree.StageCountSafe();
	for (int i = 0; i < count; ++i)
	{
		const Entity target = StageTargetEntity(world, entity, tree, i);
		if (!target.IsValid() || !world.Has<cmp_ModelRenderer>(target)) continue;

		auto* morph = world.Get<cmp_SphereMorphEffect>(target);
		if (!morph && tree.addMorphIfMissing)
		{
			morph = world.Emplace<cmp_SphereMorphEffect>(target);
		}
		if (morph)
		{
			ConfigureMorph(*morph, tree);
			morph->SnapOriginal();
		}
	}
}

void ECS::sys_TreeGrowth::InitializeRuntime(
	World& world, Entity entity, cmp_TreeGrowth& tree, TransformComponent& transform)
{
	tree.Sanitize();
	tree.editorSoloStage = -1;

	CaptureBaseState(world, entity, tree, transform);
	EnsureStageMorphs(world, entity, tree);

	// Models 方式では持ち主が唯一の見た目なので、必ず表示しておく。
	// 旧方式で非表示のまま保存されたシーンでも木が消えないようにする。
	if (tree.driveStageEntities && tree.UsesStageModels())
	{
		if (auto* renderer = world.Get<cmp_ModelRenderer>(entity)) renderer->enabled = true;
	}

	// 芽が出る時刻がマイナスなら、その分だけ育った姿から始まる（巻き戻すと芽へ戻る）。
	// 「Play開始」はステージの時計の起点（Environment で開始時刻へ合わせた瞬間）。
	// 木の初期化がそれより遅れた時（読み込み・開始演出の間に時計が進んだ時など）も、
	// その分を足して設定した時刻どおりの姿から始める。以前は初期化した瞬間を開始とみなしていたため、
	// その差の分だけ芽吹き・満開・枯れる時刻が後ろへずれていた。
	bool originValid = false;
	const double sinceStageStart = GamePauseState::GetHoursSinceSceneClockOrigin(&originValid);
	tree.runtimeAccumulatedHours = tree.PlayStartAccumulatedHours() +
		(originValid && std::isfinite(sinceStageStart) ? static_cast<float>(sinceStageStart) : 0.0f);
	if (Debug::CpuScopeProfiler::IsEnabled())
	{
		char info[384];
		std::string treeName = "?";
		if (BaseScene* scene = CurrentSceneForWorld(world))
			for (auto& obj : scene->GetECSGameObjects())
				if (obj.IsValid() && obj.Handle() == entity) { treeName = obj.GetName(); break; }
		std::snprintf(info, sizeof(info), "%s hour=%.2f since=%.3f valid=%d grow=%.3f sprout=%.2f delay=%.2f wither=%.2f thr=%.3f,%.3f ease=%d acc=%.3f prog=%.3f",
			treeName.c_str(), GamePauseState::GetTimeOfDayHour(), sinceStageStart, originValid ? 1 : 0,
			tree.growthHours, tree.sproutAtHours, tree.startDelayHours, tree.witherDelayHours, tree.stageThresholds[0], tree.stageThresholds[1], tree.easeMode,
			tree.runtimeAccumulatedHours, tree.ResolveProgress());
		Debug::CpuScopeProfiler::Record("Event/TreeGrowth init", 1.0, info);
	}
	{
		std::string treeName = "?";
		if (BaseScene* scene = CurrentSceneForWorld(world))
			for (auto& obj : scene->GetECSGameObjects())
				if (obj.IsValid() && obj.Handle() == entity) { treeName = obj.GetName(); break; }
		char line[384];
		std::snprintf(line, sizeof(line), "tree init %s: hour=%.3f sinceStageStart=%.3f growth=%.3f sproutAt=%.2f witherDelay=%.2f -> hoursFromStart=%.3f progress=%.3f",
			treeName.c_str(), GamePauseState::GetTimeOfDayHour(), sinceStageStart, tree.growthHours, tree.sproutAtHours, tree.witherDelayHours,
			tree.ToHoursFromPlayStart(tree.runtimeAccumulatedHours), tree.ResolveProgress());
		GamePauseState::AppendTimeLog(line);
	}
	tree.runtimePreviousHour = GamePauseState::GetTimeOfDayHour();
	tree.runtimePreviousElapsedHours = GamePauseState::GetTimeOfDayElapsedHours();
	tree.runtimeHasPreviousHour = true;
	tree.runtimeProgress = tree.ResolveProgress();
	tree.runtimeStage = tree.ResolveStage(tree.runtimeProgress);
	tree.runtimeReachedFull = tree.ResolveRawProgress() >= 1.0f;
	tree.runtimeWitherT = tree.ResolveWitherT();

	// 開始時の段階は演出なしでそのまま出す。
	tree.runtimeDisplayedStage = -1;
	tree.runtimeTransitionTarget = -1;
	tree.runtimeTransitionPhase = static_cast<int>(TransitionPhase::None);

	tree.runtimeInitialized = true;
	tree.runtimeStatus = "Play開始時のScaleを基準として取得しました。";
}

void ECS::sys_TreeGrowth::RestoreRuntime(
	World& world, Entity entity, cmp_TreeGrowth& tree, TransformComponent& transform)
{
	if (tree.runtimeBaseScaleCaptured)
	{
		WriteScale(transform, ToMath(tree.runtimeBaseScale));
	}

	if (tree.runtimeShadeBaseScaleCaptured || tree.runtimeShadeZoneCaptured)
	{
		const Entity shade = ResolveNamedEntity(world, tree.shadeEntityName);
		if (shade.IsValid() && world.IsAlive(shade))
		{
			if (tree.runtimeShadeBaseScaleCaptured)
			{
				if (auto* shadeTransform = world.Get<TransformComponent>(shade))
				{
					WriteScale(*shadeTransform, ToMath(tree.runtimeShadeBaseScale));
				}
			}
			if (tree.runtimeShadeZoneCaptured)
			{
				if (auto* zone = world.Get<cmp_ShadowZone>(shade))
				{
					zone->enabled = tree.runtimeShadeZoneOriginalEnabled;
				}
			}
		}
	}

	if (tree.driveStageEntities)
	{
		SnapAllStageMorphs(world, entity, tree);

		if (tree.UsesStageModels())
		{
			// 置いてあったモデルへ戻す。段階モデルのままシーンを保存しないように。
			if (tree.runtimeOriginalModelCaptured)
			{
				if (auto* renderer = world.Get<cmp_ModelRenderer>(entity))
				{
					if (cmp_ModelRenderer::NormalizeSlashes(renderer->path)
						!= cmp_ModelRenderer::NormalizeSlashes(tree.runtimeOriginalModelPath)
						&& !tree.runtimeOriginalModelPath.empty())
					{
						renderer->LoadModelFromPath(tree.runtimeOriginalModelPath);
					}
				}
			}
		}
		else
		{
			// 段階モデルは全部見せた状態・置いた大きさへ戻す。どれかが消えたままシーンを保存すると、
			// 次に開いた時に木が消えているように見える。
			const int count = tree.StageCountSafe();
			for (int i = 0; i < count; ++i)
			{
				const Entity stageEntity = ResolveStageEntity(world, tree, i);
				if (!stageEntity.IsValid()) continue;
				const size_t index = static_cast<size_t>(i);
				if (tree.runtimeStageBaseScaleCaptured[index])
				{
					if (auto* stageTransform = world.Get<TransformComponent>(stageEntity))
					{
						WriteScale(*stageTransform, ToMath(tree.runtimeStageBaseScale[index]));
					}
				}
				SetStageVisible(world, stageEntity, true);
			}
		}
	}

	tree.runtimeStageBaseScaleCaptured.fill(false);
	tree.runtimeOriginalModelCaptured = false;
	tree.runtimeDisplayedStage = -1;
	tree.runtimeTransitionTarget = -1;
	tree.runtimeTransitionPhase = static_cast<int>(TransitionPhase::None);
	tree.runtimeEditorPreviewApplied = false;
	if (tree.runtimeTrunkEntity.IsValid() && world.IsAlive(tree.runtimeTrunkEntity))
	{
		world.Destroy(tree.runtimeTrunkEntity);
	}
	tree.runtimeTrunkEntity = {};
	tree.runtimeWitherT = -1.0f;
	tree.runtimeWitherShrink01 = 0.0f;
	tree.runtimeTransitionScale = 1.0f;
	tree.runtimeTransitionTimer = 0.0f;

	tree.runtimeClockReady = false;
	tree.runtimeClockAnchorSmoothedValid = false;
}

void ECS::sys_TreeGrowth::AccumulateHours(cmp_TreeGrowth& tree)
{
	const float hour = GamePauseState::GetTimeOfDayHour();
	const double elapsed = GamePauseState::GetTimeOfDayElapsedHours();

	if (!tree.runtimeHasPreviousHour)
	{
		tree.runtimePreviousHour = hour;
		tree.runtimePreviousElapsedHours = elapsed;
		tree.runtimeHasPreviousHour = true;
		return;
	}

	// 時刻（0〜24）の差分ではなく、時刻が「流れた量」の累計の差分で育てる。
	// 以前は時刻の差分を見ていたため、リトライでステージを読み直して時刻が開始時刻へ戻った時などに、
	// その付け替え（例: 13:40 → 9:00 の -4.6時間）を巻き戻しと取り違えて木が若返っていた
	// （Max Hour Step 6時間より小さい跳びはそのまま通っていた）。
	// 累計は AutoTime と時間操作でしか動かないので、付け替えは成長に入らない。巻き戻しは負の差分になる。
	const float delta = static_cast<float>(elapsed - tree.runtimePreviousElapsedHours);
	tree.runtimePreviousElapsedHours = elapsed;

	if (Debug::CpuScopeProfiler::IsEnabled() && std::fabs(delta) > 0.5f)
	{
		char info[96];
		std::snprintf(info, sizeof(info), "prev=%.2f now=%.2f delta=%.2f acc=%.2f", tree.runtimePreviousHour, hour, delta, tree.runtimeAccumulatedHours);
		Debug::CpuScopeProfiler::Record("Event/TreeGrowth big hour step", 1.0, info);
	}
	tree.runtimePreviousHour = hour;

	// 累計の差分は「実際に流れた時間」だけなので、捨てずに全部足す。
	// （以前は時刻の差分を見ていたため、読み込み時の付け替えを捨てる Max Hour Step が必要だった。
	//   今それで捨てると、加速の大きいフレームの分だけ木が時計から遅れる）
	if (!std::isfinite(delta)) return;
	tree.runtimeAccumulatedHours += delta;

	// 満開・枯れた後に進めた時間も、開始前へ戻した時間も貯める（どちらも60日まで）。
	// こうして累計時間を時計の時刻と常に一致させ、同じ時刻へ戻せば必ず同じ姿になるようにする。
	// （見た目の成長度は ResolveRawProgress が0〜1に収めるので、範囲外でも芽 / 満開のまま）。
	tree.runtimeAccumulatedHours = std::clamp(
		tree.runtimeAccumulatedHours, tree.MinAccumulatedHours(), tree.MaxAccumulatedHours());
}

// 見えている段階（displayed）を、成長度から出した段階（logical）へ追いつかせる。
//   None : logical が変わったら、今の段階を足元の球へ縮め始めて Out へ
//   Out  : 球になりきったら入れ替え、新段階を同じ球から広げて In へ
//          途中で logical が元に戻ったら、その場から引き返す
//   In   : 広がりきったら None。途中で logical が変わったら、その場から再び球へ
// 入れ替えは Models 方式ならモデル差し替え、Entities 方式なら表示するEntityの交代。
namespace
{
	// Pop: 今のモデルを足元へ縮め、縮みきった所で入れ替えて、新しいモデルを伸ばす。
	// モデルの形そのものは崩さず大きさだけを変えるので、途中でいびつな形を経由しない。
	// 倍率は runtimeTransitionScale に置き、ApplyGrowth が段階の大きさへ掛ける。
	void AdvancePopTransition(ECS::cmp_TreeGrowth& tree, int logicalStage, bool animate)
	{
		auto phase = static_cast<TransitionPhase>(tree.runtimeTransitionPhase);
		if (!animate)
		{
			tree.runtimeDisplayedStage = logicalStage;
			tree.runtimeTransitionScale = 1.0f;
			tree.runtimeTransitionTimer = 0.0f;
			tree.runtimeTransitionTarget = -1;
			tree.runtimeTransitionPhase = static_cast<int>(TransitionPhase::None);
			return;
		}

		const float dt = UnscaledDelta();
		switch (phase)
		{
		case TransitionPhase::None:
			tree.runtimeTransitionScale = 1.0f;
			if (logicalStage != tree.runtimeDisplayedStage)
			{
				tree.runtimeTransitionTimer = 0.0f;
				tree.runtimeTransitionTarget = logicalStage;
				phase = TransitionPhase::Out;
			}
			break;

		case TransitionPhase::Out:
			tree.runtimeTransitionTarget = logicalStage;
			if (logicalStage == tree.runtimeDisplayedStage)
			{
				// 縮む途中で元へ戻った（時間を戻した）。今の大きさから伸び直す。
				tree.runtimeTransitionTimer = FindPopTime(true, std::clamp(tree.runtimeTransitionScale, 0.0f, 1.0f), tree.popOvershoot);
				phase = TransitionPhase::In;
				break;
			}
			tree.runtimeTransitionTimer += dt / (std::max)(tree.popOutSeconds, 0.02f);
			tree.runtimeTransitionScale = PopOutCurve(tree.runtimeTransitionTimer, tree.popOvershoot);
			if (tree.runtimeTransitionTimer >= 1.0f)
			{
				// 縮みきった。ここで入れ替えるので、形の違いは見えない。
				tree.runtimeDisplayedStage = logicalStage;
				tree.runtimeLastSwapStage = logicalStage;
				++tree.runtimeStageSwapCount;
				tree.runtimeTransitionScale = 0.0f;
				tree.runtimeTransitionTimer = 0.0f;
				phase = TransitionPhase::In;
			}
			break;

		case TransitionPhase::In:
			if (logicalStage != tree.runtimeDisplayedStage)
			{
				// 伸びる途中でまた変わった。今の大きさから縮み直す。
				tree.runtimeTransitionTimer = FindPopTime(false, std::clamp(tree.runtimeTransitionScale, 0.0f, 1.0f), tree.popOvershoot);
				tree.runtimeTransitionTarget = logicalStage;
				phase = TransitionPhase::Out;
				break;
			}
			tree.runtimeTransitionTimer += dt / (std::max)(tree.popInSeconds, 0.02f);
			tree.runtimeTransitionScale = PopInCurve(tree.runtimeTransitionTimer, tree.popOvershoot);
			if (tree.runtimeTransitionTimer >= 1.0f)
			{
				tree.runtimeTransitionScale = 1.0f;
				tree.runtimeTransitionTimer = 0.0f;
				tree.runtimeTransitionTarget = -1;
				phase = TransitionPhase::None;
			}
			break;
		}
		tree.runtimeTransitionPhase = static_cast<int>(phase);
	}

	// 旧段階が球になりきった所で新段階へ入れ替え、広がり始める。広がる対象が無ければ false。
	bool SwapStageAtSphere(ECS::World& world, ECS::Entity entity, ECS::cmp_TreeGrowth& tree, int logicalStage, ECS::cmp_SphereMorphEffect& current)
	{
		tree.runtimeDisplayedStage = logicalStage;
		if (tree.UsesStageModels())
		{
			// 同じEntity・同じ球のまま、モデルだけ差し替えて広げ直す。
			// 差し替え自体は ApplyStageModel で行う（球の間なので形の違いは見えない）。
			current.ContinueFromSphere();
			return true;
		}

		// 同じ球の中心・半径を新段階へ渡してから入れ替える。
		// 新段階が自分の大きさで球を作り直すと、入れ替えの瞬間に球の大きさが跳ねる。
		const DirectX::XMFLOAT3 center = current.resolvedWorldCenter;
		const float radius = current.resolvedSphereRadius;
		current.SnapOriginal();
		auto* next = FindStageMorph(world, StageTargetEntity(world, entity, tree, logicalStage));
		if (!next) return false;
		ConfigureMorph(*next, tree);
		next->resolvedWorldCenter = center;
		next->resolvedSphereRadius = radius;
		next->sphereFitLocked = true;
		next->PlayFromSphere();
		return true;
	}

	// Morph: 今の段階を球へ縮め、球の間に次の段階へ入れ替えて広げ直す。
	void AdvanceMorphTransition(ECS::World& world, ECS::Entity entity, ECS::cmp_TreeGrowth& tree, int logicalStage, float progress, bool animate)
	{
		const auto morphOf = [&](int stage) { return FindStageMorph(world, StageTargetEntity(world, entity, tree, stage)); };
		auto phase = static_cast<TransitionPhase>(tree.runtimeTransitionPhase);
		if (!animate)
		{
			if (phase != TransitionPhase::None) SnapAllStageMorphs(world, entity, tree);
			tree.runtimeDisplayedStage = logicalStage;
			tree.runtimeTransitionTarget = -1;
			tree.runtimeTransitionPhase = static_cast<int>(TransitionPhase::None);
			return;
		}

		auto* current = morphOf(tree.runtimeDisplayedStage);
		switch (phase)
		{
		case TransitionPhase::None:
			if (logicalStage == tree.runtimeDisplayedStage) break;
			if (!current)
			{
				// モーフが無い段階は即座に切り替える。
				tree.runtimeDisplayedStage = logicalStage;
				break;
			}
			ConfigureMorph(*current, tree);
			current->PlayToSphere(true);
			FitGroundSphere(world, entity, tree, tree.runtimeDisplayedStage, logicalStage, progress, *current);
			tree.runtimeTransitionTarget = logicalStage;
			phase = TransitionPhase::Out;
			break;

		case TransitionPhase::Out:
			tree.runtimeTransitionTarget = logicalStage;
			if (!current)
			{
				tree.runtimeDisplayedStage = logicalStage;
				phase = TransitionPhase::None;
			}
			else if (logicalStage == tree.runtimeDisplayedStage)
			{
				ReturnFromCurrentAmount(*current);
				phase = TransitionPhase::In;
			}
			else if (current->IsAtSphere())
			{
				phase = SwapStageAtSphere(world, entity, tree, logicalStage, *current) ? TransitionPhase::In : TransitionPhase::None;
			}
			break;

		case TransitionPhase::In:
			if (!current || !current->IsActive())
			{
				phase = TransitionPhase::None;
				tree.runtimeTransitionTarget = -1;
			}
			else if (logicalStage != tree.runtimeDisplayedStage)
			{
				// 広がる途中でまた段階が変わった。今の形から球へ戻る（球の位置は固定のまま）。
				ConfigureMorph(*current, tree);
				current->PlayToSphere(true);
				tree.runtimeTransitionTarget = logicalStage;
				phase = TransitionPhase::Out;
			}
			break;
		}
		tree.runtimeTransitionPhase = static_cast<int>(phase);
	}
}

void ECS::sys_TreeGrowth::UpdateStageDisplay(
	World& world, Entity entity, cmp_TreeGrowth& tree, int logicalStage, float progress, bool allowMorph)
{
	// 枯れ木は最後の段階の次の表示段階。入れ替えも同じ演出で行う。
	const int count = tree.DisplayStageCount();
	logicalStage = std::clamp(logicalStage, 0, count - 1);
	const bool displayedValid = tree.runtimeDisplayedStage >= 0 && tree.runtimeDisplayedStage < count;
	const bool animate = allowMorph && tree.morphOnStageChange && displayedValid;

	if (tree.UsesPopTransition())
	{
		AdvancePopTransition(tree, logicalStage, animate);
		ApplyStageModel(world, entity, tree, tree.runtimeDisplayedStage);
		return;
	}

	AdvanceMorphTransition(world, entity, tree, logicalStage, progress, animate);
	if (tree.UsesStageModels())
	{
		ApplyStageModel(world, entity, tree, tree.runtimeDisplayedStage);
		return;
	}
	for (int i = 0; i < tree.StageCountSafe(); ++i)
	{
		SetStageVisible(world, ResolveStageEntity(world, tree, i), i == tree.runtimeDisplayedStage);
	}
}

void ECS::sys_TreeGrowth::ApplyGrowth(
	World& world, Entity entity, cmp_TreeGrowth& tree, TransformComponent& transform,
	float progress, bool allowMorph, int forcedStage)
{
	if (tree.animateScale && tree.runtimeBaseScaleCaptured)
	{
		WriteScale(transform, BlendScale(
			tree.runtimeBaseScale, tree.seedScaleMultiplier, tree.fullScaleMultiplier, progress));
	}

	const bool withered = tree.WitherUsable() && tree.runtimeWitherT >= 0.0f;

	// 枯れ木の縮み。時刻ではなく実時間で進めるので、枯れた瞬間にその場ですぐ縮む。
	// 縮み始めるのは枯れ木が見えてから（入れ替えの演出が終わってから）。
	if (!withered)
	{
		tree.runtimeWitherShrink01 = 0.0f;
	}
	else if (!allowMorph)
	{
		// Editor の Solo: 0 = 入れ替わった直後の大きさ / 1 = 縮みきった大きさ。
		tree.runtimeWitherShrink01 = std::clamp(tree.runtimeWitherT, 0.0f, 1.0f);
	}
	else if (tree.IsWitherStage(tree.runtimeDisplayedStage) &&
		tree.runtimeTransitionPhase == static_cast<int>(TransitionPhase::None))
	{
		tree.runtimeWitherShrink01 = (tree.witherShrinkSeconds <= 1.0e-4f)
			? 1.0f
			: (std::min)(1.0f, tree.runtimeWitherShrink01 + UnscaledDelta() / tree.witherShrinkSeconds);
	}

	// 枯れて縮むのに合わせて日陰も縮める。枯れ木になった時は満開の日陰、縮みきると芽の日陰（= 消える）。
	const float shadeProgress = (withered && tree.witherShrinksShade)
		? 1.0f - cmp_TreeGrowth::Ease01(tree.runtimeWitherShrink01, tree.witherEaseMode)
		: progress;

	if (tree.driveShadeEntity)
	{
		const Entity shade = ResolveNamedEntity(world, tree.shadeEntityName);
		if (shade.IsValid() && world.IsAlive(shade))
		{
			if (tree.runtimeShadeBaseScaleCaptured)
			{
				if (auto* shadeTransform = world.Get<TransformComponent>(shade))
				{
					WriteScale(*shadeTransform, BlendScale(
						tree.runtimeShadeBaseScale,
						tree.shadeSeedScaleMultiplier,
						tree.shadeFullScaleMultiplier,
						shadeProgress));
				}
			}

			// 幼木のうちは日陰として成立させない。
			// 元々OFFで置かれていたゾーンを勝手にONへ変えないよう、控えた値と併せて見る。
			if (auto* zone = world.Get<cmp_ShadowZone>(shade))
			{
				const bool grownEnough = shadeProgress >= tree.shadeAppearProgress;
				zone->enabled = tree.runtimeShadeZoneCaptured
					? (tree.runtimeShadeZoneOriginalEnabled && grownEnough)
					: grownEnough;
			}
		}
	}

	if (!tree.driveStageEntities) return;

	const int logicalStage = forcedStage >= 0 ? forcedStage
		: (withered ? tree.WitherStageIndex() : tree.ResolveStage(progress));
	UpdateStageDisplay(world, entity, tree, logicalStage, progress, allowMorph);

	// 段階ごとの大きさ。Visual の倍率より後に書くので、こちらが優先される。
	if (tree.UsesStageModels())
	{
		// 1つのEntityを使い回すので、今見えている段階の大きさを使う。
		// 演出中（旧段階がまだ見えている間）は旧段階の終わりの大きさのまま。
		const int shown = tree.runtimeDisplayedStage;

		// 今見えているモデルの本来の大きさ。Pop の倍率はこれに掛ける（毎フレーム絶対値で書くので積み上がらない）。
		bool hasTarget = true;
		Math::Vector3 target;
		if (tree.IsWitherStage(shown))
		{
			target = ToMath(tree.ResolveWitherScale(tree.runtimeWitherShrink01));
		}
		else if (shown >= 0 && shown < cmp_TreeGrowth::kMaxStages && tree.stageUseCustomScale[static_cast<size_t>(shown)])
		{
			target = ToMath(tree.ResolveStageScale(shown, progress));
		}
		else if (tree.animateScale && tree.runtimeBaseScaleCaptured)
		{
			target = BlendScale(tree.runtimeBaseScale, tree.seedScaleMultiplier, tree.fullScaleMultiplier, progress);
		}
		else if (tree.runtimeBaseScaleCaptured)
		{
			target = ToMath(tree.runtimeBaseScale);
		}
		else
		{
			hasTarget = false;
		}

		if (hasTarget)
		{
			// 0 にすると行列から向きが消えるので、見えない大きさで止める。
			const float k = tree.UsesPopTransition() ? (std::max)(tree.runtimeTransitionScale, 0.001f) : 1.0f;
			WriteScale(transform, target * k);
		}
		return;
	}

	const int count = tree.StageCountSafe();
	for (int i = 0; i < count; ++i)
	{
		if (!tree.stageUseCustomScale[static_cast<size_t>(i)]) continue;
		const Entity stageEntity = ResolveStageEntity(world, tree, i);
		if (!stageEntity.IsValid()) continue;
		if (auto* stageTransform = world.Get<TransformComponent>(stageEntity))
		{
			WriteScale(*stageTransform, ToMath(tree.ResolveStageScale(i, progress)));
		}
	}
}

void ECS::sys_TreeGrowth::UpdateTrunkCollider(World& world, Entity entity, cmp_TreeGrowth& tree)
{
	// 見た目が持ち主Entityの1つだけの時に限る。今見えているモデルで決めるので、
	// 芽 → 木 の Pop では木のモデルへ入れ替わった瞬間から当たる（大きさは木と一緒に伸びる）。
	const int shown = tree.runtimeDisplayedStage;
	const bool wanted = tree.trunkCollider
		&& tree.driveStageEntities && tree.UsesStageModels()
		&& shown >= tree.trunkColliderFromStage
		&& shown < tree.StageCountSafe(); // 枯れ木（最後の段階の次）は除く

	Entity trunk = tree.runtimeTrunkEntity;
	if (!trunk.IsValid() || !world.IsAlive(trunk))
	{
		trunk = {};
		tree.runtimeTrunkEntity = {};
		// まだ一度も出していない木のために、空の判定を作り置きはしない。
		if (!wanted) return;

		trunk = world.Create();
		auto* trunkTransform = world.Emplace<TransformComponent>(trunk);
		auto* trunkCollider = world.Emplace<cmp_Collider>(trunk);
		if (!trunkTransform || !trunkCollider)
		{
			world.Destroy(trunk);
			return;
		}

		// 木の子にして、木の位置・向き・大きさ（段階の大きさと Pop の倍率）をそのまま受ける。
		trunkTransform->parent = entity;
		trunkTransform->hasParent = true;

		// 木の大きさに合わせて伸び縮みさせるので Kinematic にする（Static は Scale の変化を追わない）。
		trunkCollider->enabled = false;
		trunkCollider->bodyMode = ColliderBodyMode::Kinematic;
		trunkCollider->isTrigger = false;
		trunkCollider->group = Physics::CollisionGroup::Default;
		trunkCollider->mask = Physics::CollisionGroup::All;
		trunkCollider->typeMask = static_cast<uint32_t>(Physics::CollisionType::Default);
		trunkCollider->createContactSensor = false;
		trunkCollider->friction = 0.85f;
		trunkCollider->lockRotX = trunkCollider->lockRotY = trunkCollider->lockRotZ = true;

		tree.runtimeTrunkEntity = trunk;
		m_trunkEntities.push_back(trunk);
	}

	auto* collider = world.Get<cmp_Collider>(trunk);
	auto* trunkTransform = world.Get<TransformComponent>(trunk);
	if (!collider || !trunkTransform) return;

	// Bullet の Capsule の height は丸みを除いた円柱部分の長さ。
	const float radius = tree.trunkRadius;
	const float cylinder = (std::max)(tree.trunkHeight - radius * 2.0f, 0.001f);
	if (collider->shape.type != Physics::ShapeType::Capsule ||
		std::fabs(collider->shape.radius - radius) > 1.0e-4f ||
		std::fabs(collider->shape.height - cylinder) > 1.0e-4f)
	{
		collider->shape = Physics::ShapeDesc::MakeCapsule(radius, cylinder);
		collider->uiShapeDraft = collider->shape;
		collider->uiShapeDraftValid = true;
		++collider->version;
	}

	// Capsule は Entity の原点が中心なので、幹の真ん中まで持ち上げる。
	const Math::Vector3 center(0.0f, tree.trunkBottom + tree.trunkHeight * 0.5f, 0.0f);
	const Math::Vector3 one(1.0f, 1.0f, 1.0f);
	if (!NearlySameScale(trunkTransform->transform.position, center) ||
		!NearlySameScale(trunkTransform->transform.scale, one) ||
		trunkTransform->transform.rotation.LengthSquared() > 0.0f)
	{
		trunkTransform->transform.position = center;
		trunkTransform->transform.rotation = Math::Vector3::Zero;
		trunkTransform->transform.scale = one;
		MarkTransformDirty(*trunkTransform);
	}

	collider->enabled = wanted;
}

void ECS::sys_TreeGrowth::DestroyStaleTrunkColliders(World& world, bool all)
{
	if (m_trunkEntities.empty()) return;

	std::vector<Entity> used;
	if (!all)
	{
		world.ViewAll<cmp_TreeGrowth>([&](Entity, cmp_TreeGrowth& tree)
			{
				if (tree.runtimeTrunkEntity.IsValid()) used.push_back(tree.runtimeTrunkEntity);
			});
	}

	auto isUsed = [&](Entity e)
		{
			for (const Entity u : used)
				if (u.index == e.index && u.generation == e.generation) return true;
			return false;
		};

	std::vector<Entity> kept;
	for (const Entity e : m_trunkEntities)
	{
		if (!world.IsAlive(e)) continue;
		if (!all && isUsed(e)) { kept.push_back(e); continue; }
		world.Destroy(e);
	}
	m_trunkEntities.swap(kept);
}

void ECS::sys_TreeGrowth::PreUpdate(World& world, float /*dt*/)
{
	if (world.IsInitializationPass())
	{
		PrewarmClockIfNeeded(world);
		return;
	}

	// 経過時刻の足し込みは、Entityの更新停止（演出中の一括停止など）に関係なく毎フレーム行う。
	// 止まっている間に時刻が動くと、再開した時の差分が Max Hour Step を超えて捨てられ、
	// 育つ時刻がその分ずれていた。見た目の反映は下の View で、止まっていない時だけ行う。
	// 鎖で施錠中も足し込みは続ける（止めるのは見た目だけ）。ここで止めると、施錠していた時間の分だけ育つ時刻がずれる。
	world.ViewAll<cmp_TreeGrowth>([&](Entity, cmp_TreeGrowth& tree)
	{
		if (tree.enabled && tree.runtimeInitialized) AccumulateHours(tree);
	});

	WriteTreeTimeLogSample(world);
	if (Debug::CpuScopeProfiler::IsEnabled()) RecordTreeClockProfile(world);

	// 前回のPlayで作った幹の判定のうち、木の控えが消えたもの（シーンの読み直し等）を片付ける。
	DestroyStaleTrunkColliders(world, false);

	world.View<cmp_TreeGrowth, TransformComponent>([&](Entity entity, cmp_TreeGrowth& tree, TransformComponent& transform)
	{
		UpdateTreeEntity(world, entity, tree, transform);
	});
}

// 時計を出す木があれば、読み込み中（遷移の幕の裏）に描画の準備を済ませておく。
void ECS::sys_TreeGrowth::PrewarmClockIfNeeded(World& world)
{
	if (!m_clockRenderer) return;
	bool wantsClock = false;
	world.ViewAll<cmp_TreeGrowth>([&](Entity, cmp_TreeGrowth& tree)
	{
		if (tree.enabled && tree.showClockUi) wantsClock = true;
	});
	if (wantsClock) m_clockRenderer->Prewarm();
}

// TreeTimeLog: 木を初期化してから最初の 40 回、実時間1秒ごとに時計と各木の状態を記録する。
void ECS::sys_TreeGrowth::WriteTreeTimeLogSample(World& world)
{
	if (m_timeLogSamples >= 40) return;
	const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
	if (m_timeLogNextSeconds <= 0.0) m_timeLogNextSeconds = now;
	if (now < m_timeLogNextSeconds) return;

	m_timeLogNextSeconds = now + 1.0;
	++m_timeLogSamples;
	bool originValid = false;
	const double since = GamePauseState::GetHoursSinceSceneClockOrigin(&originValid);
	char head[200];
	std::snprintf(head, sizeof(head), "  sample %2d: hour=%.3f since=%.3f mode=%d manip=%d rate=%.3f base=%.3f switching=%d stopped=%d |",
		m_timeLogSamples, GamePauseState::GetTimeOfDayHour(), since, static_cast<int>(GamePauseState::GetTimeFlowMode()),
		GameSharedState::IsTimeManipulationActive() ? 1 : 0, GamePauseState::GetTimeOfDayManipulationRate(), GamePauseState::GetTimeOfDayBaseAutoRate(),
		SceneManager::Instance().IsSwitching() ? 1 : 0, SceneManager::Instance().AreGameUpdatesStopped() ? 1 : 0);
	std::string line = head;
	world.View<cmp_TreeGrowth>([&](Entity entity, cmp_TreeGrowth& tree)
	{
		if (!tree.enabled || !tree.runtimeInitialized) return;
		char part[160];
		std::snprintf(part, sizeof(part), " %s h=%.2f p=%.3f st=%d", ResolveTreeEntityName(world, entity).c_str(),
			tree.ToHoursFromPlayStart(tree.runtimeAccumulatedHours), tree.runtimeProgress, tree.runtimeStage);
		line += part;
	});
	GamePauseState::AppendTimeLog(line.c_str());
}

// 自動計測: 木の「Play開始からの時間」と、ステージの時計が起点から進んだ時間の差（最大）。0のままが正しい。
void ECS::sys_TreeGrowth::RecordTreeClockProfile(World& world)
{
	bool originValid = false;
	const double since = GamePauseState::GetHoursSinceSceneClockOrigin(&originValid);
	float maxDrift = 0.0f;
	world.ViewAll<cmp_TreeGrowth>([&](Entity, cmp_TreeGrowth& tree)
	{
		if (!tree.enabled || !tree.runtimeInitialized || !originValid) return;
		const float drift = std::fabs(tree.ToHoursFromPlayStart(tree.runtimeAccumulatedHours) - static_cast<float>(since));
		maxDrift = (std::max)(maxDrift, drift);
	});
	Debug::CpuScopeProfiler::Record("TreeGrowth/max clock drift (x1000 h)", static_cast<double>(maxDrift) * 1000.0);
	Debug::CpuScopeProfiler::Record("TreeGrowth/hours since stage start (x100)", since * 100.0);
	Debug::CpuScopeProfiler::Record("TreeGrowth/clock hour (x100)", static_cast<double>(GamePauseState::GetTimeOfDayHour()) * 100.0);
	Debug::CpuScopeProfiler::Record("TreeGrowth/flow mode", static_cast<double>(static_cast<int>(GamePauseState::GetTimeFlowMode())) + (GameSharedState::IsTimeManipulationActive() ? 10.0 : 0.0));
	Debug::CpuScopeProfiler::Record("TreeGrowth/rate (x100 h/s)", static_cast<double>(GamePauseState::GetTimeOfDayManipulationRate()) * 100.0);
	Debug::CpuScopeProfiler::Record("TreeGrowth/state", 1.0 + (SceneManager::Instance().IsSwitching() ? 10.0 : 0.0) + (SceneManager::Instance().AreGameUpdatesStopped() ? 100.0 : 0.0));
}

// 1本の木の見た目を今の時刻へ合わせ、段階・枯れ・満開が変わった時に合図を出す。
void ECS::sys_TreeGrowth::UpdateTreeEntity(World& world, Entity entity, cmp_TreeGrowth& tree, TransformComponent& transform)
{
	if (!tree.enabled)
	{
		if (tree.runtimeInitialized) RestoreRuntime(world, entity, tree, transform);
		return;
	}

	if (!tree.runtimeInitialized)
	{
		InitializeRuntime(world, entity, tree, transform);
		m_timeLogSamples = 0;
		m_timeLogNextSeconds = 0.0;
	}
	else
	{
		tree.Sanitize();
	}

	// 前回反映した時点の状態。時刻は PreUpdate の最初で足し込み済み。
	const int previousStage = tree.runtimeStage;
	const bool previousFull = tree.runtimeReachedFull;
	const bool previouslyAboveSeed = tree.runtimeProgress > 0.0f;

	// 鎖で施錠中は、施錠した時の姿のまま止める。時刻は足し込み続けているので、
	// 解除した瞬間に「今の時刻で本来あるべき姿」へ段階の切り替え演出つきで追いつく。
	// 合図もその時にまとめて出る（previousStage が施錠中の段階のまま残るため）。
	if (cmp_ChainLock::IsGimmickFrozen(world, entity))
	{
		ApplyGrowth(world, entity, tree, transform, tree.runtimeProgress, true);
		UpdateTrunkCollider(world, entity, tree);
		// 時計は実際の累計時間で残りを出すので、止まった見た目と食い違う。施錠中は出さない。
		tree.runtimeClockReady = false;
		return;
	}

	const float raw = tree.ResolveRawProgress();
	tree.runtimeProgress = tree.ResolveProgress();
	tree.runtimeStage = tree.ResolveStage(tree.runtimeProgress);
	const bool previouslyWithered = tree.runtimeWitherT >= 0.0f;
	tree.runtimeWitherT = tree.ResolveWitherT();

	ApplyGrowth(world, entity, tree, transform, tree.runtimeProgress, true);
	UpdateTrunkCollider(world, entity, tree);
	if (Debug::CpuScopeProfiler::IsEnabled())
	{
		// 進み具合(x1000) + 表示中の段階(x10000) + 切り替え演出中(x100000)
		const double code = static_cast<double>(tree.runtimeProgress) * 1000.0 + (std::max)(tree.runtimeDisplayedStage, 0) * 10000.0 + (tree.runtimeTransitionPhase != 0 ? 100000.0 : 0.0) + 0.5;
		Debug::CpuScopeProfiler::Record((std::string("TreeGrowth/p ") + ResolveTreeEntityName(world, entity)).c_str(), code);
	}

	const bool withered = tree.runtimeWitherT >= 0.0f;
	if (withered && !previouslyWithered) NODEGRAPH_SIGNAL(world, entity, TreeGrowthWithered);
	if (!withered && previouslyWithered) NODEGRAPH_SIGNAL(world, entity, TreeGrowthRevived);
	UpdateClockInfo(world, entity, tree, transform);

	if (tree.runtimeStage != previousStage)
	{
		// 苗→若木→成木… の段階が替わった時だけ鳴らす。時間操作で何本も同時に替わっても1回にまとめる。
		NODEGRAPH_SIGNAL(world, entity, TreeGrowthStageChanged);
		// 音・演出はこのイベントの受信ノードが出す。
	}

	// 満開の合図は1回だけ。巻き戻して下がったらまた出せるようにフラグを戻す。
	tree.runtimeReachedFull = raw >= 1.0f;
	if (tree.runtimeReachedFull && !previousFull) NODEGRAPH_SIGNAL(world, entity, TreeGrowthFull);
	if (raw <= 0.0f && previouslyAboveSeed) NODEGRAPH_SIGNAL(world, entity, TreeGrowthShrunkToSeed);
}

void ECS::sys_TreeGrowth::EditorPreview(World& world, float /*dt*/)
{
	if (world.IsInitializationPass()) return;

	// 幹の判定はPlay中だけ。Play停止の復元では消えないので、Editorへ戻ったらここで消す。
	DestroyStaleTrunkColliders(world, true);
	world.ViewAll<cmp_TreeGrowth>([](Entity, cmp_TreeGrowth& tree) { tree.runtimeTrunkEntity = {}; });

	if (cmp_TreeGrowth::HasPendingPlayEdits() && !EditorRuntimeState::IsPlayMode())
	{
		ApplyPendingPlayEdits(world);
	}

	world.ViewAll<cmp_TreeGrowth>(
		[&](Entity entity, cmp_TreeGrowth& tree)
		{
			auto* transform = world.Get<TransformComponent>(entity);
			if (!transform) return;

			tree.Sanitize();

			// 取り込みは基準Scaleを控えた後の値を見たいので、復元より前に処理する。
			if (tree.editorCaptureStage >= 0) ProcessCaptureRequest(world, tree, *transform);

			const int count = tree.DisplayStageCount();
			const bool solo = tree.driveStageEntities
				&& tree.editorSoloStage >= 0 && tree.editorSoloStage < count;

			if (!tree.enabled || (!tree.previewInEditor && !solo))
			{
				// プレビューで書き換えた後だけ元へ戻す。
				// 毎フレーム書き戻すと、Editorでの手動スケール編集を潰してしまう。
				if (tree.runtimeEditorPreviewApplied)
				{
					RestoreRuntime(world, entity, tree, *transform);
				}
				return;
			}

			// プレビュー開始時の大きさ・モデルを基準として控える。Play時と同じ扱いにする。
			if (!tree.runtimeEditorPreviewApplied)
			{
				CaptureBaseState(world, entity, tree, *transform);
				tree.runtimeEditorPreviewApplied = true;
			}

			if (solo)
			{
				// その段階の始まり/終わりの成長度で、Play中と同じ計算をする。
				// 段階の終わりはしきい値ちょうどで次の段階になってしまうので、段階は固定で渡す。
				const int stage = tree.editorSoloStage;
				if (tree.IsWitherStage(stage))
				{
					// 枯れ木の Start / End の大きさを確認する。
					tree.runtimeWitherT = tree.editorSoloShowEnd ? 1.0f : 0.0f;
					tree.runtimeProgress = 1.0f;
					ApplyGrowth(world, entity, tree, *transform, 1.0f, false, stage);
					return;
				}
				tree.runtimeWitherT = -1.0f;
				const float progress = tree.editorSoloShowEnd
					? tree.StageEndProgress(stage)
					: tree.StageStartProgress(stage);
				tree.runtimeProgress = progress;
				tree.runtimeStage = stage;
				ApplyGrowth(world, entity, tree, *transform, progress, false, stage);
				return;
			}

			const float progress = cmp_TreeGrowth::Ease01(tree.editorPreviewProgress, tree.easeMode);
			tree.runtimeWitherT = -1.0f;
			tree.runtimeProgress = progress;
			tree.runtimeStage = tree.ResolveStage(progress);
			ApplyGrowth(world, entity, tree, *transform, progress, false);
		});
}

namespace HRGen_sys_TreeGrowth
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_TreeGrowth);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_TreeGrowth>();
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

void Register_sys_TreeGrowth(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		// TransformHierarchySystem(order 0)より前に走らせて、書き込んだScaleを同じフレームで反映させる。
		// 影ゾーンはworld行列からスケールを読むので、順番がずれると日陰が1フレーム遅れる。
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_TreeGrowth, -15, &HRGen_sys_TreeGrowth::InstallFeature);
	}

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_TreeGrowth, &HRGen_sys_TreeGrowth::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_TreeGrowth::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_TreeGrowth::kTypeKey);
		host.Log(message.c_str());
	}
}
