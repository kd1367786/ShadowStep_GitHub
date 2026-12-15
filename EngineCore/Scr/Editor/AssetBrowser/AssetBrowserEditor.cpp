#include "AssetBrowserEditor.h"
#include "Framework/Core/ExceptionDiagnostics.h"

#include "Editor/Selection/EditorSelection.h"
#include "Editor/UndoRedo/EditorUndoRedo.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/Platform/Win32PathUtils.h"

#if defined(_MSC_VER)
#pragma execution_character_set("utf-8")
#endif

namespace
{
	constexpr const char* kAssetPayloadType = "ASSET_BROWSER_ITEM";
	constexpr const char* kModelRendererKey = "cmp_ModelRenderer";
	constexpr const char* kSpriteRendererKey = "cmp_SpriteRenderer";
	constexpr const char* kPolygon3DRendererKey = "cmp_Polygon3DRenderer";
	constexpr float kDefaultModelDropDistance = 10.0f;
	constexpr float kRayDistance = 2000.0f;
	constexpr int kMaxFolderTreeDepth = 8;
	constexpr int kMaxModelPreviewTriangles = 24000;
	constexpr int kMaxModelPreviewWireTriangles = 2500;
	constexpr int kMaxModelThumbnailTriangles = 4500;
	constexpr int kMaxModelThumbnailWireTriangles = 0;
	bool g_assetBrowserModelPreviewWireOverlay = false;

	std::string NormalizeSlashes(std::string value)
	{
		for (char& c : value)
		{
			if (c == '\\') c = '/';
		}
		return value;
	}

	std::string ToLowerAscii(std::string value)
	{
		std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c)
		{
			return static_cast<char>(std::tolower(c));
		});
		return value;
	}

	bool ContainsCaseInsensitive(const std::string& haystack, const std::string& needle)
	{
		if (needle.empty()) return true;
		return ToLowerAscii(haystack).find(ToLowerAscii(needle)) != std::string::npos;
	}

	bool IsSupportedModelExt(const std::string& ext)
	{
		const std::string e = ToLowerAscii(ext);
		return e == ".gltf" || e == ".glb";
	}

	bool IsSupportedTextureExt(const std::string& ext)
	{
		const std::string e = ToLowerAscii(ext);
		return e == ".png" || e == ".jpg" || e == ".jpeg" || e == ".bmp" ||
			   e == ".tga" || e == ".dds" || e == ".tif" || e == ".tiff";
	}

	bool LooksLikeEcsObjectJson(const std::filesystem::path& path)
	{
		if (ToLowerAscii(path.extension().string()) != ".json") return false;

		try
		{
			std::ifstream ifs(path);
			if (!ifs.is_open()) return false;

			std::string head;
			head.resize(2048);
			ifs.read(head.data(), static_cast<std::streamsize>(head.size()));
			head.resize(static_cast<size_t>((std::max)(std::streamsize(0), ifs.gcount())));

			return head.find("ecsObjectSet") != std::string::npos ||
				   head.find("editorECSObject") != std::string::npos ||
				   head.find("\"components\"") != std::string::npos;
		}
		catch (...)
		{
			return false;
		}
	}

	std::filesystem::path ResolveProjectPath(const std::string& pathUtf8)
	{
		std::filesystem::path path = Win32PathUtils::Utf8ToFsPath(pathUtf8);
		if (path.is_relative())
		{
			const auto root = Win32PathUtils::GetProjectRootPath();
			if (!root.empty()) path = root / path;
		}
		return path.lexically_normal();
	}

	std::string MakeProjectRelativePath(const std::filesystem::path& path)
	{
		const auto root = Win32PathUtils::GetProjectRootPath();
		std::string out;
		if (!root.empty())
		{
			out = Win32PathUtils::MakeRelativeUtf8PathNoThrow(path, root);
		}
		if (out.empty())
		{
			out = Win32PathUtils::FsPathToUtf8Generic(path.lexically_normal());
		}
		return NormalizeSlashes(out);
	}

	template<size_t N>
	void CopyStringToFixed(char (&dst)[N], const std::string& src)
	{
		if constexpr (N > 0)
		{
			std::snprintf(dst, N, "%s", src.c_str());
		}
	}

	const char* KindLabel(AssetBrowserEditor::AssetKind kind)
	{
		switch (kind)
		{
		case AssetBrowserEditor::AssetKind::Folder: return "Folder";
		case AssetBrowserEditor::AssetKind::Model: return "Model";
		case AssetBrowserEditor::AssetKind::Texture: return "Texture";
		case AssetBrowserEditor::AssetKind::EcsObjectJson: return "ECS Object";
		default: return "Unknown";
		}
	}

	ImVec4 KindColor(AssetBrowserEditor::AssetKind kind)
	{
		switch (kind)
		{
		case AssetBrowserEditor::AssetKind::Folder: return ImVec4(0.96f, 0.78f, 0.38f, 1.0f);
		case AssetBrowserEditor::AssetKind::Model: return ImVec4(0.45f, 0.72f, 1.00f, 1.0f);
		case AssetBrowserEditor::AssetKind::Texture: return ImVec4(0.60f, 0.92f, 0.62f, 1.0f);
		case AssetBrowserEditor::AssetKind::EcsObjectJson: return ImVec4(1.00f, 0.78f, 0.42f, 1.0f);
		default: return ImVec4(0.70f, 0.70f, 0.70f, 1.0f);
		}
	}

	const char* ViewModeLabel(AssetBrowserEditor::ViewMode mode)
	{
		switch (mode)
		{
		case AssetBrowserEditor::ViewMode::Models: return "Models";
		case AssetBrowserEditor::ViewMode::Textures: return "Textures";
		case AssetBrowserEditor::ViewMode::EcsObjects: return "ECS Objects";
		default: return "All";
		}
	}

	const char* TextureCreateModeLabel(AssetBrowserEditor::TextureCreateMode mode)
	{
		switch (mode)
		{
		case AssetBrowserEditor::TextureCreateMode::Polygon3D: return "3D Polygon";
		default: return "Sprite2D";
		}
	}

	bool BuildRayFromViewport(float viewportX, float viewportY, float viewportW, float viewportH,
		Math::Vector3& outOrigin, Math::Vector3& outDir)
	{
		const Camera* camera = Camera::GetActiveCamera();
		if (!camera) return false;
		if (viewportW <= 1.0f || viewportH <= 1.0f) return false;

		const ImVec2 mouse = ImGui::GetIO().MousePos;
		const float localX = (mouse.x - viewportX) / viewportW;
		const float localY = (mouse.y - viewportY) / viewportH;
		if (!std::isfinite(localX) || !std::isfinite(localY)) return false;

		const float ndcX = localX * 2.0f - 1.0f;
		const float ndcY = 1.0f - localY * 2.0f;

		const DirectX::XMMATRIX view = static_cast<DirectX::XMMATRIX>(camera->GetCameraViewMatrix());
		const DirectX::XMMATRIX proj = static_cast<DirectX::XMMATRIX>(camera->GetProjMatrix());
		const DirectX::XMMATRIX invVP = DirectX::XMMatrixInverse(nullptr, view * proj);

		DirectX::XMVECTOR nearPoint = DirectX::XMVectorSet(ndcX, ndcY, 0.0f, 1.0f);
		DirectX::XMVECTOR farPoint = DirectX::XMVectorSet(ndcX, ndcY, 1.0f, 1.0f);
		nearPoint = DirectX::XMVector4Transform(nearPoint, invVP);
		farPoint = DirectX::XMVector4Transform(farPoint, invVP);

		DirectX::XMFLOAT4 near4{};
		DirectX::XMFLOAT4 far4{};
		DirectX::XMStoreFloat4(&near4, nearPoint);
		DirectX::XMStoreFloat4(&far4, farPoint);
		if (std::abs(near4.w) <= 0.000001f || std::abs(far4.w) <= 0.000001f) return false;

		outOrigin = Math::Vector3(near4.x / near4.w, near4.y / near4.w, near4.z / near4.w);
		const Math::Vector3 farWorld(far4.x / far4.w, far4.y / far4.w, far4.z / far4.w);
		outDir = farWorld - outOrigin;
		if (outDir.LengthSquared() <= 0.000001f) return false;
		outDir.Normalize();
		return true;
	}

	Math::Vector3 RoundToIntegerDropPosition(const Math::Vector3& value)
	{
		auto roundFinite = [](float v) -> float
		{
			return std::isfinite(v) ? std::round(v) : 0.0f;
		};
		return Math::Vector3(roundFinite(value.x), roundFinite(value.y), roundFinite(value.z));
	}

	Math::Vector3 Resolve3DDropPosition(float viewportX, float viewportY, float viewportW, float viewportH)
	{
		Math::Vector3 rayOrigin{};
		Math::Vector3 rayDir{};
		if (!BuildRayFromViewport(viewportX, viewportY, viewportW, viewportH, rayOrigin, rayDir))
		{
			return Math::Vector3::Zero;
		}

		const Math::Vector3 rayEnd = rayOrigin + rayDir * kRayDistance;
		Physics::RaycastHit hit{};
		if (Physics::PhysicsWorld::Instance().RaycastIgnoringUserByGroupOnly(
			DirectX::XMFLOAT3(rayOrigin.x, rayOrigin.y, rayOrigin.z),
			DirectX::XMFLOAT3(rayEnd.x, rayEnd.y, rayEnd.z),
			hit,
			nullptr,
			Physics::CollisionGroup::All,
			static_cast<std::uint32_t>(Physics::CollisionType::All)))
		{
			return Math::Vector3(hit.point.x, hit.point.y, hit.point.z);
		}

		if (std::abs(rayDir.y) > 0.000001f)
		{
			const float t = -rayOrigin.y / rayDir.y;
			if (t > 0.0f && std::isfinite(t))
			{
				return rayOrigin + rayDir * t;
			}
		}

		return rayOrigin + rayDir * kDefaultModelDropDistance;
	}

	Math::Vector3 Resolve2DDropPosition(float viewportX, float viewportY, float viewportW, float viewportH)
	{
		const ImVec2 mouse = ImGui::GetIO().MousePos;
		float deviceW = 1280.0f;
		float deviceH = 720.0f;

		try
		{
			deviceW = static_cast<float>((std::max)(1u, Dx12Device::Instance().GetWidth()));
			deviceH = static_cast<float>((std::max)(1u, Dx12Device::Instance().GetHeight()));
		}
		catch (...)
		{
			static std::atomic_flag s_exceptionReported = ATOMIC_FLAG_INIT;
			Debug::LogCaughtExceptionOnceNoThrow(s_exceptionReported, "AssetBrowserEditor", "デバイス寸法の取得（既定サイズを使用）");
		}

		const float localX = (mouse.x - viewportX) / (std::max)(1.0f, viewportW);
		const float localY = (mouse.y - viewportY) / (std::max)(1.0f, viewportH);
		return Math::Vector3((localX - 0.5f) * deviceW, (0.5f - localY) * deviceH, 0.0f);
	}

	bool AddComponentByFactory(ECS::World& world, ECS::Entity entity, const char* key, const Json& data)
	{
		ECS::ECSComponentFactory::Entry entry{};
		if (!ECS::ECSComponentFactory::Instance().TryGet(key, entry)) return false;
		if (entry.create) entry.create(world, entity);
		if (entry.load) entry.load(world, entity, data);
		return entry.has ? entry.has(world, entity) : true;
	}

	std::string FileStemDisplayName(const std::string& path)
	{
		try
		{
			const auto fs = Win32PathUtils::Utf8ToFsPath(path);
			std::string stem = Win32PathUtils::FsPathToUtf8Generic(fs.stem());
			if (!stem.empty()) return stem;
		}
		catch (...) { Debug::LogCaughtExceptionNoThrow("AssetBrowser", "ファイル名の解析"); }
		return path;
	}

	float GetTextureAspectNoThrow(const std::string& path)
	{
		try
		{
			auto tex = AssetsDX12::Instance().LoadTexture(ResolveProjectPath(path));
			if (tex)
			{
				uint32_t w = 0;
				uint32_t h = 0;
				tex->GetSize(w, h);
				if (w > 0 && h > 0) return static_cast<float>(w) / static_cast<float>(h);
			}
		}
		catch (...) { Debug::LogCaughtExceptionNoThrow("AssetBrowser", "テクスチャ比率の取得"); }
		return 1.0f;
	}

	AssetBrowserEditor::DropResult CreateModelEntity(const AssetBrowserEditor::DragPayload& payload,
		float viewportX, float viewportY, float viewportW, float viewportH)
	{
		AssetBrowserEditor::DropResult result{};
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene)
		{
			result.message = "No current scene.";
			return result;
		}

		ECS::World& world = scene->GetECS();
		ECS::ECSObject& obj = scene->CreateECSGameObject(FileStemDisplayName(payload.path));
		const ECS::Entity entity = obj.Handle();

		auto* tr = world.Get<ECS::TransformComponent>(entity);
		if (!tr) tr = world.Emplace<ECS::TransformComponent>(entity);
		if (tr)
		{
			const Math::Vector3 p = RoundToIntegerDropPosition(Resolve3DDropPosition(viewportX, viewportY, viewportW, viewportH));
			tr->transform.position = p;
			tr->transform.scale = Math::Vector3(1.0f, 1.0f, 1.0f);
			tr->hasParent = false;
			tr->parent = {};
			tr->dirty = true;
			tr->transform.MarkDirty();
		}

		Json renderer;
		renderer["enabled"] = true;
		renderer["path"] = NormalizeSlashes(payload.path);
		renderer["drawPhase"] = static_cast<std::uint32_t>(DrawPhase3D::Lit);
		renderer["color"] = Json::array({ 1.0f, 1.0f, 1.0f, 1.0f });
		const bool added = AddComponentByFactory(world, entity, kModelRendererKey, renderer);
		if (!added)
		{
			scene->DeleteEditorECSObject(entity, false, nullptr);
			result.message = "cmp_ModelRenderer is not registered yet. HotReload DLL may not be loaded.";
			return result;
		}

		EditorSelection::SelectEcs(entity);
		EditorUndoRedo::Instance().RecordECSObjectCreated(entity, true, "Drop Model Asset");
		result.created = true;
		result.message = "Created model entity.";
		return result;
	}

	AssetBrowserEditor::DropResult CreateTextureSpriteEntity(const AssetBrowserEditor::DragPayload& payload,
		float viewportX, float viewportY, float viewportW, float viewportH)
	{
		AssetBrowserEditor::DropResult result{};
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene)
		{
			result.message = "No current scene.";
			return result;
		}

		ECS::World& world = scene->GetECS();
		ECS::ECSObject& obj = scene->CreateECSGameObject(FileStemDisplayName(payload.path));
		const ECS::Entity entity = obj.Handle();

		auto* tr = world.Get<ECS::TransformComponent>(entity);
		if (!tr) tr = world.Emplace<ECS::TransformComponent>(entity);
		if (tr)
		{
			const Math::Vector3 p = RoundToIntegerDropPosition(Resolve2DDropPosition(viewportX, viewportY, viewportW, viewportH));
			tr->transform.position = p;
			tr->transform.scale = Math::Vector3(1.0f, 1.0f, 1.0f);
			tr->hasParent = false;
			tr->parent = {};
			tr->dirty = true;
			tr->transform.MarkDirty();
		}

		Json sprite;
		sprite["enabled"] = true;
		sprite["texturePath"] = NormalizeSlashes(payload.path);
		sprite["color"] = Json::array({ 1.0f, 1.0f, 1.0f, 1.0f });
		sprite["hasRect"] = false;
		sprite["layer"] = 0;
		const bool added = AddComponentByFactory(world, entity, kSpriteRendererKey, sprite);
		if (!added)
		{
			scene->DeleteEditorECSObject(entity, false, nullptr);
			result.message = "cmp_SpriteRenderer is not registered yet. HotReload DLL may not be loaded.";
			return result;
		}

		EditorSelection::SelectEcs(entity);
		EditorUndoRedo::Instance().RecordECSObjectCreated(entity, true, "Drop Texture Asset");
		result.created = true;
		result.message = "Created sprite entity.";
		return result;
	}

	AssetBrowserEditor::DropResult CreateTexturePolygonEntity(const AssetBrowserEditor::DragPayload& payload,
		float viewportX, float viewportY, float viewportW, float viewportH)
	{
		AssetBrowserEditor::DropResult result{};
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene)
		{
			result.message = "No current scene.";
			return result;
		}

		ECS::World& world = scene->GetECS();
		ECS::ECSObject& obj = scene->CreateECSGameObject(FileStemDisplayName(payload.path));
		const ECS::Entity entity = obj.Handle();

		auto* tr = world.Get<ECS::TransformComponent>(entity);
		if (!tr) tr = world.Emplace<ECS::TransformComponent>(entity);
		if (tr)
		{
			const Math::Vector3 p = RoundToIntegerDropPosition(Resolve3DDropPosition(viewportX, viewportY, viewportW, viewportH));
			tr->transform.position = p;
			tr->transform.scale = Math::Vector3(1.0f, 1.0f, 1.0f);
			tr->hasParent = false;
			tr->parent = {};
			tr->dirty = true;
			tr->transform.MarkDirty();
		}

		const float aspect = (std::max)(0.05f, (std::min)(20.0f, GetTextureAspectNoThrow(payload.path)));
		const float w = (aspect >= 1.0f) ? 1.0f : aspect;
		const float h = (aspect >= 1.0f) ? (1.0f / aspect) : 1.0f;
		const float hw = w * 0.5f;
		const float hh = h * 0.5f;

		Json polygon;
		polygon["enabled"] = true;
		polygon["texturePath"] = NormalizeSlashes(payload.path);
		polygon["drawPhase"] = static_cast<std::uint32_t>(DrawPhase3D::Unlit);
		polygon["color"] = Json::array({ 1.0f, 1.0f, 1.0f, 1.0f });
		polygon["doubleSided"] = true;
		polygon["autoUvFromBounds"] = false;
		polygon["showVertexEditor"] = true;
		polygon["vertices"] = Json::array();
		auto addVertex = [&](float x, float y, float z, float u, float v)
		{
			Json vertex;
			vertex["x"] = x;
			vertex["y"] = y;
			vertex["z"] = z;
			vertex["u"] = u;
			vertex["v"] = v;
			polygon["vertices"].push_back(vertex);
		};
		addVertex(-hw,  hh, 0.0f, 0.0f, 0.0f);
		addVertex( hw,  hh, 0.0f, 1.0f, 0.0f);
		addVertex( hw, -hh, 0.0f, 1.0f, 1.0f);
		addVertex(-hw, -hh, 0.0f, 0.0f, 1.0f);

		const bool added = AddComponentByFactory(world, entity, kPolygon3DRendererKey, polygon);
		if (!added)
		{
			scene->DeleteEditorECSObject(entity, false, nullptr);
			result.message = "cmp_Polygon3DRenderer is not registered yet. HotReload DLL may not be loaded.";
			return result;
		}

		EditorSelection::SelectEcs(entity);
		EditorUndoRedo::Instance().RecordECSObjectCreated(entity, true, "Drop Texture Polygon Asset");
		result.created = true;
		result.message = "Created 3D polygon texture entity.";
		return result;
	}

	AssetBrowserEditor::DropResult CreateTextureEntity(const AssetBrowserEditor::DragPayload& payload,
		float viewportX, float viewportY, float viewportW, float viewportH)
	{
		const auto mode = static_cast<AssetBrowserEditor::TextureCreateMode>(payload.textureCreateMode);
		if (mode == AssetBrowserEditor::TextureCreateMode::Polygon3D)
		{
			return CreateTexturePolygonEntity(payload, viewportX, viewportY, viewportW, viewportH);
		}
		return CreateTextureSpriteEntity(payload, viewportX, viewportY, viewportW, viewportH);
	}

	AssetBrowserEditor::DropResult CreateEcsObjectFromJson(const AssetBrowserEditor::DragPayload& payload,
		float viewportX, float viewportY, float viewportW, float viewportH)
	{
		AssetBrowserEditor::DropResult result{};
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene)
		{
			result.message = "No current scene.";
			return result;
		}

		ECS::Entity root{};
		ECS::ECSObject* restored = scene->LoadECSObjectJsonFile(payload.path, &root);
		if (!restored || !root.IsValid())
		{
			result.message = "Failed to load ECS object json.";
			return result;
		}

		if (auto* tr = scene->GetECS().Get<ECS::TransformComponent>(root))
		{
			const Math::Vector3 p = RoundToIntegerDropPosition(Resolve3DDropPosition(viewportX, viewportY, viewportW, viewportH));

			// 個別保存に焼き込まれた回転・Scale・shearを維持し、配置座標だけを変更する。
			Math::Matrix placedRootMatrix = tr->transform.GetLocalMatrixSM();
			placedRootMatrix._41 = p.x;
			placedRootMatrix._42 = p.y;
			placedRootMatrix._43 = p.z;
			placedRootMatrix._44 = 1.0f;

			tr->hasParent = false;
			tr->parent = {};
			tr->transform.SetParent(nullptr);
			tr->transform.SetLocalMatrix(placedRootMatrix);
			tr->dirty = true;
			tr->transform.MarkDirty();
		}

		EditorSelection::SelectEcs(root);
		EditorUndoRedo::Instance().RecordECSObjectCreated(root, true, "Drop ECS Object Asset");
		result.created = true;
		result.message = "Loaded ECS object.";
		return result;
	}

	void DrawCenteredTextInRect(ImDrawList* drawList, const ImVec2& min, const ImVec2& max, const char* text, ImU32 color)
	{
		if (!drawList || !text) return;
		const ImVec2 textSize = ImGui::CalcTextSize(text);
		const ImVec2 pos(
			min.x + ((max.x - min.x) - textSize.x) * 0.5f,
			min.y + ((max.y - min.y) - textSize.y) * 0.5f);
		drawList->AddText(pos, color, text);
	}

	void DrawFileIcon(ImDrawList* drawList, const ImVec2& min, const ImVec2& max, AssetBrowserEditor::AssetKind kind)
	{
		if (!drawList) return;
		const ImVec4 tint = KindColor(kind);
		const ImU32 col = ImGui::ColorConvertFloat4ToU32(tint);
		const ImU32 soft = ImGui::ColorConvertFloat4ToU32(ImVec4(tint.x, tint.y, tint.z, 0.18f));
		drawList->AddRectFilled(min, max, soft, 6.0f);
		drawList->AddRect(min, max, col, 6.0f, 0, 2.0f);

		if (kind == AssetBrowserEditor::AssetKind::Folder)
		{
			const float w = max.x - min.x;
			const float h = max.y - min.y;
			const ImVec2 tabMin(min.x + w * 0.15f, min.y + h * 0.22f);
			const ImVec2 tabMax(min.x + w * 0.47f, min.y + h * 0.38f);
			const ImVec2 bodyMin(min.x + w * 0.12f, min.y + h * 0.34f);
			const ImVec2 bodyMax(max.x - w * 0.12f, max.y - h * 0.18f);
			drawList->AddRectFilled(tabMin, tabMax, col, 4.0f);
			drawList->AddRectFilled(bodyMin, bodyMax, col, 5.0f);
			return;
		}

		if (kind == AssetBrowserEditor::AssetKind::Model)
		{
			const float w = max.x - min.x;
			const float h = max.y - min.y;

			// Draw the model glyph in the visual center of the thumbnail area.
			// The 3D cube has depth only to the lower side, so using the raw rect
			// center makes it look as if it has slipped down and can overlap the
			// file name.  Keep the cube smaller and anchor it slightly above center.
			const float cx = min.x + w * 0.5f;
			const float cy = min.y + h * 0.39f;
			const float sx = w * 0.24f;
			const float sy = h * 0.17f;
			const float depth = h * 0.20f;

			const ImVec2 top0(cx,          cy - sy - depth * 0.36f);
			const ImVec2 top1(cx + sx,     cy - depth * 0.10f);
			const ImVec2 top2(cx,          cy + sy - depth * 0.36f);
			const ImVec2 top3(cx - sx,     cy - depth * 0.10f);

			const ImVec2 bot1(top1.x, top1.y + depth);
			const ImVec2 bot2(top2.x, top2.y + depth);
			const ImVec2 bot3(top3.x, top3.y + depth);

			const ImU32 faceA = ImGui::ColorConvertFloat4ToU32(ImVec4(tint.x, tint.y, tint.z, 0.28f));
			const ImU32 faceB = ImGui::ColorConvertFloat4ToU32(ImVec4(tint.x, tint.y, tint.z, 0.20f));
			const ImU32 faceC = ImGui::ColorConvertFloat4ToU32(ImVec4(tint.x, tint.y, tint.z, 0.14f));

			drawList->AddQuadFilled(top0, top1, top2, top3, faceA);
			drawList->AddQuadFilled(top1, bot1, bot2, top2, faceB);
			drawList->AddQuadFilled(top2, bot2, bot3, top3, faceC);

			drawList->AddLine(top0, top1, col, 2.0f); drawList->AddLine(top1, top2, col, 2.0f);
			drawList->AddLine(top2, top3, col, 2.0f); drawList->AddLine(top3, top0, col, 2.0f);
			drawList->AddLine(top1, bot1, col, 2.0f); drawList->AddLine(top2, bot2, col, 2.0f);
			drawList->AddLine(top3, bot3, col, 2.0f); drawList->AddLine(bot1, bot2, col, 2.0f);
			drawList->AddLine(bot2, bot3, col, 2.0f);
			return;
		}

		DrawCenteredTextInRect(drawList, min, max, KindLabel(kind), col);
	}

	DirectX::XMFLOAT3 TransformPoint(const DirectX::XMFLOAT3& p, DirectX::FXMMATRIX m)
	{
		DirectX::XMFLOAT3 out{};
		DirectX::XMStoreFloat3(&out, DirectX::XMVector3TransformCoord(DirectX::XMLoadFloat3(&p), m));
		return out;
	}

	bool IsDirectoryUsable(const std::filesystem::path& path)
	{
		std::error_code ec;
		return std::filesystem::exists(path, ec) && std::filesystem::is_directory(path, ec);
	}

	size_t NextUtf8Boundary(const std::string& text, size_t pos)
	{
		if (pos >= text.size()) return text.size();

		const unsigned char lead = static_cast<unsigned char>(text[pos]);
		size_t length = 1;
		if ((lead & 0xE0u) == 0xC0u) length = 2;
		else if ((lead & 0xF0u) == 0xE0u) length = 3;
		else if ((lead & 0xF8u) == 0xF0u) length = 4;

		if (pos + length > text.size()) return pos + 1;
		for (size_t i = 1; i < length; ++i)
		{
			const unsigned char continuation = static_cast<unsigned char>(text[pos + i]);
			if ((continuation & 0xC0u) != 0x80u) return pos + 1;
		}
		return pos + length;
	}

	size_t FitUtf8Prefix(const std::string& text, size_t start, float maxWidth, float reservedWidth = 0.0f)
	{
		if (start >= text.size()) return text.size();
		const float usableWidth = (std::max)(1.0f, maxWidth - reservedWidth);
		size_t best = start;
		size_t cursor = start;
		while (cursor < text.size())
		{
			const size_t next = NextUtf8Boundary(text, cursor);
			const float width = ImGui::CalcTextSize(text.data() + start, text.data() + next).x;
			if (width > usableWidth) break;
			best = next;
			cursor = next;
		}

		// 極端に狭い場合でも、UTF-8の1文字だけは表示対象にする。
		if (best == start) best = NextUtf8Boundary(text, start);
		return best;
	}

	size_t PreferAssetNameBreak(const std::string& text, size_t start, size_t fittedEnd)
	{
		size_t preferred = start;
		size_t cursor = start;
		while (cursor < fittedEnd)
		{
			const size_t next = NextUtf8Boundary(text, cursor);
			if (next == cursor + 1)
			{
				const char c = text[cursor];
				if (c == '_' || c == '-' || c == '.' || c == '/' || c == '\\' || c == ' ')
				{
					preferred = next;
				}
			}
			cursor = next;
		}

		// 行の前半で切れ過ぎる場合は、幅いっぱいの位置を優先する。
		const size_t fittedBytes = fittedEnd - start;
		if (preferred == start || preferred - start < fittedBytes / 2) return fittedEnd;
		return preferred;
	}

	struct AssetLabelLines
	{
		std::string first;
		std::string second;
		bool truncated = false;
	};

	AssetLabelLines MakeAssetLabelLines(const std::string& text, float maxWidth)
	{
		AssetLabelLines result{};
		if (text.empty()) return result;

		if (ImGui::CalcTextSize(text.c_str()).x <= maxWidth)
		{
			result.first = text;
			return result;
		}

		size_t firstEnd = FitUtf8Prefix(text, 0, maxWidth);
		firstEnd = PreferAssetNameBreak(text, 0, firstEnd);
		result.first = text.substr(0, firstEnd);

		size_t secondStart = firstEnd;
		while (secondStart < text.size() && text[secondStart] == ' ') ++secondStart;
		if (secondStart >= text.size()) return result;

		const char* ellipsis = "...";
		const float ellipsisWidth = ImGui::CalcTextSize(ellipsis).x;
		if (ImGui::CalcTextSize(text.data() + secondStart, text.data() + text.size()).x <= maxWidth)
		{
			result.second = text.substr(secondStart);
			return result;
		}

		size_t secondEnd = FitUtf8Prefix(text, secondStart, maxWidth, ellipsisWidth);
		secondEnd = PreferAssetNameBreak(text, secondStart, secondEnd);
		result.second = text.substr(secondStart, secondEnd - secondStart) + ellipsis;
		result.truncated = secondEnd < text.size();
		return result;
	}

	void DrawAssetTooltip(const std::string& displayName, const char* kindLabel, const std::string& path, bool folder)
	{
		constexpr float tooltipTextWidth = 430.0f;
		ImGui::BeginTooltip();

		// Tooltipは自動幅のままだと長いパスを1文字幅まで縮める場合がある。
		// 先に表示幅を確保してから、その幅で名前とパスを折り返す。
		const ImVec2 cursor = ImGui::GetCursorPos();
		ImGui::Dummy(ImVec2(tooltipTextWidth, 0.0f));
		ImGui::SetCursorPos(cursor);
		ImGui::PushTextWrapPos(cursor.x + tooltipTextWidth);
		ImGui::TextUnformatted(displayName.c_str());
		ImGui::TextDisabled("%s", kindLabel);
		ImGui::Separator();
		ImGui::TextUnformatted(path.c_str());
		if (folder)
		{
			ImGui::TextDisabled("ダブルクリックで開きます。");
		}
		ImGui::PopTextWrapPos();
		ImGui::EndTooltip();
	}
}

void AssetBrowserEditor::Init()
{
	m_currentFolder = m_rootFolder;
	InvalidateFolderTreeCache();
	RefreshAssetList();
}

void AssetBrowserEditor::DrawUI()
{
	ImGui::Begin("アセットブラウザ###Asset Browser");

	// 以前の大型レイアウトで保存された親ウィンドウの横スクロールを残さない。
	// 3ペインの見た目は維持し、幅だけを現在のウィンドウ内へ収める。
	ImGui::SetScrollX(0.0f);

	DrawToolbar();
	ImGui::Separator();

	const float totalW = (std::max)(1.0f, ImGui::GetContentRegionAvail().x);
	const float spacing = ImGui::GetStyle().ItemSpacing.x;
	const float panesW = (std::max)(1.0f, totalW - spacing * 2.0f);

	float folderW = (std::clamp)(panesW * 0.22f, 130.0f, 220.0f);
	float previewW = (std::clamp)(panesW * 0.28f, 180.0f, 360.0f);
	float fileW = panesW - folderW - previewW;

	// 狭いDockでも親ウィンドウを横スクロールさせず、中央の一覧を優先して残す。
	if (fileW < 170.0f)
	{
		float shortage = 170.0f - fileW;
		const float previewShrink = (std::min)(shortage, (std::max)(0.0f, previewW - 145.0f));
		previewW -= previewShrink;
		shortage -= previewShrink;

		const float folderShrink = (std::min)(shortage, (std::max)(0.0f, folderW - 110.0f));
		folderW -= folderShrink;
		shortage -= folderShrink;
		fileW = (std::max)(70.0f, panesW - folderW - previewW);
	}

	// フォルダ階層は深くなるため、このペインだけ横スクロールを許可する。
	// SetScrollX(0)を毎フレーム呼ぶと、ユーザーが動かした位置が直後に左端へ戻る。
	ImGui::BeginChild(
		"##asset_folders",
		ImVec2(folderW, 0.0f),
		true,
		ImGuiWindowFlags_HorizontalScrollbar);
	DrawFolderPane();
	ImGui::EndChild();

	ImGui::SameLine();
	ImGui::BeginChild("##asset_files", ImVec2(fileW, 0.0f), true);
	ImGui::SetScrollX(0.0f);
	DrawAssetGrid();
	ImGui::EndChild();

	ImGui::SameLine();
	ImGui::BeginChild("##asset_preview", ImVec2(0.0f, 0.0f), true);
	ImGui::SetScrollX(0.0f);
	DrawPreviewPanel();
	ImGui::EndChild();

	if (!m_status.empty())
	{
		ImGui::Separator();
		ImGui::TextWrapped("%s", m_status.c_str());
	}

	ImGui::End();
}

void AssetBrowserEditor::DrawToolbar()
{
	char rootBuffer[512]{};
	std::snprintf(rootBuffer, sizeof(rootBuffer), "%s", m_rootFolder.c_str());
	ImGui::SetNextItemWidth(260.0f);
	if (ImGui::InputText("ルート###Root", rootBuffer, IM_ARRAYSIZE(rootBuffer), ImGuiInputTextFlags_EnterReturnsTrue))
	{
		m_rootFolder = NormalizeSlashes(rootBuffer);
		if (m_rootFolder.empty()) m_rootFolder = "Asset";
		m_currentFolder = m_rootFolder;
		InvalidateFolderTreeCache();
		RefreshAssetList();
	}
	ImGui::SameLine();
	if (ImGui::Button("更新###Refresh"))
	{
		InvalidateFolderTreeCache();
		RefreshAssetList();
	}
	ImGui::SameLine();
	if (ImGui::Button("ルート###Root"))
	{
		NavigateToFolder(m_rootFolder);
	}
	ImGui::SameLine();
	if (ImGui::Button("上へ###Up") && !IsCurrentRoot())
	{
		try
		{
			std::filesystem::path cur = Win32PathUtils::Utf8ToFsPath(m_currentFolder);
			const auto parent = cur.parent_path();
			if (!parent.empty()) NavigateToFolder(Win32PathUtils::FsPathToUtf8Generic(parent));
		}
		catch (...) { Debug::LogCaughtExceptionNoThrow("AssetBrowser", "親フォルダーへの移動"); }
	}

	ImGui::TextDisabled("フォルダー: %s", m_currentFolder.c_str());

	char filterBuffer[256]{};
	std::snprintf(filterBuffer, sizeof(filterBuffer), "%s", m_filter.c_str());
	ImGui::SetNextItemWidth(260.0f);
	if (ImGui::InputTextWithHint("フィルター###Filter", "name / path. Empty = current folder only", filterBuffer, IM_ARRAYSIZE(filterBuffer)))
	{
		m_filter = filterBuffer;
		RefreshAssetList();
	}

	ImGui::SameLine();
	if (ImGui::BeginCombo("表示###View", ViewModeLabel(m_viewMode)))
	{
		const ViewMode modes[] = { ViewMode::All, ViewMode::Models, ViewMode::Textures, ViewMode::EcsObjects };
		for (ViewMode mode : modes)
		{
			const bool selected = m_viewMode == mode;
			if (ImGui::Selectable(ViewModeLabel(mode), selected))
			{
				m_viewMode = mode;
				RefreshAssetList();
			}
			if (selected) ImGui::SetItemDefaultFocus();
		}
		ImGui::EndCombo();
	}

	ImGui::SameLine();
	if (ImGui::BeginCombo("テクスチャをドロップ###Texture Drop", TextureCreateModeLabel(m_textureCreateMode)))
	{
		const TextureCreateMode modes[] = { TextureCreateMode::Sprite2D, TextureCreateMode::Polygon3D };
		for (TextureCreateMode mode : modes)
		{
			const bool selected = m_textureCreateMode == mode;
			if (ImGui::Selectable(TextureCreateModeLabel(mode), selected))
			{
				m_textureCreateMode = mode;
			}
			if (selected) ImGui::SetItemDefaultFocus();
		}
		ImGui::EndCombo();
	}

	ImGui::Checkbox("テクスチャのサムネイル###Texture thumbnails", &m_showTextureThumbnails);
	ImGui::SameLine();
	ImGui::Checkbox("モデルのサムネイル###Model thumbnails", &m_showModelThumbnails);
	ImGui::SameLine();
	ImGui::SetNextItemWidth(120.0f);
	if (ImGui::DragInt("最大ファイル数###Max files", &m_maxScanFiles, 50.0f, 100, 30000))
	{
		m_maxScanFiles = (std::clamp)(m_maxScanFiles, 100, 30000);
	}

	ImGui::TextDisabled("フォルダーをダブルクリックして移動します。モデル・テクスチャ・ECS JSONはGame画面へドラッグできます。");
}

void AssetBrowserEditor::DrawFolderPane()
{
	ImGui::TextUnformatted("フォルダー一覧");
	ImGui::Separator();

	// フォルダ存在確認と子ディレクトリ列挙を毎フレーム行うと、
	// ダウンロードやVisual StudioのビルドでディスクI/Oが混雑した時に描画スレッドまで止まる。
	// 有効性はRefreshAssetList時に更新し、ツリー自体はキャッシュだけから描画する。
	if (!m_assetRootValid)
	{
		ImGui::TextWrapped("ルートフォルダーが見つかりません。");
		return;
	}

	const std::filesystem::path root = ResolveProjectPath(m_rootFolder);
	DrawFolderTreeNode(root, 0);
}

const std::vector<std::filesystem::path>& AssetBrowserEditor::GetCachedChildDirectories(const std::filesystem::path& folderPath)
{
	std::string cacheKey;
	try
	{
		cacheKey = NormalizeSlashes(Win32PathUtils::FsPathToUtf8Generic(folderPath.lexically_normal()));
	}
	catch (...)
	{
		cacheKey = NormalizeSlashes(Win32PathUtils::FsPathToUtf8Generic(folderPath));
	}

	if (const auto found = m_folderChildrenCache.find(cacheKey); found != m_folderChildrenCache.end())
	{
		return found->second;
	}

	std::vector<std::filesystem::path> dirs;
	std::error_code ec;
	for (std::filesystem::directory_iterator it(
			folderPath,
			std::filesystem::directory_options::skip_permission_denied,
			ec),
		end;
		it != end && !ec;
		it.increment(ec))
	{
		std::error_code typeEc;
		if (it->is_directory(typeEc) && !typeEc)
		{
			dirs.push_back(it->path());
		}
	}

	std::sort(dirs.begin(), dirs.end(), [](const auto& a, const auto& b)
	{
		return ToLowerAscii(Win32PathUtils::FsPathToUtf8Generic(a.filename())) <
			   ToLowerAscii(Win32PathUtils::FsPathToUtf8Generic(b.filename()));
	});

	auto [inserted, _] = m_folderChildrenCache.emplace(cacheKey, std::move(dirs));
	return inserted->second;
}

void AssetBrowserEditor::InvalidateFolderTreeCache()
{
	m_folderChildrenCache.clear();
}

void AssetBrowserEditor::DrawFolderTreeNode(const std::filesystem::path& folderPath, int depth)
{
	if (depth > kMaxFolderTreeDepth) return;

	const std::string rel = MakeProjectRelativePath(folderPath);
	const std::string name = (depth == 0) ? m_rootFolder : Win32PathUtils::FsPathToUtf8Generic(folderPath.filename());
	const bool selected = NormalizeSlashes(rel) == NormalizeSlashes(m_currentFolder);
	const auto& dirs = GetCachedChildDirectories(folderPath);

	ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanFullWidth;
	if (selected) flags |= ImGuiTreeNodeFlags_Selected;
	if (dirs.empty()) flags |= ImGuiTreeNodeFlags_Leaf;

	const float labelAvailable = (std::max)(
		32.0f,
		ImGui::GetContentRegionAvail().x - ImGui::GetTreeNodeToLabelSpacing() - ImGui::GetStyle().FramePadding.x * 2.0f);
	const bool labelClipped = ImGui::CalcTextSize(name.c_str()).x > labelAvailable;

	ImGui::PushID(rel.c_str());
	const bool open = ImGui::TreeNodeEx(name.c_str(), flags);
	const bool rowHovered = ImGui::IsItemHovered();
	if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
	{
		NavigateToFolder(rel);
	}
	if (rowHovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
	{
		NavigateToFolder(rel);
	}
	if (rowHovered && labelClipped && !ImGui::IsMouseDragging(ImGuiMouseButton_Left))
	{
		DrawAssetTooltip(name, KindLabel(AssetKind::Folder), rel, true);
	}

	if (open)
	{
		for (const auto& dir : dirs)
		{
			DrawFolderTreeNode(dir, depth + 1);
		}
		ImGui::TreePop();
	}
	ImGui::PopID();
}

bool AssetBrowserEditor::ShouldShowAssetKind(AssetKind kind) const
{
	if (kind == AssetKind::Folder) return m_filter.empty();
	switch (m_viewMode)
	{
	case ViewMode::Models: return kind == AssetKind::Model;
	case ViewMode::Textures: return kind == AssetKind::Texture;
	case ViewMode::EcsObjects: return kind == AssetKind::EcsObjectJson;
	default: return true;
	}
}

void AssetBrowserEditor::RefreshAssetList()
{
	m_items.clear();
	m_selectedIndex = -1;
	m_resetAssetGridScroll = true;
	m_assetRootValid = false;

	std::error_code ec;
	const std::filesystem::path root = ResolveProjectPath(m_rootFolder);
	if (!std::filesystem::exists(root, ec) || !std::filesystem::is_directory(root, ec))
	{
		m_status = "Asset root folder was not found: " + m_rootFolder;
		return;
	}
	m_assetRootValid = true;

	std::filesystem::path scanFolder = ResolveProjectPath(m_currentFolder);
	if (!std::filesystem::exists(scanFolder, ec) || !std::filesystem::is_directory(scanFolder, ec))
	{
		m_currentFolder = m_rootFolder;
		scanFolder = root;
	}

	auto addFileIfSupported = [&](const std::filesystem::path& path)
	{
		const std::string ext = ToLowerAscii(path.extension().string());
		AssetKind kind = AssetKind::Unknown;
		if (IsSupportedModelExt(ext)) kind = AssetKind::Model;
		else if (IsSupportedTextureExt(ext)) kind = AssetKind::Texture;
		else if (LooksLikeEcsObjectJson(path)) kind = AssetKind::EcsObjectJson;
		else return;

		if (!ShouldShowAssetKind(kind)) return;

		AssetItem item{};
		item.kind = kind;
		item.path = MakeProjectRelativePath(path);
		item.displayName = Win32PathUtils::FsPathToUtf8Generic(path.filename());
		item.extension = ext;
		if (!m_filter.empty() && !ContainsCaseInsensitive(item.displayName, m_filter) && !ContainsCaseInsensitive(item.path, m_filter))
		{
			return;
		}
		m_items.push_back(std::move(item));
	};

	int scanned = 0;
	if (m_filter.empty())
	{
		for (std::filesystem::directory_iterator it(scanFolder, std::filesystem::directory_options::skip_permission_denied, ec), end;
			it != end && !ec;
			it.increment(ec))
		{
			if (scanned >= m_maxScanFiles) break;
			++scanned;

			const auto path = it->path();
			if (it->is_directory(ec))
			{
				if (ShouldShowAssetKind(AssetKind::Folder))
				{
					AssetItem item{};
					item.kind = AssetKind::Folder;
					item.path = MakeProjectRelativePath(path);
					item.displayName = Win32PathUtils::FsPathToUtf8Generic(path.filename());
					m_items.push_back(std::move(item));
				}
			}
			else if (it->is_regular_file(ec))
			{
				addFileIfSupported(path);
			}
		}
	}
	else
	{
		for (std::filesystem::recursive_directory_iterator it(root, std::filesystem::directory_options::skip_permission_denied, ec), end;
			it != end && !ec;
			it.increment(ec))
		{
			if (scanned >= m_maxScanFiles) break;
			if (!it->is_regular_file(ec)) continue;
			++scanned;
			addFileIfSupported(it->path());
		}
	}

	std::sort(m_items.begin(), m_items.end(), [](const AssetItem& a, const AssetItem& b)
	{
		if (a.kind != b.kind)
		{
			if (a.kind == AssetKind::Folder) return true;
			if (b.kind == AssetKind::Folder) return false;
			return static_cast<int>(a.kind) < static_cast<int>(b.kind);
		}
		return ToLowerAscii(a.displayName) < ToLowerAscii(b.displayName);
	});

	if (scanned >= m_maxScanFiles)
	{
		m_status = "Asset scan reached Max files. Increase Max files if some assets are missing.";
	}
	else
	{
		char msg[256]{};
		if (m_filter.empty())
		{
			std::snprintf(msg, sizeof(msg), "Showing %d items in %s.", static_cast<int>(m_items.size()), m_currentFolder.c_str());
		}
		else
		{
			std::snprintf(msg, sizeof(msg), "Found %d matching assets under %s.", static_cast<int>(m_items.size()), m_rootFolder.c_str());
		}
		m_status = msg;
	}
}

void AssetBrowserEditor::DrawAssetGrid()
{
	const float minCellWidth = 124.0f;
	const float iconSize = 76.0f;
	const ImGuiStyle& style = ImGui::GetStyle();
	const float availX = (std::max)(1.0f, ImGui::GetContentRegionAvail().x);
	const int columns = (std::max)(1, static_cast<int>((availX + style.ItemSpacing.x) / (minCellWidth + style.ItemSpacing.x)));

	// スクロールは外側のasset_files Childだけに持たせる。
	// Table側へScrollYを付けると、フォルダ移動後に以前の位置が残り、
	// 1件しかない一覧が空に見えることがある。
	ImGui::SetScrollX(0.0f);
	if (m_resetAssetGridScroll)
	{
		ImGui::SetScrollY(0.0f);
		m_resetAssetGridScroll = false;
	}

	if (m_items.empty())
	{
		ImGui::TextDisabled(m_filter.empty() ? "No assets in this folder." : "No assets match filter.");
		return;
	}

	std::string pendingFolder;
	const ImGuiTableFlags tableFlags =
		ImGuiTableFlags_SizingStretchSame |
		ImGuiTableFlags_NoPadOuterX;

	if (ImGui::BeginTable("##asset_browser_grid", columns, tableFlags))
	{
		for (int i = 0; i < static_cast<int>(m_items.size()); ++i)
		{
			AssetItem& item = m_items[static_cast<size_t>(i)];
			ImGui::TableNextColumn();
			ImGui::PushID(i);
			const float tileWidth = (std::max)(92.0f, ImGui::GetContentRegionAvail().x);
			if (DrawAssetItem(item, tileWidth, iconSize))
			{
				pendingFolder = item.path;
			}
			ImGui::PopID();
		}
		ImGui::EndTable();
	}

	if (!pendingFolder.empty())
	{
		NavigateToFolder(pendingFolder);
	}
}

bool AssetBrowserEditor::DrawAssetItem(AssetItem& item, float tileWidth, float iconSize)
{
	const int index = static_cast<int>(&item - m_items.data());
	const bool selected = index == m_selectedIndex;
	const ImGuiStyle& style = ImGui::GetStyle();
	const float lineHeight = ImGui::GetTextLineHeight();
	const float labelHeight = lineHeight * 2.0f + style.ItemInnerSpacing.y;
	const float tileHeight = style.FramePadding.y * 2.0f + iconSize + style.ItemSpacing.y + labelHeight;
	const ImVec2 tileMin = ImGui::GetCursorScreenPos();
	const ImVec2 tileMax(tileMin.x + tileWidth, tileMin.y + tileHeight);
	const bool tileHovered =
		ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
		ImGui::IsMouseHoveringRect(tileMin, tileMax, true);
	bool openFolder = false;

	ImDrawList* drawList = ImGui::GetWindowDrawList();
	if (selected || tileHovered)
	{
		ImVec4 background = ImGui::GetStyleColorVec4(selected ? ImGuiCol_Header : ImGuiCol_HeaderHovered);
		background.w *= selected ? 0.72f : 0.42f;
		drawList->AddRectFilled(tileMin, tileMax, ImGui::ColorConvertFloat4ToU32(background), style.FrameRounding);
	}

	const float iconX = tileMin.x + (std::max)(0.0f, (tileWidth - iconSize) * 0.5f);
	const float iconY = tileMin.y + style.FramePadding.y;
	ImGui::SetCursorScreenPos(ImVec2(iconX, iconY));

	if (selected)
	{
		ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_Header));
	}

	bool iconClicked = false;
	const ImVec2 buttonSize(iconSize, iconSize);
	if (item.kind == AssetKind::Texture && m_showTextureThumbnails && EnsureTexturePreview(item))
	{
		const ImTextureID texId = (ImTextureID)item.previewTexture->GetSrvGpuHandle().ptr;
		iconClicked = ImGui::ImageButton(
			"##asset_thumbnail",
			ImTextureRef(texId),
			buttonSize,
			ImVec2(0, 0),
			ImVec2(1, 1),
			ImVec4(0, 0, 0, 0),
			ImVec4(1, 1, 1, 1));
	}
	else if (item.kind == AssetKind::Model && m_showModelThumbnails && ImGui::IsRectVisible(buttonSize) && EnsureModelPreview(item))
	{
		iconClicked = DrawModelWirePreview(*item.previewModel, buttonSize, false, kMaxModelThumbnailTriangles, kMaxModelThumbnailWireTriangles);
	}
	else
	{
		iconClicked = ImGui::Button("##asset_icon", buttonSize);
		DrawFileIcon(drawList, ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), item.kind);
	}

	const ImVec2 iconMin = ImGui::GetItemRectMin();
	const ImVec2 iconMax = ImGui::GetItemRectMax();
	if (selected)
	{
		ImGui::PopStyleColor();
		drawList->AddRect(iconMin, iconMax, ImGui::GetColorU32(ImGuiCol_HeaderActive), 6.0f, 0, 2.0f);
	}

	if (item.kind != AssetKind::Folder && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID))
	{
		DragPayload payload{};
		payload.kind = static_cast<std::uint32_t>(item.kind);
		payload.textureCreateMode = static_cast<std::uint32_t>(m_textureCreateMode);
		CopyStringToFixed(payload.path, item.path);
		CopyStringToFixed(payload.displayName, item.displayName);
		ImGui::SetDragDropPayload(kAssetPayloadType, &payload, sizeof(payload));
		ImGui::TextWrapped("%s", item.displayName.c_str());
		ImGui::TextDisabled("%s", KindLabel(item.kind));
		if (item.kind == AssetKind::Texture)
		{
			ImGui::TextDisabled("作成形式: %s", TextureCreateModeLabel(m_textureCreateMode));
		}
		ImGui::EndDragDropSource();
	}

	const float textPaddingX = style.FramePadding.x + 3.0f;
	const float labelWidth = (std::max)(24.0f, tileWidth - textPaddingX * 2.0f);
	const AssetLabelLines lines = MakeAssetLabelLines(item.displayName, labelWidth);
	const ImVec2 labelPos(tileMin.x + textPaddingX, iconY + iconSize + style.ItemSpacing.y);
	const ImU32 textColor = ImGui::GetColorU32(ImGuiCol_Text);
	drawList->PushClipRect(
		ImVec2(tileMin.x, labelPos.y),
		ImVec2(tileMax.x, tileMax.y),
		true);
	if (!lines.first.empty())
	{
		drawList->AddText(labelPos, textColor, lines.first.c_str());
	}
	if (!lines.second.empty())
	{
		drawList->AddText(ImVec2(labelPos.x, labelPos.y + lineHeight + style.ItemInnerSpacing.y), textColor, lines.second.c_str());
	}
	drawList->PopClipRect();

	// セル全体をレイアウト上の1項目として確保する。クリック判定自体は
	// tileMin～tileMaxで行うため、名前の文字上だけを狙う必要はない。
	ImGui::SetCursorScreenPos(tileMin);
	ImGui::Dummy(ImVec2(tileWidth, tileHeight));

	const bool tileClicked = tileHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
	if (tileClicked || iconClicked)
	{
		m_selectedIndex = index;
		m_status = item.path;
	}

	if (item.kind == AssetKind::Folder && tileHovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
	{
		openFolder = true;
	}

	if (selected || tileHovered)
	{
		drawList->AddRect(
			tileMin,
			tileMax,
			ImGui::GetColorU32(selected ? ImGuiCol_HeaderActive : ImGuiCol_HeaderHovered),
			style.FrameRounding,
			0,
			selected ? 2.0f : 1.0f);
	}

	if (tileHovered && !ImGui::IsMouseDragging(ImGuiMouseButton_Left))
	{
		DrawAssetTooltip(item.displayName, KindLabel(item.kind), item.path, item.kind == AssetKind::Folder);
	}

	return openFolder;
}

AssetBrowserEditor::AssetItem* AssetBrowserEditor::GetSelectedItem()
{
	if (m_selectedIndex < 0 || m_selectedIndex >= static_cast<int>(m_items.size())) return nullptr;
	return &m_items[static_cast<size_t>(m_selectedIndex)];
}

const AssetBrowserEditor::AssetItem* AssetBrowserEditor::GetSelectedItem() const
{
	if (m_selectedIndex < 0 || m_selectedIndex >= static_cast<int>(m_items.size())) return nullptr;
	return &m_items[static_cast<size_t>(m_selectedIndex)];
}

void AssetBrowserEditor::DrawPreviewPanel()
{
	ImGui::TextUnformatted("プレビュー");
	ImGui::Separator();

	AssetItem* item = GetSelectedItem();
	if (!item)
	{
		ImGui::TextWrapped("プレビューするアセットを選択してください。");
		return;
	}

	ImGui::TextWrapped("%s", item->displayName.c_str());
	ImGui::TextColored(KindColor(item->kind), "%s", KindLabel(item->kind));
	ImGui::Separator();

	if (item->kind == AssetKind::Folder)
	{
		DrawFileIcon(ImGui::GetWindowDrawList(), ImGui::GetCursorScreenPos(), ImVec2(ImGui::GetCursorScreenPos().x + 128.0f, ImGui::GetCursorScreenPos().y + 96.0f), item->kind);
		ImGui::Dummy(ImVec2(128.0f, 104.0f));
		if (ImGui::Button("フォルダーを開く###Open Folder"))
		{
			NavigateToFolder(item->path);
		}
	}
	else if (item->kind == AssetKind::Texture)
	{
		DrawTexturePreview(*item);
	}
	else if (item->kind == AssetKind::Model)
	{
		DrawModelPreview(*item);
	}
	else
	{
		DrawFileIcon(ImGui::GetWindowDrawList(), ImGui::GetCursorScreenPos(), ImVec2(ImGui::GetCursorScreenPos().x + 128.0f, ImGui::GetCursorScreenPos().y + 96.0f), item->kind);
		ImGui::Dummy(ImVec2(128.0f, 104.0f));
	}

	ImGui::Separator();
	ImGui::TextWrapped("%s", item->path.c_str());
}

bool AssetBrowserEditor::EnsureTexturePreview(AssetItem& item)
{
	if (item.kind != AssetKind::Texture) return false;
	if (item.previewTried) return item.previewTexture && item.previewTexture->GetSrvGpuHandle().ptr != 0;

	item.previewTried = true;
	try
	{
		item.previewTexture = AssetsDX12::Instance().LoadTexture(ResolveProjectPath(item.path));
		item.previewFailed = !item.previewTexture;
	}
	catch (...)
	{
		item.previewFailed = true;
	}
	return item.previewTexture && item.previewTexture->GetSrvGpuHandle().ptr != 0;
}

bool AssetBrowserEditor::EnsureModelPreview(AssetItem& item)
{
	if (item.kind != AssetKind::Model) return false;
	if (item.modelPreviewTried) return !!item.previewModel;

	item.modelPreviewTried = true;
	try
	{
		item.previewModel = AssetsDX12::Instance().LoadModel(ResolveProjectPath(item.path));
		item.modelPreviewFailed = !item.previewModel;
	}
	catch (...)
	{
		item.modelPreviewFailed = true;
	}
	return !!item.previewModel;
}

void AssetBrowserEditor::DrawTexturePreview(AssetItem& item)
{
	ImGui::TextUnformatted("ドロップ方式");
	if (ImGui::RadioButton("2Dスプライト###Sprite2D", m_textureCreateMode == TextureCreateMode::Sprite2D))
	{
		m_textureCreateMode = TextureCreateMode::Sprite2D;
	}
	ImGui::SameLine();
	if (ImGui::RadioButton("3Dポリゴン###3D Polygon", m_textureCreateMode == TextureCreateMode::Polygon3D))
	{
		m_textureCreateMode = TextureCreateMode::Polygon3D;
	}

	if (!EnsureTexturePreview(item))
	{
		ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.25f, 1.0f), "Texture preview failed.");
		return;
	}

	uint32_t texW = 0;
	uint32_t texH = 0;
	item.previewTexture->GetSize(texW, texH);
	if (texW == 0 || texH == 0)
	{
		texW = 256;
		texH = 256;
	}

	const float availW = (std::max)(120.0f, ImGui::GetContentRegionAvail().x);
	const float maxW = (std::min)(availW, 320.0f);
	const float maxH = 320.0f;
	const float scale = (std::min)(maxW / static_cast<float>(texW), maxH / static_cast<float>(texH));
	const ImVec2 imageSize(
		(std::max)(48.0f, static_cast<float>(texW) * scale),
		(std::max)(48.0f, static_cast<float>(texH) * scale));

	const ImTextureID texId = (ImTextureID)item.previewTexture->GetSrvGpuHandle().ptr;
	ImGui::Image(texId, imageSize);
	ImGui::TextDisabled("%u x %u", texW, texH);
}

void AssetBrowserEditor::DrawModelPreview(AssetItem& item)
{
	ImGui::Checkbox("自動回転###Auto rotate", &m_autoRotateModelPreview);
	ImGui::SameLine();
	ImGui::Checkbox("ワイヤーを重ねる###Wire overlay", &g_assetBrowserModelPreviewWireOverlay);
	if (m_autoRotateModelPreview)
	{
		m_modelPreviewYaw += ImGui::GetIO().DeltaTime * 0.65f;
	}
	ImGui::DragFloat("ヨー###Yaw", &m_modelPreviewYaw, 0.01f, -12.56f, 12.56f, "%.2f");
	ImGui::DragFloat("ピッチ###Pitch", &m_modelPreviewPitch, 0.01f, -1.45f, 1.45f, "%.2f");

	const float previewSize = (std::min)(ImGui::GetContentRegionAvail().x, 320.0f);
	const ImVec2 size((std::max)(180.0f, previewSize), (std::max)(180.0f, previewSize));

	if (!EnsureModelPreview(item))
	{
		ImGui::InvisibleButton("##model_preview_failed", size);
		const ImVec2 min = ImGui::GetItemRectMin();
		const ImVec2 max = ImGui::GetItemRectMax();
		ImDrawList* dl = ImGui::GetWindowDrawList();
		const ImU32 col = ImGui::GetColorU32(ImGuiCol_TextDisabled);
		dl->AddRect(min, max, col, 6.0f);
		DrawCenteredTextInRect(dl, min, max, "Model preview failed", col);
		ImGui::TextWrapped("モデルをドラッグすることはできます。プレビュー読み込みに失敗したか、未対応形式です。");
		return;
	}

	DrawModelWirePreview(*item.previewModel, size, g_assetBrowserModelPreviewWireOverlay, kMaxModelPreviewTriangles, kMaxModelPreviewWireTriangles);

	const auto& parts = item.previewModel->GetMeshParts();
	const auto& nodes = item.previewModel->GetNodes();
	const auto& anims = item.previewModel->GetAnimations();
	size_t vertices = 0;
	size_t triangles = 0;
	for (const auto& part : parts)
	{
		vertices += part.mesh.GetCpuVertices().size();
		triangles += part.mesh.GetCpuIndices().size() / 3;
	}
	ImGui::TextDisabled("メッシュパーツ数: %d", static_cast<int>(parts.size()));
	ImGui::TextDisabled("ノード数: %d", static_cast<int>(nodes.size()));
	ImGui::TextDisabled("頂点数: %d", static_cast<int>(vertices));
	ImGui::TextDisabled("三角形数: %d", static_cast<int>(triangles));
	ImGui::TextDisabled("アニメーション数: %d", static_cast<int>(anims.size()));
	if (item.previewModel->HasBounds())
	{
		ImGui::TextDisabled("境界半径: %.3f", item.previewModel->GetBoundsRadius());
	}
}

namespace
{
	// モデルプレビュー用の簡易ソフトウェア描画 (ImGui の三角形で塗る)。
	struct ModelPreviewTriangle
	{
		ImVec2 a{};
		ImVec2 b{};
		ImVec2 c{};
		float depth = 0.0f;
		ImU32 fill = 0;
	};

	float PreviewClamp01(float v)
	{
		return (std::max)(0.0f, (std::min)(1.0f, v));
	}

	// ノード階層を親から合成した絶対行列。
	std::vector<DirectX::XMFLOAT4X4> ComputePreviewNodeWorlds(const ModelData& model)
	{
		const auto& nodes = model.GetNodes();
		std::vector<DirectX::XMFLOAT4X4> nodeAbsWorld(nodes.size());
		std::vector<unsigned char> nodeDone(nodes.size(), 0);
		const auto calcNodeWorld = [&](auto&& self, int nodeIndex) -> DirectX::XMMATRIX
		{
			if (nodeIndex < 0 || nodeIndex >= static_cast<int>(nodes.size())) return DirectX::XMMatrixIdentity();
			const size_t index = static_cast<size_t>(nodeIndex);
			if (nodeDone[index]) return DirectX::XMLoadFloat4x4(&nodeAbsWorld[index]);

			DirectX::XMMATRIX local = DirectX::XMLoadFloat4x4(&nodes[index].world);
			if (nodes[index].parent >= 0) local = local * self(self, nodes[index].parent);
			DirectX::XMStoreFloat4x4(&nodeAbsWorld[index], local);
			nodeDone[index] = 1;
			return local;
		};
		for (int i = 0; i < static_cast<int>(nodes.size()); ++i) calcNodeWorld(calcNodeWorld, i);
		return nodeAbsWorld;
	}

	DirectX::XMMATRIX PreviewPartMatrix(const ModelData::MeshPart& part, const std::vector<DirectX::XMFLOAT4X4>& nodeWorlds)
	{
		// Skinned mesh は ModelData の bounds 計算でも node 行列を掛けない。
		// ここで node 行列を掛けると、Bip/root scale などで極小化・画面外化してプレビューが映らなくなる。
		if (part.skinned) return DirectX::XMMatrixIdentity();
		if (part.nodeIndex >= 0 && part.nodeIndex < static_cast<int>(nodeWorlds.size()))
			return DirectX::XMLoadFloat4x4(&nodeWorlds[static_cast<size_t>(part.nodeIndex)]);
		return DirectX::XMMatrixIdentity();
	}

	// 全 CPU 頂点の AABB から中心と半径を出す。頂点が無ければ false。
	bool ComputePreviewBounds(const ModelData& model, const std::vector<DirectX::XMFLOAT4X4>& nodeWorlds,
		DirectX::XMFLOAT3& outCenter, float& outRadius)
	{
		DirectX::XMVECTOR aabbMin = DirectX::XMVectorReplicate((std::numeric_limits<float>::max)());
		DirectX::XMVECTOR aabbMax = DirectX::XMVectorReplicate(-(std::numeric_limits<float>::max)());
		bool hasAnyVertex = false;
		for (const auto& part : model.GetMeshParts())
		{
			const auto& verts = part.mesh.GetCpuVertices();
			if (verts.empty()) continue;
			const DirectX::XMMATRIX partMatrix = PreviewPartMatrix(part, nodeWorlds);
			for (const auto& vtx : verts)
			{
				const DirectX::XMVECTOR v = DirectX::XMVector3TransformCoord(DirectX::XMLoadFloat3(&vtx.position), partMatrix);
				aabbMin = DirectX::XMVectorMin(aabbMin, v);
				aabbMax = DirectX::XMVectorMax(aabbMax, v);
			}
			hasAnyVertex = true;
		}
		if (!hasAnyVertex) return false;

		DirectX::XMFLOAT3 lo{}, hi{};
		DirectX::XMStoreFloat3(&lo, aabbMin);
		DirectX::XMStoreFloat3(&hi, aabbMax);
		outCenter = { (lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f };
		const float dx = hi.x - lo.x;
		const float dy = hi.y - lo.y;
		const float dz = hi.z - lo.z;
		outRadius = (std::max)(0.0001f, std::sqrt(dx * dx + dy * dy + dz * dz) * 0.5f);
		return true;
	}

	// パーツごとに予算内で三角形を間引きながら画面座標へ投影し、面の向きで陰影をつける。
	std::vector<ModelPreviewTriangle> CollectPreviewTriangles(
		const ModelData& model, const std::vector<DirectX::XMFLOAT4X4>& nodeWorlds,
		const DirectX::XMFLOAT3& boundsCenter, float boundsRadius, const DirectX::XMMATRIX& previewRot,
		const ImVec2& screenCenter, float viewScale, int triangleBudget, const ImVec4& fallbackColor)
	{
		struct PreviewPoint
		{
			ImVec2 screen{};
			DirectX::XMFLOAT3 preview{};
		};
		const DirectX::XMVECTOR centerVec = DirectX::XMLoadFloat3(&boundsCenter);
		const float invRadius = 1.0f / boundsRadius;
		const auto makePreviewPoint = [&](const DirectX::XMFLOAT3& p, const DirectX::XMMATRIX& partMatrix) -> PreviewPoint
		{
			DirectX::XMVECTOR v = DirectX::XMVector3TransformCoord(DirectX::XMLoadFloat3(&p), partMatrix);
			v = DirectX::XMVectorSubtract(v, centerVec);
			v = DirectX::XMVector3TransformCoord(v, previewRot);
			PreviewPoint out{};
			DirectX::XMStoreFloat3(&out.preview, v);
			out.screen = ImVec2(
				screenCenter.x + out.preview.x * invRadius * viewScale,
				screenCenter.y - out.preview.y * invRadius * viewScale);
			return out;
		};
		const auto isFinitePoint = [](const PreviewPoint& p) -> bool
		{
			return std::isfinite(p.screen.x) && std::isfinite(p.screen.y) &&
				std::isfinite(p.preview.x) && std::isfinite(p.preview.y) && std::isfinite(p.preview.z);
		};

		const auto& parts = model.GetMeshParts();
		const int safeTriangleBudget = (std::max)(1, triangleBudget);
		const int perPartBudget = (std::max)(1, safeTriangleBudget / (std::max)(1, static_cast<int>(parts.size())));
		const DirectX::XMVECTOR lightDir = DirectX::XMVector3Normalize(DirectX::XMVectorSet(-0.35f, 0.55f, -0.75f, 0.0f));

		std::vector<ModelPreviewTriangle> triangles;
		triangles.reserve(static_cast<size_t>(safeTriangleBudget));
		for (const auto& part : parts)
		{
			if (static_cast<int>(triangles.size()) >= safeTriangleBudget) break;
			const auto& verts = part.mesh.GetCpuVertices();
			const auto& indices = part.mesh.GetCpuIndices();
			if (verts.empty() || indices.size() < 3) continue;

			const DirectX::XMMATRIX partMatrix = PreviewPartMatrix(part, nodeWorlds);
			const int triangleCount = static_cast<int>(indices.size() / 3);
			const int step = (std::max)(1, (triangleCount + perPartBudget - 1) / perPartBudget);
			DirectX::XMFLOAT4 base = part.material.GetBaseColorFactor();
			if ((base.x <= 0.001f && base.y <= 0.001f && base.z <= 0.001f) || !std::isfinite(base.x) || !std::isfinite(base.y) || !std::isfinite(base.z))
			{
				base.x = fallbackColor.x;
				base.y = fallbackColor.y;
				base.z = fallbackColor.z;
			}

			for (int tri = 0; tri < triangleCount && static_cast<int>(triangles.size()) < safeTriangleBudget; tri += step)
			{
				const uint32_t i0 = indices[static_cast<size_t>(tri) * 3 + 0];
				const uint32_t i1 = indices[static_cast<size_t>(tri) * 3 + 1];
				const uint32_t i2 = indices[static_cast<size_t>(tri) * 3 + 2];
				if (i0 >= verts.size() || i1 >= verts.size() || i2 >= verts.size()) continue;

				const PreviewPoint a = makePreviewPoint(verts[i0].position, partMatrix);
				const PreviewPoint b = makePreviewPoint(verts[i1].position, partMatrix);
				const PreviewPoint c = makePreviewPoint(verts[i2].position, partMatrix);
				if (!isFinitePoint(a) || !isFinitePoint(b) || !isFinitePoint(c)) continue;

				const DirectX::XMVECTOR va = DirectX::XMLoadFloat3(&a.preview);
				const DirectX::XMVECTOR vb = DirectX::XMLoadFloat3(&b.preview);
				const DirectX::XMVECTOR vc = DirectX::XMLoadFloat3(&c.preview);
				DirectX::XMVECTOR n = DirectX::XMVector3Cross(DirectX::XMVectorSubtract(vb, va), DirectX::XMVectorSubtract(vc, va));
				if (DirectX::XMVectorGetX(DirectX::XMVector3LengthSq(n)) < 0.00000001f) continue;
				n = DirectX::XMVector3Normalize(n);

				const float ndotl = PreviewClamp01(std::fabs(DirectX::XMVectorGetX(DirectX::XMVector3Dot(n, lightDir))));
				const float facing = PreviewClamp01(std::fabs(DirectX::XMVectorGetZ(n)));
				const float faceLight = 0.42f + 0.44f * ndotl + 0.14f * facing;
				const ImVec4 fillColor(
					PreviewClamp01(base.x * faceLight),
					PreviewClamp01(base.y * faceLight),
					PreviewClamp01(base.z * faceLight),
					1.0f);

				ModelPreviewTriangle out{};
				out.a = a.screen;
				out.b = b.screen;
				out.c = c.screen;
				out.depth = (a.preview.z + b.preview.z + c.preview.z) / 3.0f;
				out.fill = ImGui::ColorConvertFloat4ToU32(fillColor);
				triangles.push_back(out);
			}
		}
		return triangles;
	}

	// 奥から順に塗り、必要なら間引いたワイヤーを重ねる。
	void DrawPreviewTriangles(ImDrawList* dl, std::vector<ModelPreviewTriangle>& triangles,
		bool wireOverlay, int wireTriangleBudget, ImU32 wireCol)
	{
		std::sort(triangles.begin(), triangles.end(), [](const ModelPreviewTriangle& a, const ModelPreviewTriangle& b)
		{
			return a.depth < b.depth;
		});

		for (const ModelPreviewTriangle& tri : triangles)
		{
			// Slightly expand triangles around their centroid. This hides the tiny cracks that
			// appear when many ImGui filled triangles are rasterized independently.
			const ImVec2 centroid((tri.a.x + tri.b.x + tri.c.x) / 3.0f, (tri.a.y + tri.b.y + tri.c.y) / 3.0f);
			const auto expand = [&](const ImVec2& p) -> ImVec2
			{
				const float x = p.x - centroid.x;
				const float y = p.y - centroid.y;
				const float len = std::sqrt(x * x + y * y);
				if (len <= 0.0001f) return p;
				const float grow = 0.45f / len;
				return ImVec2(p.x + x * grow, p.y + y * grow);
			};
			dl->AddTriangleFilled(expand(tri.a), expand(tri.b), expand(tri.c), tri.fill);
		}

		const int safeWireBudget = (std::max)(0, wireTriangleBudget);
		if (!wireOverlay || safeWireBudget <= 0) return;
		const int wireStep = (std::max)(1, static_cast<int>(triangles.size()) / safeWireBudget);
		for (size_t i = 0; i < triangles.size(); i += static_cast<size_t>(wireStep))
		{
			const ModelPreviewTriangle& tri = triangles[i];
			dl->AddTriangle(tri.a, tri.b, tri.c, wireCol, 0.35f);
		}
	}
}

bool AssetBrowserEditor::DrawModelWirePreview(const ModelData& model, const ImVec2& size, bool wireOverlay, int triangleBudget, int wireTriangleBudget)
{
	const bool clicked = ImGui::InvisibleButton("##model_wire_preview", size);
	const ImVec2 min = ImGui::GetItemRectMin();
	const ImVec2 max = ImGui::GetItemRectMax();
	const ImVec2 center((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f);
	const float viewScale = (std::min)(size.x, size.y) * 0.43f;

	ImDrawList* dl = ImGui::GetWindowDrawList();
	const ImU32 frameCol = ImGui::GetColorU32(ImGuiCol_Border);
	const ImU32 disabledCol = ImGui::GetColorU32(ImGuiCol_TextDisabled);
	const ImVec4 modelColor = KindColor(AssetKind::Model);
	dl->AddRectFilled(min, max, ImGui::GetColorU32(ImGuiCol_FrameBg), 6.0f);
	dl->AddRect(min, max, frameCol, 6.0f);

	if (model.GetMeshParts().empty())
	{
		DrawCenteredTextInRect(dl, min, max, "No mesh data", disabledCol);
		return clicked;
	}

	const std::vector<DirectX::XMFLOAT4X4> nodeWorlds = ComputePreviewNodeWorlds(model);
	DirectX::XMFLOAT3 boundsCenter{};
	float boundsRadius = 1.0f;
	if (!ComputePreviewBounds(model, nodeWorlds, boundsCenter, boundsRadius))
	{
		DrawCenteredTextInRect(dl, min, max, "No CPU mesh preview", disabledCol);
		return clicked;
	}

	const DirectX::XMMATRIX previewRot = DirectX::XMMatrixRotationRollPitchYaw(m_modelPreviewPitch, m_modelPreviewYaw, 0.0f);
	std::vector<ModelPreviewTriangle> triangles = CollectPreviewTriangles(
		model, nodeWorlds, boundsCenter, boundsRadius, previewRot, center, viewScale, triangleBudget, modelColor);
	if (triangles.empty())
	{
		DrawCenteredTextInRect(dl, min, max, "No drawable triangles", disabledCol);
		return clicked;
	}

	dl->PushClipRect(min, max, true);
	DrawPreviewTriangles(dl, triangles, wireOverlay, wireTriangleBudget, ImGui::ColorConvertFloat4ToU32(modelColor));
	// A soft frame hides jagged clipping at the preview border and makes the model stand out.
	dl->AddRect(min, max, frameCol, 6.0f, 0, 1.0f);
	dl->PopClipRect();
	return clicked;
}

void AssetBrowserEditor::NavigateToFolder(const std::string& folderPath)
{
	std::filesystem::path fs = ResolveProjectPath(folderPath);
	if (!IsDirectoryUsable(fs)) return;
	m_currentFolder = NormalizeSlashes(MakeProjectRelativePath(fs));
	m_filter.clear();
	RefreshAssetList();
}

bool AssetBrowserEditor::IsCurrentRoot() const
{
	return NormalizeSlashes(m_currentFolder) == NormalizeSlashes(m_rootFolder);
}

AssetBrowserEditor::DropResult AssetBrowserEditor::AcceptDropOnGameViewport(
	float viewportX, float viewportY, float viewportW, float viewportH)
{
	DropResult result{};
	if (viewportW <= 1.0f || viewportH <= 1.0f) return result;

	if (!ImGui::BeginDragDropTarget()) return result;

	if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kAssetPayloadType))
	{
		result.accepted = true;
		if (payload->DataSize == sizeof(DragPayload) && payload->Data)
		{
			const DragPayload data = *static_cast<const DragPayload*>(payload->Data);
			const AssetKind kind = static_cast<AssetKind>(data.kind);
			switch (kind)
			{
			case AssetKind::Model:
				result = CreateModelEntity(data, viewportX, viewportY, viewportW, viewportH);
				result.accepted = true;
				break;
			case AssetKind::Texture:
				result = CreateTextureEntity(data, viewportX, viewportY, viewportW, viewportH);
				result.accepted = true;
				break;
			case AssetKind::EcsObjectJson:
				result = CreateEcsObjectFromJson(data, viewportX, viewportY, viewportW, viewportH);
				result.accepted = true;
				break;
			default:
				result.message = "Unsupported asset kind.";
				break;
			}
		}
		else
		{
			result.message = "Invalid asset payload.";
		}
	}

	ImGui::EndDragDropTarget();
	return result;
}
