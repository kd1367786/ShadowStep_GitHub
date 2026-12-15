#pragma once

#include <cstdint>
#include <imgui.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"
#include "Framework/Physics/PhysicsTypes.h"

namespace ECS
{
struct cmp_Goal final : public ECS::IComponent
{
	// Goal判定を有効にする。
	bool m_enabled = true;

	// Playerにcmp_Colliderが無い場合、Goal検出専用のSensor Capsuleを自動追加する。
	// SensorはCollisionGroup::Rayに置くため、Player移動の押し出し・壁判定には使われない。
	bool m_autoCreatePlayerSensor = true;

	// Goal側のTriggerが拾う対象Type。
	// 既存SceneでPlayer側ColliderのTypeがDefault/Sensorでも拾えるよう、初期値はAll。
	uint32_t m_targetTypeMask = static_cast<uint32_t>(Physics::CollisionType::All);

	// 実行時状態。保存しない。
	bool m_reached = false;
	bool m_touchingPlayer = false;
	bool m_touchedThisFrame = false;
	int m_touchingPlayerCount = 0;
	ECS::Entity m_lastTouchedPlayer{};

	void ExposeToEditor() override;

	void SaveData(Json& json) const override;

	void LoadData(const Json& json) override;
};
} // namespace ECS

// 旧コード向けの型名。保存データ・HotReload登録キーは変更しません。
using cmp_Goal = ECS::cmp_Goal;

void Register_cmp_Goal(HotReload::HostContext& host, HotReload::SceneContext& scene);
