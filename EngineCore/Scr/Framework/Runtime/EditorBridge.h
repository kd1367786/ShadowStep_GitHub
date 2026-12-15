#pragma once

// Runtime（ゲームプラグインの System / Component）からエディタ機能を使うための仲介。
//
// 依存の向き:
//   Runtime  ──呼ぶ──▶  EditorBridge（Framework）  ◀──実装を登録──  Editor
//
// Runtime は Editor/... を include せず、このヘッダーだけを使う。
// エディタは起動時（ImGuiManager::Init）に実装を Install し、終了時に Uninstall する。
// エディタが居ない構成（Runtime 単体）では、すべて「選択なし・何もしない」既定動作になる。
//
// 対象は Runtime 側の描画/当たり判定と結び付いた編集補助だけ:
//   - 選択状態の参照・ビューポートでのピック候補提出
//   - Transform ギズモの抑制
//   - Undo への記録
//   - FreeCamera が描画カメラかどうか

#include <vector>

#include <json.hpp>

#include "Framework/Core/EngineCoreAPI.h"
#include "Framework/ECS/ECSWorld.h"

class BaseScene;
class GameObject;

namespace EditorBridge
{
	using EcsBatchInstanceDeleteHandler = bool(*)(ECS::World& world, ECS::Entity entity, int instanceIndex);

	// エディタが登録する実装。未使用の関数は nullptr でよい（既定動作になる）。
	struct Api
	{
		// ---- 選択 ----
		bool (*hasEcs)() = nullptr;
		ECS::Entity (*getEcs)() = nullptr;
		bool (*isEcsSelected)(ECS::Entity entity) = nullptr;
		void (*selectEcs)(ECS::Entity entity) = nullptr;
		void (*selectEcsBatchInstance)(ECS::Entity entity, int instanceIndex) = nullptr;
		void (*clear)() = nullptr;
		const std::vector<ECS::Entity>& (*getSelectedEcsEntities)() = nullptr;
		bool (*hasEcsBatchInstance)() = nullptr;
		int (*getEcsBatchInstanceIndex)() = nullptr;
		void (*registerEcsBatchInstanceDeleteHandler)(EcsBatchInstanceDeleteHandler handler) = nullptr;

		// ---- ビューポートのピック ----
		void (*notifyViewportPickClick)(bool clearOnEmpty, bool contextClick) = nullptr;
		void (*blockViewportPickForCurrentFrame)() = nullptr;
		void (*submitEcsWorldPick)(ECS::Entity entity, float distance) = nullptr;
		void (*submitGameObjectWorldPick)(GameObject* object, float distance) = nullptr;
		void (*submitEcsBatchWorldPick)(ECS::Entity entity, int instanceIndex, float distance) = nullptr;
		void (*submitEcsOverlayPick)(ECS::Entity entity, int layer, int drawOrder) = nullptr;
		void (*submitGameObjectOverlayPick)(GameObject* object, int drawOrder) = nullptr;

		// ---- ギズモ ----
		void (*setTransformGizmoSuppressed)(bool suppressed) = nullptr;
		bool (*isTransformGizmoSuppressed)() = nullptr;

		// ---- Undo ----
		bool (*recordGroupedEcsObjectEdits)(
			BaseScene* scene,
			const std::vector<ECS::Entity>& entities,
			const std::vector<nlohmann::json>& beforeSnapshots,
			const std::vector<nlohmann::json>& afterSnapshots,
			const char* label) = nullptr;

		// ---- FreeCamera ----
		bool (*isFreeCameraActiveForFrame)() = nullptr;
	};

	ENGINECORE_API void Install(const Api& api) noexcept;
	ENGINECORE_API void Uninstall() noexcept;
	ENGINECORE_API bool IsEditorAttached() noexcept;

	// Runtime から使う入口。関数名は Editor 側（EditorSelection 等）と揃えてある。
	namespace Selection
	{
		ENGINECORE_API bool HasEcs();
		ENGINECORE_API ECS::Entity GetEcs();
		ENGINECORE_API bool IsEcsSelected(ECS::Entity entity);
		ENGINECORE_API void SelectEcs(ECS::Entity entity);
		ENGINECORE_API void SelectEcsBatchInstance(ECS::Entity entity, int instanceIndex);
		ENGINECORE_API void Clear();
		// エディタが居なければ空配列。
		ENGINECORE_API const std::vector<ECS::Entity>& GetSelectedEcsEntities();
		ENGINECORE_API bool HasEcsBatchInstance();
		ENGINECORE_API int GetEcsBatchInstanceIndex();
		ENGINECORE_API void RegisterEcsBatchInstanceDeleteHandler(EcsBatchInstanceDeleteHandler handler);

		ENGINECORE_API void NotifyViewportPickClick(bool clearOnEmpty, bool contextClick = false);
		ENGINECORE_API void BlockViewportPickForCurrentFrame();
		ENGINECORE_API void SubmitEcsWorldPick(ECS::Entity entity, float distance);
		ENGINECORE_API void SubmitGameObjectWorldPick(GameObject* object, float distance);
		ENGINECORE_API void SubmitEcsBatchWorldPick(ECS::Entity entity, int instanceIndex, float distance);
		ENGINECORE_API void SubmitEcsOverlayPick(ECS::Entity entity, int layer, int drawOrder);
		ENGINECORE_API void SubmitGameObjectOverlayPick(GameObject* object, int drawOrder);

		ENGINECORE_API void SetTransformGizmoSuppressed(bool suppressed);
		ENGINECORE_API bool IsTransformGizmoSuppressed();
	}

	namespace Undo
	{
		// 複数 ECS Entity の編集を1回の Undo として記録する。エディタが居なければ false。
		ENGINECORE_API bool RecordGroupedEcsObjectEdits(
			BaseScene* scene,
			const std::vector<ECS::Entity>& entities,
			const std::vector<nlohmann::json>& beforeSnapshots,
			const std::vector<nlohmann::json>& afterSnapshots,
			const char* label);
	}

	namespace FreeCamera
	{
		// エディタの FreeCamera がこのフレームの描画カメラか。エディタが居なければ false。
		ENGINECORE_API bool IsActiveCameraForFrame();
	}
}
