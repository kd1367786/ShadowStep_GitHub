#include "Pch.h"
#include "Scr/Common/Render/cmp_Polygon3DRenderer.h"
#include <imgui_stdlib.h>

#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"

// ---- ヘッダーから移動したInspector補助処理 ----

void ECS::cmp_Polygon3DRenderer::DrawPhaseEditor()
{
	ImGui::SeparatorText("描画 Phase");
	const auto phases = magic_enum::enum_values<DrawPhase3D>();
	const auto names = magic_enum::enum_names<DrawPhase3D>();
	for (size_t i = 0; i < phases.size(); ++i)
	{
		if (phases[i] == DrawPhase3D::None) continue;
		bool checked = (drawPhase & phases[i]) != DrawPhase3D::None;
		if (ImGui::Checkbox(std::string(names[i]).c_str(), &checked))
		{
			if (checked)
			{
				drawPhase = static_cast<DrawPhase3D>(static_cast<std::uint32_t>(drawPhase) | static_cast<std::uint32_t>(phases[i]));
			}
			else
			{
				drawPhase = static_cast<DrawPhase3D>(static_cast<std::uint32_t>(drawPhase) & ~static_cast<std::uint32_t>(phases[i]));
			}
		}
		if (i + 1 < phases.size()) ImGui::SameLine();
	}
	if (drawPhase == DrawPhase3D::None)
	{
		ImGui::TextColored(ImVec4(1, 0.35f, 0.25f, 1), "No draw phase selected.");
	}
}

void ECS::cmp_Polygon3DRenderer::DrawVertexEditor()
{
	ImGui::SeparatorText("頂点");
	int count = static_cast<int>(vertices.size());
	if (ImGui::InputInt("頂点数###Vertex Count", &count))
	{
		count = std::clamp(count, 3, 66);
		const size_t oldSize = vertices.size();
		vertices.resize(static_cast<size_t>(count));
		if (vertices.size() > oldSize)
		{
			for (size_t i = oldSize; i < vertices.size(); ++i)
			{
				vertices[i].position = { 0.0f, 0.0f, 0.0f };
				vertices[i].uv = { 0.5f, 0.5f };
			}
		}
		if (autoUvFromBounds) AssignAutoUvFromBounds();
		meshDirty = true;
	}

	if (ImGui::Button("Vertexを追加###Add Vertex"))
	{
		if (vertices.size() < 66)
		{
			vertices.push_back({ {0.0f, 0.0f, 0.0f}, {0.5f, 0.5f} });
			if (autoUvFromBounds) AssignAutoUvFromBounds();
			meshDirty = true;
		}
	}
	ImGui::SameLine();
	if (ImGui::Button("Lastを削除###Remove Last"))
	{
		if (vertices.size() > 3)
		{
			vertices.pop_back();
			if (autoUvFromBounds) AssignAutoUvFromBounds();
			meshDirty = true;
		}
	}
	ImGui::SameLine();
	if (ImGui::Button("Meshを再生成###Rebuild Mesh"))
	{
		meshDirty = true;
		EnsureMeshBuilt();
	}

	for (size_t i = 0; i < vertices.size(); ++i)
	{
		ImGui::PushID(static_cast<int>(i));
		bool changed = false;
		ImGui::Text("%zu", i);
		ImGui::SameLine();
		changed |= ImGui::DragFloat3("位置###Pos", &vertices[i].position.x, 0.01f, -10000.0f, 10000.0f, "%.3f");
		if (!autoUvFromBounds)
		{
			changed |= ImGui::DragFloat2("UV", &vertices[i].uv.x, 0.001f, -8.0f, 8.0f, "%.3f");
		}
		if (changed)
		{
			if (autoUvFromBounds) AssignAutoUvFromBounds();
			meshDirty = true;
		}
		ImGui::PopID();
	}
}



// ---- エディタ表示・保存/読込 ----

void ECS::cmp_Polygon3DRenderer::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["color"] = Json::array({ color.x, color.y, color.z, color.w });
	json["drawPhase"] = static_cast<std::uint32_t>(drawPhase);
	json["doubleSided"] = doubleSided;
	json["texturePath"] = texturePath;
	json["autoUvFromBounds"] = autoUvFromBounds;
	json["showVertexEditor"] = showVertexEditor;
	json["vertices"] = Json::array();
	for (const auto& v : vertices)
	{
		Json item;
		item["x"] = v.position.x;
		item["y"] = v.position.y;
		item["z"] = v.position.z;
		item["u"] = v.uv.x;
		item["v"] = v.uv.y;
		json["vertices"].push_back(item);
	}
}

void ECS::cmp_Polygon3DRenderer::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	drawPhase = static_cast<DrawPhase3D>(json.value("drawPhase", static_cast<std::uint32_t>(drawPhase)));
	doubleSided = json.value("doubleSided", doubleSided);
	texturePath = json.value("texturePath", texturePath);
	autoUvFromBounds = json.value("autoUvFromBounds", autoUvFromBounds);
	showVertexEditor = json.value("showVertexEditor", showVertexEditor);

	if (json.contains("color") && json["color"].is_array() && json["color"].size() >= 4)
	{
		color.x = json["color"][0].get<float>();
		color.y = json["color"][1].get<float>();
		color.z = json["color"][2].get<float>();
		color.w = json["color"][3].get<float>();
	}

	if (json.contains("vertices") && json["vertices"].is_array())
	{
		vertices.clear();
		for (const auto& n : json["vertices"])
		{
			if (!n.is_object()) continue;
			Vertex3D v{};
			v.position.x = n.value("x", 0.0f);
			v.position.y = n.value("y", 0.0f);
			v.position.z = n.value("z", 0.0f);
			v.uv.x = n.value("u", 0.0f);
			v.uv.y = n.value("v", 0.0f);
			vertices.push_back(v);
		}
	}

	meshDirty = true;
	textureDirty = !texturePath.empty();
	m_editorLastTextureLoadFailed = false;
	EnsureValidGeometry();
	if (!texturePath.empty())
	{
		LoadTextureFromPath(texturePath);
	}
	else
	{
		texture.reset();
		polygon.SetExternalTexture(nullptr);
	}
}

void ECS::cmp_Polygon3DRenderer::ExposeToEditor()
{
	if (!texture && !texturePath.empty() && !m_editorLastTextureLoadFailed)
	{
		LoadTextureFromPath(texturePath);
	}

	ImGui::Checkbox("有効###Enabled", &enabled);
	ImGui::ColorEdit4("色###Color", &color.x);
	DrawPhaseEditor();
	ImGui::Checkbox("両面描画###Double Sided", &doubleSided);
	if (ImGui::IsItemDeactivatedAfterEdit()) meshDirty = true;

	ImGui::SeparatorText("テクスチャ");
	ImGui::InputText("テクスチャパス###Texture Path", &texturePath);
	if (ImGui::IsItemDeactivatedAfterEdit())
	{
		texturePath = NormalizeSlashes(texturePath);
		textureDirty = true;
		m_editorLastTextureLoadFailed = false;
	}
	if (ImGui::Button("Browse テクスチャ###Browse Texture"))
	{
		std::string selected;
		if (OpenTextureFileDialog(selected))
		{
			LoadTextureFromPath(selected);
		}
	}
	ImGui::SameLine();
	if (ImGui::Button("読み込み###Load"))
	{
		LoadTextureFromPath(texturePath);
	}
	ImGui::SameLine();
	if (ImGui::Button("クリア###Clear"))
	{
		texturePath.clear();
		texture.reset();
		polygon.SetExternalTexture(nullptr);
		m_editorLastTextureLoadFailed = false;
	}
	if (m_editorLastTextureLoadFailed)
	{
		ImGui::TextColored(ImVec4(1, 0.35f, 0.25f, 1), "Texture load failed or unsupported path.");
	}

	ImGui::SeparatorText("3D多角形");
	static int presetSides = 6;
	static float presetRadius = 0.5f;
	static float presetWidth = 1.0f;
	static float presetHeight = 1.0f;
	ImGui::DragFloat("プリセット幅###Preset Width", &presetWidth, 0.01f, 0.001f, 100.0f);
	ImGui::DragFloat("プリセット高さ###Preset Height", &presetHeight, 0.01f, 0.001f, 100.0f);
	if (ImGui::Button("Quadをリセット###Reset Quad")) ResetToQuad(presetWidth, presetHeight);
	ImGui::SameLine();
	if (ImGui::Button("Triangleをリセット###Reset Triangle")) ResetToTriangle(std::max(presetWidth, presetHeight) * 0.5f);
	ImGui::DragInt("プリセット Sides###Preset Sides", &presetSides, 1.0f, 3, 64);
	ImGui::DragFloat("プリセット半径###Preset Radius", &presetRadius, 0.01f, 0.001f, 100.0f);
	if (ImGui::Button("正多角形をリセット###Reset Regular Polygon")) ResetToRegularPolygon(presetSides, presetRadius);

	bool autoUv = autoUvFromBounds;
	if (ImGui::Checkbox("自動 UV から XY Bounds###Auto UV From XY Bounds", &autoUv))
	{
		autoUvFromBounds = autoUv;
		if (autoUvFromBounds) AssignAutoUvFromBounds();
		meshDirty = true;
	}
	ImGui::Checkbox("頂点エディタを表示###Show Vertex Editor", &showVertexEditor);

	if (showVertexEditor)
	{
		DrawVertexEditor();
	}

	if (textureDirty && !texturePath.empty())
	{
		LoadTextureFromPath(texturePath);
	}

	ImGui::TextWrapped("3D空間に描く画像ポリゴンです。Transformで位置・回転・拡縮できます。obj_Polygon と同じ StandardShader::DrawPolygon 経路です。");
}

namespace HRGen_cmp_Polygon3DRenderer
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_Polygon3DRenderer);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 313;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Render;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_Polygon3DRenderer>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e))
		{
			w.Emplace<ECS::TransformComponent>(e);
		}
		if (!w.Has<ECS::cmp_Polygon3DRenderer>(e))
		{
			w.Emplace<ECS::cmp_Polygon3DRenderer>(e);
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<ECS::cmp_Polygon3DRenderer>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_Polygon3DRenderer>(e))
		{
			c->ExposeToEditor();
		}
	}

	static bool Save(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_Polygon3DRenderer>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_Polygon3DRenderer>(e);
		if (!c) c = w.Emplace<ECS::cmp_Polygon3DRenderer>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_Polygon3DRenderer(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_Polygon3DRenderer,
		HRGen_cmp_Polygon3DRenderer::kCategory,
		HRGen_cmp_Polygon3DRenderer::kOrder,
		&HRGen_cmp_Polygon3DRenderer::Has,
		&HRGen_cmp_Polygon3DRenderer::Add,
		&HRGen_cmp_Polygon3DRenderer::Remove,
		&HRGen_cmp_Polygon3DRenderer::Draw);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_Polygon3DRenderer::kTypeKey,
		HRGen_cmp_Polygon3DRenderer::kOrder,
		ownerId,
		&HRGen_cmp_Polygon3DRenderer::Has,
		&HRGen_cmp_Polygon3DRenderer::Add,
		&HRGen_cmp_Polygon3DRenderer::Save,
		&HRGen_cmp_Polygon3DRenderer::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_Polygon3DRenderer::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_Polygon3DRenderer::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
