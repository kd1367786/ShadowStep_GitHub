#include "Pch.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Render/SharedPom/SharedPomEditor.h"

#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Core/Logger.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Scr/Common/Ui/ImGuiScopedTab.h"

// ---- ヘッダーから移動したInspector補助処理 ----

bool ECS::cmp_ModelRenderer::DrawTextureRegionPicker(const char* id, const Texture* texture, DirectX::XMFLOAT2& minUv, DirectX::XMFLOAT2& maxUv)
{
	if (!TextureIsPreviewable(texture))
	{
		ImGui::TextDisabled("プレビュー画像がまだ読み込まれていません。先にテクスチャを選択または再読込してください。");
		return false;
	}

	uint32_t texW = 0;
	uint32_t texH = 0;
	texture->GetSize(texW, texH);
	if (texW == 0 || texH == 0)
	{
		texW = 256;
		texH = 256;
	}

	const float availableW = std::max(160.0f, ImGui::GetContentRegionAvail().x);
	const float maxPreviewW = std::min(availableW, 520.0f);
	const float maxPreviewH = 360.0f;
	const float scale = std::min(maxPreviewW / static_cast<float>(texW), maxPreviewH / static_cast<float>(texH));
	const ImVec2 imageSize(std::max(96.0f, static_cast<float>(texW) * scale), std::max(96.0f, static_cast<float>(texH) * scale));

	NormalizeTextureUvRegion(minUv, maxUv);

	const ImVec2 imageMin = ImGui::GetCursorScreenPos();
	const ImVec2 imageMax(imageMin.x + imageSize.x, imageMin.y + imageSize.y);
	ImGui::InvisibleButton(id, imageSize);
	ImDrawList* drawList = ImGui::GetWindowDrawList();
	drawList->AddImage((ImTextureID)texture->GetSrvGpuHandle().ptr, imageMin, imageMax, ImVec2(0, 0), ImVec2(1, 1));

	const auto uvToScreen = [&](const DirectX::XMFLOAT2& uv)
	{
		return ImVec2(imageMin.x + uv.x * imageSize.x, imageMin.y + uv.y * imageSize.y);
	};
	const auto screenToUv = [&](const ImVec2& p)
	{
		const float u = (p.x - imageMin.x) / std::max(imageSize.x, 1.0f);
		const float v = (p.y - imageMin.y) / std::max(imageSize.y, 1.0f);
		return DirectX::XMFLOAT2(std::clamp(u, 0.0f, 1.0f), std::clamp(v, 0.0f, 1.0f));
	};

	ImVec2 rectMin = uvToScreen(minUv);
	ImVec2 rectMax = uvToScreen(maxUv);
	if (rectMax.x < rectMin.x) std::swap(rectMax.x, rectMin.x);
	if (rectMax.y < rectMin.y) std::swap(rectMax.y, rectMin.y);
	const ImVec2 corners[4] = { rectMin, ImVec2(rectMax.x, rectMin.y), ImVec2(rectMin.x, rectMax.y), rectMax };
	DrawRegionPickerOverlay(drawList, imageMin, imageMax, rectMin, rectMax, corners);

	// ドラッグ中の状態 (同時に操作できるのは1つだけ)。
	static ImGuiID s_activeDragId = 0;
	static RegionDragMode s_dragMode = RegionDragMode::None;
	static DirectX::XMFLOAT2 s_dragStartMouseUv{ 0.0f, 0.0f };
	static DirectX::XMFLOAT2 s_dragStartMinUv{ 0.0f, 0.0f };
	static DirectX::XMFLOAT2 s_dragStartMaxUv{ 1.0f, 1.0f };

	const ImGuiID widgetId = ImGui::GetItemID();
	if (ImGui::IsItemActivated())
	{
		const ImVec2 mouse = ImGui::GetIO().MousePos;
		s_dragMode = PickRegionDragMode(mouse, corners, rectMin, rectMax);
		s_activeDragId = widgetId;
		s_dragStartMouseUv = screenToUv(mouse);
		s_dragStartMinUv = minUv;
		s_dragStartMaxUv = maxUv;
	}
	if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) && s_activeDragId == widgetId)
	{
		s_activeDragId = 0;
		s_dragMode = RegionDragMode::None;
	}

	bool changed = false;
	if (ImGui::IsItemActive() && s_activeDragId == widgetId && s_dragMode != RegionDragMode::None)
	{
		DirectX::XMFLOAT2 newMin = minUv;
		DirectX::XMFLOAT2 newMax = maxUv;
		ApplyRegionDrag(s_dragMode, screenToUv(ImGui::GetIO().MousePos), s_dragStartMouseUv, s_dragStartMinUv, s_dragStartMaxUv, newMin, newMax);
		NormalizeTextureUvRegion(newMin, newMax);
		if (std::fabs(newMin.x - minUv.x) > 0.0001f || std::fabs(newMin.y - minUv.y) > 0.0001f ||
			std::fabs(newMax.x - maxUv.x) > 0.0001f || std::fabs(newMax.y - maxUv.y) > 0.0001f)
		{
			minUv = newMin;
			maxUv = newMax;
			changed = true;
		}
	}

	ImGui::TextDisabled("画像上でドラッグ: 新規選択 / 内側ドラッグ: 移動 / 角ドラッグ: リサイズ");
	ImGui::Text("UV最小 %.3f, %.3f  最大 %.3f, %.3f", minUv.x, minUv.y, maxUv.x, maxUv.y);
	return changed;
}


namespace
{
	using ECS::EditorUi::ScopedTabBar;
	using ECS::EditorUi::ScopedTabItem;

	// Scene内で同じpartOverrides JSONが多数のEntityに複製されている場合、
	// nlohmann::jsonの数十フィールド解析をEntityごとに繰り返さない。
	// 各componentはEditorで個別変更されるため最終vectorはcopyするが、JSON変換は1回だけ。
	std::mutex g_scenePartOverrideCacheMutex;
	std::unordered_map<std::string, std::shared_ptr<const std::vector<ECS::cmp_ModelRenderer::PartMaterialOverride>>> g_scenePartOverrideCache;

	std::uint64_t AppendVariantHash(std::uint64_t hash, const void* data, size_t size)
	{
		const auto* bytes = static_cast<const std::uint8_t*>(data);
		for (size_t i = 0; i < size; ++i)
		{
			hash ^= static_cast<std::uint64_t>(bytes[i]);
			hash *= 1099511628211ull;
		}
		return hash;
	}

	void HashVariantJson(const Json& value, std::uint64_t& h1, std::uint64_t& h2)
	{
		const std::uint8_t type = static_cast<std::uint8_t>(value.type());
		h1 = AppendVariantHash(h1, &type, sizeof(type));
		h2 = AppendVariantHash(h2, &type, sizeof(type));
		if (value.is_null()) return;
		if (value.is_boolean())
		{
			const std::uint8_t v = value.get<bool>() ? 1u : 0u;
			h1 = AppendVariantHash(h1, &v, sizeof(v));
			h2 = AppendVariantHash(h2, &v, sizeof(v));
			return;
		}
		if (value.is_number_integer())
		{
			const std::int64_t v = value.get<std::int64_t>();
			h1 = AppendVariantHash(h1, &v, sizeof(v));
			h2 = AppendVariantHash(h2, &v, sizeof(v));
			return;
		}
		if (value.is_number_unsigned())
		{
			const std::uint64_t v = value.get<std::uint64_t>();
			h1 = AppendVariantHash(h1, &v, sizeof(v));
			h2 = AppendVariantHash(h2, &v, sizeof(v));
			return;
		}
		if (value.is_number_float())
		{
			const double v = value.get<double>();
			h1 = AppendVariantHash(h1, &v, sizeof(v));
			h2 = AppendVariantHash(h2, &v, sizeof(v));
			return;
		}
		if (value.is_string())
		{
			const std::string& text = value.get_ref<const std::string&>();
			const std::uint64_t n = static_cast<std::uint64_t>(text.size());
			h1 = AppendVariantHash(h1, &n, sizeof(n));
			h2 = AppendVariantHash(h2, &n, sizeof(n));
			if (!text.empty())
			{
				h1 = AppendVariantHash(h1, text.data(), text.size());
				h2 = AppendVariantHash(h2, text.data(), text.size());
			}
			return;
		}
		if (value.is_array())
		{
			const std::uint64_t n = static_cast<std::uint64_t>(value.size());
			h1 = AppendVariantHash(h1, &n, sizeof(n));
			h2 = AppendVariantHash(h2, &n, sizeof(n));
			for (const Json& child : value) HashVariantJson(child, h1, h2);
			return;
		}
		if (value.is_object())
		{
			const std::uint64_t n = static_cast<std::uint64_t>(value.size());
			h1 = AppendVariantHash(h1, &n, sizeof(n));
			h2 = AppendVariantHash(h2, &n, sizeof(n));
			for (auto it = value.begin(); it != value.end(); ++it)
			{
				const std::string& key = it.key();
				const std::uint64_t keySize = static_cast<std::uint64_t>(key.size());
				h1 = AppendVariantHash(h1, &keySize, sizeof(keySize));
				h2 = AppendVariantHash(h2, &keySize, sizeof(keySize));
				h1 = AppendVariantHash(h1, key.data(), key.size());
				h2 = AppendVariantHash(h2, key.data(), key.size());
				HashVariantJson(it.value(), h1, h2);
			}
		}
	}

	std::string MakeVariantJsonSignature(const Json& value)
	{
		// dump()で巨大なJSON文字列をEntityごとに生成すると、同じMaterialを大量配置したSceneほど
		// allocation/copyが増える。独立seedの128-bit署名ならcache keyを固定長にできる。
		std::uint64_t h1 = 1469598103934665603ull;
		std::uint64_t h2 = 1099511628211ull ^ 0x9E3779B97F4A7C15ull;
		HashVariantJson(value, h1, h2);
		char text[40]{};
		std::snprintf(text, sizeof(text), "%016llx%016llx",
			static_cast<unsigned long long>(h1),
			static_cast<unsigned long long>(h2));
		return std::string(text);
	}


}

namespace HRGen_cmp_ModelRenderer
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_ModelRenderer);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr const char* kLegacyTypeKey = "ModelRendererComponent";
	static constexpr int kOrder = 300;
	static constexpr ECS::Editor::ComponentCategory kCategory =
		ECS::Editor::ComponentCategory::Render;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_ModelRenderer>(e);
	}

	static void Reserve(ECS::World& w, size_t entityCapacity, size_t denseCount)
	{
		w.ReserveStorage<ECS::cmp_ModelRenderer>(entityCapacity, denseCount);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e))
		{
			w.Emplace<ECS::TransformComponent>(e);
		}

		if (!w.Has<ECS::cmp_ModelRenderer>(e))
		{
			w.Emplace<ECS::cmp_ModelRenderer>(e);
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<ECS::cmp_ModelRenderer>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_ModelRenderer>(e))
		{
			c->SetEditorContext(&w, e);
			c->ExposeToEditor();
			c->ClearEditorContext();
		}
	}

	static bool SaveMain(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_ModelRenderer>(e);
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
		auto* c = w.Get<ECS::cmp_ModelRenderer>(e);
		if (!c) c = w.Emplace<ECS::cmp_ModelRenderer>(e);
		if (c) c->LoadData(in);
	}
}


namespace HRGen_cmp_ModelRendererNodeGraph
{
	static constexpr int kMaxAnimationLabelLength = 96;

	static ECS::cmp_ModelRenderer* FindRenderer(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.world || !context.entity.IsValid()) return nullptr;
		return context.world->Get<ECS::cmp_ModelRenderer>(context.entity);
	}

	static std::string ResolveCueName(const Debug::NodeGraph::NodeGraphNode& node)
	{
		if (!node.motionCueName.empty()) return node.motionCueName;
		// 旧保存データ互換。以前のMotionノードはmotionNameへ直接アニメーション名を保存していた。
		return node.motionName;
	}

	static std::string BuildAnimationLabel(const ModelData::AnimationClip& clip, int index)
	{
		std::string label = clip.name.empty()
			? ("Animation " + std::to_string(index))
			: clip.name;
		if (label.size() > kMaxAnimationLabelLength)
		{
			label.resize(kMaxAnimationLabelLength - 3);
			label += "...";
		}
		return label;
	}

	static int ResolveMotionIndex(ECS::cmp_ModelRenderer& renderer, const Debug::NodeGraph::NodeGraphNode& node)
	{
		auto data = renderer.GetModelDataShared();
		if (!data) return -1;

		const auto& animations = data->GetAnimations();
		if (node.motionIndex >= 0 && node.motionIndex < static_cast<int>(animations.size()))
		{
			return node.motionIndex;
		}

		if (!node.motionName.empty())
		{
			for (int i = 0; i < static_cast<int>(animations.size()); ++i)
			{
				if (animations[static_cast<size_t>(i)].name == node.motionName)
				{
					return i;
				}
			}
		}

		return -1;
	}

	static void ConfigurePlayCue(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Play Motion Cue";
		node.motionCueName.clear();
		node.motionName.clear();
		node.motionIndex = -1;
		node.motionLoop = true;
		node.motionRestart = true;
		node.motionStartTime = 0.0f;
		node.motionSpeed = 1.0f;
		node.cooldownSeconds = 0.0f;
	}

	static void ConfigureStopCue(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Stop Motion Cue";
		node.motionCueName.clear();
		node.motionName.clear();
		node.motionIndex = -1;
		node.cooldownSeconds = 0.0f;
	}

	static void ConfigureStopAllCues(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Stop All Motion Cues";
		node.motionCueName.clear();
		node.motionName.clear();
		node.motionIndex = -1;
		node.cooldownSeconds = 0.0f;
	}

	static void ConfigureSetMotionSpeed(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Set Motion Speed";
		node.motionSpeed = 1.0f;
		node.cooldownSeconds = 0.0f;
	}

	static bool DrawCueCombo(ECS::cmp_ModelRenderer& renderer, Debug::NodeGraph::NodeGraphNode& node)
	{
		const std::string preview = ResolveCueName(node).empty() ? std::string("未設定") : ResolveCueName(node);
		bool changed = false;

		if (renderer.motionCues.empty())
		{
			ImGui::TextDisabled("cmp_ModelRendererにMotion Cueがありません。");
			return false;
		}

		if (ImGui::BeginCombo("Cue選択", preview.c_str()))
		{
			for (const auto& cue : renderer.motionCues)
			{
				if (cue.name.empty()) continue;
				const bool selected = (ResolveCueName(node) == cue.name);
				std::string label = cue.name;
				if (!cue.enabled) label += "  [無効]";
				if (ImGui::Selectable(label.c_str(), selected))
				{
					node.motionCueName = cue.name;
					node.motionName.clear();
					changed = true;
				}
				if (selected) ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}

		return changed;
	}

	static void DrawSelectedCueSummary(ECS::cmp_ModelRenderer& renderer, Debug::NodeGraph::NodeGraphNode& node)
	{
		const std::string cueName = ResolveCueName(node);
		if (cueName.empty())
		{
			ImGui::TextDisabled("Cueが未選択です。先にCueを選ぶか、Cue名を入力してください。");
			return;
		}

		ECS::cmp_ModelRenderer::MotionCue* cue = renderer.FindMotionCue(cueName);
		if (!cue)
		{
			ImGui::TextWrapped("選択中のCueはcmp_ModelRendererに存在しません。");
			if (ImGui::Button("このCueをcmp_ModelRendererに作成"))
			{
				renderer.EnsureMotionCue(cueName);
			}
			return;
		}

		ImGui::SeparatorText("選択モーション Cue###選択Motion Cue");
		const int animationIndex = renderer.ResolveMotionCueAnimationIndex(*cue);
		std::string motionLabel = "未設定";
		if (auto data = renderer.GetModelDataShared())
		{
			const auto& animations = data->GetAnimations();
			if (animationIndex >= 0 && animationIndex < static_cast<int>(animations.size()))
			{
				motionLabel = BuildAnimationLabel(animations[static_cast<size_t>(animationIndex)], animationIndex);
			}
		}

		ImGui::Text("モーション: %s", motionLabel.c_str());
		ImGui::Text("ループ: %s / 再開: %s / 速度: %.2f / ブレンド: %.2f / クールダウン: %.2f",
			cue->loop ? "On" : "Off",
			cue->restart ? "On" : "Off",
			cue->speed,
			cue->blendSeconds,
			cue->cooldownSeconds);

		if (animationIndex < 0)
		{
			ImGui::TextDisabled("このCueのMotionが現在のモデルに存在しません。cmp_ModelRenderer側で再設定してください。");
		}
		else if (ImGui::SmallButton("このCueをテスト再生"))
		{
			cue->requestPlay = true;
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("このCueを停止"))
		{
			cue->requestStop = true;
		}
	}

	static void DrawCueInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;

		ImGui::TextWrapped("同じECSオブジェクトのcmp_ModelRendererにあるMotion Cueを選んで呼びます。対象Motion、Loop、Restart、Speed、Blendはcmp_ModelRenderer側で管理します。");

		if (!context.world || !context.entity.IsValid())
		{
			ImGui::TextUnformatted("ECSオブジェクトが選択されていません。");
			ImGui::InputText("Cue名", &node.motionCueName);
			ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
			return;
		}

		ECS::cmp_ModelRenderer* renderer = FindRenderer(context);
		if (!renderer)
		{
			ImGui::TextWrapped("このECSオブジェクトにはcmp_ModelRendererがありません。");
			ImGui::TextUnformatted("ECS Object Tree側でcmp_ModelRendererを追加してから、NodeGraphの「登録関数 > Motion」から作成してください。");
			return;
		}

		if (renderer->motionCues.empty())
		{
			ImGui::TextDisabled("cmp_ModelRendererにMotion Cueがありません。");
			if (ImGui::Button("+ NewMotionCueを作成"))
			{
				auto& cue = renderer->AddMotionCue("NewMotionCue");
				node.motionCueName = cue.name;
				node.motionName.clear();
				node.title = (node.functionKey == "Motion.StopCue" ? "Stop " : "Play ") + node.motionCueName;
			}
		}

		const bool changedByCombo = DrawCueCombo(*renderer, node);
		ImGui::InputText("Cue名", &node.motionCueName);

		if (changedByCombo)
		{
			if (node.functionKey == "Motion.StopCue") node.title = "Stop " + node.motionCueName;
			else node.title = "Play " + node.motionCueName;
		}

		ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");

		if (node.functionKey == "Motion.PlayCue")
		{
			const char* timingNames[] = { "すぐ実行", "モーション開始時", "モーション終了時" };
			int timing = std::clamp(node.motionOutputTiming, 0, 2);
			if (ImGui::Combo("OUTタイミング", &timing, timingNames, IM_ARRAYSIZE(timingNames)))
			{
				node.motionOutputTiming = timing;
			}
			if (node.motionOutputTiming == 2)
			{
				ImGui::TextDisabled("Loop ONのCueは終了しないため、終了OUTは基本的にLoop OFFで使ってください。");
			}
		}

		if (!node.motionCueName.empty() && !renderer->FindMotionCue(node.motionCueName))
		{
			if (ImGui::Button("入力したCue名で新規作成"))
			{
				renderer->EnsureMotionCue(node.motionCueName);
			}
		}

		DrawSelectedCueSummary(*renderer, node);
	}

	static void DrawStopAllInspector(Debug::NodeGraph::FunctionContext& context)
	{
		ImGui::TextWrapped("同じECSオブジェクトのcmp_ModelRendererが管理しているモーションを停止します。");
		if (context.world && context.entity.IsValid() && !FindRenderer(context))
		{
			ImGui::TextWrapped("このECSオブジェクトにはcmp_ModelRendererがありません。");
			ImGui::TextUnformatted("ECS Object Tree側でcmp_ModelRendererを追加してから使ってください。");
		}
		if (context.node)
		{
			ImGui::DragFloat("ノード側クールダウン", &context.node->cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
		}
	}

	static void DrawSetSpeedInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		ImGui::TextWrapped("現在再生中のモーション速度だけを変更します。0で一時停止、1で通常速度です。");
		ImGui::DragFloat("速度###Speed", &context.node->motionSpeed, 0.01f, 0.0f, 8.0f, "%.2f x");
		ImGui::DragFloat("ノード側クールダウン", &context.node->cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
	}

	static void ExecutePlayCue(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;

		auto* renderer = FindRenderer(context);
		if (!renderer)
		{
			Debug::Logger::Instance().Info("NodeGraph", "Play Motion Cue failed: cmp_ModelRenderer is missing.");
			return;
		}

		const std::string cueName = ResolveCueName(*context.node);
		if (auto* cue = renderer->FindMotionCue(cueName))
		{
			cue->requestPlay = true;
			return;
		}

		// 旧ノード互換: Motion Cueが無い場合だけ、旧形式の直接Animation指定で再生する。
		const int motionIndex = ResolveMotionIndex(*renderer, *context.node);
		if (motionIndex < 0)
		{
			Debug::Logger::Instance().Info("NodeGraph", "Play Motion Cue failed: Cue is not selected or missing.");
			return;
		}

		auto work = renderer->EnsureModelWorkInstance();
		if (!work)
		{
			Debug::Logger::Instance().Info("NodeGraph", "Play Motion Cue failed: ModelWork could not be created.");
			return;
		}

		const float speed = (std::clamp)(context.node->motionSpeed, 0.0f, 8.0f);
		const float blend = (std::clamp)(renderer->m_editorMotionBlendSeconds, 0.0f, 2.0f);

		if (context.node->motionRestart || work->GetCurrentAnimationIndex() != motionIndex)
		{
			work->PlayAnimationCrossFade(motionIndex, context.node->motionLoop, context.node->motionStartTime, blend);
			work->SetAnimationSpeed(speed);
		}
		else
		{
			work->SetAnimationSpeed(speed);
			work->SetAnimationLoop(context.node->motionLoop);
		}

		renderer->m_editorSelectedAnimationIndex = motionIndex;
		renderer->m_editorAnimationLoop = context.node->motionLoop;
		// 旧形式の直接再生も、自動Idle/Walk/Runに即座に上書きされないようにする。
		renderer->BeginAutoMotionOverride(motionIndex, context.node->motionLoop, true);
	}

	static void ExecuteStopCue(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;

		auto* renderer = FindRenderer(context);
		if (!renderer)
		{
			Debug::Logger::Instance().Info("NodeGraph", "Stop Motion Cue failed: cmp_ModelRenderer is missing.");
			return;
		}

		const std::string cueName = ResolveCueName(*context.node);
		if (cueName.empty())
		{
			Debug::Logger::Instance().Info("NodeGraph", "Stop Motion Cue failed: Cue is not selected.");
			return;
		}

		if (!renderer->FindMotionCue(cueName))
		{
			Debug::Logger::Instance().Info("NodeGraph", "Stop Motion Cue failed: Cue is missing: %s", cueName.c_str());
			return;
		}

		renderer->RequestStopMotionCue(cueName);
	}

	static void ExecuteStopAllCues(Debug::NodeGraph::FunctionContext& context)
	{
		auto* renderer = FindRenderer(context);
		if (!renderer)
		{
			Debug::Logger::Instance().Info("NodeGraph", "Stop All Motion Cues failed: cmp_ModelRenderer is missing.");
			return;
		}
		renderer->RequestStopAllMotions();
	}

	static void ExecuteSetMotionSpeed(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;

		auto* renderer = FindRenderer(context);
		if (!renderer)
		{
			Debug::Logger::Instance().Info("NodeGraph", "Set Motion Speed failed: cmp_ModelRenderer is missing.");
			return;
		}

		auto work = renderer->GetModelWorkShared();
		if (!work)
		{
			Debug::Logger::Instance().Info("NodeGraph", "Set Motion Speed ignored: ModelWork is not active.");
			return;
		}
		work->SetAnimationSpeed(context.node->motionSpeed);
	}

	static void RegisterNodeGraphFunctions(uint64_t ownerId, HotReload::HostContext& host)
	{
		auto& registry = Debug::NodeGraph::NodeGraphFunctionRegistry::Instance();

		registry.RegisterRaw(
			"Motion.PlayCue",
			"Play Motion Cue",
			"Motion",
			"cmp_ModelRendererのMotion Cue名を指定してglTF/glbアニメーションを再生します。NodeGraphはMotion設定を持ちません。",
			10,
			ownerId,
			&ConfigurePlayCue,
			&DrawCueInspector,
			&ExecutePlayCue,
			nullptr,
			HRGen_cmp_ModelRenderer::kTypeKey);

		registry.RegisterRaw(
			"Motion.StopCue",
			"Stop Motion Cue",
			"Motion",
			"cmp_ModelRendererの指定Motion Cueを停止します。",
			20,
			ownerId,
			&ConfigureStopCue,
			&DrawCueInspector,
			&ExecuteStopCue,
			nullptr,
			HRGen_cmp_ModelRenderer::kTypeKey);

		registry.RegisterRaw(
			"Motion.StopAllCues",
			"Stop All Motion Cues",
			"Motion",
			"cmp_ModelRendererで再生中のモーションを停止します。",
			30,
			ownerId,
			&ConfigureStopAllCues,
			&DrawStopAllInspector,
			&ExecuteStopAllCues,
			nullptr,
			HRGen_cmp_ModelRenderer::kTypeKey);

		registry.RegisterRaw(
			"Motion.SetSpeed",
			"Set Motion Speed",
			"Motion",
			"再生中モーションの速度だけを変更します。0で一時停止できます。",
			40,
			ownerId,
			&ConfigureSetMotionSpeed,
			&DrawSetSpeedInspector,
			&ExecuteSetMotionSpeed,
			nullptr,
			HRGen_cmp_ModelRenderer::kTypeKey);

		if (host.Log)
		{
			host.Log("Registered cmp_ModelRenderer NodeGraph motion nodes.");
		}
	}
}


void Register_cmp_ModelRenderer(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_ModelRenderer,
		HRGen_cmp_ModelRenderer::kCategory,
		HRGen_cmp_ModelRenderer::kOrder,
		&HRGen_cmp_ModelRenderer::Has,
		&HRGen_cmp_ModelRenderer::Add,
		&HRGen_cmp_ModelRenderer::Remove,
		&HRGen_cmp_ModelRenderer::Draw);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_ModelRenderer::kTypeKey,
		HRGen_cmp_ModelRenderer::kOrder,
		ownerId,
		&HRGen_cmp_ModelRenderer::Has,
		&HRGen_cmp_ModelRenderer::Add,
		&HRGen_cmp_ModelRenderer::SaveMain,
		&HRGen_cmp_ModelRenderer::Load,
		nullptr,
		&HRGen_cmp_ModelRenderer::Reserve);

	// 古い保存シーンが以前の EngineCore キーでも読み込めるようにする。
	// ただしこの別名は保存しないため、JSON内でコンポーネントが重複しない。
	factory.RegisterRawOwned(
		HRGen_cmp_ModelRenderer::kLegacyTypeKey,
		HRGen_cmp_ModelRenderer::kOrder + 10000,
		ownerId,
		&HRGen_cmp_ModelRenderer::Has,
		&HRGen_cmp_ModelRenderer::Add,
		&HRGen_cmp_ModelRenderer::SaveAlias,
		&HRGen_cmp_ModelRenderer::Load,
		nullptr,
		&HRGen_cmp_ModelRenderer::Reserve);

	HRGen_cmp_ModelRendererNodeGraph::RegisterNodeGraphFunctions(ownerId, host);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_ModelRenderer::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_ModelRenderer::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}

// cmp_ModelRenderer のシリアライズ/エディタUIの実装本体。
// ヘッダのインライン肥大化を避けるため、宣言はヘッダ・定義はここに置く。
namespace ECS
{
	void cmp_ModelRenderer::SaveData(Json& json) const
		{
			json["enabled"] = enabled;
			json["path"] = path;
			json["color"] = Json::array({ color.x, color.y, color.z, color.w });

			Json ambientVisual;
			ambientVisual["enabled"] = ambientVisualEnabled;
			ambientVisual["floatEnabled"] = ambientFloatEnabled;
			ambientVisual["floatAmplitude"] = Json::array({ ambientFloatAmplitude.x, ambientFloatAmplitude.y, ambientFloatAmplitude.z });
			ambientVisual["floatFrequencyHz"] = ambientFloatFrequencyHz;
			ambientVisual["floatPhaseRadians"] = ambientFloatPhaseRadians;
			json["ambientVisual"] = ambientVisual;

			json["drawPhase"] = static_cast<std::uint32_t>(drawPhase);
			json["receiveShadow"] = receiveShadow;
			json["suppressShadowOutline"] = suppressShadowOutline;
			json["enableModelLod"] = enableModelLod;
			json["forcedLod"] = forcedLod;
			json["lod1Distance"] = lod1Distance;
			json["lod2Distance"] = lod2Distance;
			json["lodHysteresis"] = lodHysteresis;
			json["enableMeshletHierarchyLod"] = enableMeshletHierarchyLod;
			json["forcedMeshletLod"] = forcedMeshletLod;
			json["meshletLod1Distance"] = meshletLod1Distance;
			json["meshletLod2Distance"] = meshletLod2Distance;
			json["meshletLodHysteresis"] = meshletLodHysteresis;
			json["shadowLodBias"] = shadowLodBias;
			json["enableLodDebugTint"] = enableLodDebugTint;
			json["lod1Path"] = lod1Path;
			json["lod2Path"] = lod2Path;
			json["editorSelectedAnimationIndex"] = m_editorSelectedAnimationIndex;
			json["editorAnimationLoop"] = m_editorAnimationLoop;
			json["editorAutoPlayOnSelect"] = m_editorAutoPlayOnSelect;
			json["editorMotionBlendSeconds"] = m_editorMotionBlendSeconds;

			json["animationSourcePath"] = animationSourcePath;
			json["animationSourceReplaceExisting"] = animationSourceReplaceExisting;
			json["animationSourceIncludeTranslation"] = animationSourceIncludeTranslation;
			json["animationSourceIncludeScale"] = animationSourceIncludeScale;
			json["animationSourceKeepRootMotion"] = animationSourceKeepRootMotion;
			json["animationSourceSimplifyNames"] = animationSourceSimplifyNames;
			json["animationSourceAutoTranslationScale"] = animationSourceAutoTranslationScale;
			json["animationSourceTranslationScale"] = animationSourceTranslationScale;

			Json autoMotion;
			autoMotion["enabled"] = autoMotionEnabled;
			autoMotion["walkThreshold"] = autoMotionWalkThreshold;
			autoMotion["runThreshold"] = autoMotionRunThreshold;
			autoMotion["jumpThreshold"] = autoMotionJumpThreshold;
			autoMotion["fallThreshold"] = autoMotionFallThreshold;
			autoMotion["landThreshold"] = autoMotionLandThreshold;
			autoMotion["velocitySmoothing"] = autoMotionVelocitySmoothing;
			auto saveAutoSlot = [](const AutoMotionSlot& slot)
			{
				Json item;
				item["motionName"] = slot.motionName;
				item["motionIndex"] = slot.motionIndex;
				item["loop"] = slot.loop;
				item["speed"] = slot.speed;
				item["blendSeconds"] = slot.blendSeconds;
				return item;
			};
			autoMotion["idle"] = saveAutoSlot(autoMotionIdle);
			autoMotion["walk"] = saveAutoSlot(autoMotionWalk);
			autoMotion["run"] = saveAutoSlot(autoMotionRun);
			autoMotion["jump"] = saveAutoSlot(autoMotionJump);
			autoMotion["fall"] = saveAutoSlot(autoMotionFall);
			autoMotion["land"] = saveAutoSlot(autoMotionLand);
			json["autoMotion"] = autoMotion;

			Json overrides = Json::array();
			for (const auto& ov : m_partOverrides)
			{
				Json item;
				item["baseColorTexturePath"] = ov.baseColorTexturePath;
				item["normalTexturePath"] = ov.normalTexturePath;
				item["heightTexturePath"] = ov.heightTexturePath;
				item["overrideMaterialSettings"] = HasAnyMaterialSettingOverride(ov);
				item["overrideSurfaceSettings"] = ov.overrideSurfaceSettings || ov.overrideMaterialSettings;
				item["overridePomSettings"] = ov.overridePomSettings || ov.overrideMaterialSettings;
				item["overrideDetailUvSettings"] = ov.overrideDetailUvSettings || ov.overrideMaterialSettings;
				item["overrideTextureRegionSettings"] = ov.overrideTextureRegionSettings || ov.overrideMaterialSettings;
				item["textureUvMin"] = Json::array({ ov.textureUvMin.x, ov.textureUvMin.y });
				item["textureUvMax"] = Json::array({ ov.textureUvMax.x, ov.textureUvMax.y });
				item["textureUvRotationDegrees"] = ov.textureUvRotationDegrees;
				item["textureFlipX"] = ov.textureFlipX;
				item["textureFlipY"] = ov.textureFlipY;
				item["textureRepeatEnabled"] = ov.textureRepeatEnabled;
				item["textureRepeatX"] = ov.textureRepeatX;
				item["textureRepeatY"] = ov.textureRepeatY;
				item["baseTextureBrightness"] = ov.baseTextureBrightness;
				item["forceWhiteBaseColor"] = ov.forceWhiteBaseColor;
				item["baseColorFactor"] = Json::array({ ov.baseColorFactor.x, ov.baseColorFactor.y, ov.baseColorFactor.z, ov.baseColorFactor.w });
				item["metallic"] = ov.metallic;
				item["roughness"] = ov.roughness;
				item["ior"] = ov.ior;
				item["specularStrength"] = ov.specularStrength;
				item["aoStrength"] = ov.aoStrength;
				item["clearcoat"] = ov.clearcoat;
				item["transmission"] = ov.transmission;
				item["emissiveColor"] = Json::array({ ov.emissiveColor.x, ov.emissiveColor.y, ov.emissiveColor.z });
				item["emissiveIntensity"] = ov.emissiveIntensity;
				item["shadingModel"] = ov.shadingModel;
				item["transparent"] = ov.transparent;
				item["axisFadeMode"] = ov.axisFadeMode;
				item["axisFadeStart"] = ov.axisFadeStart;
				item["axisFadeEnd"] = ov.axisFadeEnd;
				item["axisFadeCurve"] = ov.axisFadeCurve;
				item["axisFadeMinAlpha"] = ov.axisFadeMinAlpha;
				item["enablePOM"] = ov.enablePOM;
				item["pomHeightScale"] = ov.pomHeightScale;
				item["pomMinLayers"] = ov.pomMinLayers;
				item["pomMaxLayers"] = ov.pomMaxLayers;
				item["pomMaxTexCoordOffset"] = ov.pomMaxTexCoordOffset;
				item["normalStrength"] = ov.normalStrength;
				item["detailUvMapMode"] = ov.detailUvMapMode;
				item["detailUvClampToEdge"] = ov.detailUvClampToEdge;
				item["detailUvScale"] = Json::array({ ov.detailUvScale.x, ov.detailUvScale.y });
				item["detailUvOffset"] = Json::array({ ov.detailUvOffset.x, ov.detailUvOffset.y });
				item["detailUvScrollSpeed"] = Json::array({ ov.detailUvScrollSpeed.x, ov.detailUvScrollSpeed.y });
				overrides.push_back(item);
			}
			json["partOverrides"] = overrides;

			Json motionCueArray = Json::array();
			for (const auto& cue : motionCues)
			{
				Json item;
				item["name"] = cue.name;
				item["motionName"] = cue.motionName;
				item["motionIndex"] = cue.motionIndex;
				item["enabled"] = cue.enabled;
				item["loop"] = cue.loop;
				item["restart"] = cue.restart;
				item["startTime"] = cue.startTime;
				item["speed"] = cue.speed;
				item["blendSeconds"] = cue.blendSeconds;
				item["cooldownSeconds"] = cue.cooldownSeconds;
				item["blockAutoMotion"] = cue.blockAutoMotion;
				item["returnToAutoMotion"] = cue.returnToAutoMotion;
				motionCueArray.push_back(item);
			}
			json["motionCues"] = motionCueArray;
		}

	namespace
	{
		// json[key] が n 要素以上の配列なら、先頭 n 個を out へ読む。
		template <size_t N>
		bool ReadJsonFloats(const Json& json, const char* key, float* out)
		{
			auto it = json.find(key);
			if (it == json.end() || !it->is_array() || it->size() < N) return false;
			for (size_t i = 0; i < N; ++i) out[i] = (*it)[i].get<float>();
			return true;
		}
		bool ReadJsonFloat2(const Json& json, const char* key, DirectX::XMFLOAT2& out) { return ReadJsonFloats<2>(json, key, &out.x); }
		bool ReadJsonFloat3(const Json& json, const char* key, DirectX::XMFLOAT3& out) { return ReadJsonFloats<3>(json, key, &out.x); }
		bool ReadJsonFloat4(const Json& json, const char* key, DirectX::XMFLOAT4& out) { return ReadJsonFloats<4>(json, key, &out.x); }

		cmp_ModelRenderer::PartMaterialOverride LoadPartMaterialOverride(const Json& item)
		{
			cmp_ModelRenderer::PartMaterialOverride ov;
			ov.baseColorTexturePath = cmp_ModelRenderer::NormalizeSlashes(item.value("baseColorTexturePath", std::string{}));
			ov.normalTexturePath = cmp_ModelRenderer::NormalizeSlashes(item.value("normalTexturePath", std::string{}));
			ov.heightTexturePath = cmp_ModelRenderer::NormalizeSlashes(item.value("heightTexturePath", std::string{}));
			// 旧データの overrideMaterialSettings は、分割後の各 override フラグの既定値として使う。
			const bool legacyMaterialOverride = item.value("overrideMaterialSettings", false);
			ov.overrideMaterialSettings = false;
			ov.overrideSurfaceSettings = item.value("overrideSurfaceSettings", legacyMaterialOverride);
			ov.overridePomSettings = item.value("overridePomSettings", legacyMaterialOverride);
			ov.overrideDetailUvSettings = item.value("overrideDetailUvSettings", legacyMaterialOverride);
			ov.overrideTextureRegionSettings = item.value("overrideTextureRegionSettings", legacyMaterialOverride);

			ReadJsonFloat2(item, "textureUvMin", ov.textureUvMin);
			ReadJsonFloat2(item, "textureUvMax", ov.textureUvMax);
			cmp_ModelRenderer::NormalizeTextureUvRegion(ov.textureUvMin, ov.textureUvMax);
			ov.textureUvRotationDegrees = item.value("textureUvRotationDegrees", 0.0f);
			ov.textureFlipX = item.value("textureFlipX", false);
			ov.textureFlipY = item.value("textureFlipY", false);
			ov.textureRepeatEnabled = item.value("textureRepeatEnabled", false);
			ov.textureRepeatX = std::clamp(item.value("textureRepeatX", 1), 1, 128);
			ov.textureRepeatY = std::clamp(item.value("textureRepeatY", 1), 1, 128);
			ov.baseTextureBrightness = std::clamp(item.value("baseTextureBrightness", 1.0f), 0.0f, 16.0f);
			ov.forceWhiteBaseColor = item.value("forceWhiteBaseColor", false);

			ReadJsonFloat4(item, "baseColorFactor", ov.baseColorFactor);
			ov.metallic = item.value("metallic", 0.0f);
			ov.roughness = item.value("roughness", 1.0f);
			ov.ior = item.value("ior", 1.5f);
			ov.specularStrength = item.value("specularStrength", 1.0f);
			ov.aoStrength = item.value("aoStrength", 1.0f);
			ov.clearcoat = item.value("clearcoat", 0.0f);
			ov.transmission = item.value("transmission", 0.0f);
			ReadJsonFloat3(item, "emissiveColor", ov.emissiveColor);
			ov.emissiveIntensity = item.value("emissiveIntensity", 1.0f);
			ov.shadingModel = item.value("shadingModel", static_cast<int>(Material::ShadingModel::Inherit));
			ov.transparent = item.value("transparent", false);
			ov.axisFadeMode = item.value("axisFadeMode", 0);
			ov.axisFadeStart = item.value("axisFadeStart", 0.0f);
			ov.axisFadeEnd = item.value("axisFadeEnd", -1.0f);
			ov.axisFadeCurve = item.value("axisFadeCurve", 1.0f);
			ov.axisFadeMinAlpha = item.value("axisFadeMinAlpha", 0.0f);

			ov.enablePOM = item.value("enablePOM", false);
			ov.pomHeightScale = item.value("pomHeightScale", 0.015f);
			ov.pomMinLayers = item.value("pomMinLayers", 8.0f);
			ov.pomMaxLayers = item.value("pomMaxLayers", 24.0f);
			ov.pomMaxTexCoordOffset = item.value("pomMaxTexCoordOffset", 0.01f);
			ov.normalStrength = item.value("normalStrength", 1.0f);

			if (item.contains("detailUvMapMode")) ov.detailUvMapMode = item.value("detailUvMapMode", 0);
			else ov.detailUvMapMode = item.value("detailUvUseWorldSpace", false) ? 2 : 0;
			// 旧データでShared SheetがClamp保存されていても、画像端を引き延ばさず必ずタイル表示する。
			const bool sharedSheet = ov.detailUvMapMode >= 3 && ov.detailUvMapMode <= 5;
			ov.detailUvClampToEdge = !sharedSheet && item.value("detailUvClampToEdge", false);
			ReadJsonFloat2(item, "detailUvScale", ov.detailUvScale);
			ReadJsonFloat2(item, "detailUvOffset", ov.detailUvOffset);
			ReadJsonFloat2(item, "detailUvScrollSpeed", ov.detailUvScrollSpeed);
			return ov;
		}

		cmp_ModelRenderer::MotionCue LoadMotionCue(const Json& item)
		{
			cmp_ModelRenderer::MotionCue cue;
			cue.name = item.value("name", cue.name);
			cue.motionName = item.value("motionName", cue.motionName);
			cue.motionIndex = item.value("motionIndex", cue.motionIndex);
			cue.enabled = item.value("enabled", cue.enabled);
			cue.loop = item.value("loop", cue.loop);
			cue.restart = item.value("restart", cue.restart);
			cue.startTime = item.value("startTime", cue.startTime);
			cue.speed = item.value("speed", cue.speed);
			cue.blendSeconds = (std::clamp)(item.value("blendSeconds", cue.blendSeconds), 0.0f, 2.0f);
			cue.cooldownSeconds = item.value("cooldownSeconds", cue.cooldownSeconds);
			cue.blockAutoMotion = item.value("blockAutoMotion", cue.blockAutoMotion);
			cue.returnToAutoMotion = item.value("returnToAutoMotion", cue.returnToAutoMotion);
			return cue;
		}

		void LoadAutoMotionSlot(const Json& owner, const char* key, cmp_ModelRenderer::AutoMotionSlot& slot)
		{
			auto it = owner.find(key);
			if (it == owner.end() || !it->is_object()) return;
			const Json& item = *it;
			slot.motionName = item.value("motionName", slot.motionName);
			slot.motionIndex = item.value("motionIndex", slot.motionIndex);
			slot.loop = item.value("loop", slot.loop);
			slot.speed = std::clamp(item.value("speed", slot.speed), 0.0f, 8.0f);
			slot.blendSeconds = std::clamp(item.value("blendSeconds", slot.blendSeconds), 0.0f, 2.0f);
		}
	}

	void cmp_ModelRenderer::LoadData(const Json& json)
	{
		enabled = json.value("enabled", enabled);
		path = NormalizeSlashes(json.value("path", path));
		LoadAmbientVisualSettings(json);
		LoadLodSettings(json);
		LoadAnimationSettings(json);

		m_editorLastLoadFailed = false;
		m_editorLastTextureLoadFailed = false;
		ResetLodRuntime();
		ReadJsonFloat4(json, "color", color);
		if (json.contains("drawPhase"))
		{
			drawPhase = static_cast<DrawPhase3D>(json["drawPhase"].get<std::uint32_t>());
		}
		receiveShadow = json.value("receiveShadow", receiveShadow);
		suppressShadowOutline = json.value("suppressShadowOutline", suppressShadowOutline);
		LoadPartOverrides(json);

		motionCues.clear();
		requestStopAllMotions = false;
		if (auto it = json.find("motionCues"); it != json.end() && it->is_array())
		{
			for (const auto& item : *it)
			{
				if (item.is_object()) motionCues.push_back(LoadMotionCue(item));
			}
		}
		ClearMotionRuntime();

		if (!path.empty()) LoadModelFromPath(path);
		else model = std::monostate{};
		// Editor上のReload/モデル差替えへ古いScene signatureを持ち越さない。
		m_sceneLoadMaterialVariantSignature.clear();
		if (!lod1Path.empty()) LoadLodModelFromPath(1, lod1Path);
		if (!lod2Path.empty()) LoadLodModelFromPath(2, lod2Path);
	}

	void cmp_ModelRenderer::LoadAmbientVisualSettings(const Json& json)
	{
		if (auto it = json.find("ambientVisual"); it != json.end() && it->is_object())
		{
			const Json& ambientVisual = *it;
			ambientVisualEnabled = ambientVisual.value("enabled", ambientVisualEnabled);
			ambientFloatEnabled = ambientVisual.value("floatEnabled", ambientFloatEnabled);
			if (ReadJsonFloat3(ambientVisual, "floatAmplitude", ambientFloatAmplitude))
			{
				ambientFloatAmplitude.x = std::clamp(ambientFloatAmplitude.x, -2.0f, 2.0f);
				ambientFloatAmplitude.y = std::clamp(ambientFloatAmplitude.y, -2.0f, 2.0f);
				ambientFloatAmplitude.z = std::clamp(ambientFloatAmplitude.z, -2.0f, 2.0f);
			}
			ambientFloatFrequencyHz = std::clamp(ambientVisual.value("floatFrequencyHz", ambientFloatFrequencyHz), 0.0f, 8.0f);
			ambientFloatPhaseRadians = ambientVisual.value("floatPhaseRadians", ambientFloatPhaseRadians);
			if (!std::isfinite(ambientFloatPhaseRadians)) ambientFloatPhaseRadians = 0.0f;
		}
		m_ambientVisualTimeSeconds = 0.0f;
		m_ambientVisualPrevTimeSeconds = 0.0f;
	}

	void cmp_ModelRenderer::LoadLodSettings(const Json& json)
	{
		enableModelLod = json.value("enableModelLod", enableModelLod);
		forcedLod = json.value("forcedLod", forcedLod);
		lod1Distance = json.value("lod1Distance", lod1Distance);
		lod2Distance = json.value("lod2Distance", lod2Distance);
		lodHysteresis = json.value("lodHysteresis", lodHysteresis);
		enableMeshletHierarchyLod = json.value("enableMeshletHierarchyLod", enableMeshletHierarchyLod);
		forcedMeshletLod = json.value("forcedMeshletLod", forcedMeshletLod);
		meshletLod1Distance = json.value("meshletLod1Distance", meshletLod1Distance);
		meshletLod2Distance = json.value("meshletLod2Distance", meshletLod2Distance);
		meshletLodHysteresis = json.value("meshletLodHysteresis", meshletLodHysteresis);
		shadowLodBias = json.value("shadowLodBias", shadowLodBias);
		enableLodDebugTint = json.value("enableLodDebugTint", enableLodDebugTint);
		lod1Path = NormalizeSlashes(json.value("lod1Path", lod1Path));
		lod2Path = NormalizeSlashes(json.value("lod2Path", lod2Path));
	}

	// Editor のアニメーション再生設定・外部アニメーション取り込み設定・自動モーション。
	void cmp_ModelRenderer::LoadAnimationSettings(const Json& json)
	{
		m_editorSelectedAnimationIndex = json.value("editorSelectedAnimationIndex", m_editorSelectedAnimationIndex);
		m_editorAnimationLoop = json.value("editorAnimationLoop", m_editorAnimationLoop);
		m_editorAutoPlayOnSelect = json.value("editorAutoPlayOnSelect", m_editorAutoPlayOnSelect);
		m_editorMotionBlendSeconds = (std::clamp)(json.value("editorMotionBlendSeconds", m_editorMotionBlendSeconds), 0.0f, 2.0f);
		animationSourcePath = NormalizeSlashes(json.value("animationSourcePath", animationSourcePath));
		animationSourceReplaceExisting = json.value("animationSourceReplaceExisting", animationSourceReplaceExisting);
		animationSourceIncludeTranslation = json.value("animationSourceIncludeTranslation", animationSourceIncludeTranslation);
		animationSourceIncludeScale = json.value("animationSourceIncludeScale", animationSourceIncludeScale);
		animationSourceKeepRootMotion = json.value("animationSourceKeepRootMotion", animationSourceKeepRootMotion);
		animationSourceSimplifyNames = json.value("animationSourceSimplifyNames", animationSourceSimplifyNames);
		animationSourceAutoTranslationScale = json.value("animationSourceAutoTranslationScale", animationSourceAutoTranslationScale);
		animationSourceTranslationScale = std::clamp(json.value("animationSourceTranslationScale", animationSourceTranslationScale), 0.0001f, 10000.0f);

		auto it = json.find("autoMotion");
		if (it == json.end() || !it->is_object()) return;
		const Json& autoMotion = *it;
		autoMotionEnabled = autoMotion.value("enabled", autoMotionEnabled);
		autoMotionWalkThreshold = std::max(0.0f, autoMotion.value("walkThreshold", autoMotionWalkThreshold));
		autoMotionRunThreshold = std::max(autoMotionWalkThreshold, autoMotion.value("runThreshold", autoMotionRunThreshold));
		autoMotionJumpThreshold = std::max(0.0f, autoMotion.value("jumpThreshold", autoMotionJumpThreshold));
		autoMotionFallThreshold = std::max(0.0f, autoMotion.value("fallThreshold", autoMotionFallThreshold));
		autoMotionLandThreshold = std::max(0.0f, autoMotion.value("landThreshold", autoMotionLandThreshold));
		autoMotionVelocitySmoothing = std::clamp(autoMotion.value("velocitySmoothing", autoMotionVelocitySmoothing), 0.0f, 60.0f);
		LoadAutoMotionSlot(autoMotion, "idle", autoMotionIdle);
		LoadAutoMotionSlot(autoMotion, "walk", autoMotionWalk);
		LoadAutoMotionSlot(autoMotion, "run", autoMotionRun);
		LoadAutoMotionSlot(autoMotion, "jump", autoMotionJump);
		LoadAutoMotionSlot(autoMotion, "fall", autoMotionFall);
		LoadAutoMotionSlot(autoMotion, "land", autoMotionLand);
	}

	void cmp_ModelRenderer::ResetLodRuntime()
	{
		lod1Model = std::monostate{};
		lod2Model = std::monostate{};
		m_runtimeSelectedLod = 0;
		m_runtimeRequestedLod = 0;
		m_runtimeDrawLod = 0;
		m_runtimeMeshletLod = 0;
		m_runtimeRequestedMeshletLod = 0;
		m_runtimeLodCameraDistance = 0.0f;
		m_runtimeLodFallback = false;
		m_runtimeLodMessage = "LOD data loaded";
	}

	// パーツごとの Material override。同じ JSON は Scene 間で共有 cache から写す。
	void cmp_ModelRenderer::LoadPartOverrides(const Json& json)
	{
		m_partOverrides.clear();
		m_sceneLoadMaterialVariantSignature.clear();
		auto it = json.find("partOverrides");
		if (it == json.end() || !it->is_array()) return;

		// Load時だけexact JSON signatureを使う。hash collisionで別Materialを共有しない。
		m_sceneLoadMaterialVariantSignature = MakeVariantJsonSignature(*it);
		if (!m_sceneLoadMaterialVariantSignature.empty())
		{
			std::lock_guard<std::mutex> lock(g_scenePartOverrideCacheMutex);
			auto cacheIt = g_scenePartOverrideCache.find(m_sceneLoadMaterialVariantSignature);
			if (cacheIt != g_scenePartOverrideCache.end() && cacheIt->second)
			{
				m_partOverrides = *(cacheIt->second);
				return;
			}
		}

		m_partOverrides.reserve(it->size());
		for (const auto& item : *it) m_partOverrides.push_back(LoadPartMaterialOverride(item));

		if (m_sceneLoadMaterialVariantSignature.empty()) return;
		auto cached = std::make_shared<const std::vector<PartMaterialOverride>>(m_partOverrides);
		std::lock_guard<std::mutex> lock(g_scenePartOverrideCacheMutex);
		if (g_scenePartOverrideCache.size() >= 2048u) g_scenePartOverrideCache.clear();
		g_scenePartOverrideCache.emplace(m_sceneLoadMaterialVariantSignature, std::move(cached));
	}

	void cmp_ModelRenderer::ExposeToEditor()
		{
			EnsureLodModelsLoaded();
			if (!HasModel() && !path.empty() && !m_editorLastLoadFailed)
			{
				LoadModelFromPath(path);
			}

			ImGui::Checkbox("有効###Enabled", &enabled);

			ImGui::Text("モデル: %s", HasModel() ? "(set)" : "(none)");
			if (path.empty())
			{
				ImGui::TextDisabled("パス: 未指定");
			}
			else
			{
				ImGui::TextWrapped("パス: %s", path.c_str());
			}

			if (ImGui::Button("Model...を選択###Select Model..."))
			{
				std::string pick = path;
				if (pick.empty()) pick = "Asset/Model/";
				if (OpenModelFileDialog(pick))
				{
					LoadModelFromPath(pick);
					return;
				}
			}
			ImGui::SameLine();
			if (ImGui::Button("再読み込み###Reload"))
			{
				if (!path.empty())
				{
					LoadModelFromPath(path);
					return;
				}
			}
			ImGui::SameLine();
			if (ImGui::Button("クリア###Clear"))
			{
				path.clear();
				model = std::monostate{};
				m_editorLastLoadFailed = false;
				m_editorLastTextureLoadFailed = false;
				m_editorSelectedAnimationIndex = -1;
				m_editorTextureTargetPart = -1;
				m_editorLastTexturePath.clear();
				m_partOverrides.clear();
				lod1Path.clear();
				lod2Path.clear();
				lod1Model = std::monostate{};
				lod2Model = std::monostate{};
				m_runtimeSelectedLod = 0;
				m_runtimeRequestedLod = 0;
				m_runtimeDrawLod = 0;
				m_runtimeMeshletLod = 0;
				m_runtimeRequestedMeshletLod = 0;
				m_runtimeLodCameraDistance = 0.0f;
				m_runtimeLodFallback = false;
				m_runtimeLodMessage = "LOD cleared";
				motionCues.clear();
				ClearMotionRuntime();
				return;
			}

			if (m_editorLastLoadFailed)
			{
				ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "Model load failed (.gltf/.glb only / path encoding)");
			}

			// Inspectorはタブで分ける。モデル差し替えの入口だけを常に上へ出し、
			// マテリアル / アニメーション / LOD / 描画は同時に1つだけ表示する。
			// タブの中で早期returnしても、Scoped~のデストラクタがEnd~を必ず呼ぶ。
			ScopedTabBar tabs("##ModelRendererTabs");
			if (!tabs.open) return;

			if (ScopedTabItem tab{ "マテリアル" }; tab.open) EditorSection_Material();
			if (ScopedTabItem tab{ "アニメーション" }; tab.open) EditorSection_Animation();
			if (ScopedTabItem tab{ "LOD" }; tab.open) EditorSection_Lod();
			if (ScopedTabItem tab{ "描画" }; tab.open) EditorSection_Render();
		}

	void cmp_ModelRenderer::EditorSection_Material()
	{
		const auto data = GetModelDataShared();
		if (!data) return;
		const auto& parts = data->GetMeshParts();
		EnsurePartOverrideSize(parts.size());
		if (parts.empty()) return;

		EditorMaterial_PartList(data);
		const std::string preview = EditorMaterial_TargetPart(data);
		const PartMaterialOverride currentView = GetEffectiveOverrideForSelection(*data);

		// Shared POM は ModelData を複製することがあるため、適用したフレームは古い parts 参照を使わずに終える。
		if (EditorMaterial_SharedPom(data, currentView, preview)) return;

		bool pomEnabled = currentView.enablePOM;
		if (ImGui::Checkbox("POMを使用###Use POM", &pomEnabled))
		{
			ForEachSelectedPartOverride([&](PartMaterialOverride& ov, size_t)
			{
				ov.overridePomSettings = true;
				ov.enablePOM = pomEnabled;
			});
			ApplyMaterialSettingsOnly();
		}
		ImGui::SameLine();
		ImGui::TextDisabled("Normalは任意です。HeightはPOM使用時のみ必要です。");

		// 各区画はモデルを読み直した時に true を返す。parts の参照が無効になるので、その時点で描画を終える。
		EditorMaterial_Overview(preview, currentView);
		if (EditorMaterial_Surface(currentView)) return;
		if (EditorMaterial_TextureOverrides(data, currentView, pomEnabled)) return;
		EditorMaterial_DetailUv(currentView);
		EditorMaterial_Pom(data, currentView, pomEnabled);
		if (EditorMaterial_Reset()) return;

		if (m_editorLastTextureLoadFailed)
		{
			ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f),
				"Some texture overrides could not be loaded. Check the selected image path and format.");
		}
	}

	void cmp_ModelRenderer::EditorMaterial_PartList(const std::shared_ptr<ModelData>& data)
	{
		const auto& parts = data->GetMeshParts();
		// ---- マテリアル一覧 ----
		// 下の詳細セクションは「All Parts か 1パート」単位でしか編集できないため、
		// どのパートがどんなマテリアルなのかが掴めなかった。
		// ここで全パートを並べ、よく触る項目をその場で編集できるようにする。
		// Shading列でパート単位に描画モデルを切り替えられる。
		// Unlitは陰影を受けず明るく出る。Cartoonはトゥーン。Inheritはモデル本来の設定。
		// 詳細（テクスチャ / UV / POM）は今までどおり下のセクションで扱う。
		if (ImGui::CollapsingHeader("マテリアル一覧", ImGuiTreeNodeFlags_DefaultOpen))
		{
			constexpr ImGuiTableFlags kMaterialTableFlags =
				ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
				ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_ScrollY;
			const float tableHeight = ImGui::GetTextLineHeightWithSpacing() *
				std::min<float>(9.0f, static_cast<float>(parts.size()) + 1.5f);

			if (ImGui::BeginTable("##MaterialPartList", 7, kMaterialTableFlags, ImVec2(0.0f, tableHeight)))
			{
				ImGui::TableSetupScrollFreeze(0, 1);
				ImGui::TableSetupColumn("パート", ImGuiTableColumnFlags_WidthStretch, 2.2f);
				ImGui::TableSetupColumn("ベースカラー###Base Color", ImGuiTableColumnFlags_WidthStretch, 1.0f);
				ImGui::TableSetupColumn("金属度###Metallic", ImGuiTableColumnFlags_WidthStretch, 1.2f);
				ImGui::TableSetupColumn("粗さ###Roughness", ImGuiTableColumnFlags_WidthStretch, 1.2f);
				ImGui::TableSetupColumn("発光###Emissive", ImGuiTableColumnFlags_WidthStretch, 1.0f);
				// パートごとに描画モデルを変えられるようにする。
				// 一部だけUnlit（陰影なしで明るく）やCartoonにしたい用途がここで完結する。
				ImGui::TableSetupColumn("シェーディング###Shading", ImGuiTableColumnFlags_WidthStretch, 1.4f);
				// 半透明にするとアルファブレンドのパスへ回り、
				// ベース画像のアルファがそのまま濃さになる。
				ImGui::TableSetupColumn("透明", ImGuiTableColumnFlags_WidthStretch, 0.6f);
				ImGui::TableHeadersRow();

				bool materialListChanged = false;
				for (size_t i = 0; i < parts.size(); ++i)
				{
					ImGui::PushID(static_cast<int>(i));
					ImGui::TableNextRow();

					const PartMaterialOverride& view = m_partOverrides[i];
					const bool overriding = view.overrideSurfaceSettings || view.overrideMaterialSettings;
					const auto& mat = parts[i].material;

					ImGui::TableSetColumnIndex(0);
					const std::string label = GetMeshPartDisplayName(*data, i);
					// 行を選ぶと、下の詳細セクションの編集対象もそのパートへ切り替える。
					if (ImGui::Selectable(label.c_str(), m_editorTextureTargetPart == static_cast<int>(i),
						ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap))
					{
						m_editorTextureTargetPart = static_cast<int>(i);
					}
					if (overriding)
					{
						ImGui::SameLine();
						ImGui::TextDisabled("（上書き）");
					}

					ImGui::TableSetColumnIndex(1);
					DirectX::XMFLOAT4 baseColor = overriding ? view.baseColorFactor : mat.GetBaseColorFactor();
					float rgba[4]{ baseColor.x, baseColor.y, baseColor.z, baseColor.w };
					ImGui::SetNextItemWidth(-FLT_MIN);
					if (ImGui::ColorEdit4("##BaseColor", rgba,
						ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaPreviewHalf))
					{
						PartMaterialOverride& ov = BeginPartSurfaceEdit(parts, i);
						ov.baseColorFactor = { rgba[0], rgba[1], rgba[2], rgba[3] };
						materialListChanged = true;
					}

					ImGui::TableSetColumnIndex(2);
					float metallic = overriding ? view.metallic : mat.GetMetallic();
					ImGui::SetNextItemWidth(-FLT_MIN);
					if (ImGui::DragFloat("##Metallic", &metallic, 0.005f, 0.0f, 1.0f, "%.2f"))
					{
						BeginPartSurfaceEdit(parts, i).metallic = std::clamp(metallic, 0.0f, 1.0f);
						materialListChanged = true;
					}

					ImGui::TableSetColumnIndex(3);
					float roughness = overriding ? view.roughness : mat.GetRoughness();
					ImGui::SetNextItemWidth(-FLT_MIN);
					if (ImGui::DragFloat("##Roughness", &roughness, 0.005f, 0.0f, 1.0f, "%.2f"))
					{
						BeginPartSurfaceEdit(parts, i).roughness = std::clamp(roughness, 0.0f, 1.0f);
						materialListChanged = true;
					}

					ImGui::TableSetColumnIndex(4);
					DirectX::XMFLOAT3 emissive = overriding ? view.emissiveColor : mat.GetEmissive();
					float emissiveRgb[3]{ emissive.x, emissive.y, emissive.z };
					ImGui::SetNextItemWidth(-FLT_MIN);
					if (ImGui::ColorEdit3("##Emissive", emissiveRgb,
						ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_HDR | ImGuiColorEditFlags_Float))
					{
						PartMaterialOverride& ov = BeginPartSurfaceEdit(parts, i);
						ov.emissiveColor = { emissiveRgb[0], emissiveRgb[1], emissiveRgb[2] };
						materialListChanged = true;
					}

					ImGui::TableSetColumnIndex(5);
					{
						static const char* kRowShadingItems[] = { "継承", "Lit", "Unlit", "カートゥーン", "明るさ重視" };
						int rowShading = std::clamp(
							overriding ? view.shadingModel : static_cast<int>(mat.GetShadingModel()),
							0, 4);
						ImGui::SetNextItemWidth(-FLT_MIN);
						if (ImGui::Combo("##Shading", &rowShading, kRowShadingItems, IM_ARRAYSIZE(kRowShadingItems)))
						{
							BeginPartSurfaceEdit(parts, i).shadingModel = std::clamp(rowShading, 0, 4);
							materialListChanged = true;
						}
					}

					ImGui::TableSetColumnIndex(6);
					{
						bool rowTransparent = overriding ? view.transparent : false;
						if (ImGui::Checkbox("##Transparent", &rowTransparent))
						{
							BeginPartSurfaceEdit(parts, i).transparent = rowTransparent;
							materialListChanged = true;
						}
					}

					ImGui::PopID();
				}
				ImGui::EndTable();

				if (materialListChanged)
				{
					// テクスチャは読み直さない。数値だけをModelDataへ反映する。
					ApplyMaterialSettingsOnly();
				}
			}

			ImGui::TextDisabled("行をクリックすると、下の詳細セクションの編集対象もそのパートになります。");
			if (ImGui::SmallButton("All Partsへ戻す")) m_editorTextureTargetPart = -1;
		}
	}

	std::string cmp_ModelRenderer::EditorMaterial_TargetPart(const std::shared_ptr<ModelData>& data)
	{
		const auto& parts = data->GetMeshParts();
		ImGui::Separator();
		ImGui::TextUnformatted("マテリアル / POM");
		ImGui::TextDisabled("POM には Height が必要です。Normal は任意です。数値変更ではテクスチャを再読み込みしません。");

		std::string preview = "All Parts";
		if (m_editorTextureTargetPart >= 0 && m_editorTextureTargetPart < (int)parts.size())
		{
			preview = GetMeshPartDisplayName(*data, (size_t)m_editorTextureTargetPart);
		}

		if (m_editorTextureTargetPart < 0)
		{
			ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.25f, 1.0f),
				"Target Part = All Parts : ここで指定したテクスチャは全パートへ入ります。");
			ImGui::TextDisabled("1パートだけに入れたい時は、下のTarget Partか上のマテリアル一覧の行を選んでください。");
		}

		if (ImGui::BeginCombo("対象 Part###Target Part", preview.c_str()))
		{
			const bool selectedAll = (m_editorTextureTargetPart < 0);
			if (ImGui::Selectable("すべての部位###All Parts", selectedAll))
			{
				m_editorTextureTargetPart = -1;
			}
			if (selectedAll) ImGui::SetItemDefaultFocus();

			for (size_t i = 0; i < parts.size(); ++i)
			{
				const std::string label = GetMeshPartDisplayName(*data, i);
				const bool selected = (m_editorTextureTargetPart == (int)i);
				if (ImGui::Selectable(label.c_str(), selected))
				{
					m_editorTextureTargetPart = (int)i;
				}
				if (selected) ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}
		return preview;
	}

	bool cmp_ModelRenderer::EditorMaterial_SharedPom(const std::shared_ptr<ModelData>& data, const PartMaterialOverride& currentView, const std::string& preview)
	{
		// 対象パーツが All Parts の時は、Part 0 を読み込み元にする。
		const int partCount = static_cast<int>(data->GetMeshParts().size());
		const int sourcePart = (m_editorTextureTargetPart >= 0 && m_editorTextureTargetPart < partCount) ? m_editorTextureTargetPart : 0;
		return SharedPomEditor::DrawPanel(*this, m_editorWorld, m_editorEntity, currentView, sourcePart, m_editorTextureTargetPart < 0, preview);
	}

	void cmp_ModelRenderer::EditorMaterial_Overview(const std::string& preview, const PartMaterialOverride& currentView)
	{
		const bool hasAnimatedDetailUv =
			(std::fabs(currentView.detailUvScrollSpeed.x) > 1.0e-6f) ||
			(std::fabs(currentView.detailUvScrollSpeed.y) > 1.0e-6f);
		if (ImGui::CollapsingHeader("概要###Overview", ImGuiTreeNodeFlags_DefaultOpen))
		{
			ImGui::Text("編集対象: %s", preview.c_str());
			ImGui::TextDisabled("適用範囲: %s", (m_editorTextureTargetPart < 0) ? "All Parts" : "Single Part");
			if (m_editorTextureTargetPart < 0)
			{
				ImGui::TextDisabled("全パートモードではテクスチャ・UV・POM設定をすべてのパートへ適用します。");
			}
			if (hasAnimatedDetailUv)
			{
				ImGui::TextColored(
					ImVec4(1.0f, 0.85f, 0.30f, 1.0f),
					"Animated Normal / Height UV is active. Temporal history is kept during continuous animation and reset only when this state changes.");
			}
		}

	}

	bool cmp_ModelRenderer::EditorMaterial_Surface(const PartMaterialOverride& currentView)
	{
		if (!ImGui::CollapsingHeader("表面 / マテリアル###Surface / Material")) return false;
		ImGui::TextDisabled("この項目はモデルの見た目を直接変更します。Deferred / GBufferマテリアルに適用されます。");

		bool materialOverrideEnabled = currentView.overrideSurfaceSettings;
		if (ImGui::Checkbox("サーフェスの上書きを有効化###Enable Surface Override", &materialOverrideEnabled))
		{
			ForEachSelectedPartOverride([&](PartMaterialOverride& ov, size_t)
			{
				ov.overrideSurfaceSettings = materialOverrideEnabled;
			});

			// Surface OverrideをOFFにした場合は、モデル本来のマテリアルを復元する必要がある。
			// キャッシュ済みモデルから再読み込みし、残りの独立したoverrideを再適用する。
			// これにより Surface / POM / Detail のフラグが互いに影響するのを避ける。
			if (!materialOverrideEnabled && !path.empty())
			{
				LoadModelFromPath(path);
				return true;
			}
			ApplyMaterialSettingsOnly();
		}

		if (!materialOverrideEnabled)
		{
			ImGui::TextDisabled("色味・金属度・粗さ・発光・シェーディング方式を編集するには有効にしてください。");
			return false;
		}
		EditorMaterial_SurfaceValues(currentView);
		return EditorMaterial_SurfacePresets();
	}

	// 選択中パーツの Surface 値の編集。変更した値だけを全選択パーツへ書き、Surface Override を ON にする。
	void cmp_ModelRenderer::EditorMaterial_SurfaceValues(const PartMaterialOverride& currentView)
	{
		const auto applySurface = [&](auto&& assign)
		{
			ForEachSelectedPartOverride([&](PartMaterialOverride& ov, size_t)
			{
				ov.overrideSurfaceSettings = true;
				assign(ov);
			});
			ApplyMaterialSettingsOnly();
		};
		const auto slider = [&](const char* label, float PartMaterialOverride::* field, float lo, float hi)
		{
			float value = currentView.*field;
			if (ImGui::SliderFloat(label, &value, lo, hi, "%.2f"))
				applySurface([&](PartMaterialOverride& ov) { ov.*field = value; });
		};
		const auto drag = [&](const char* label, float PartMaterialOverride::* field)
		{
			float value = currentView.*field;
			if (ImGui::DragFloat(label, &value, 0.01f, -10000.0f, 10000.0f, "%.3f"))
				applySurface([&](PartMaterialOverride& ov) { ov.*field = value; });
		};

		DirectX::XMFLOAT4 tint = currentView.baseColorFactor;
		if (ImGui::ColorEdit4("ベース色・色調###Base Color / Tint", &tint.x))
			applySurface([&](PartMaterialOverride& ov) { ov.baseColorFactor = tint; });

		slider("Metallic", &PartMaterialOverride::metallic, 0.0f, 1.0f);
		slider("Roughness", &PartMaterialOverride::roughness, 0.02f, 1.0f);
		slider("IOR", &PartMaterialOverride::ior, 1.0f, 3.0f);
		ImGui::TextDisabled("屈折率の例: 水 1.33 / プラスチック 1.45 / ガラス 1.50 / ダイヤモンド 2.42");
		slider("Specular Strength", &PartMaterialOverride::specularStrength, 0.0f, 2.0f);
		slider("AO Strength", &PartMaterialOverride::aoStrength, 0.0f, 2.0f);
		slider("Clearcoat", &PartMaterialOverride::clearcoat, 0.0f, 1.0f);
		slider("Transmission", &PartMaterialOverride::transmission, 0.0f, 1.0f);
		ImGui::TextDisabled("透過表現はDeferredでの簡易近似であり、正確な屈折ではありません。");

		ImGui::SeparatorText("軸フェード");
		ImGui::TextWrapped("指定した軸に沿ってアルファを落とします。地形の側面を下ほど薄く、エフェクトの先端を薄く、遠景を距離で薄く、といった用途に使えます。");
		ImGui::TextDisabled("不透明描画のままディザで画素を間引いて薄くします。深度も裏面カリングも通常どおりなので、裏面や奥の物が透けることはありません。Lit / Unlit / Cartoon すべてで効きます。");
		static const char* const kAxisFadeItems[] = {
			"無効", "ローカルX", "ローカルY", "ローカルZ", "ワールドY", "カメラ距離" };
		int fadeMode = std::clamp(currentView.axisFadeMode, 0, 5);
		if (ImGui::Combo("フェード軸###Fade Axis", &fadeMode, kAxisFadeItems, IM_ARRAYSIZE(kAxisFadeItems)))
			applySurface([&](PartMaterialOverride& ov) { ov.axisFadeMode = std::clamp(fadeMode, 0, 5); });
		if (fadeMode > 0)
		{
			drag("Fade Start (不透明)", &PartMaterialOverride::axisFadeStart);
			drag("Fade End (最も薄い)", &PartMaterialOverride::axisFadeEnd);
			slider("Fade Curve", &PartMaterialOverride::axisFadeCurve, 0.05f, 8.0f);
			slider("Fade Min Alpha", &PartMaterialOverride::axisFadeMinAlpha, 0.0f, 1.0f);
			ImGui::TextDisabled("Start側が不透明、End側が最も薄くなります。逆にしたい時は2つの値を入れ替えてください。");
			ImGui::TextDisabled("薄い部分は静止していれば数フレームでTAAが均します。止まった直後に粒が見えるのは正常です。");
		}

		static const char* const kShadingItems[] = { "継承", "Lit", "Unlit", "カートゥーン", "明るさ重視" };
		int shadingModel = std::clamp(currentView.shadingModel, 0, 4);
		if (ImGui::Combo("Shading モデル###Shading Model", &shadingModel, kShadingItems, IM_ARRAYSIZE(kShadingItems)))
			applySurface([&](PartMaterialOverride& ov) { ov.shadingModel = shadingModel; });

		DirectX::XMFLOAT3 emissiveColor = currentView.emissiveColor;
		if (ImGui::ColorEdit3("発光色###Emissive Color", &emissiveColor.x))
			applySurface([&](PartMaterialOverride& ov) { ov.emissiveColor = emissiveColor; });
		slider("Emissive Intensity", &PartMaterialOverride::emissiveIntensity, 0.0f, 20.0f);
	}

	// Surface のプリセットと「Surface だけ戻す」。モデルを読み直した時は true。
	bool cmp_ModelRenderer::EditorMaterial_SurfacePresets()
	{
		struct SurfacePreset
		{
			const char* name;
			DirectX::XMFLOAT4 baseColor;
			float metallic, roughness, ior, specular, ao, clearcoat, transmission;
			DirectX::XMFLOAT3 emissiveColor;
			float emissiveIntensity;
			bool sameLine; // 前のボタンと同じ行に並べる
		};
		static const SurfacePreset kPresets[] = {
			{ "Plastic",     { 1.0f, 1.0f, 1.0f, 1.0f },   0.0f, 0.55f, 1.45f, 1.0f, 1.0f,  0.0f,  0.0f,  { 0.0f, 0.0f, 0.0f },  1.0f, false },
			{ "Metal",       { 1.0f, 1.0f, 1.0f, 1.0f },   1.0f, 0.18f, 1.50f, 1.0f, 1.0f,  0.0f,  0.0f,  { 0.0f, 0.0f, 0.0f },  1.0f, true },
			{ "Rough Metal", { 1.0f, 1.0f, 1.0f, 1.0f },   1.0f, 0.65f, 1.50f, 1.0f, 1.0f,  0.0f,  0.0f,  { 0.0f, 0.0f, 0.0f },  1.0f, true },
			{ "Rubber",      { 1.0f, 1.0f, 1.0f, 1.0f },   0.0f, 0.88f, 1.45f, 0.7f, 1.0f,  0.0f,  0.0f,  { 0.0f, 0.0f, 0.0f },  1.0f, false },
			{ "Wet",         { 1.0f, 1.0f, 1.0f, 1.0f },   0.0f, 0.08f, 1.33f, 1.2f, 1.0f,  0.35f, 0.15f, { 0.0f, 0.0f, 0.0f },  1.0f, true },
			{ "Glass",       { 0.88f, 0.96f, 1.0f, 1.0f }, 0.0f, 0.02f, 1.50f, 1.4f, 0.75f, 0.45f, 0.75f, { 0.0f, 0.0f, 0.0f },  1.0f, true },
			{ "Neon",        { 1.0f, 1.0f, 1.0f, 1.0f },   0.0f, 0.15f, 1.50f, 1.0f, 1.0f,  0.0f,  0.0f,  { 1.0f, 0.35f, 0.9f }, 5.0f, true },
		};

		ImGui::SeparatorText("Quick プリセット");
		for (const SurfacePreset& p : kPresets)
		{
			if (p.sameLine) ImGui::SameLine();
			if (ImGui::Button(p.name))
			{
				ApplySurfacePresetToSelection(p.baseColor, p.metallic, p.roughness, p.ior, p.specular, p.ao,
					p.clearcoat, p.transmission, p.emissiveColor, p.emissiveIntensity, Material::ShadingModel::Lit);
			}
		}

		if (!ImGui::Button("サーフェスのみリセット###Reset Surface Only")) return false;
		ForEachSelectedPartOverride([&](PartMaterialOverride& ov, size_t)
		{
			ov.overrideSurfaceSettings = false;
			ov.baseColorFactor = { 1.0f, 1.0f, 1.0f, 1.0f };
			ov.metallic = 0.0f;
			ov.roughness = 1.0f;
			ov.ior = 1.5f;
			ov.specularStrength = 1.0f;
			ov.aoStrength = 1.0f;
			ov.clearcoat = 0.0f;
			ov.transmission = 0.0f;
			ov.emissiveColor = { 0.0f, 0.0f, 0.0f };
			ov.emissiveIntensity = 1.0f;
			ov.shadingModel = static_cast<int>(Material::ShadingModel::Inherit);
		});
		if (!path.empty()) LoadModelFromPath(path);
		return true;
	}

	bool cmp_ModelRenderer::EditorMaterial_TextureOverrides(const std::shared_ptr<ModelData>& data, const PartMaterialOverride& currentView, bool pomEnabled)
	{
		if (!ImGui::CollapsingHeader("テクスチャ上書き###Texture Overrides", ImGuiTreeNodeFlags_DefaultOpen)) return false;

		bool forceWhiteBaseColor = currentView.forceWhiteBaseColor;
		if (ImGui::Checkbox("力マテリアル色 White 用テクスチャ###Force Material Color White for Texture", &forceWhiteBaseColor))
		{
			ForEachSelectedPartOverride([&](PartMaterialOverride& ov, size_t)
			{
				ov.forceWhiteBaseColor = forceWhiteBaseColor;
			});
			if (!forceWhiteBaseColor && !path.empty())
			{
				// 白固定を解除した時はモデル本来のBaseColorFactorを復元し、残りのoverrideだけ再適用する。
				LoadModelFromPath(path);
				return true;
			}
			ApplyMaterialSettingsOnly();
		}
		ImGui::TextDisabled("有効時はMaterialのRGBを白へ固定します（αは維持）。テクスチャ本来の色を表示できます。");

		if (DrawTextureSlotEditor("Normal Texture", "Normal", 1, "(none)")) return true;
		if (DrawTextureSlotEditor("Height Texture", "Height", 2, "(none)", pomEnabled, "Turn on Use POM to enable Height texture controls.")) return true;
		if (DrawTextureSlotEditor("Base Texture (Optional)", "Base", 0, "(none / use model texture)")) return true;

		if (!ImGui::TreeNodeEx("テクスチャ UV / 元範囲 / タイリング###Texture UV / Source Range / Tiling", ImGuiTreeNodeFlags_DefaultOpen)) return false;
		// TreeNode 内で即 return すると ImGui::TreePop() が呼ばれず、Inspector の ImGui::End() で
		// ErrorRecoveryTryToRecoverWindowState に落ちる。モデルの再読み込みは TreePop の後で行う。
		const bool reloadModel = EditorTexture_UvControls(data->GetMeshParts(), currentView);
		ImGui::TreePop();
		if (reloadModel)
		{
			LoadModelFromPath(path);
			return true;
		}
		return false;
	}

	// テクスチャの UV 範囲・タイリング・向き。モデルの再読み込みが必要になったら true。
	bool cmp_ModelRenderer::EditorTexture_UvControls(const std::vector<ModelData::MeshPart>& parts, const PartMaterialOverride& currentView)
	{
		bool reloadModel = false;
		bool regionOverrideEnabled = currentView.overrideTextureRegionSettings;
		if (ImGui::Checkbox("テクスチャ UV Controlsを有効化###Enable Texture UV Controls", &regionOverrideEnabled))
		{
			ForEachSelectedPartOverride([&](PartMaterialOverride& ov, size_t)
			{
				ov.overrideTextureRegionSettings = regionOverrideEnabled;
				if (regionOverrideEnabled)
				{
					NormalizeTextureUvRegion(ov.textureUvMin, ov.textureUvMax);
				}
				else
				{
					ov.textureUvMin = { 0.0f, 0.0f };
					ov.textureUvMax = { 1.0f, 1.0f };
					ov.textureRepeatEnabled = false;
					ov.textureRepeatX = 1;
					ov.textureRepeatY = 1;
				}
			});
			// 無効にした時は、モデル本来のサンプラー設定へ戻すため読み直す。
			if (!regionOverrideEnabled && !path.empty())
				reloadModel = true;
			else
				ApplyMaterialSettingsOnly();
		}

		if (!regionOverrideEnabled)
		{
			ImGui::TextDisabled("アトラスの切り出しや、小さい画像のタイル貼りを使う場合は有効にしてください。");
			return reloadModel;
		}

		EditorTexture_SourceRange(parts, currentView);
		if (EditorTexture_Repeat(currentView)) reloadModel = true;
		EditorTexture_Orientation(currentView);
		EditorTexture_RegionPresets();
		return reloadModel;
	}

	void cmp_ModelRenderer::ApplyTextureRegion(DirectX::XMFLOAT2 minUv, DirectX::XMFLOAT2 maxUv)
	{
		NormalizeTextureUvRegion(minUv, maxUv);
		ForEachSelectedPartOverride([&](PartMaterialOverride& ov, size_t)
		{
			ov.overrideTextureRegionSettings = true;
			ov.textureUvMin = minUv;
			ov.textureUvMax = maxUv;
		});
		ApplyMaterialSettingsOnly();
	}

	// 範囲を選ぶ時の下絵。対象パーツ (All Parts なら最初に見つかったパーツ) の、指定スロットの画像を優先して使う。
	const Texture* cmp_ModelRenderer::ResolveRegionPreviewTexture(const std::vector<ModelData::MeshPart>& parts) const
	{
		const int preferredSlot = m_editorTextureRegionPreviewSlot;
		if (m_editorTextureTargetPart >= 0 && m_editorTextureTargetPart < static_cast<int>(parts.size()))
		{
			const auto& part = parts[static_cast<size_t>(m_editorTextureTargetPart)];
			const Texture* texture = GetPreviewTextureForSlot(part, preferredSlot);
			if (TextureIsPreviewable(texture)) return texture;
			for (int fallbackSlot = 0; fallbackSlot < 3; ++fallbackSlot)
			{
				texture = GetPreviewTextureForSlot(part, fallbackSlot);
				if (TextureIsPreviewable(texture)) return texture;
			}
			return nullptr;
		}

		for (const auto& part : parts)
		{
			const Texture* texture = GetPreviewTextureForSlot(part, preferredSlot);
			if (TextureIsPreviewable(texture)) return texture;
		}
		for (const auto& part : parts)
		{
			for (int fallbackSlot = 0; fallbackSlot < 3; ++fallbackSlot)
			{
				const Texture* texture = GetPreviewTextureForSlot(part, fallbackSlot);
				if (TextureIsPreviewable(texture)) return texture;
			}
		}
		return nullptr;
	}

	void cmp_ModelRenderer::EditorTexture_SourceRange(const std::vector<ModelData::MeshPart>& parts, const PartMaterialOverride& currentView)
	{
		const char* previewTextureItems[] = { "ベースカラー", "通常", "高さ" };
		m_editorTextureRegionPreviewSlot = std::clamp(m_editorTextureRegionPreviewSlot, 0, 2);
		ImGui::Combo("プレビュー テクスチャ###Preview Texture", &m_editorTextureRegionPreviewSlot, previewTextureItems, IM_ARRAYSIZE(previewTextureItems));

		DirectX::XMFLOAT2 pickedMin = currentView.textureUvMin;
		DirectX::XMFLOAT2 pickedMax = currentView.textureUvMax;
		if (DrawTextureRegionPicker("##TextureSourceRangePicker", ResolveRegionPreviewTexture(parts), pickedMin, pickedMax))
		{
			ApplyTextureRegion(pickedMin, pickedMax);
		}

		float uvRect[4] = { currentView.textureUvMin.x, currentView.textureUvMin.y, currentView.textureUvMax.x, currentView.textureUvMax.y };
		if (ImGui::DragFloat4("UV 最小 / 最大###UV Min / Max", uvRect, 0.002f, 0.0f, 1.0f, "%.3f"))
		{
			ApplyTextureRegion({ uvRect[0], uvRect[1] }, { uvRect[2], uvRect[3] });
		}
	}

	void cmp_ModelRenderer::EditorTexture_RegionPresets()
	{
		if (ImGui::Button("全体画像###Full Image")) ApplyTextureRegion({ 0.0f, 0.0f }, { 1.0f, 1.0f });
		ImGui::SameLine();
		if (ImGui::Button("左半分###Left Half")) ApplyTextureRegion({ 0.0f, 0.0f }, { 0.5f, 1.0f });
		ImGui::SameLine();
		if (ImGui::Button("右半分###Right Half")) ApplyTextureRegion({ 0.5f, 0.0f }, { 1.0f, 1.0f });

		if (ImGui::Button("上半分###Top Half")) ApplyTextureRegion({ 0.0f, 0.0f }, { 1.0f, 0.5f });
		ImGui::SameLine();
		if (ImGui::Button("下半分###Bottom Half")) ApplyTextureRegion({ 0.0f, 0.5f }, { 1.0f, 1.0f });
		ImGui::SameLine();
		if (ImGui::Button("中央50%###Center 50%")) ApplyTextureRegion({ 0.25f, 0.25f }, { 0.75f, 0.75f });

		ImGui::TextDisabled("矩形で非繰り返しUVの0～1範囲を指定します。Repeatでは画像全体をWrapでタイル表示します。");
	}

	void cmp_ModelRenderer::ApplyTextureRepeat(int x, int y)
	{
		x = std::clamp(x, 1, 128);
		y = std::clamp(y, 1, 128);
		ForEachSelectedPartOverride([&](PartMaterialOverride& ov, size_t)
		{
			ov.overrideTextureRegionSettings = true;
			ov.textureRepeatEnabled = true;
			ov.textureRepeatX = x;
			ov.textureRepeatY = y;
		});
		ApplyMaterialSettingsOnly();
	}

	// タイリング。モデルの再読み込みが必要になったら true。
	bool cmp_ModelRenderer::EditorTexture_Repeat(const PartMaterialOverride& currentView)
	{
		bool reloadModel = false;
		ImGui::SeparatorText("テクスチャタイリング / 繰り返し");
		bool repeatTexture = currentView.textureRepeatEnabled;
		if (ImGui::Checkbox("テクスチャを繰り返し表示（タイル）###Repeat Texture (Tile)", &repeatTexture))
		{
			ForEachSelectedPartOverride([&](PartMaterialOverride& ov, size_t)
			{
				ov.overrideTextureRegionSettings = true;
				ov.textureRepeatEnabled = repeatTexture;
				ov.textureRepeatX = std::clamp(ov.textureRepeatX, 1, 128);
				ov.textureRepeatY = std::clamp(ov.textureRepeatY, 1, 128);
			});
			// Repeat中に強制したWrap状態をモデル本来の値へ戻す。
			if (!repeatTexture && !path.empty())
				reloadModel = true;
			else
				ApplyMaterialSettingsOnly();
		}

		if (repeatTexture)
		{
			int repeatCount[2] = {
				std::clamp(currentView.textureRepeatX, 1, 128),
				std::clamp(currentView.textureRepeatY, 1, 128)
			};
			if (ImGui::DragInt2("X・Y方向に繰り返す###Repeat X / Y", repeatCount, 1.0f, 1, 128))
			{
				ApplyTextureRepeat(repeatCount[0], repeatCount[1]);
			}
			if (ImGui::Button("2 x 2")) ApplyTextureRepeat(2, 2);
			ImGui::SameLine();
			if (ImGui::Button("4 x 4")) ApplyTextureRepeat(4, 4);
			ImGui::SameLine();
			if (ImGui::Button("8 x 8")) ApplyTextureRepeat(8, 8);
			ImGui::SameLine();
			if (ImGui::Button("16 x 16")) ApplyTextureRepeat(16, 16);
		}
		ImGui::TextDisabled("タイル設定はBase・Normal・Height・POM・PBRで共通です。Repeat中は画像全体を使い、切り出し設定はRepeatを無効にした時のため保持します。");
		return reloadModel;
	}

	// テクスチャの回転は 90 度単位に丸める (0 / 90 / 180 / 270)。
	float cmp_ModelRenderer::SnapTextureRotationDegrees(float degrees)
	{
		if (!std::isfinite(degrees)) return 0.0f;
		const int quadrant = static_cast<int>(std::lround(degrees / 90.0f)) & 3;
		return static_cast<float>(quadrant * 90);
	}

	// 回転と反転の組み合わせを、Display Mapping の8種類のどれかへ対応させる。
	int cmp_ModelRenderer::TextureDisplayPresetIndex(float rotationDegrees, bool flipX, bool flipY)
	{
		const int quadrant = static_cast<int>(SnapTextureRotationDegrees(rotationDegrees) / 90.0f) & 3;
		switch (quadrant)
		{
		case 0:
			if (!flipX && !flipY) return 0;
			if ( flipX && !flipY) return 1;
			if (!flipX &&  flipY) return 2;
			return 3;
		case 1:
			if (!flipX && !flipY) return 4;
			if ( flipX && !flipY) return 6;
			if (!flipX &&  flipY) return 7;
			return 5;
		case 2:
			return 3;
		case 3:
			if (!flipX && !flipY) return 5;
			if ( flipX && !flipY) return 7;
			if (!flipX &&  flipY) return 6;
			return 4;
		default:
			return 0;
		}
	}

	void cmp_ModelRenderer::ApplyTextureOrientation(float rotationDegrees, bool flipX, bool flipY, float brightness)
	{
		const float fixedRotationDeg = SnapTextureRotationDegrees(rotationDegrees);
		const float fixedBrightness = std::clamp(brightness, 0.0f, 16.0f);
		ForEachSelectedPartOverride([&](PartMaterialOverride& ov, size_t)
		{
			ov.overrideTextureRegionSettings = true;
			ov.textureUvRotationDegrees = fixedRotationDeg;
			ov.textureFlipX = flipX;
			ov.textureFlipY = flipY;
			ov.baseTextureBrightness = fixedBrightness;
		});
		ApplyMaterialSettingsOnly();
	}

	void cmp_ModelRenderer::ApplyTextureDisplayPreset(int presetIndex, float brightness)
	{
		float rotation = 0.0f;
		bool flipX = false;
		bool flipY = false;
		switch (presetIndex)
		{
		case 1: flipX = true; break;
		case 2: flipY = true; break;
		case 3: flipX = true; flipY = true; break;
		case 4: rotation = 90.0f; break;
		case 5: rotation = 270.0f; break;
		case 6: rotation = 90.0f; flipX = true; break;
		case 7: rotation = 270.0f; flipX = true; break;
		default: break;
		}
		ApplyTextureOrientation(rotation, flipX, flipY, brightness);
	}

	// テクスチャの向き (回転 / 反転) と明るさ。
	void cmp_ModelRenderer::EditorTexture_Orientation(const PartMaterialOverride& currentView)
	{
		static const char* kDisplayPresetItems[] =
		{
			"通常",
			"左右反転",
			"上下反転",
			"180°回転",
			"右90°回転",
			"左90°回転",
			"右90°回転＋反転",
			"左90°回転＋反転",
		};
		const float brightness = currentView.baseTextureBrightness;
		int displayPreset = TextureDisplayPresetIndex(currentView.textureUvRotationDegrees, currentView.textureFlipX, currentView.textureFlipY);
		if (ImGui::Combo("表示マッピング###Display Mapping", &displayPreset, kDisplayPresetItems, IM_ARRAYSIZE(kDisplayPresetItems)))
		{
			ApplyTextureDisplayPreset(displayPreset, brightness);
		}

		if (ImGui::Button("法線###Normal")) ApplyTextureDisplayPreset(0, brightness);
		ImGui::SameLine();
		if (ImGui::Button("回転右###Rotate Right")) ApplyTextureDisplayPreset(4, brightness);
		ImGui::SameLine();
		if (ImGui::Button("回転左###Rotate Left")) ApplyTextureDisplayPreset(5, brightness);
		ImGui::SameLine();
		if (ImGui::Button("左右反転###Mirror LR")) ApplyTextureDisplayPreset(1, brightness);

		float textureBrightness = brightness;
		if (ImGui::DragFloat("基本テクスチャ明るさ###Base Texture Brightness", &textureBrightness, 0.02f, 0.0f, 16.0f, "%.2f x"))
		{
			ApplyTextureOrientation(currentView.textureUvRotationDegrees, currentView.textureFlipX, currentView.textureFlipY, textureBrightness);
		}
		ImGui::SameLine();
		if (ImGui::Button("画像の明るさ###Picture Bright"))
		{
			// 看板・絵のパーツ用。ライティングの影響を受けない Unlit にして、明るさ 2.0 で表示する。
			ForEachSelectedPartOverride([&](PartMaterialOverride& ov, size_t)
			{
				ov.overrideTextureRegionSettings = true;
				ov.overrideSurfaceSettings = true;
				ov.textureUvRotationDegrees = SnapTextureRotationDegrees(ov.textureUvRotationDegrees);
				ov.baseTextureBrightness = 2.0f;
				ov.shadingModel = static_cast<int>(Material::ShadingModel::Unlit);
				ov.baseColorFactor = { 1.0f, 1.0f, 1.0f, ov.baseColorFactor.w };
				ov.emissiveColor = { 0.0f, 0.0f, 0.0f };
				ov.emissiveIntensity = 1.0f;
			});
			ApplyMaterialSettingsOnly();
		}
		ImGui::TextDisabled("回転がおかしい場合は表示マッピングを切り替えてください。8つのプリセットで通常・反転・90度回転を指定できます。Picture Brightは看板などにUnlitと明るさ2.0を設定します。");
	}

	// 選択中の Part の Detail UV 設定を上書き扱いにして編集し、マテリアルへ反映する。
	template <class Edit>
	void cmp_ModelRenderer::EditSelectedDetailUv(Edit&& edit)
	{
		ForEachSelectedPartOverride([&](PartMaterialOverride& ov, size_t)
		{
			ov.overrideDetailUvSettings = true;
			edit(ov);
		});
		ApplyMaterialSettingsOnly();
	}

	void cmp_ModelRenderer::EditorMaterial_DetailUv(const PartMaterialOverride& currentView)
	{
		if (!ImGui::CollapsingHeader("詳細 UV / アニメーション###Detail UV / Animation")) return;
		if (ImGui::TreeNodeEx("マッピング###Mapping", ImGuiTreeNodeFlags_DefaultOpen))
		{
			EditorDetailUv_Mapping(currentView);
			ImGui::TreePop();
		}
		if (ImGui::TreeNodeEx("変換 / アニメーション###Transform / Animation", ImGuiTreeNodeFlags_DefaultOpen))
		{
			EditorDetailUv_Transform(currentView);
			ImGui::TreePop();
		}
		if (ImGui::TreeNode("簡易操作###Quick Actions"))
		{
			EditorDetailUv_QuickActions();
			ImGui::TreePop();
		}
	}

	void cmp_ModelRenderer::EditorDetailUv_Mapping(const PartMaterialOverride& currentView)
	{
		const char* mappingItems =
			"Mesh UV\0"
			"Model Projection (Local XY)\0"
			"Field Flow (World XZ / Detail Only)\0"
			"Shared Sheet (World XZ / All Maps)\0"
			"Shared Sheet (World XY / All Maps)\0"
			"Shared Sheet (World YZ / All Maps)\0";
		int mapMode = currentView.detailUvMapMode;
		if (ImGui::Combo("マッピングモード###Mapping Mode", &mapMode, mappingItems))
		{
			EditSelectedDetailUv([&](PartMaterialOverride& ov) { ov.detailUvMapMode = mapMode; });
		}

		bool clampToEdge = currentView.textureRepeatEnabled ? false : currentView.detailUvClampToEdge;
		ImGui::BeginDisabled(currentView.textureRepeatEnabled);
		if (ImGui::Checkbox("制限端 (no repeat)###Clamp edge (no repeat)", &clampToEdge))
		{
			EditSelectedDetailUv([&](PartMaterialOverride& ov) { ov.detailUvClampToEdge = clampToEdge; });
		}
		ImGui::EndDisabled();
		if (currentView.textureRepeatEnabled)
		{
			ImGui::TextDisabled("Material Repeat有効中は、Normal・Height・POMをWrapに固定してタイル境界を揃えます。");
		}
		ImGui::TextDisabled(
			"Shared Sheetは個別モデルのUVを無視し、Base・PBR・Normal・Height・POMで連続したワールド座標テクスチャを使います。");
	}

	void cmp_ModelRenderer::EditorDetailUv_Transform(const PartMaterialOverride& currentView)
	{
		float normalStrength = currentView.normalStrength;
		if (ImGui::DragFloat("法線強度###Normal Strength", &normalStrength, 0.01f, 0.0f, 4.0f, "%.2f"))
		{
			EditSelectedDetailUv([&](PartMaterialOverride& ov) { ov.normalStrength = normalStrength; });
		}

		// 内部は UV の倍率だが、見た目の模様の大きさ (= 1 / 倍率) で編集する。
		const DirectX::XMFLOAT2 uvScale = currentView.detailUvScale;
		float sizeVals[2] = {
			1.0f / std::max(std::fabs(uvScale.x), 1.0e-4f),
			1.0f / std::max(std::fabs(uvScale.y), 1.0e-4f)
		};
		if (ImGui::DragFloat2("パターンサイズ###Pattern Size", sizeVals, 0.01f, 0.001f, 1000.0f, "%.3f"))
		{
			const DirectX::XMFLOAT2 newScale{ 1.0f / std::max(sizeVals[0], 0.001f), 1.0f / std::max(sizeVals[1], 0.001f) };
			EditSelectedDetailUv([&](PartMaterialOverride& ov) { ov.detailUvScale = newScale; });
		}

		float offsetVals[2] = { currentView.detailUvOffset.x, currentView.detailUvOffset.y };
		if (ImGui::DragFloat2("パターンオフセット###Pattern Offset", offsetVals, 0.002f, -100.0f, 100.0f, "%.3f"))
		{
			EditSelectedDetailUv([&](PartMaterialOverride& ov) { ov.detailUvOffset = { offsetVals[0], offsetVals[1] }; });
		}

		float scrollVals[2] = { currentView.detailUvScrollSpeed.x, currentView.detailUvScrollSpeed.y };
		if (ImGui::DragFloat2("パターン Scroll / sec###Pattern Scroll / sec", scrollVals, 0.001f, -10.0f, 10.0f, "%.4f"))
		{
			EditSelectedDetailUv([&](PartMaterialOverride& ov) { ov.detailUvScrollSpeed = { scrollVals[0], scrollVals[1] }; });
		}
		ImGui::TextDisabled("パターンサイズを増やすと表示模様が大きくなります。");
	}

	void cmp_ModelRenderer::EditorDetailUv_QuickActions()
	{
		if (ImGui::Button("Detail UVをリセット###Reset Detail UV"))
		{
			EditSelectedDetailUv([](PartMaterialOverride& ov)
			{
				ov.detailUvMapMode = 0;
				ov.detailUvClampToEdge = false;
				ov.detailUvScale = { 1.0f, 1.0f };
				ov.detailUvOffset = { 0.0f, 0.0f };
				ov.detailUvScrollSpeed = { 0.0f, 0.0f };
			});
		}

		if (ImGui::Button("水法線プリセット###Water Normal Preset"))
		{
			EditSelectedDetailUv([](PartMaterialOverride& ov)
			{
				ov.detailUvMapMode = 2;
				ov.detailUvClampToEdge = false;
				ov.detailUvScale = { 0.12f, 0.12f };
				ov.detailUvOffset = { 0.0f, 0.0f };
				ov.detailUvScrollSpeed = { 0.04f, 0.02f };
				ov.normalStrength = 1.2f;
			});
		}

		if (ImGui::Button("合わせるへモデル###Fit to Model"))
		{
			// モデルの境界球が画像1枚にちょうど収まるよう、ローカル XY 投影で合わせる。
			auto fitData = GetModelDataShared();
			if (fitData && fitData->HasBounds())
			{
				const auto center = fitData->GetBoundsCenter();
				const float radius = std::max(fitData->GetBoundsRadius(), 1.0e-4f);
				const float scale = 1.0f / (radius * 2.0f);
				const DirectX::XMFLOAT2 fitScale{ scale, scale };
				const DirectX::XMFLOAT2 fitOffset{ 0.5f - center.x * scale, 0.5f - center.y * scale };
				EditSelectedDetailUv([&](PartMaterialOverride& ov)
				{
					ov.detailUvMapMode = 1;
					ov.detailUvClampToEdge = true;
					ov.detailUvScale = fitScale;
					ov.detailUvOffset = fitOffset;
					ov.detailUvScrollSpeed = { 0.0f, 0.0f };
				});
			}
		}
		ImGui::TextDisabled("Fit to ModelはローカルXY投影を使用し、画像端では座標を固定します。");
	}

	void cmp_ModelRenderer::EditorMaterial_Pom(const std::shared_ptr<ModelData>& data, const PartMaterialOverride& currentView, bool pomEnabled)
	{
		const auto& parts = data->GetMeshParts();
		if (ImGui::CollapsingHeader("POM設定###POM Settings", pomEnabled ? ImGuiTreeNodeFlags_DefaultOpen : 0))
		{
			if (!pomEnabled)
			{
				ImGui::TextDisabled("POMが無効です。高さに基づく奥行き設定を編集するには有効にしてください。");
			}
			else
			{
				if (ImGui::TreeNodeEx("基本操作###Basic Controls", ImGuiTreeNodeFlags_DefaultOpen))
				{
					float pomHeightScale = currentView.pomHeightScale;
					if (ImGui::DragFloat("POM 高さ拡大率###POM Height Scale", &pomHeightScale, 0.001f, 0.0f, 0.03f, "%.4f"))
					{
						ForEachSelectedPartOverride([&](PartMaterialOverride& ov, size_t)
						{
							ov.overridePomSettings = true;
							ov.pomHeightScale = pomHeightScale;
						});
						ApplyMaterialSettingsOnly();
					}

					float pomMinLayers = currentView.pomMinLayers;
					if (ImGui::DragFloat("POM 最小レイヤー###POM Min Layers", &pomMinLayers, 0.1f, 1.0f, 128.0f, "%.1f"))
					{
						ForEachSelectedPartOverride([&](PartMaterialOverride& ov, size_t)
						{
							ov.overridePomSettings = true;
							ov.pomMinLayers = pomMinLayers;
							if (ov.pomMaxLayers < ov.pomMinLayers) ov.pomMaxLayers = ov.pomMinLayers;
						});
						ApplyMaterialSettingsOnly();
					}

					float pomMaxLayers = currentView.pomMaxLayers;
					if (ImGui::DragFloat("POM 最大レイヤー###POM Max Layers", &pomMaxLayers, 0.1f, 1.0f, 128.0f, "%.1f"))
					{
						ForEachSelectedPartOverride([&](PartMaterialOverride& ov, size_t)
						{
							ov.overridePomSettings = true;
							ov.pomMaxLayers = pomMaxLayers;
							if (ov.pomMaxLayers < ov.pomMinLayers) ov.pomMinLayers = ov.pomMaxLayers;
						});
						ApplyMaterialSettingsOnly();
					}

					float pomMaxOffset = currentView.pomMaxTexCoordOffset;
					if (ImGui::DragFloat("POM 最大 UV オフセット###POM Max UV Offset", &pomMaxOffset, 0.001f, 0.0f, 0.02f, "%.4f"))
					{
						ForEachSelectedPartOverride([&](PartMaterialOverride& ov, size_t)
						{
							ov.overridePomSettings = true;
							ov.pomMaxTexCoordOffset = pomMaxOffset;
						});
						ApplyMaterialSettingsOnly();
					}
					ImGui::TreePop();
				}

				if (ImGui::TreeNode("診断情報###Diagnostics"))
				{
					if (m_editorTextureTargetPart >= 0 && m_editorTextureTargetPart < (int)parts.size())
					{
						const auto& part = parts[(size_t)m_editorTextureTargetPart];
						ImGui::Text("現在のテクスチャ  Base:%s  Normal:%s  Height:%s",
							part.material.GetBaseColorTexture() ? "Yes" : "No",
							part.material.GetNormalTexture() ? "Yes" : "No",
							part.material.GetHeightTexture() ? "Yes" : "No");

						if (part.material.GetHeightTexture() == nullptr)
						{
							ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.25f, 1.0f), "POM needs a height texture.");
						}
					}
					else
					{
						ImGui::TextDisabled("テクスチャ状態を確認するパーツを選んでください。");
					}
					ImGui::TreePop();
				}
			}
		}

	}

	bool cmp_ModelRenderer::EditorMaterial_Reset()
	{
		if (!ImGui::CollapsingHeader("/ Cleanupをリセット###Reset / Cleanup")) return false;
		if (ImGui::Button("選択中のマテリアル上書きをリセット###Reset Selected Material Overrides"))
		{
			ResetMaterialOverrides(false);
			return true;
		}
		if (ImGui::Button("すべてのマテリアル上書きをリセット###Reset All Material Overrides"))
		{
			ResetMaterialOverrides(true);
			return true;
		}
		return false;
	}

	void cmp_ModelRenderer::ResetMaterialOverrides(bool allParts)
	{
		// All Parts の時は一時的に選択を All Parts にして、テクスチャスロットを全パート分復元する。
		const int oldTargetPart = m_editorTextureTargetPart;
		if (allParts)
		{
			m_editorTextureTargetPart = -1;
			for (auto& ov : m_partOverrides)
				ov = PartMaterialOverride{};
		}
		else
		{
			ForEachSelectedPartOverride([](PartMaterialOverride& ov, size_t) { ov = PartMaterialOverride{}; });
		}
		for (int slot = 0; slot < 3; ++slot)
			RestoreTextureSlotForSelection(slot);
		m_editorTextureTargetPart = oldTargetPart;
		if (!path.empty())
			LoadModelFromPath(path);
	}

	// ---- マテリアル編集の補助 ----

	void cmp_ModelRenderer::CopySurfaceFromMaterial(PartMaterialOverride& ov, const Material& mat)
	{
		ov.baseColorFactor = mat.GetBaseColorFactor();
		ov.metallic = mat.GetMetallic();
		ov.roughness = mat.GetRoughness();
		ov.ior = mat.GetIOR();
		ov.specularStrength = mat.GetSpecularStrength();
		ov.aoStrength = mat.GetAOStrength();
		ov.clearcoat = mat.GetClearcoat();
		ov.transmission = mat.GetTransmission();
		ov.emissiveColor = mat.GetEmissive();
		ov.emissiveIntensity = 1.0f;
		ov.shadingModel = static_cast<int>(mat.GetShadingModel());
	}

	cmp_ModelRenderer::PartMaterialOverride& cmp_ModelRenderer::BeginPartSurfaceEdit(const std::vector<ModelData::MeshPart>& parts, size_t index)
	{
		// 一覧で触ったパートを、そのまま下のテクスチャ/UV/POMの編集対象にする。
		// ここを繋いでいないと、行の値だけ個別に変えたつもりでも Target Part は "All Parts" のままなので、
		// 続けてテクスチャを指定した瞬間に全パートへ適用されてしまう。
		m_editorTextureTargetPart = static_cast<int>(index);

		// Override が未設定のパートは、モデル本来の値を初期値にする (いきなり白いデフォルト値で上書きしない)。
		PartMaterialOverride& ov = m_partOverrides[index];
		if (!ov.overrideSurfaceSettings && !ov.overrideMaterialSettings)
		{
			const auto& mat = parts[index].material;
			CopySurfaceFromMaterial(ov, mat);
			ov.transparent = mat.IsTransparent();
			ov.overrideSurfaceSettings = true;
		}
		return ov;
	}

	cmp_ModelRenderer::PartMaterialOverride cmp_ModelRenderer::GetEffectiveOverrideForSelection(const ModelData& data) const
	{
		// 選択中のパート (All Parts なら先頭のパート) の、Override が無い項目をモデル本来の値で埋めたもの。
		const auto& parts = data.GetMeshParts();
		PartMaterialOverride result;
		if (parts.empty()) return result;
		const size_t index = (m_editorTextureTargetPart >= 0 && m_editorTextureTargetPart < static_cast<int>(parts.size()))
			? static_cast<size_t>(m_editorTextureTargetPart)
			: 0u;
		result = m_partOverrides[index];
		const auto& mat = parts[index].material;
		if (!result.overrideSurfaceSettings && !result.overrideMaterialSettings)
			CopySurfaceFromMaterial(result, mat);
		if (!result.overridePomSettings && !result.overrideMaterialSettings)
		{
			result.enablePOM = mat.IsParallaxOcclusionEnabled();
			result.pomHeightScale = mat.GetParallaxHeightScale();
			result.pomMinLayers = mat.GetParallaxMinLayers();
			result.pomMaxLayers = mat.GetParallaxMaxLayers();
			result.pomMaxTexCoordOffset = mat.GetParallaxMaxTexCoordOffset();
		}
		if (!result.overrideDetailUvSettings && !result.overrideMaterialSettings)
		{
			result.normalStrength = mat.GetNormalMapStrength();
			result.detailUvMapMode = static_cast<int>(mat.GetDetailUvMapMode());
			result.detailUvClampToEdge = mat.GetDetailUvClampToEdge();
			result.detailUvScale = mat.GetDetailUvScale();
			result.detailUvOffset = mat.GetDetailUvOffset();
			result.detailUvScrollSpeed = mat.GetDetailUvScrollSpeed();
		}
		if (!result.overrideTextureRegionSettings && !result.overrideMaterialSettings)
		{
			result.textureUvMin = mat.GetTextureUvRegionMin();
			result.textureUvMax = mat.GetTextureUvRegionMax();
			result.textureUvRotationDegrees = DirectX::XMConvertToDegrees(mat.GetTextureUvRotationRadians());
			result.textureFlipX = mat.GetTextureUvFlipX();
			result.textureFlipY = mat.GetTextureUvFlipY();
			result.textureRepeatEnabled = mat.GetTextureUvRepeatEnabled();
			result.textureRepeatX = static_cast<int>(mat.GetTextureUvRepeatX());
			result.textureRepeatY = static_cast<int>(mat.GetTextureUvRepeatY());
			result.baseTextureBrightness = mat.GetBaseTextureBrightness();
		}
		return result;
	}

	const std::string& cmp_ModelRenderer::GetOverrideTexturePath(const PartMaterialOverride& ov, int kind)
	{
		switch (kind)
		{
		case 0: return ov.baseColorTexturePath;
		case 1: return ov.normalTexturePath;
		default: return ov.heightTexturePath;
		}
	}

	std::string cmp_ModelRenderer::GetSelectionTexturePathSummary(int kind) const
	{
		// 1パート選択ならそのパス。All Parts なら全パートで同じ時だけそのパス、違えば "(multiple values)"。
		if (m_editorTextureTargetPart >= 0 && m_editorTextureTargetPart < static_cast<int>(m_partOverrides.size()))
			return GetOverrideTexturePath(m_partOverrides[static_cast<size_t>(m_editorTextureTargetPart)], kind);
		if (m_partOverrides.empty()) return {};
		const std::string& first = GetOverrideTexturePath(m_partOverrides.front(), kind);
		for (const auto& ov : m_partOverrides)
		{
			if (GetOverrideTexturePath(ov, kind) != first)
				return "(multiple values)";
		}
		return first;
	}

	void cmp_ModelRenderer::ClearTexturePathFromSelection(int kind)
	{
		ForEachSelectedPartOverride([&](PartMaterialOverride& ov, size_t)
		{
			switch (kind)
			{
			case 0: ov.baseColorTexturePath.clear(); break;
			case 1: ov.normalTexturePath.clear(); break;
			case 2: ov.heightTexturePath.clear(); break;
			default: break;
			}
		});
		// クリア時はこのテクスチャスロットだけを復元する。
		// モデル全体を再読み込みすると、ファイル選択後にエディタが固まったように感じる。
		RestoreTextureSlotForSelection(kind);
	}

	void cmp_ModelRenderer::ApplySurfacePresetToSelection(const DirectX::XMFLOAT4& baseColor, float metallicValue, float roughnessValue,
		float iorValue, float specularValue, float aoValue, float clearcoatValue, float transmissionValue,
		const DirectX::XMFLOAT3& emissiveColorValue, float emissiveIntensityValue, Material::ShadingModel shadingModelValue)
	{
		ForEachSelectedPartOverride([&](PartMaterialOverride& ov, size_t)
		{
			ov.overrideSurfaceSettings = true;
			ov.baseColorFactor = baseColor;
			ov.metallic = metallicValue;
			ov.roughness = roughnessValue;
			ov.ior = iorValue;
			ov.specularStrength = specularValue;
			ov.aoStrength = aoValue;
			ov.clearcoat = clearcoatValue;
			ov.transmission = transmissionValue;
			ov.emissiveColor = emissiveColorValue;
			ov.emissiveIntensity = emissiveIntensityValue;
			ov.shadingModel = static_cast<int>(shadingModelValue);
		});
		ApplyMaterialSettingsOnly();
	}

	bool cmp_ModelRenderer::DrawTextureSlotEditor(const char* treeLabel, const char* statusLabel, int kind,
		const char* emptyText, bool enabledControls, const char* disabledMessage)
	{
		// テクスチャを差し替えた/外した時は true を返す (呼び出し側は parts の参照を捨てて描画を終える)。
		if (!ImGui::TreeNodeEx(treeLabel, ImGuiTreeNodeFlags_DefaultOpen)) return false;
		bool handledAndShouldReturn = false;

		const std::string path = GetSelectionTexturePathSummary(kind);
		ImGui::TextWrapped("%s: %s", statusLabel, path.empty() ? emptyText : path.c_str());
		if (disabledMessage && !enabledControls)
			ImGui::TextDisabled("%s", disabledMessage);

		ImGui::PushID(kind);
		if (enabledControls)
		{
			const std::string selectLabel = std::string("Select ") + treeLabel + "...";
			if (ImGui::Button(selectLabel.c_str()))
			{
				std::string pick = BuildModelLocalTextureDialogStartPath(path);
				if (OpenTextureFileDialog(pick))
					handledAndShouldReturn = ApplyTextureOverrideToSelection(kind, pick);
			}
			ImGui::SameLine();
			const std::string clearLabel = std::string("Clear ") + treeLabel;
			if (ImGui::Button(clearLabel.c_str()))
			{
				ClearTexturePathFromSelection(kind);
				handledAndShouldReturn = true;
			}
		}
		else
		{
			ImGui::TextDisabled("この機能が無効なため操作できません。");
		}
		ImGui::PopID();
		ImGui::TreePop();
		return handledAndShouldReturn;
	}

	void cmp_ModelRenderer::EditorSection_Animation()
	{
		EditorAnimation_SourceSection();

		auto data = GetModelDataShared();
		if (!data) return;
		const auto& anims = data->GetAnimations();
		if (anims.empty() || !ImGui::CollapsingHeader("アニメーション / 動き###Animation / Motion")) return;

		EditorAnimation_PreviewControls(anims);
		EditorAnimation_AutoLocomotion(anims);

		if (ImGui::Button("モーションを再生###Play Motion")) PlaySelectedAnimation(true);
		ImGui::SameLine();
		if (ImGui::Button("Motionを停止###Stop Motion")) StopSelectedAnimation();
		if (!GetModelWorkShared())
		{
			ImGui::TextDisabled("PlayModelWork が未生成です。");
		}

		EditorAnimation_MotionCues(anims);
	}

	std::string cmp_ModelRenderer::AnimationClipLabel(const std::vector<ModelData::AnimationClip>& anims, int index)
	{
		const auto& clip = anims[static_cast<size_t>(index)];
		return clip.name.empty() ? ("Animation " + std::to_string(index)) : clip.name;
	}

	// クリップを選ぶ Combo。選び直したら outIndex に入れて true。allowNone なら先頭に「(none)」(-1) を出す。
	bool cmp_ModelRenderer::DrawAnimationClipCombo(const char* label, const std::vector<ModelData::AnimationClip>& anims, int currentIndex,
		const char* emptyPreview, bool allowNone, bool showDuration, int& outIndex)
	{
		const bool hasCurrent = currentIndex >= 0 && currentIndex < static_cast<int>(anims.size());
		const std::string preview = hasCurrent ? AnimationClipLabel(anims, currentIndex) : std::string(emptyPreview);
		if (!ImGui::BeginCombo(label, preview.c_str())) return false;

		bool changed = false;
		if (allowNone && ImGui::Selectable("なし###(none)", currentIndex < 0))
		{
			outIndex = -1;
			changed = true;
		}
		for (int i = 0; i < static_cast<int>(anims.size()); ++i)
		{
			std::string itemLabel = AnimationClipLabel(anims, i);
			const float duration = anims[static_cast<size_t>(i)].duration;
			if (showDuration && duration > 0.0f)
			{
				itemLabel += "  [" + std::to_string(duration).substr(0, 4) + "s]";
			}
			const bool selected = (i == currentIndex);
			if (ImGui::Selectable(itemLabel.c_str(), selected))
			{
				outIndex = i;
				changed = true;
			}
			if (selected) ImGui::SetItemDefaultFocus();
		}
		ImGui::EndCombo();
		return changed;
	}

	// 外部 Animation Set / Retarget。別の glTF/glb のアニメーションをボーン名で現在のモデルへ当てる。
	void cmp_ModelRenderer::EditorAnimation_SourceSection()
	{
		if (!ImGui::CollapsingHeader("アニメーション設定 / Retarget###Animation Set / Retarget", ImGuiTreeNodeFlags_DefaultOpen)) return;

		ImGui::TextWrapped("別のglTF/glbに入っているAnimationを、ボーン名で現在のモデルへ適用します。同じ人型SkeletonならモデルごとにAnimationを複製する必要はありません。");
		if (animationSourcePath.empty()) ImGui::TextDisabled("アニメーション元: (none)");
		else ImGui::TextWrapped("アニメーション元: %s", animationSourcePath.c_str());

		if (ImGui::Button("アニメーションセットを選択...###Select Animation Set..."))
		{
			std::string pick = animationSourcePath.empty() ? std::string("Asset/Model/") : animationSourcePath;
			if (OpenModelFileDialog(pick)) ApplyAnimationSourceFromPath(pick, true);
		}
		ImGui::SameLine();
		if (ImGui::Button("アニメーションセットを再読み込み###Reload Animation Set")) ReloadAnimationSource();
		ImGui::SameLine();
		if (ImGui::Button("アニメーションセットをクリア###Clear Animation Set")) ClearAnimationSourceAndReloadModel();

		ImGui::Checkbox("Replace モデル animations###Replace model animations", &animationSourceReplaceExisting);
		ImGui::SameLine();
		ImGui::Checkbox("クリップ名を簡略化###Simplify clip names", &animationSourceSimplifyNames);
		ImGui::Checkbox("ボーンの平行移動を取り込む###Import bone translation", &animationSourceIncludeTranslation);
		ImGui::SameLine();
		ImGui::Checkbox("取り込み拡大率###Import scale", &animationSourceIncludeScale);
		ImGui::Checkbox("ルートモーションを保持###Keep root motion", &animationSourceKeepRootMotion);
		ImGui::SameLine();
		ImGui::Checkbox("自動 translation 拡大率###Auto translation scale", &animationSourceAutoTranslationScale);
		ImGui::SetNextItemWidth(160.0f);
		ImGui::DragFloat(animationSourceAutoTranslationScale ? "Translation Scale Multiplier" : "Translation Scale",
			&animationSourceTranslationScale, 0.01f, 0.0001f, 100.0f, "%.3f");
		ImGui::TextDisabled("設定変更後は Reload Animation Set を押してください。Root Motion OFFではECS/物理側の移動を優先します。");

		// 読み込み結果の報告。
		const auto& report = m_animationImportReport;
		if (m_animationSourceLoaded)
		{
			ImGui::TextColored(ImVec4(0.35f, 0.9f, 0.45f, 1.0f),
				"Imported %d / %d clips, matched bones %d / %d, translation x%.3f",
				report.importedClipCount, report.sourceClipCount,
				report.matchedAnimatedNodeCount, report.sourceAnimatedNodeCount,
				report.appliedTranslationScale);
		}
		if (!report.error.empty())
		{
			ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "%s", report.error.c_str());
		}
		if (!report.warning.empty())
		{
			ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.2f, 1.0f), "%s", report.warning.c_str());
		}
		if (report.missingAnimatedNodeCount > 0)
		{
			ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.2f, 1.0f), "Missing animated bones: %d", report.missingAnimatedNodeCount);
			if (ImGui::TreeNode("見つからないボーン名###Missing bone names"))
			{
				for (const auto& name : report.missingNodeNames) ImGui::BulletText("%s", name.c_str());
				ImGui::TreePop();
			}
		}
	}

	// エディタでの試し再生に使うクリップの選択。
	void cmp_ModelRenderer::EditorAnimation_PreviewControls(const std::vector<ModelData::AnimationClip>& anims)
	{
		if (m_editorSelectedAnimationIndex < 0 || m_editorSelectedAnimationIndex >= static_cast<int>(anims.size()))
			m_editorSelectedAnimationIndex = 0;

		int picked = m_editorSelectedAnimationIndex;
		if (DrawAnimationClipCombo("Motion", anims, m_editorSelectedAnimationIndex, "(none)", false, false, picked))
		{
			m_editorSelectedAnimationIndex = picked;
			if (m_editorAutoPlayOnSelect) PlaySelectedAnimation(true);
		}
		ImGui::Checkbox("ループ動き###Loop Motion", &m_editorAnimationLoop);
		ImGui::SameLine();
		ImGui::Checkbox("自動 Play ON 選択###Auto Play on Select", &m_editorAutoPlayOnSelect);
		ImGui::DragFloat("エディタブレンド###Editor Blend", &m_editorMotionBlendSeconds, 0.01f, 0.0f, 2.0f, "%.2f 秒");
	}

	// Transform の実移動量から Idle / Walk / Run / Jump / Fall / Land を自動で選ぶ設定。
	void cmp_ModelRenderer::EditorAnimation_AutoLocomotion(const std::vector<ModelData::AnimationClip>& anims)
	{
		if (!ImGui::TreeNodeEx("自動 Locomotion###Automatic Locomotion", ImGuiTreeNodeFlags_DefaultOpen)) return;

		ImGui::Checkbox("自動モーションを有効化###Enable Auto Motion", &autoMotionEnabled);
		ImGui::SameLine();
		if (ImGui::Button("人型アニメーションを自動割り当て###Auto Assign Humanoid Clips"))
		{
			AutoAssignHumanoidMotions();
			ResetAutoMotionRuntime();
		}
		ImGui::TextDisabled("Transformの実移動量から Idle / Walk / Run / Jump / Fall / Land を自動選択します。");

		ImGui::DragFloat("Walk しきい値###Walk Threshold", &autoMotionWalkThreshold, 0.01f, 0.0f, 100.0f, "%.2f");
		ImGui::DragFloat("実行しきい値###Run Threshold", &autoMotionRunThreshold, 0.05f, 0.0f, 100.0f, "%.2f");
		if (autoMotionRunThreshold < autoMotionWalkThreshold) autoMotionRunThreshold = autoMotionWalkThreshold;
		ImGui::DragFloat("ジャンプしきい値###Jump Threshold", &autoMotionJumpThreshold, 0.05f, 0.0f, 100.0f, "%.2f");
		ImGui::DragFloat("Fall しきい値###Fall Threshold", &autoMotionFallThreshold, 0.05f, 0.0f, 100.0f, "%.2f");
		ImGui::DragFloat("Land 垂直しきい値###Land Vertical Threshold", &autoMotionLandThreshold, 0.01f, 0.0f, 10.0f, "%.2f");
		ImGui::DragFloat("速度の平滑化###Velocity Smoothing", &autoMotionVelocitySmoothing, 0.1f, 0.0f, 60.0f, "%.1f");
		ImGui::Text("実行時: %s  Horizontal %.2f  Vertical %.2f%s",
			AutoMotionStateLabel(m_autoMotionCurrentState),
			m_autoMotionHorizontalSpeed,
			m_autoMotionVerticalSpeed,
			m_autoMotionOverrideActive ? "  [Cue Override]" : "");

		DrawAutoMotionSlot("Idle", autoMotionIdle, anims);
		DrawAutoMotionSlot("Walk", autoMotionWalk, anims);
		DrawAutoMotionSlot("Run", autoMotionRun, anims);
		DrawAutoMotionSlot("Jump", autoMotionJump, anims);
		DrawAutoMotionSlot("Fall", autoMotionFall, anims);
		DrawAutoMotionSlot("Land", autoMotionLand, anims);
		ImGui::TreePop();
	}

	void cmp_ModelRenderer::DrawAutoMotionSlot(const char* label, AutoMotionSlot& slot, const std::vector<ModelData::AnimationClip>& anims)
	{
		ImGui::PushID(label);
		ImGui::TextUnformatted(label);
		ImGui::SameLine(85.0f);
		ImGui::SetNextItemWidth(260.0f);
		int picked = -1;
		if (DrawAnimationClipCombo("Motion", anims, ResolveAutoMotionAnimationIndex(slot), "(none)", true, false, picked))
		{
			slot.motionIndex = picked;
			if (picked >= 0) slot.motionName = anims[static_cast<size_t>(picked)].name;
			else slot.motionName.clear();
		}
		ImGui::SameLine();
		ImGui::Checkbox("ループ###Loop", &slot.loop);
		ImGui::SetNextItemWidth(110.0f);
		ImGui::DragFloat("速度###Speed", &slot.speed, 0.01f, 0.0f, 8.0f, "%.2f x");
		ImGui::SameLine();
		ImGui::SetNextItemWidth(110.0f);
		ImGui::DragFloat("ブレンド###Blend", &slot.blendSeconds, 0.01f, 0.0f, 2.0f, "%.2f s");
		ImGui::PopID();
	}

	// Motion Cue。NodeGraph からは Cue 名だけを呼び、対象 Motion や Loop / Speed / Blend などはここで管理する。
	void cmp_ModelRenderer::EditorAnimation_MotionCues(const std::vector<ModelData::AnimationClip>& anims)
	{
		ImGui::SeparatorText("モーションCue");
		ImGui::TextWrapped("NodeGraphからはMotion Cue名だけを呼びます。対象Motion、Loop、Restart、Speed、Blend、Cooldownはここで管理します。");

		if (ImGui::Button("+ Cue追加")) AddMotionCue("NewMotionCue");
		ImGui::SameLine();
		if (ImGui::Button("+ 選択中MotionからCue追加")) AddMotionCueFromAnimation(m_editorSelectedAnimationIndex);
		ImGui::SameLine();
		if (ImGui::Button("全MotionからCue作成"))
		{
			for (int i = 0; i < static_cast<int>(anims.size()); ++i) AddMotionCueFromAnimation(i);
		}
		if (ImGui::Button("全停止")) RequestStopAllMotions();
		ImGui::SameLine();
		if (ImGui::Button("全Cue削除"))
		{
			motionCues.clear();
			RequestStopAllMotions();
		}

		if (motionCues.empty())
		{
			ImGui::TextDisabled("Cueはまだありません。必要な分だけ「+ Cue追加」で作成してください。");
			return;
		}

		for (size_t i = 0; i < motionCues.size(); ++i)
		{
			ImGui::PushID(static_cast<int>(i));
			const bool deleteRequested = DrawMotionCueEditor(motionCues[i], anims);
			ImGui::PopID();
			if (deleteRequested)
			{
				motionCues.erase(motionCues.begin() + static_cast<std::ptrdiff_t>(i));
				break;
			}
		}
	}

	// Cue 1つ分の編集欄。削除ボタンが押されたら true。
	bool cmp_ModelRenderer::DrawMotionCueEditor(MotionCue& cue, const std::vector<ModelData::AnimationClip>& anims)
	{
		std::string header = cue.name.empty() ? "Cue" : cue.name;
		if (!cue.enabled) header += "  [無効]";

		const bool open = ImGui::TreeNodeEx("キュー###cue", ImGuiTreeNodeFlags_DefaultOpen, "%s", header.c_str());
		ImGui::SameLine();
		if (ImGui::SmallButton("再生")) cue.requestPlay = true;
		ImGui::SameLine();
		if (ImGui::SmallButton("停止")) cue.requestStop = true;
		ImGui::SameLine();
		const bool deleteRequested = ImGui::SmallButton("削除");
		if (!open) return deleteRequested;

		ImGui::Checkbox("Cue有効", &cue.enabled);
		ImGui::InputText("Cue名", &cue.name);
		int picked = -1;
		if (DrawAnimationClipCombo("Motion", anims, ResolveMotionCueAnimationIndex(cue), "未設定", false, true, picked))
		{
			ApplyAnimationToMotionCue(cue, picked);
		}
		ImGui::Checkbox("ループ###Loop", &cue.loop);
		ImGui::SameLine();
		ImGui::Checkbox("再開始###Restart", &cue.restart);
		ImGui::Checkbox("自動Motionを一時停止", &cue.blockAutoMotion);
		if (cue.blockAutoMotion)
		{
			ImGui::SameLine();
			ImGui::Checkbox("完了後に自動へ戻す", &cue.returnToAutoMotion);
		}
		ImGui::DragFloat("開始時間###Start Time", &cue.startTime, 0.01f, 0.0f, 120.0f, "%.2f 秒");
		ImGui::DragFloat("速度###Speed", &cue.speed, 0.01f, 0.0f, 8.0f, "%.2f x");
		ImGui::DragFloat("ブレンド###Blend", &cue.blendSeconds, 0.01f, 0.0f, 2.0f, "%.2f 秒");
		ImGui::DragFloat("クールダウン", &cue.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
		if (cue.runtimeCooldown > 0.0f)
		{
			ImGui::Text("クールダウン: %.2f", cue.runtimeCooldown);
		}
		if (ResolveMotionCueAnimationIndex(cue) < 0)
		{
			ImGui::TextDisabled("Motionが未設定、または現在のモデルに存在しません。");
		}
		ImGui::TreePop();
		return deleteRequested;
	}

	void cmp_ModelRenderer::EditorSection_Lod()
		{
			{
				ImGui::SeparatorText("詳細LOD／Meshlet LOD");
				ImGui::SeparatorText("モデル LOD / Meshlet Hierarchy LOD");
				ImGui::Checkbox("モデル切替LODを有効化###Enable model-switch LOD", &enableModelLod);
			ImGui::TextDisabled("Model LODは別々のglTF/glbファイルを選びます。下のMeshlet階層LODは選択中モデル内のMeshlet範囲を選びます。");

			const char* forceItems[] = { "自動", "LOD0", "LOD1", "LOD2" };
			int forceCombo = std::clamp(forcedLod + 1, 0, 3);
			if (ImGui::Combo("モデル LOD forced モード###Model LOD forced mode", &forceCombo, forceItems, IM_ARRAYSIZE(forceItems)))
			{
				forcedLod = forceCombo - 1;
			}
			ImGui::DragFloat("モデル LOD1 切替距離###Model LOD1 switch distance", &lod1Distance, 0.5f, 0.0f, 10000.0f, "%.1f");
			ImGui::DragFloat("モデル LOD2 切替距離###Model LOD2 switch distance", &lod2Distance, 0.5f, 0.0f, 10000.0f, "%.1f");
			if (lod2Distance < lod1Distance + 0.01f) lod2Distance = lod1Distance + 0.01f;
			ImGui::DragFloat("モデル LOD 遷移 / ヒステリシス###Model LOD transition / hysteresis", &lodHysteresis, 0.1f, 0.0f, 1000.0f, "%.1f");

			ImGui::SeparatorText("Meshlet階層LOD");
			ImGui::Checkbox("meshlet hierarchy LODを有効化###Enable meshlet hierarchy LOD", &enableMeshletHierarchyLod);
			ImGui::TextDisabled("LOD0は全Meshletを使用し、LOD1/LOD2はメッシュ内部に生成した少数の代表Meshletを使用します。");
			int meshletForceCombo = std::clamp(forcedMeshletLod + 1, 0, 3);
			if (ImGui::Combo("Meshlet LOD forced モード###Meshlet LOD forced mode", &meshletForceCombo, forceItems, IM_ARRAYSIZE(forceItems)))
			{
				forcedMeshletLod = meshletForceCombo - 1;
			}
			ImGui::DragFloat("Meshlet LOD1 切替距離###Meshlet LOD1 switch distance", &meshletLod1Distance, 0.5f, 0.0f, 10000.0f, "%.1f");
			ImGui::DragFloat("Meshlet LOD2 切替距離###Meshlet LOD2 switch distance", &meshletLod2Distance, 0.5f, 0.0f, 10000.0f, "%.1f");
			if (meshletLod2Distance < meshletLod1Distance + 0.01f) meshletLod2Distance = meshletLod1Distance + 0.01f;
			ImGui::DragFloat("Meshlet LODの遷移・ヒステリシス###Meshlet LOD transition / hysteresis", &meshletLodHysteresis, 0.1f, 0.0f, 1000.0f, "%.1f");

			ImGui::DragFloat("影 LOD バイアス###Shadow LOD bias", &shadowLodBias, 0.1f, -2.0f, 2.0f, "%.1f");
			ImGui::Checkbox("デバッグ色調選択中 LOD###Debug tint selected LOD", &enableLodDebugTint);
			ImGui::Text("モデル LOD availability: LOD0=%s  LOD1=%s  LOD2=%s",
				HasLodModel(0) ? "ready" : "missing",
				HasLodModel(1) ? "ready" : "missing",
				HasLodModel(2) ? "ready" : "missing");
			ImGui::Text("モデル LOD runtime: request=LOD%d  selected=LOD%d  draw=LOD%d  distance=%.2f",
				m_runtimeRequestedLod,
				m_runtimeSelectedLod,
				m_runtimeDrawLod,
				m_runtimeLodCameraDistance);
			ImGui::Text("実行時Meshlet LOD: 要求=LOD%d / 描画=LOD%d",
				m_runtimeRequestedMeshletLod,
				m_runtimeMeshletLod);
			ImGui::TextWrapped("LODの状態: %s", m_runtimeLodMessage.c_str());
			if (m_runtimeLodFallback)
			{
				ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.2f, 1.0f), "Requested model LOD was not available, so renderer fell back to a lower loaded LOD.");
			}
			if (enableLodDebugTint)
			{
				ImGui::TextDisabled("デバッグ色: LOD0は元の色、LOD1は暖色、LOD2は青。Shadow/Velocityパスには色を付けません。");
			}

			auto drawLodSlot = [&](int lodIndex, std::string& lodPath, ModelHandle& lodModel)
			{
				ImGui::PushID(lodIndex);
				ImGui::Text("LOD%dモデル: %s", lodIndex, std::holds_alternative<std::monostate>(lodModel) ? "(none)" : "(set)");
				if (lodPath.empty()) ImGui::TextDisabled("パス: 未指定");
				else ImGui::TextWrapped("パス: %s", lodPath.c_str());
				if (ImGui::Button("LOD Model...を選択###Select LOD Model..."))
				{
					std::string pick = lodPath.empty() ? std::string("Asset/Model/") : lodPath;
					if (OpenModelFileDialog(pick))
					{
						LoadLodModelFromPath(lodIndex, pick);
					}
				}
				ImGui::SameLine();
				if (ImGui::Button("LODを再読み込み###Reload LOD"))
				{
					if (!lodPath.empty()) LoadLodModelFromPath(lodIndex, lodPath);
				}
				ImGui::SameLine();
				if (ImGui::Button("LODをクリア###Clear LOD"))
				{
					ClearLodModel(lodIndex);
				}
				ImGui::PopID();
			};
				drawLodSlot(1, lod1Path, lod1Model);
				drawLodSlot(2, lod2Path, lod2Model);
			}
		}

	void cmp_ModelRenderer::EditorSection_Render()
		{
			{
				ImGui::SeparatorText("描画設定");
				ImGui::TextUnformatted("描画フェーズ");

				const auto phases = magic_enum::enum_values<DrawPhase3D>();
				const auto names = magic_enum::enum_names<DrawPhase3D>();
				std::vector<const char*> items;
				for (auto& n : names) items.push_back(n.data());

				for (size_t i = 0; i < phases.size(); ++i)
				{
					// None is not a real bit and Shadow is exposed separately below.
					if (phases[i] == DrawPhase3D::None || phases[i] == DrawPhase3D::Shadow) continue;
					bool checked = (drawPhase & phases[i]) != DrawPhase3D::None;
					if (ImGui::Checkbox(items[i], &checked))
					{
						if (checked) drawPhase |= phases[i];
						else drawPhase = static_cast<DrawPhase3D>(
							static_cast<int>(drawPhase) & ~static_cast<int>(phases[i]));
					}
				}

				bool castShadow = (drawPhase & DrawPhase3D::Shadow) != DrawPhase3D::None;
				if (ImGui::Checkbox("影を落とす###Cast Shadow", &castShadow))
				{
					if (castShadow) drawPhase |= DrawPhase3D::Shadow;
					else drawPhase = static_cast<DrawPhase3D>(
						static_cast<int>(drawPhase) & ~static_cast<int>(DrawPhase3D::Shadow));
				}
				ImGui::Checkbox("Receive 影###Receive Shadow", &receiveShadow);
				ImGui::Checkbox("キャラクターとして照らす###Suppress Shadow Outline", &suppressShadowOutline);
				if (ImGui::IsItemHovered()) ImGui::SetTooltip("体全体をカメラ側から均一に照らし、影の境界線（青い線）も出しません。床には光が漏れません（プレイヤー向け）。");

				float c[4]{ color.x, color.y, color.z, color.w };
				if (ImGui::ColorEdit4("色###Color", c))
				{
					color = { c[0], c[1], c[2], c[3] };
				}

				if (ImGui::TreeNode("環境の浮遊モーション###Ambient Float Motion"))
				{
					ImGui::Checkbox("有効##AmbientVisual", &ambientVisualEnabled);
					ImGui::Checkbox("浮遊モーション###Float Motion", &ambientFloatEnabled);
					float amp[3]{ ambientFloatAmplitude.x, ambientFloatAmplitude.y, ambientFloatAmplitude.z };
					if (ImGui::DragFloat3("浮遊振幅###Float Amplitude", amp, 0.005f, -2.0f, 2.0f, "%.3f"))
						ambientFloatAmplitude = { amp[0], amp[1], amp[2] };
					ImGui::SliderFloat("Float 周波数 Hz###Float Frequency Hz", &ambientFloatFrequencyHz, 0.0f, 3.0f, "%.2f");
					ImGui::SliderFloat("浮遊位相###Float Phase", &ambientFloatPhaseRadians, -DirectX::XM_2PI, DirectX::XM_2PI, "%.2f");
					ImGui::TextDisabled("不透明描画専用です。Transform・Collider・アニメーションのルートは変更しません。");
					ImGui::TreePop();
				}
			}
		}
}
