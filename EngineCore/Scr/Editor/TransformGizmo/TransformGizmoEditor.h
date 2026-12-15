#pragma once

#include "Editor/BaseEditor/BaseEditor.h"
#include "imgui.h"
#include "ImGuizmo.h"

class TransformGizmoEditor : public BaseEditor
{
public:
	TransformGizmoEditor() = default;
	~TransformGizmoEditor() override = default;

	void Init() override;
	void DrawUI() override;

private:
	void DrawSettingsWindow();
	void DrawGizmoOverlay();
	const float* SnapForOperation(ImGuizmo::OPERATION operation) const;
	void ApplyShortcuts();

	bool m_enabled = true;
	bool m_useSnap = true;
	bool m_drawGrid = true;
	bool m_requireGameViewportHover = true;
	bool m_clipToGameViewport = true;

	ImGuizmo::OPERATION m_operation = ImGuizmo::TRANSLATE;
	ImGuizmo::MODE m_mode = ImGuizmo::WORLD;

	bool m_dragLockActive = false;
	ImGuizmo::OPERATION m_lockedOperation = ImGuizmo::TRANSLATE;
	ImGuizmo::MODE m_lockedMode = ImGuizmo::WORLD;
	bool m_lockedUseSnap = true;
	float m_lockedSnap[3] = { 1.0f, 1.0f, 1.0f };

	// 操作を離した時に Inspector の数値を丸める。
	// 回転はギズモの合成で 89.98 のような端数が残りやすいので、既定でON。
	bool m_tidyNumbersOnRelease = true;
	float m_tidyRotationStepDeg = 1.0f;
	float m_tidyLinearStep = 0.001f;

	float m_snapTranslation[3] = { 1.0f, 1.0f, 1.0f };
	float m_snapRotation[3] = { 15.0f, 15.0f, 15.0f };
	float m_snapScale[3] = { 0.1f, 0.1f, 0.1f };

	float m_gridSize = 20.0f;
	float m_gizmoSizeClipSpace = 0.16f;
};
