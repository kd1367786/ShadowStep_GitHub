#pragma once

#include <cstdint>
#include <string>

#include <DirectXMath.h>
#include <imgui.h>
#include <imgui_stdlib.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
struct cmp_Checkpoint final : public ECS::IComponent
{
	// Checkpointとして使用するか。
	bool m_enabled = true;

	// Runtime上で分かりやすくするための名前。
	// Scene/Entity名には依存させず、Checkpoint自身が識別名を持つ。
	std::string m_checkpointName = "Checkpoint";

	// Entityのワールド位置へ加える復帰位置補正。
	// 地面への埋まりを避けたい場合はYを少し上げる。
	DirectX::XMFLOAT3 m_respawnOffset{ 0.0f, 0.05f, 0.0f };

	// ONの場合、復帰時にCheckpoint Entityの回転もPlayerへ適用する。
	bool m_applyRotation = false;

	// 実行時表示用。CheckpointRuntimeの保存状態そのものではない。
	bool m_isActive = false;
	uint32_t m_activationCount = 0;
	std::string m_runtimeStatus = "未有効化";

	void ExposeToEditor() override;

	void SaveData(Json& json) const override;

	void LoadData(const Json& json) override;
};
} // namespace ECS

// 旧ソース互換: ホットリロードの登録キーは従来の文字列名を維持する。
using cmp_Checkpoint = ECS::cmp_Checkpoint;

namespace CheckpointRuntime
{
	struct ActiveCheckpointInfo
	{
		bool valid = false;
		uint64_t revision = 0;
		std::string checkpointName;
		DirectX::XMFLOAT3 worldPosition{ 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT3 rotationRadians{ 0.0f, 0.0f, 0.0f };
		bool applyRotation = false;
	};

	// Activateノードから呼ぶ。SceneManagerやReload状態には依存せず、
	// 最後に有効化されたCheckpointの復帰情報をRuntime領域へ保存する。
	bool Activate(ECS::World& world, ECS::Entity checkpointEntity);

	// Respawnノードから呼ぶ。保存済みの有効CheckpointへPlayerを移動する。
	bool RespawnPlayer(ECS::World& world, ECS::Entity playerEntity);

	// Clearノードから明示的に呼ぶ。現在の有効Checkpointを破棄する。
	// FirstStart -> Clear Active Checkpoint のようにNodeGraph上で制御する。
	void ClearActive(ECS::World* world = nullptr);

	bool GetActiveCheckpoint(ActiveCheckpointInfo& outInfo);
}

void Register_cmp_Checkpoint(HotReload::HostContext& host, HotReload::SceneContext& scene);
