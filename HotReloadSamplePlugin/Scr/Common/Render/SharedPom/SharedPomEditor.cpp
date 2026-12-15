#include "Pch.h"
#include "Scr/Common/Render/SharedPom/SharedPomEditor.h"

#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Runtime/EditorBridge.h"

namespace
{
	struct SharedPomEditorState
	{
		bool initialized = false;
		bool texturesDirty = true;
		std::uint64_t sourceKey = 0;
		std::uint64_t targetSignature = 0;
		int sourcePart = -2;

		std::string baseTexturePath;
		std::string normalTexturePath;
		std::string heightTexturePath;
		bool applyBaseTexture = true;
		bool applyNormalTexture = true;
		bool applyHeightTexture = true;
		bool forceWhiteBaseColor = false;
		float baseTextureBrightness = 1.0f;

		bool enablePOM = true;
		float pomHeightScale = 0.015f;
		float pomMinLayers = 8.0f;
		float pomMaxLayers = 24.0f;
		float pomMaxTexCoordOffset = 0.01f;
		float normalStrength = 1.0f;

		int projectionPlane = 0; // 0 = XZ, 1 = XY, 2 = YZ
		float worldPatternSizeX = 1.0f;
		float worldPatternSizeY = 1.0f;
		DirectX::XMFLOAT2 patternOffset{ 0.0f, 0.0f };
		DirectX::XMFLOAT2 scrollSpeed{ 0.0f, 0.0f };
		std::string status;
	};

	struct SharedPomTarget
	{
		ECS::Entity entity{};
		ECS::cmp_ModelRenderer* renderer = nullptr;
		std::shared_ptr<ModelData> data;
	};

	struct SharedPomApplyStats
	{
		int modelCount = 0;
		int partCount = 0;
		int failedModelCount = 0;
	};

	struct SharedPomLiveUndoState
	{
		BaseScene* scene = nullptr;
		std::vector<ECS::Entity> entities;
		std::vector<Json> beforeSnapshots;
		bool active = false;
	};

	SharedPomEditorState g_sharedPomEditorState;
	SharedPomLiveUndoState g_sharedPomLiveUndoState;
	std::unordered_map<std::uint64_t, std::vector<std::uint8_t>> g_sharedPomPartMasks;

	std::uint64_t SharedPomEntityKey(ECS::Entity e)
	{
		return (static_cast<std::uint64_t>(e.generation) << 32u) |
			static_cast<std::uint64_t>(e.index);
	}

	std::vector<std::uint8_t>& EnsureSharedPomPartMask(ECS::Entity e, size_t partCount)
	{
		auto& mask = g_sharedPomPartMasks[SharedPomEntityKey(e)];
		const size_t oldSize = mask.size();
		mask.resize(partCount, 1u);
		for (size_t i = oldSize; i < partCount; ++i) mask[i] = 1u;
		return mask;
	}

	std::string SharedPomEntityLabel(BaseScene* scene, ECS::Entity e)
	{
		if (scene)
		{
			for (const auto& object : scene->GetECSGameObjects())
			{
				if (object.Handle() == e)
				{
					if (!object.GetName().empty())
					{
						return object.GetName() + " [" + std::to_string(e.index) + ":" + std::to_string(e.generation) + "]";
					}
					break;
				}
			}
		}
		return "Entity [" + std::to_string(e.index) + ":" + std::to_string(e.generation) + "]";
	}

	DirectX::XMMATRIX ResolveSharedPomNodeWorld(
		const std::vector<ModelData::Node>& nodes,
		int nodeIndex,
		std::vector<std::uint8_t>& state,
		std::vector<DirectX::XMMATRIX>& cache)
	{
		using namespace DirectX;
		if (nodeIndex < 0 || nodeIndex >= static_cast<int>(nodes.size()))
		{
			return XMMatrixIdentity();
		}

		const size_t index = static_cast<size_t>(nodeIndex);
		if (state[index] == 2u) return cache[index];
		if (state[index] == 1u) return XMMatrixIdentity();

		state[index] = 1u;
		const XMMATRIX parent = ResolveSharedPomNodeWorld(nodes, nodes[index].parent, state, cache);
		const XMMATRIX local = XMLoadFloat4x4(&nodes[index].world);
		cache[index] = local * parent;
		state[index] = 2u;
		return cache[index];
	}

	DirectX::XMMATRIX BuildSharedPomEntityWorld(
		ECS::World& world,
		ECS::Entity entity,
		int depth = 0)
	{
		using namespace DirectX;
		const auto* transform = world.Get<ECS::TransformComponent>(entity);
		if (!transform) return XMMatrixIdentity();

		const XMMATRIX local = static_cast<XMMATRIX>(transform->transform.GetLocalMatrixSM());
		const bool hasValidParent =
			depth < 64 && transform->hasParent && transform->parent.IsValid() &&
			transform->parent != entity && world.IsAlive(transform->parent) &&
			world.Has<ECS::TransformComponent>(transform->parent);
		if (!hasValidParent) return local;
		return local * BuildSharedPomEntityWorld(world, transform->parent, depth + 1);
	}

	void ProjectSharedPomWorldPoint(
		const DirectX::XMFLOAT3& point,
		int projectionPlane,
		float& outU,
		float& outV)
	{
		switch (std::clamp(projectionPlane, 0, 2))
		{
		case 1: // XY
			outU = point.x;
			outV = point.y;
			break;
		case 2: // YZ
			outU = point.y;
			outV = point.z;
			break;
		case 0: // XZ
		default:
			outU = point.x;
			outV = point.z;
			break;
		}
	}

	bool ComputeSharedPomPartWorldBounds(
		ECS::World& world,
		ECS::Entity entity,
		const ModelData& data,
		size_t partIndex,
		DirectX::XMFLOAT3& outMin,
		DirectX::XMFLOAT3& outMax)
	{
		using namespace DirectX;
		const auto& parts = data.GetMeshParts();
		if (partIndex >= parts.size()) return false;

		const auto& vertices = parts[partIndex].mesh.GetCpuVertices();
		if (vertices.empty()) return false;

		XMMATRIX partLocal = XMMatrixIdentity();
		const auto& nodes = data.GetNodes();
		const int nodeIndex = parts[partIndex].nodeIndex;
		if (!nodes.empty() && nodeIndex >= 0 && nodeIndex < static_cast<int>(nodes.size()))
		{
			std::vector<std::uint8_t> state(nodes.size(), 0u);
			std::vector<XMMATRIX> cache(nodes.size(), XMMatrixIdentity());
			partLocal = ResolveSharedPomNodeWorld(nodes, nodeIndex, state, cache);
		}

		const XMMATRIX finalWorld = partLocal * BuildSharedPomEntityWorld(world, entity);
		outMin = {
			std::numeric_limits<float>::max(),
			std::numeric_limits<float>::max(),
			std::numeric_limits<float>::max() };
		outMax = {
			-std::numeric_limits<float>::max(),
			-std::numeric_limits<float>::max(),
			-std::numeric_limits<float>::max() };

		for (const auto& vertex : vertices)
		{
			XMFLOAT3 p{};
			XMStoreFloat3(&p, XMVector3TransformCoord(XMLoadFloat3(&vertex.position), finalWorld));
			outMin.x = (std::min)(outMin.x, p.x);
			outMin.y = (std::min)(outMin.y, p.y);
			outMin.z = (std::min)(outMin.z, p.z);
			outMax.x = (std::max)(outMax.x, p.x);
			outMax.y = (std::max)(outMax.y, p.y);
			outMax.z = (std::max)(outMax.z, p.z);
		}
		return true;
	}

	bool ComputeSharedPomCheckedProjectedBounds(
		ECS::World& world,
		const std::vector<SharedPomTarget>& targets,
		int projectionPlane,
		float& outMinU,
		float& outMinV,
		float& outMaxU,
		float& outMaxV)
	{
		outMinU = std::numeric_limits<float>::max();
		outMinV = std::numeric_limits<float>::max();
		outMaxU = -std::numeric_limits<float>::max();
		outMaxV = -std::numeric_limits<float>::max();
		bool found = false;

		for (const auto& target : targets)
		{
			if (!target.renderer || !target.data) continue;
			const auto& mask = EnsureSharedPomPartMask(
				target.entity, target.data->GetMeshParts().size());
			for (size_t partIndex = 0; partIndex < mask.size(); ++partIndex)
			{
				if (mask[partIndex] == 0u) continue;

				DirectX::XMFLOAT3 minWorld{};
				DirectX::XMFLOAT3 maxWorld{};
				if (!ComputeSharedPomPartWorldBounds(
					world, target.entity, *target.data, partIndex, minWorld, maxWorld))
				{
					continue;
				}

				const DirectX::XMFLOAT3 corners[8] = {
					{ minWorld.x, minWorld.y, minWorld.z },
					{ maxWorld.x, minWorld.y, minWorld.z },
					{ minWorld.x, maxWorld.y, minWorld.z },
					{ maxWorld.x, maxWorld.y, minWorld.z },
					{ minWorld.x, minWorld.y, maxWorld.z },
					{ maxWorld.x, minWorld.y, maxWorld.z },
					{ minWorld.x, maxWorld.y, maxWorld.z },
					{ maxWorld.x, maxWorld.y, maxWorld.z }
				};
				for (const auto& corner : corners)
				{
					float u = 0.0f;
					float v = 0.0f;
					ProjectSharedPomWorldPoint(corner, projectionPlane, u, v);
					outMinU = (std::min)(outMinU, u);
					outMinV = (std::min)(outMinV, v);
					outMaxU = (std::max)(outMaxU, u);
					outMaxV = (std::max)(outMaxV, v);
					found = true;
				}
			}
		}
		return found;
	}

	std::vector<SharedPomTarget> GatherSharedPomTargets(
		ECS::World& world,
		ECS::Entity primaryEntity)
	{
		std::vector<SharedPomTarget> targets;
		auto append = [&](ECS::Entity entity)
		{
			if (!entity.IsValid() || !world.IsAlive(entity)) return;
			for (const auto& existing : targets)
			{
				if (existing.entity == entity) return;
			}

			auto* renderer = world.Get<ECS::cmp_ModelRenderer>(entity);
			if (!renderer) return;
			auto data = renderer->GetModelDataShared();
			if (!data) return;
			renderer->EnsurePartOverrideSize(data->GetMeshParts().size());
			targets.push_back({ entity, renderer, std::move(data) });
		};

		for (const ECS::Entity entity : EditorBridge::Selection::GetSelectedEcsEntities())
		{
			append(entity);
		}
		append(primaryEntity);
		return targets;
	}

	int CountEnabledSharedPomParts(const SharedPomTarget& target)
	{
		const auto& mask = EnsureSharedPomPartMask(target.entity, target.data->GetMeshParts().size());
		int count = 0;
		for (const std::uint8_t value : mask) count += (value != 0u) ? 1 : 0;
		return count;
	}

	std::uint64_t ComputeSharedPomTargetSignature(const std::vector<SharedPomTarget>& targets)
	{
		constexpr std::uint64_t kOffset = 1469598103934665603ull;
		constexpr std::uint64_t kPrime = 1099511628211ull;
		std::uint64_t hash = kOffset;
		auto append = [&](std::uint64_t value)
		{
			hash ^= value;
			hash *= kPrime;
		};

		for (const auto& target : targets)
		{
			append(SharedPomEntityKey(target.entity));
			const size_t partCount = target.data ? target.data->GetMeshParts().size() : 0u;
			EnsureSharedPomPartMask(target.entity, partCount);
			append(static_cast<std::uint64_t>(partCount));
		}
		return hash;
	}

	void ResetSharedPomLiveUndo()
	{
		g_sharedPomLiveUndoState.scene = nullptr;
		g_sharedPomLiveUndoState.entities.clear();
		g_sharedPomLiveUndoState.beforeSnapshots.clear();
		g_sharedPomLiveUndoState.active = false;
	}

	void BeginSharedPomLiveUndo(
		BaseScene* scene,
		ECS::World* world,
		const std::vector<SharedPomTarget>& targets)
	{
		if (g_sharedPomLiveUndoState.active) return;
		if (!scene || !world || (&scene->GetECS() != world)) return;

		g_sharedPomLiveUndoState.scene = scene;
		for (const auto& target : targets)
		{
			if (!target.entity.IsValid() || !world->IsAlive(target.entity)) continue;
			if (CountEnabledSharedPomParts(target) <= 0) continue;
			g_sharedPomLiveUndoState.entities.push_back(target.entity);
			g_sharedPomLiveUndoState.beforeSnapshots.push_back(
				scene->CaptureEditorECSObjectSnapshot(target.entity));
		}
		g_sharedPomLiveUndoState.active = !g_sharedPomLiveUndoState.entities.empty();
		if (!g_sharedPomLiveUndoState.active)
		{
			ResetSharedPomLiveUndo();
		}
	}

	bool CommitSharedPomLiveUndo(const char* label)
	{
		if (!g_sharedPomLiveUndoState.active || !g_sharedPomLiveUndoState.scene)
		{
			ResetSharedPomLiveUndo();
			return false;
		}

		BaseScene* scene = g_sharedPomLiveUndoState.scene;
		std::vector<Json> afterSnapshots;
		afterSnapshots.reserve(g_sharedPomLiveUndoState.entities.size());
		for (size_t i = 0; i < g_sharedPomLiveUndoState.entities.size(); ++i)
		{
			const ECS::Entity entity = g_sharedPomLiveUndoState.entities[i];
			if (scene->GetECS().IsAlive(entity))
			{
				afterSnapshots.push_back(scene->CaptureEditorECSObjectSnapshot(entity));
			}
			else
			{
				afterSnapshots.push_back(g_sharedPomLiveUndoState.beforeSnapshots[i]);
			}
		}

		const bool recorded = EditorBridge::Undo::RecordGroupedEcsObjectEdits(
			scene,
			g_sharedPomLiveUndoState.entities,
			g_sharedPomLiveUndoState.beforeSnapshots,
			afterSnapshots,
			label ? label : "Edit Shared POM");
		ResetSharedPomLiveUndo();
		return recorded;
	}

	// チェックしたパーツへ共有テクスチャと POM 設定を書き込み、マテリアルへ反映する。
	SharedPomApplyStats ApplySharedPomToTargets(
		const std::vector<SharedPomTarget>& targets,
		const SharedPomEditorState& options,
		bool reloadTextures)
	{
		SharedPomApplyStats stats;
		const bool applyBaseNow = options.applyBaseTexture;
		const float patternX = (std::max)(options.worldPatternSizeX, 0.001f);
		const float patternY = (std::max)(options.worldPatternSizeY, 0.001f);
		const int sharedSheetMode = 3 + std::clamp(options.projectionPlane, 0, 2);
		const DirectX::XMFLOAT2 sharedScale{ 1.0f / patternX, 1.0f / patternY };
		const DirectX::XMFLOAT2 sharedOffset = options.patternOffset;

		for (const auto& target : targets)
		{
			if (!target.renderer || !target.data) continue;
			auto& mask = EnsureSharedPomPartMask(target.entity, target.data->GetMeshParts().size());
			bool changedAnyPart = false;

			for (size_t partIndex = 0; partIndex < mask.size(); ++partIndex)
			{
				if (mask[partIndex] == 0u) continue;
				if (partIndex >= target.renderer->m_partOverrides.size()) continue;

				auto& destination = target.renderer->m_partOverrides[partIndex];
				if (applyBaseNow)
				{
					destination.baseColorTexturePath = options.baseTexturePath;
					destination.forceWhiteBaseColor = options.forceWhiteBaseColor;
					destination.baseTextureBrightness = options.baseTextureBrightness;
				}
				if (options.applyNormalTexture)
				{
					destination.normalTexturePath = options.normalTexturePath;
				}
				if (options.applyHeightTexture)
				{
					destination.heightTexturePath = options.heightTexturePath;
				}

				destination.overridePomSettings = true;
				destination.enablePOM = options.enablePOM;
				destination.pomHeightScale = options.pomHeightScale;
				destination.pomMinLayers = (std::max)(options.pomMinLayers, 1.0f);
				destination.pomMaxLayers = (std::max)(options.pomMaxLayers, destination.pomMinLayers);
				destination.pomMaxTexCoordOffset = (std::max)(options.pomMaxTexCoordOffset, 0.0f);

				// 各モデルのメッシュUVは使わず、全対象を同じワールド平面へ投影する。
				// 同じワールド座標は必ず同じUVになるため、Entityの大きさやUV展開が違っても
				// 模様の間隔と継ぎ目が変わらない。
				destination.overrideDetailUvSettings = true;
				destination.normalStrength = (std::max)(options.normalStrength, 0.0f);
				destination.detailUvMapMode = sharedSheetMode;
				// 一括POMは全モデルで同じワールド座標UVを共有し、画像端ではWrapで繰り返す。
				// Clampすると端の1列が広い面積へ引き延ばされるため、Shared Sheetでは必ず無効にする。
				destination.detailUvClampToEdge = false;
				destination.detailUvScale = sharedScale;
				destination.detailUvOffset = sharedOffset;
				destination.detailUvScrollSpeed = options.scrollSpeed;

				// Shared Sheet modeではBase/PBR mapもDetail UVを使うため、旧メッシュUV側の
				// Region/Repeat/Rotationを中立化し、二重に拡縮されるのを防ぐ。
				destination.overrideTextureRegionSettings = true;
				destination.textureUvMin = { 0.0f, 0.0f };
				destination.textureUvMax = { 1.0f, 1.0f };
				destination.textureUvRotationDegrees = 0.0f;
				destination.textureFlipX = false;
				destination.textureFlipY = false;
				destination.textureRepeatEnabled = false;
				destination.textureRepeatX = 1;
				destination.textureRepeatY = 1;

				changedAnyPart = true;
				++stats.partCount;
			}

			if (!changedAnyPart) continue;
			++stats.modelCount;

			if (reloadTextures &&
				((options.applyBaseTexture && options.baseTexturePath.empty()) ||
				 (options.applyNormalTexture && options.normalTexturePath.empty()) ||
				 (options.applyHeightTexture && options.heightTexturePath.empty())))
			{
				if (auto editableData = target.renderer->EnsureEditableModelData())
				{
					auto& editableParts = editableData->GetMeshPartsMutable();
					for (size_t partIndex = 0; partIndex < mask.size() && partIndex < editableParts.size(); ++partIndex)
					{
						if (mask[partIndex] == 0u) continue;
						if (options.applyBaseTexture && options.baseTexturePath.empty())
						{
							ECS::cmp_ModelRenderer::RestoreTextureSlotToOriginal(editableParts[partIndex], 0);
						}
						if (options.applyNormalTexture && options.normalTexturePath.empty())
						{
							ECS::cmp_ModelRenderer::RestoreTextureSlotToOriginal(editableParts[partIndex], 1);
						}
						if (options.applyHeightTexture && options.heightTexturePath.empty())
						{
							ECS::cmp_ModelRenderer::RestoreTextureSlotToOriginal(editableParts[partIndex], 2);
						}
					}
				}
			}

			const bool applied = reloadTextures
				? target.renderer->ApplyAllMaterialOverrides()
				: target.renderer->ApplyMaterialSettingsOnly();
			if (!applied)
			{
				++stats.failedModelCount;
			}
		}
		return stats;
	}

	// 1フレーム分の Shared POM パネル。編集で立った「適用 / テクスチャ再読込 / Undo 確定」の要求を集め、最後にまとめて処理する。
	class SharedPomPanel
	{
	public:
		SharedPomPanel(
			const ECS::cmp_ModelRenderer& primary,
			ECS::World* world,
			ECS::Entity primaryEntity,
			const ECS::cmp_ModelRenderer::PartMaterialOverride& source,
			int sourcePart)
			: m_primary(primary)
			, m_world(world)
			, m_primaryEntity(primaryEntity)
			, m_source(source)
			, m_sourcePart(sourcePart)
			, m_scene(SceneManager::Instance().GetCurrentScene())
		{
		}

		bool Draw(bool sourceIsAllParts, const std::string& sourcePreview)
		{
			if (!ImGui::CollapsingHeader("共有 POM / Multi モデル###Shared POM / Multi Model", ImGuiTreeNodeFlags_DefaultOpen)) return false;

			SyncTargets();
			if (!m_state.initialized) CopySettingsFromSource();

			DrawSummary(sourceIsAllParts, sourcePreview);
			DrawTextureSet();
			if (ImGui::TreeNodeEx("詳細テクスチャ／POM###SharedPomDetail", ImGuiTreeNodeFlags_DefaultOpen))
			{
				DrawMapping();
				DrawPatternTransform();
				DrawQuickActions();
				ImGui::TreePop();
			}
			DrawPomSettings();
			DrawTargets();

			const bool applied = ApplyQueuedChanges();
			if (!m_state.status.empty())
			{
				ImGui::TextWrapped("%s", m_state.status.c_str());
			}
			return applied;
		}

	private:
		// 対象 (選択中の ModelRenderer) を集め直す。顔ぶれが変わったら、ドラッグ中の Undo を確定してテクスチャを読み直す。
		void SyncTargets()
		{
			if (m_world && m_primaryEntity.IsValid())
			{
				m_targets = GatherSharedPomTargets(*m_world, m_primaryEntity);
			}
			if (g_sharedPomLiveUndoState.active && g_sharedPomLiveUndoState.scene != m_scene)
			{
				ResetSharedPomLiveUndo();
			}

			const std::uint64_t targetSignature = ComputeSharedPomTargetSignature(m_targets);
			if (m_state.targetSignature == targetSignature) return;
			if (m_state.targetSignature != 0u && g_sharedPomLiveUndoState.active)
			{
				CommitSharedPomLiveUndo("Edit Shared POM");
			}
			m_state.targetSignature = targetSignature;
			m_state.texturesDirty = true;
		}

		void CopySettingsFromSource()
		{
			const auto& view = m_source;
			m_state.initialized = true;
			m_state.texturesDirty = true;
			m_state.sourceKey = m_primaryEntity.IsValid() ? SharedPomEntityKey(m_primaryEntity) : 0u;
			m_state.sourcePart = m_sourcePart;
			m_state.baseTexturePath = view.baseColorTexturePath;
			m_state.normalTexturePath = view.normalTexturePath;
			m_state.heightTexturePath = view.heightTexturePath;
			m_state.forceWhiteBaseColor = view.forceWhiteBaseColor;
			m_state.baseTextureBrightness = view.baseTextureBrightness;
			m_state.enablePOM = view.enablePOM;
			m_state.pomHeightScale = view.pomHeightScale;
			m_state.pomMinLayers = view.pomMinLayers;
			m_state.pomMaxLayers = view.pomMaxLayers;
			m_state.pomMaxTexCoordOffset = view.pomMaxTexCoordOffset;
			m_state.normalStrength = view.normalStrength;
			m_state.scrollSpeed = view.detailUvScrollSpeed;
			m_state.patternOffset = view.detailUvOffset;
			// UV スケールの逆数が、ワールドでの模様1枚の大きさ。
			m_state.worldPatternSizeX = 1.0f / (std::max)(std::fabs(view.detailUvScale.x), 1.0e-4f);
			m_state.worldPatternSizeY = 1.0f / (std::max)(std::fabs(view.detailUvScale.y), 1.0e-4f);
			// Detail UV の 3〜5 は Shared Sheet (XZ / XY / YZ)。
			if (view.detailUvMapMode >= 3 && view.detailUvMapMode <= 5)
			{
				m_state.projectionPlane = view.detailUvMapMode - 3;
			}
		}

		// 変更を予約する。最初の変更で Undo 用に変更前の状態を撮っておく。
		void QueueChange(bool reloadTextures, bool commitNow)
		{
			BeginSharedPomLiveUndo(m_scene, m_world, m_targets);
			m_applyRequested = true;
			m_reloadTextures = m_reloadTextures || reloadTextures || m_state.texturesDirty;
			m_commitRequested = m_commitRequested || commitNow;
		}

		// テクスチャの選び方が変わった。読み直して、すぐ Undo を確定する。
		void QueueTextureChange()
		{
			m_state.texturesDirty = true;
			QueueChange(true, true);
		}

		// ドラッグ中はライブで反映し、離した時に Undo を1つにまとめて確定する。
		void FinishDrag()
		{
			if (ImGui::IsItemDeactivatedAfterEdit())
			{
				m_commitRequested = true;
			}
		}

		void DragLive(const char* label, float* value, float speed, float minValue, float maxValue, const char* format)
		{
			if (ImGui::DragFloat(label, value, speed, minValue, maxValue, format))
			{
				QueueChange(false, false);
			}
			FinishDrag();
		}

		void DragLive2(const char* label, DirectX::XMFLOAT2& value, float speed, float minValue, float maxValue, const char* format)
		{
			if (ImGui::DragFloat2(label, &value.x, speed, minValue, maxValue, format))
			{
				QueueChange(false, false);
			}
			FinishDrag();
		}

		void DrawSummary(bool sourceIsAllParts, const std::string& sourcePreview)
		{
			ImGui::Text("選択中のモデル Renderer数: %d", static_cast<int>(m_targets.size()));
			ImGui::TextColored(ImVec4(0.45f, 0.95f, 0.55f, 1.0f), "Live Preview: ON  -  values update while dragging.");
			ImGui::TextWrapped(
				"チェックした全パーツで連続したワールド座標のBase・Normal・Heightテクスチャを共有します。モデル境界でも模様を揃え、画像端で自然に繰り返します。");
			if (sourceIsAllParts)
			{
				ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.25f, 1.0f), "Source is All Parts. Part 0 values are used when loading source settings.");
			}
			else
			{
				ImGui::Text("参照元パーツ: %s", sourcePreview.c_str());
			}

			if (ImGui::Button("読み込みから元 Part###Load From Source Part"))
			{
				CopySettingsFromSource();
				QueueChange(true, true);
				m_state.status = "Loaded the source part and updated all checked parts.";
			}
		}

		bool DrawTexturePicker(const char* label, std::string& texturePath)
		{
			bool changed = false;
			ImGui::PushID(label);
			ImGui::TextWrapped("%s: %s", label, texturePath.empty() ? "(not selected)" : texturePath.c_str());
			if (ImGui::SmallButton("選択...###Select..."))
			{
				std::string pick = m_primary.BuildModelLocalTextureDialogStartPath(texturePath);
				if (ECS::cmp_ModelRenderer::OpenTextureFileDialog(pick))
				{
					texturePath = ECS::cmp_ModelRenderer::NormalizeSlashes(pick);
					changed = true;
				}
			}
			ImGui::SameLine();
			if (ImGui::SmallButton("クリア###Clear") && !texturePath.empty())
			{
				texturePath.clear();
				changed = true;
			}
			ImGui::PopID();
			return changed;
		}

		// 「この種類のテクスチャを当てるか」のチェックと、テクスチャの選択欄。チェックが ON の時だけ選択欄を出す。
		bool DrawTextureSlot(const char* applyLabel, bool& apply, const char* pickerLabel, std::string& texturePath)
		{
			if (ImGui::Checkbox(applyLabel, &apply))
			{
				QueueTextureChange();
			}
			if (apply && DrawTexturePicker(pickerLabel, texturePath))
			{
				QueueTextureChange();
			}
			return apply;
		}

		void DrawTextureSet()
		{
			if (!ImGui::TreeNodeEx("共有テクスチャセットを1つ使用###One Shared Texture Set", ImGuiTreeNodeFlags_DefaultOpen)) return;

			if (DrawTextureSlot("Apply Base texture", m_state.applyBaseTexture, "Base", m_state.baseTexturePath))
			{
				if (ImGui::Checkbox("力 white base 色###Force white base color", &m_state.forceWhiteBaseColor))
				{
					QueueChange(false, true);
				}
				DragLive("Base Texture Brightness", &m_state.baseTextureBrightness, 0.01f, 0.0f, 8.0f, "%.2f");
			}
			DrawTextureSlot("Apply Normal texture", m_state.applyNormalTexture, "Normal", m_state.normalTexturePath);
			DrawTextureSlot("Apply Height texture", m_state.applyHeightTexture, "Height", m_state.heightTexturePath);
			ImGui::TreePop();
		}

		void DrawMapping()
		{
			if (!ImGui::TreeNodeEx("マッピング###SharedPomMapping", ImGuiTreeNodeFlags_DefaultOpen)) return;
			const char* mappingItems =
				"Shared Sheet (World XZ / All Maps)\0"
				"Shared Sheet (World XY / All Maps)\0"
				"Shared Sheet (World YZ / All Maps)\0";
			int mappingMode = m_state.projectionPlane;
			if (ImGui::Combo("マッピングモード###Mapping Mode", &mappingMode, mappingItems))
			{
				m_state.projectionPlane = std::clamp(mappingMode, 0, 2);
				QueueChange(false, true);
			}
			ImGui::TextDisabled("Shared Sheetはモデル間でも全マップを揃えます。画像端は引き伸ばさずWrapで繰り返します。");
			ImGui::TreePop();
		}

		void DrawPatternTransform()
		{
			if (!ImGui::TreeNodeEx("変換／アニメーション###SharedPomTransform", ImGuiTreeNodeFlags_DefaultOpen)) return;

			DragLive("Normal Strength", &m_state.normalStrength, 0.01f, 0.0f, 4.0f, "%.2f");

			float sizeVals[2] = { m_state.worldPatternSizeX, m_state.worldPatternSizeY };
			if (ImGui::DragFloat2("パターンサイズ###Pattern Size", sizeVals, 0.01f, 0.001f, 1000.0f, "%.3f"))
			{
				m_state.worldPatternSizeX = (std::max)(sizeVals[0], 0.001f);
				m_state.worldPatternSizeY = (std::max)(sizeVals[1], 0.001f);
				QueueChange(false, false);
			}
			FinishDrag();

			DragLive2("Pattern Offset", m_state.patternOffset, 0.002f, -100.0f, 100.0f, "%.3f");
			DragLive2("Pattern Scroll / sec", m_state.scrollSpeed, 0.001f, -10.0f, 10.0f, "%.4f");

			ImGui::TextDisabled("Pattern Sizeは1タイルのワールドサイズです。大きくするほど繰り返し画像も大きく表示されます。");
			ImGui::TreePop();
		}

		void DrawQuickActions()
		{
			if (!ImGui::TreeNode("簡易操作###SharedPomQuickActions")) return;

			if (ImGui::Button("合わせる 1つテクスチャへ Checked 部位###Fit One Texture To Checked Parts"))
			{
				float minU = 0.0f;
				float minV = 0.0f;
				float maxU = 0.0f;
				float maxV = 0.0f;
				if (m_world && ComputeSharedPomCheckedProjectedBounds(*m_world, m_targets, m_state.projectionPlane, minU, minV, maxU, maxV))
				{
					const float extentU = (std::max)(maxU - minU, 0.001f);
					const float extentV = (std::max)(maxV - minV, 0.001f);
					m_state.worldPatternSizeX = extentU;
					m_state.worldPatternSizeY = extentV;
					m_state.patternOffset = { -minU / extentU, -minV / extentV };
					m_state.scrollSpeed = { 0.0f, 0.0f };
					QueueChange(false, true);
					m_state.status = "Set one repeat tile to the checked-parts bounds. The same tile continues outside that range.";
				}
				else
				{
					m_state.status = "Could not read bounds from the checked model parts.";
				}
			}

			if (ImGui::Button("Pattern Transformをリセット###Reset Pattern Transform"))
			{
				m_state.worldPatternSizeX = 1.0f;
				m_state.worldPatternSizeY = 1.0f;
				m_state.patternOffset = { 0.0f, 0.0f };
				m_state.scrollSpeed = { 0.0f, 0.0f };
				QueueChange(false, true);
			}
			ImGui::TreePop();
		}

		void DrawPomSettings()
		{
			if (ImGui::Checkbox("POMを使用###SharedPomUsePOM", &m_state.enablePOM))
			{
				QueueChange(false, true);
			}

			if (!ImGui::CollapsingHeader("POM設定###SharedPomSettings", m_state.enablePOM ? ImGuiTreeNodeFlags_DefaultOpen : 0)) return;

			if (!m_state.enablePOM)
			{
				ImGui::TextDisabled("POMが無効です。高さに基づく奥行き設定を編集するには有効にしてください。");
				return;
			}

			if (ImGui::TreeNodeEx("基本操作###SharedPomBasicControls", ImGuiTreeNodeFlags_DefaultOpen))
			{
				DragLive("POM Height Scale", &m_state.pomHeightScale, 0.001f, 0.0f, 0.03f, "%.4f");

				// 最小層数と最大層数は、片方を動かした時にもう片方が逆転しないよう追従させる。
				if (ImGui::DragFloat("POM 最小レイヤー###POM Min Layers", &m_state.pomMinLayers, 0.1f, 1.0f, 128.0f, "%.1f"))
				{
					m_state.pomMinLayers = (std::clamp)(m_state.pomMinLayers, 1.0f, 128.0f);
					m_state.pomMaxLayers = (std::max)(m_state.pomMaxLayers, m_state.pomMinLayers);
					QueueChange(false, false);
				}
				FinishDrag();
				if (ImGui::DragFloat("POM 最大レイヤー###POM Max Layers", &m_state.pomMaxLayers, 0.1f, 1.0f, 128.0f, "%.1f"))
				{
					m_state.pomMaxLayers = (std::clamp)(m_state.pomMaxLayers, 1.0f, 128.0f);
					m_state.pomMinLayers = (std::min)(m_state.pomMinLayers, m_state.pomMaxLayers);
					QueueChange(false, false);
				}
				FinishDrag();

				DragLive("POM Max UV Offset", &m_state.pomMaxTexCoordOffset, 0.001f, 0.0f, 0.02f, "%.4f");
				ImGui::TreePop();
			}

			if (m_state.applyHeightTexture && m_state.heightTexturePath.empty())
			{
				ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.25f, 1.0f), "POM is enabled, but no shared Height texture is selected.");
			}
		}

		// 対象のモデルごとに、どのパーツへ当てるかを選ぶ。パーツを増やした時だけテクスチャを読み直す。
		void DrawTargets()
		{
			if (!ImGui::TreeNodeEx("対象モデル・部位###SharedPomTargets", ImGuiTreeNodeFlags_DefaultOpen)) return;

			for (const auto& target : m_targets)
			{
				ImGui::PushID(static_cast<int>(target.entity.index));
				ImGui::PushID(static_cast<int>(target.entity.generation));
				auto& targetMask = EnsureSharedPomPartMask(target.entity, target.data->GetMeshParts().size());
				const std::string modelTreeLabel = SharedPomEntityLabel(m_scene, target.entity) + "  (" +
					std::to_string(CountEnabledSharedPomParts(target)) + "/" +
					std::to_string(targetMask.size()) + ")";
				if (ImGui::TreeNode(modelTreeLabel.c_str()))
				{
					if (ImGui::SmallButton("すべて ON###All On"))
					{
						const bool hadDisabled = std::any_of(targetMask.begin(), targetMask.end(),
							[](std::uint8_t value) { return value == 0u; });
						std::fill(targetMask.begin(), targetMask.end(), 1u);
						if (hadDisabled) QueueTextureChange();
					}
					ImGui::SameLine();
					if (ImGui::SmallButton("すべて OFF###All Off"))
					{
						std::fill(targetMask.begin(), targetMask.end(), 0u);
					}

					for (size_t partIndex = 0; partIndex < targetMask.size(); ++partIndex)
					{
						bool applyPart = targetMask[partIndex] != 0u;
						const std::string partLabel = ECS::cmp_ModelRenderer::GetMeshPartDisplayName(*target.data, partIndex);
						ImGui::PushID(static_cast<int>(partIndex));
						if (ImGui::Checkbox(partLabel.c_str(), &applyPart))
						{
							targetMask[partIndex] = applyPart ? 1u : 0u;
							if (applyPart) QueueTextureChange();
						}
						ImGui::PopID();
					}
					ImGui::TreePop();
				}
				ImGui::PopID();
				ImGui::PopID();
			}
			ImGui::TreePop();
		}

		// このフレームの変更要求をまとめて対象へ反映する。反映したら true。
		bool ApplyQueuedChanges()
		{
			bool applied = false;
			if (m_applyRequested)
			{
				int enabledTargetParts = 0;
				for (const auto& target : m_targets)
				{
					enabledTargetParts += CountEnabledSharedPomParts(target);
				}

				if (m_world && !m_targets.empty() && enabledTargetParts > 0)
				{
					const bool reloadTextures = m_reloadTextures || m_state.texturesDirty;
					const SharedPomApplyStats stats = ApplySharedPomToTargets(m_targets, m_state, reloadTextures);
					if (reloadTextures)
					{
						m_state.texturesDirty = stats.failedModelCount > 0;
					}
					m_state.status =
						"Live updated " + std::to_string(stats.modelCount) + " model(s), " +
						std::to_string(stats.partCount) + " part(s).";
					if (stats.failedModelCount > 0)
					{
						m_state.status += " Update failed: " + std::to_string(stats.failedModelCount) + " model(s).";
					}
					applied = true;
				}
				else
				{
					m_state.status = "Enable at least one model part to use the live shared POM editor.";
					m_commitRequested = true;
				}
			}

			if (m_commitRequested)
			{
				CommitSharedPomLiveUndo("Edit Shared POM");
			}
			return applied;
		}

		const ECS::cmp_ModelRenderer& m_primary;
		ECS::World* m_world = nullptr;
		ECS::Entity m_primaryEntity{};
		const ECS::cmp_ModelRenderer::PartMaterialOverride& m_source;
		int m_sourcePart = 0;
		BaseScene* m_scene = nullptr;
		SharedPomEditorState& m_state = g_sharedPomEditorState;
		std::vector<SharedPomTarget> m_targets;

		bool m_applyRequested = false;
		bool m_reloadTextures = false;
		bool m_commitRequested = false;
	};
}

namespace SharedPomEditor
{
	bool DrawPanel(
		const ECS::cmp_ModelRenderer& primary,
		ECS::World* world,
		ECS::Entity primaryEntity,
		const ECS::cmp_ModelRenderer::PartMaterialOverride& source,
		int sourcePart,
		bool sourceIsAllParts,
		const std::string& sourcePreview)
	{
		SharedPomPanel panel(primary, world, primaryEntity, source, sourcePart);
		return panel.Draw(sourceIsAllParts, sourcePreview);
	}
}
