#include "Pch.h"
#include "Scr/Common/Render/cmp_ModelBatchRenderer.h"
#include "Scr/Common/Render/cmp_DeformableModelBatchRenderer.h"

#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"


// ---- エディタ表示・保存/読込 ----

void ECS::cmp_ModelBatchRenderer::SaveData(Json& json) const
{
	cmp_ModelRenderer::SaveData(json);
	batch.SaveData(json);
}

void ECS::cmp_ModelBatchRenderer::LoadData(const Json& json)
{
	cmp_ModelRenderer::LoadData(json);
	batch.LoadData(json);
}

void ECS::cmp_ModelBatchRenderer::ExposeToEditor()
{
	if (ImGui::CollapsingHeader("モデルバッチレンダラー###Model Batch Renderer", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::TextDisabled("描画専用の高速バッチです。このComponentではメッシュ細分割や風・波の変形負荷は発生しません。");
		batch.ExposeToEditor();
	}

	ImGui::Separator();
	cmp_ModelRenderer::ExposeToEditor();
}

namespace HRGen_cmp_ModelBatchRenderer
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_ModelBatchRenderer);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 305;
	static constexpr ECS::Editor::ComponentCategory kCategory =
		ECS::Editor::ComponentCategory::Render;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_ModelBatchRenderer>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e))
		{
			w.Emplace<ECS::TransformComponent>(e);
		}

		if (!w.Has<ECS::cmp_ModelBatchRenderer>(e))
		{
			ECS::cmp_DeformableModelBatchRenderer oldDeformBatchCopy{};
			bool hadOldDeformBatch = false;
			if (auto* oldDeformBatch = w.Get<ECS::cmp_DeformableModelBatchRenderer>(e))
			{
				oldDeformBatchCopy = *oldDeformBatch;
				hadOldDeformBatch = true;
				w.Remove<ECS::cmp_DeformableModelBatchRenderer>(e);
			}

			auto* c = w.Emplace<ECS::cmp_ModelBatchRenderer>(e);
			if (!c) return;

			if (hadOldDeformBatch)
			{
				static_cast<ECS::cmp_ModelRenderer&>(*c) = static_cast<ECS::cmp_ModelRenderer&>(oldDeformBatchCopy);
				c->batch = oldDeformBatchCopy.batch;
				c->MarkBatchDirty();
				return;
			}

			// 既存のDeformableModelRendererから通常バッチへ変換する場合は、
			// 変形設定は捨てて通常ModelRenderer相当の設定だけ引き継ぐ。
			if (auto* oldDeform = w.Get<ECS::cmp_DeformableModelRenderer>(e))
			{
				static_cast<ECS::cmp_ModelRenderer&>(*c) = static_cast<ECS::cmp_ModelRenderer&>(*oldDeform);
				w.Remove<ECS::cmp_DeformableModelRenderer>(e);
				c->MarkBatchDirty();
				return;
			}

			// 既存の通常ModelRendererから自然に移行できるようにする。
			if (auto* oldModel = w.Get<ECS::cmp_ModelRenderer>(e))
			{
				static_cast<ECS::cmp_ModelRenderer&>(*c) = *oldModel;
				w.Remove<ECS::cmp_ModelRenderer>(e);
				c->MarkBatchDirty();
			}
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<ECS::cmp_ModelBatchRenderer>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_ModelBatchRenderer>(e))
		{
			c->ExposeToEditor();
		}
	}

	static bool SaveMain(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_ModelBatchRenderer>(e);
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
		auto* c = w.Get<ECS::cmp_ModelBatchRenderer>(e);
		if (!c) c = w.Emplace<ECS::cmp_ModelBatchRenderer>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_ModelBatchRenderer(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_ModelBatchRenderer,
		HRGen_cmp_ModelBatchRenderer::kCategory,
		HRGen_cmp_ModelBatchRenderer::kOrder,
		&HRGen_cmp_ModelBatchRenderer::Has,
		&HRGen_cmp_ModelBatchRenderer::Add,
		&HRGen_cmp_ModelBatchRenderer::Remove,
		&HRGen_cmp_ModelBatchRenderer::Draw);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_ModelBatchRenderer::kTypeKey,
		HRGen_cmp_ModelBatchRenderer::kOrder,
		ownerId,
		&HRGen_cmp_ModelBatchRenderer::Has,
		&HRGen_cmp_ModelBatchRenderer::Add,
		&HRGen_cmp_ModelBatchRenderer::SaveMain,
		&HRGen_cmp_ModelBatchRenderer::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_ModelBatchRenderer::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_ModelBatchRenderer::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
