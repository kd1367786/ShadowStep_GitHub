#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "Editor/BaseEditor/BaseEditor.h"

class Texture;
class ModelData;
struct ImVec2;

class AssetBrowserEditor : public BaseEditor
{
public:
	enum class AssetKind : std::uint32_t
	{
		Unknown = 0,
		Folder,
		Model,
		Texture,
		EcsObjectJson,
	};

	enum class ViewMode : std::uint32_t
	{
		All = 0,
		Models,
		Textures,
		EcsObjects,
	};

	enum class TextureCreateMode : std::uint32_t
	{
		Sprite2D = 0,
		Polygon3D,
	};

	struct DragPayload
	{
		std::uint32_t kind = 0;
		std::uint32_t textureCreateMode = 0;
		char path[1024]{};
		char displayName[256]{};
	};

	struct DropResult
	{
		bool accepted = false;
		bool created = false;
		std::string message;
	};

	AssetBrowserEditor() = default;
	~AssetBrowserEditor() override = default;

	void Init() override;
	void DrawUI() override;

	// GameScreen の ImGui::Image 上で呼ぶ。Asset Browser のドラッグを受け取り、
	// ドロップ位置へ Entity を生成する。
	static DropResult AcceptDropOnGameViewport(float viewportX, float viewportY, float viewportW, float viewportH);

private:
	struct AssetItem
	{
		AssetKind kind = AssetKind::Unknown;
		std::string path;
		std::string displayName;
		std::string extension;

		std::shared_ptr<Texture> previewTexture;
		bool previewTried = false;
		bool previewFailed = false;

		std::shared_ptr<ModelData> previewModel;
		bool modelPreviewTried = false;
		bool modelPreviewFailed = false;
	};

	void RefreshAssetList();
	void DrawToolbar();
	void DrawFolderPane();
	void DrawFolderTreeNode(const std::filesystem::path& folderPath, int depth);
	const std::vector<std::filesystem::path>& GetCachedChildDirectories(const std::filesystem::path& folderPath);
	void InvalidateFolderTreeCache();
	void DrawAssetGrid();
	bool DrawAssetItem(AssetItem& item, float cellSize, float iconSize);
	void DrawPreviewPanel();

	AssetItem* GetSelectedItem();
	const AssetItem* GetSelectedItem() const;
	bool ShouldShowAssetKind(AssetKind kind) const;
	void NavigateToFolder(const std::string& folderPath);
	bool IsCurrentRoot() const;

	bool EnsureTexturePreview(AssetItem& item);
	bool EnsureModelPreview(AssetItem& item);
	void DrawTexturePreview(AssetItem& item);
	void DrawModelPreview(AssetItem& item);
	bool DrawModelWirePreview(const ModelData& model, const ImVec2& size, bool wireOverlay, int triangleBudget, int wireTriangleBudget);

	std::vector<AssetItem> m_items;
	std::unordered_map<std::string, std::vector<std::filesystem::path>> m_folderChildrenCache;
	bool m_assetRootValid = false;
	std::string m_rootFolder = "Asset";
	std::string m_currentFolder = "Asset";
	std::string m_filter;
	std::string m_status;

	ViewMode m_viewMode = ViewMode::All;
	TextureCreateMode m_textureCreateMode = TextureCreateMode::Sprite2D;

	bool m_showTextureThumbnails = true;
	bool m_showModelThumbnails = true;
	bool m_resetAssetGridScroll = true;
	bool m_autoRotateModelPreview = false;
	float m_modelPreviewYaw = 0.70f;
	float m_modelPreviewPitch = 0.35f;
	int m_maxScanFiles = 4000;
	int m_selectedIndex = -1;
};
