#pragma once

#include "Editor/BaseEditor/BaseEditor.h"

#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

class BaseScene;
class GameObject;
class Transform;

class GameObjectTree : public BaseEditor
{
public:
	GameObjectTree() = default;
	~GameObjectTree() override = default;

	void Init() override;
	void PreDraw() override;
	void DrawUI() override;

	// Gameビュー上の右クリックメニュー。呼び出し側がPopupを管理する。
	void DrawContextMenuContents(GameObject* obj);

	GameObject* GetSelected() const { return m_selected; }
	void SetSelected(GameObject* obj) { m_selected = obj; }

	// 親変更・生成・破棄などで階層が変わったときに呼ぶ。
	void MarkHierarchyDirty() { m_hierarchyDirty = true; }

public:
	struct Node
	{
		GameObject* obj = nullptr;
		int index = -1;
	};

private:

	std::vector<Node> m_roots;
	std::unordered_map<GameObject*, std::vector<Node>> m_children;
	std::unordered_map<Transform*, Node> m_byTransform;

	size_t   m_cachedCount = 0;
	uint32_t m_drawCounter = 0;
	bool     m_hierarchyDirty = true;
	BaseScene* m_parentPivotScene = nullptr;

	// Shift範囲選択はSceneをまたいで保持しない。前フレームの表示順は、
	// 上方向へのShiftクリックでも範囲を即時解決するために使う。
	GameObject* m_selectionAnchor = nullptr;
	std::vector<GameObject*> m_visibleOrderCurrent;
	std::vector<GameObject*> m_visibleOrderPrevious;
	BaseScene* m_selectionScene = nullptr;
	uint64_t m_selectionSceneSerial = 0;

	void RebuildHierarchy(const std::vector<std::shared_ptr<GameObject>>& all);
	bool ShouldRebuild(const std::vector<std::shared_ptr<GameObject>>& all) const;

	// DrawUI の区画。
	void SyncSelectionWithScene(BaseScene* scene, std::vector<std::shared_ptr<GameObject>>& all);
	void DropStaleSelection(const std::vector<std::shared_ptr<GameObject>>& all);
	void DrawCreateDeleteSection(BaseScene* scene);
	void DrawSelectionSummary();
	void DrawFilteredList(const std::vector<std::shared_ptr<GameObject>>& all);
	void DrawHierarchyTree(BaseScene* scene, std::vector<std::shared_ptr<GameObject>>& all,
		std::vector<Node>& roots, std::unordered_map<GameObject*, std::vector<Node>>& children);

	GameObject* m_selected = nullptr;
};
