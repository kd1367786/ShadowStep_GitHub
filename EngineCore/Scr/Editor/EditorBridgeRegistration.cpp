#include "Pch.h"
#include "Editor/EditorBridgeRegistration.h"

#include "Editor/FreeCamera/FreeCamera.h"
#include "Editor/Selection/EditorSelection.h"
#include "Editor/UndoRedo/EditorUndoRedo.h"
#include "Framework/Runtime/EditorBridge.h"

// Editor の実装を Framework/Runtime/EditorBridge へ登録する。
// Runtime 側はこの登録を通してだけエディタ機能に触れる（Editor/... を include しない）。
namespace EditorBridgeRegistration
{
	namespace
	{
		void NotifyViewportPickClick(bool clearOnEmpty, bool contextClick)
		{
			EditorSelection::NotifyViewportPickClick(clearOnEmpty, contextClick);
		}

		bool IsFreeCameraActiveForFrame()
		{
			auto freeCamera = ImGuiManager::Instance().GetEditor<FreeCameraEditor>();
			return freeCamera && freeCamera->IsActiveCameraForFrame();
		}
	}

	void Install()
	{
		EditorBridge::Api api{};
		api.hasEcs = &EditorSelection::HasEcs;
		api.getEcs = &EditorSelection::GetEcs;
		api.isEcsSelected = &EditorSelection::IsEcsSelected;
		api.selectEcs = &EditorSelection::SelectEcs;
		api.selectEcsBatchInstance = &EditorSelection::SelectEcsBatchInstance;
		api.clear = &EditorSelection::Clear;
		api.getSelectedEcsEntities = &EditorSelection::GetSelectedEcsEntities;
		api.hasEcsBatchInstance = &EditorSelection::HasEcsBatchInstance;
		api.getEcsBatchInstanceIndex = &EditorSelection::GetEcsBatchInstanceIndex;
		api.registerEcsBatchInstanceDeleteHandler = &EditorSelection::RegisterEcsBatchInstanceDeleteHandler;

		api.notifyViewportPickClick = &NotifyViewportPickClick;
		api.blockViewportPickForCurrentFrame = &EditorSelection::BlockViewportPickForCurrentFrame;
		api.submitEcsWorldPick = &EditorSelection::SubmitEcsWorldPick;
		api.submitGameObjectWorldPick = &EditorSelection::SubmitGameObjectWorldPick;
		api.submitEcsBatchWorldPick = &EditorSelection::SubmitEcsBatchWorldPick;
		api.submitEcsOverlayPick = &EditorSelection::SubmitEcsOverlayPick;
		api.submitGameObjectOverlayPick = &EditorSelection::SubmitGameObjectOverlayPick;

		api.setTransformGizmoSuppressed = &EditorSelection::SetTransformGizmoSuppressed;
		api.isTransformGizmoSuppressed = &EditorSelection::IsTransformGizmoSuppressed;

		api.recordGroupedEcsObjectEdits = &EditorUndoRedoBridge::RecordGroupedEcsObjectEdits;
		api.isFreeCameraActiveForFrame = &IsFreeCameraActiveForFrame;

		EditorBridge::Install(api);
	}

	void Uninstall()
	{
		EditorBridge::Uninstall();
	}
}
