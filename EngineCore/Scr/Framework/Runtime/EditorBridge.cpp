#include "Pch.h"
#include "Framework/Runtime/EditorBridge.h"

namespace EditorBridge
{
	namespace
	{
		// Install/Uninstall はメインスレッドの起動/終了時だけ。呼び出し側は毎フレーム読むため、
		// コピーを取らずに直接読む（Install 中に Runtime が並行して呼ぶことは無い前提）。
		Api g_api{};
		bool g_attached = false;

		const std::vector<ECS::Entity>& EmptyEntities()
		{
			static const std::vector<ECS::Entity> empty;
			return empty;
		}
	}

	void Install(const Api& api) noexcept
	{
		g_api = api;
		g_attached = true;
	}

	void Uninstall() noexcept
	{
		g_api = Api{};
		g_attached = false;
	}

	bool IsEditorAttached() noexcept
	{
		return g_attached;
	}

	namespace Selection
	{
		bool HasEcs() { return g_api.hasEcs ? g_api.hasEcs() : false; }
		ECS::Entity GetEcs() { return g_api.getEcs ? g_api.getEcs() : ECS::Entity{}; }
		bool IsEcsSelected(ECS::Entity entity) { return g_api.isEcsSelected ? g_api.isEcsSelected(entity) : false; }
		void SelectEcs(ECS::Entity entity) { if (g_api.selectEcs) g_api.selectEcs(entity); }
		void SelectEcsBatchInstance(ECS::Entity entity, int instanceIndex) { if (g_api.selectEcsBatchInstance) g_api.selectEcsBatchInstance(entity, instanceIndex); }
		void Clear() { if (g_api.clear) g_api.clear(); }
		const std::vector<ECS::Entity>& GetSelectedEcsEntities() { return g_api.getSelectedEcsEntities ? g_api.getSelectedEcsEntities() : EmptyEntities(); }
		bool HasEcsBatchInstance() { return g_api.hasEcsBatchInstance ? g_api.hasEcsBatchInstance() : false; }
		int GetEcsBatchInstanceIndex() { return g_api.getEcsBatchInstanceIndex ? g_api.getEcsBatchInstanceIndex() : -1; }
		void RegisterEcsBatchInstanceDeleteHandler(EcsBatchInstanceDeleteHandler handler) { if (g_api.registerEcsBatchInstanceDeleteHandler) g_api.registerEcsBatchInstanceDeleteHandler(handler); }

		void NotifyViewportPickClick(bool clearOnEmpty, bool contextClick) { if (g_api.notifyViewportPickClick) g_api.notifyViewportPickClick(clearOnEmpty, contextClick); }
		void BlockViewportPickForCurrentFrame() { if (g_api.blockViewportPickForCurrentFrame) g_api.blockViewportPickForCurrentFrame(); }
		void SubmitEcsWorldPick(ECS::Entity entity, float distance) { if (g_api.submitEcsWorldPick) g_api.submitEcsWorldPick(entity, distance); }
		void SubmitGameObjectWorldPick(GameObject* object, float distance) { if (g_api.submitGameObjectWorldPick) g_api.submitGameObjectWorldPick(object, distance); }
		void SubmitEcsBatchWorldPick(ECS::Entity entity, int instanceIndex, float distance) { if (g_api.submitEcsBatchWorldPick) g_api.submitEcsBatchWorldPick(entity, instanceIndex, distance); }
		void SubmitEcsOverlayPick(ECS::Entity entity, int layer, int drawOrder) { if (g_api.submitEcsOverlayPick) g_api.submitEcsOverlayPick(entity, layer, drawOrder); }
		void SubmitGameObjectOverlayPick(GameObject* object, int drawOrder) { if (g_api.submitGameObjectOverlayPick) g_api.submitGameObjectOverlayPick(object, drawOrder); }

		void SetTransformGizmoSuppressed(bool suppressed) { if (g_api.setTransformGizmoSuppressed) g_api.setTransformGizmoSuppressed(suppressed); }
		bool IsTransformGizmoSuppressed() { return g_api.isTransformGizmoSuppressed ? g_api.isTransformGizmoSuppressed() : false; }
	}

	namespace Undo
	{
		bool RecordGroupedEcsObjectEdits(
			BaseScene* scene,
			const std::vector<ECS::Entity>& entities,
			const std::vector<nlohmann::json>& beforeSnapshots,
			const std::vector<nlohmann::json>& afterSnapshots,
			const char* label)
		{
			if (!g_api.recordGroupedEcsObjectEdits) return false;
			return g_api.recordGroupedEcsObjectEdits(scene, entities, beforeSnapshots, afterSnapshots, label);
		}
	}

	namespace FreeCamera
	{
		bool IsActiveCameraForFrame()
		{
			return g_api.isFreeCameraActiveForFrame ? g_api.isFreeCameraActiveForFrame() : false;
		}
	}
}
