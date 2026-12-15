#pragma once

#include "Editor/BaseEditor/BaseEditor.h"
#include "Framework/ECS/ECSWorld.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

class BaseScene;
namespace ECS { class ECSObject; }

class ECSObjectTree : public BaseEditor
{
public:
	ECSObjectTree() = default;
	~ECSObjectTree() override = default;

	void Init() override;
	void PreDraw() override;
	void DrawUI() override;

	// Gameビュー上の右クリックでも、Object Treeと同じEntityメニューを描画する。
	// 呼び出し側がImGui::BeginPopup/EndPopupを管理する。
	void DrawContextMenuContents(ECS::Entity e);

	bool HasSelected() const { return m_hasSelected; }
	ECS::Entity GetSelected() const { return m_selected; }
	void SetSelected(ECS::Entity e) { m_selected = e; m_hasSelected = true; }
	void ClearSelected() { m_hasSelected = false; m_selected = {}; }

	void MarkHierarchyDirty() { m_hierarchyDirty = true; }

	struct Node
	{
		ECS::Entity e{};
		int listIndex = -1;
	};

private:
	// DrawUI の区画。
	void ResetSelectionOnSceneChange(BaseScene* scene);
	void DropDeadSelection(ECS::World& world);
	void AddNewEntity(BaseScene* scene);
	// ライブラリの JSON を新しい Entity として読み込み、選択する。
	void LoadLibraryObject(BaseScene* scene, const std::string& path, const char* loadedStatus);
	void DrawWindowContextMenu(BaseScene* scene);
	void DrawLibrarySection(BaseScene* scene, ECS::World& world, std::vector<ECS::ECSObject>& all);
	void DrawLibrarySaveControls(BaseScene* scene, ECS::World& world, std::vector<ECS::ECSObject>& all);
	void DrawLibraryFileList(BaseScene* scene);
	void DrawSelectionSummary(BaseScene* scene, ECS::World& world, std::vector<ECS::ECSObject>& all);
	void DrawTreeBody(BaseScene* scene, ECS::World& world, std::vector<ECS::ECSObject>& all);
	void DrawFilteredEntityList(ECS::World& world, std::vector<ECS::ECSObject>& all);

	// 階層。毎フレーム作り直すが、入れ物は使い回してメモリ確保を避ける。
	std::vector<Node> m_roots;
	std::unordered_map<ECS::Entity, std::vector<Node>, ECS::EntityHash> m_children;
	std::unordered_map<ECS::Entity, int, ECS::EntityHash> m_indexMap;
	// 検索欄。空でない間は階層ではなく一致した Entity を平らに並べる。
	char m_treeFilter[128] = {};

	bool     m_hierarchyDirty = true;
	BaseScene* m_parentPivotScene = nullptr;

	ECS::Entity m_selectionAnchor{};
	std::vector<ECS::Entity> m_visibleOrderCurrent;
	std::vector<ECS::Entity> m_visibleOrderPrevious;
	BaseScene* m_selectionScene = nullptr;
	uint64_t m_selectionSceneSerial = 0;

	ECS::Entity m_selected{};
	bool m_hasSelected = false;
};
