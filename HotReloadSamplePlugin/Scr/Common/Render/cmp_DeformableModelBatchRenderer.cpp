#include "Pch.h"
#include "Scr/Common/Render/cmp_DeformableModelBatchRenderer.h"
#include "Scr/Common/Render/cmp_ModelBatchRenderer.h"

#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"


// ---- エディタ表示・保存/読込 ----

void ECS::cmp_DeformableModelBatchRenderer::SaveData(Json& json) const
{
	cmp_DeformableModelRenderer::SaveData(json);
	batch.SaveData(json);
	json["batchOptimizeForManyInstances"] = batchOptimizeForManyInstances;
	json["batchHeavyInstanceThreshold"] = batchHeavyInstanceThreshold;
	json["batchDeformUpdateRate"] = batchDeformUpdateRate;
	json["batchSkipShadowPassWhenHeavy"] = batchSkipShadowPassWhenHeavy;
}

void ECS::cmp_DeformableModelBatchRenderer::LoadData(const Json& json)
{
	cmp_DeformableModelRenderer::LoadData(json);
	batch.LoadData(json);
	batchOptimizeForManyInstances = json.value("batchOptimizeForManyInstances", batchOptimizeForManyInstances);
	batchHeavyInstanceThreshold = json.value("batchHeavyInstanceThreshold", batchHeavyInstanceThreshold);
	batchDeformUpdateRate = json.value("batchDeformUpdateRate", batchDeformUpdateRate);
	batchSkipShadowPassWhenHeavy = json.value("batchSkipShadowPassWhenHeavy", batchSkipShadowPassWhenHeavy);
	batchHeavyInstanceThreshold = std::max<uint32_t>(1u, batchHeavyInstanceThreshold);
	batchDeformUpdateRate = std::clamp(batchDeformUpdateRate, 0.0f, 120.0f);
}

void ECS::cmp_DeformableModelBatchRenderer::ExposeToEditor()
{
	if (ImGui::CollapsingHeader("変形可能モデルバッチレンダラー###Deformable Model Batch Renderer", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::TextDisabled("草・葉・布状の看板・水面向けバッチ描画です。変形が不要なら通常のModel Batch Rendererを使用してください。");

		if (ImGui::TreeNodeEx("メッシュ分割バッチプリセット###Mesh Split Batch Presets", ImGuiTreeNodeFlags_DefaultOpen))
		{
			ImGui::TextDisabled("メッシュ分割/風/波つきの大量配置用プリセットです。押した後に密度・半径・散らばりを調整してください。");
			if (ImGui::Button("草ランダムフィールド###Grass Random Field")) ApplyGrassRandomFieldPreset();
			ImGui::SameLine();
			if (ImGui::Button("草円###Grass Circle")) ApplyGrassCirclePreset();
			ImGui::SameLine();
			if (ImGui::Button("草リング###Grass Ring")) ApplyGrassRingPreset();
			if (ImGui::Button("水表面格子###Water Surface Grid")) ApplyWaterSurfaceGridPreset();
			ImGui::TextDisabled("Grass系はDraw分割を少し小さめにして、風変形つき大量描画の固まりを避けやすくします。");
			ImGui::TreePop();
		}

		batch.ExposeToEditor();
		ImGui::SeparatorText("メッシュ分割バッチ最適化");
		ImGui::Checkbox("大量インスタンス向けに最適化###Optimize For Many Instances", &batchOptimizeForManyInstances);
		ImGui::InputScalar("高負荷インスタンスしきい値###Heavy Instance Threshold", ImGuiDataType_U32, &batchHeavyInstanceThreshold);
		ImGui::DragFloat("変形更新速度###Deform Update Rate", &batchDeformUpdateRate, 1.0f, 0.0f, 120.0f, "%.1f fps");
		ImGui::Checkbox("高負荷時は影パスを省略###Skip Shadow Pass When Heavy", &batchSkipShadowPassWhenHeavy);
		ImGui::TextDisabled("大量配置ではメッシュ分割/風/波の更新頻度と影パスを抑えてCPU/GPU負荷を下げます。影が必要ならOFFにしてください。");
	}

	ImGui::Separator();
	cmp_DeformableModelRenderer::ExposeToEditor();
}

namespace HRGen_cmp_DeformableModelBatchRenderer
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_DeformableModelBatchRenderer);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 306;
	static constexpr ECS::Editor::ComponentCategory kCategory =
		ECS::Editor::ComponentCategory::Render;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_DeformableModelBatchRenderer>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e))
		{
			w.Emplace<ECS::TransformComponent>(e);
		}

		if (!w.Has<ECS::cmp_DeformableModelBatchRenderer>(e))
		{
			ECS::cmp_ModelBatchRenderer oldBatchCopy{};
			bool hadOldBatch = false;
			if (auto* oldBatch = w.Get<ECS::cmp_ModelBatchRenderer>(e))
			{
				oldBatchCopy = *oldBatch;
				hadOldBatch = true;
				w.Remove<ECS::cmp_ModelBatchRenderer>(e);
			}

			auto* c = w.Emplace<ECS::cmp_DeformableModelBatchRenderer>(e);
			if (!c) return;

			if (hadOldBatch)
			{
				static_cast<ECS::cmp_ModelRenderer&>(*c) = static_cast<ECS::cmp_ModelRenderer&>(oldBatchCopy);
				c->batch = oldBatchCopy.batch;
				c->MarkBatchDirty();
			}

			// 既存のDeformableModelRendererから自然に移行できるようにする。
			if (auto* oldDeform = w.Get<ECS::cmp_DeformableModelRenderer>(e))
			{
				static_cast<ECS::cmp_DeformableModelRenderer&>(*c) = *oldDeform;
				w.Remove<ECS::cmp_DeformableModelRenderer>(e);
				c->MarkBatchDirty();
				c->MarkSplitDirty();
				return;
			}

			if (auto* oldModel = w.Get<ECS::cmp_ModelRenderer>(e))
			{
				static_cast<ECS::cmp_ModelRenderer&>(*c) = *oldModel;
				w.Remove<ECS::cmp_ModelRenderer>(e);
				c->MarkBatchDirty();
				c->MarkSplitDirty();
			}
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		// 変形バッチを外す時は、配置情報とモデルを通常バッチとして残す。
		// 分割済みメッシュの参照を急に破棄しないので、Inspector操作時の固まりも避けやすい。
		if (auto* deform = w.Get<ECS::cmp_DeformableModelBatchRenderer>(e))
		{
			if (!w.Has<ECS::cmp_ModelBatchRenderer>(e))
			{
				if (auto* plain = w.Emplace<ECS::cmp_ModelBatchRenderer>(e))
				{
					deform->CopyAsPlainModelRendererTo(*plain);
					plain->batch = deform->batch;
					plain->MarkBatchDirty();
				}
			}

			// 分割済みGPUリソースをRemove時に即時破棄しない。
			// バッチは頂点数/インスタンス数が多く、ここでの解放待ちが固まりになりやすい。
			static std::vector<ECS::cmp_ModelRenderer::ModelHandle> s_retiredDeformBatchModels;
			s_retiredDeformBatchModels.emplace_back(deform->model);
			if (deform->m_unsplitSourceModel)
			{
				deform->model = deform->m_unsplitSourceModel;
			}
			else
			{
				deform->model = std::monostate{};
			}
		}
		w.Remove<ECS::cmp_DeformableModelBatchRenderer>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_DeformableModelBatchRenderer>(e))
		{
			c->ExposeToEditor();
		}
	}

	static bool SaveMain(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_DeformableModelBatchRenderer>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static bool SaveAlias(ECS::World&, ECS::Entity, Json&)
	{
		return false;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_DeformableModelBatchRenderer>(e);
		if (!c) c = w.Emplace<ECS::cmp_DeformableModelBatchRenderer>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_DeformableModelBatchRenderer(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_DeformableModelBatchRenderer,
		HRGen_cmp_DeformableModelBatchRenderer::kCategory,
		HRGen_cmp_DeformableModelBatchRenderer::kOrder,
		&HRGen_cmp_DeformableModelBatchRenderer::Has,
		&HRGen_cmp_DeformableModelBatchRenderer::Add,
		&HRGen_cmp_DeformableModelBatchRenderer::Remove,
		&HRGen_cmp_DeformableModelBatchRenderer::Draw);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_DeformableModelBatchRenderer::kTypeKey,
		HRGen_cmp_DeformableModelBatchRenderer::kOrder,
		ownerId,
		&HRGen_cmp_DeformableModelBatchRenderer::Has,
		&HRGen_cmp_DeformableModelBatchRenderer::Add,
		&HRGen_cmp_DeformableModelBatchRenderer::SaveMain,
		&HRGen_cmp_DeformableModelBatchRenderer::Load,
		&HRGen_cmp_DeformableModelBatchRenderer::Remove);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_DeformableModelBatchRenderer::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_DeformableModelBatchRenderer::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
