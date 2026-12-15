#include "Pch.h"
#include "cmp_Goal.h"

#include "Scr/Common/Physics/cmp_Collider.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"

namespace
{
	void ConfigureGoalTriggerCollider(ECS::cmp_Collider& collider)
	{
		collider.enabled = true;
		collider.bodyMode = ECS::ColliderBodyMode::Trigger;
		collider.isTrigger = true;
		// GoalはPlayerの移動カプセルに押し返されないよう、
		// PlayerのCharacter Collision Maskに含まれないRay Groupへ置く。
		// bodyModeはTriggerなのでBulletの接触応答も発生しない。
		collider.group = Physics::CollisionGroup::Ray;
		collider.mask = Physics::CollisionGroup::All;
		collider.typeMask = static_cast<uint32_t>(Physics::CollisionType::Event)
			| static_cast<uint32_t>(Physics::CollisionType::Sensor);
		// 見た目どおりの当たり判定にするため、モデルの頂点から凸包を作る（モデルが無ければ sys_Goal が箱に戻す）。
		collider.shape = Physics::ShapeDesc::MakeBox(0.75f, 0.75f, 0.75f);
		collider.shape.type = Physics::ShapeType::ConvexHull;
		collider.uiShapeDraft = collider.shape;
		collider.uiShapeDraftValid = true;
		++collider.version;
	}
}


// ---- エディタ表示・保存/読込 ----

void ECS::cmp_Goal::ExposeToEditor()
{
	ImGui::Checkbox("ゴール有効###Goal Enabled", &m_enabled);
	ImGui::Checkbox("自動作成プレイヤー Sensor###Auto Create Player Sensor", &m_autoCreatePlayerSensor);
	ImGui::TextDisabled("Goalに触れたPlayerの cmp_Player::m_Goal を true にします。");
	ImGui::TextDisabled("Goal/Player Sensorは押し出しに使わず、重なり検出だけに使います。");
	ImGui::TextDisabled("Goalのcmp_Colliderは Trigger + Ray Group にして、Player移動の壁判定から外します。");

	ImGui::SeparatorText("実行時の状態");
	ImGui::Text("到達: %s", m_reached ? "true" : "false");
	ImGui::Text("プレイヤー接触中: %s", m_touchingPlayer ? "true" : "false");
	ImGui::Text("このフレームで接触: %s", m_touchedThisFrame ? "true" : "false");
	ImGui::Text("接触プレイヤー数: %d", m_touchingPlayerCount);
	if (m_lastTouchedPlayer.IsValid())
	{
		ImGui::Text("最後のプレイヤーEntity: %u / %u", m_lastTouchedPlayer.index, m_lastTouchedPlayer.generation);
	}
	else
	{
		ImGui::TextDisabled("最後のプレイヤーEntity: なし");
	}

	if (ImGui::Button("ゴールの実行状態をリセット###Reset Goal Runtime State"))
	{
		m_reached = false;
		m_touchingPlayer = false;
		m_touchedThisFrame = false;
		m_touchingPlayerCount = 0;
		m_lastTouchedPlayer = {};
	}

	ImGui::SeparatorText("対象フィルター");
	ImGui::Text("対象タイプマスク: 0x%08X", static_cast<unsigned>(m_targetTypeMask));
	if (ImGui::SmallButton("すべて##GoalTarget"))
	{
		m_targetTypeMask = static_cast<uint32_t>(Physics::CollisionType::All);
	}
	ImGui::SameLine();
	if (ImGui::SmallButton("プレイヤー のみ##GoalTarget"))
	{
		m_targetTypeMask = static_cast<uint32_t>(Physics::CollisionType::Player);
	}
	ImGui::SameLine();
	if (ImGui::SmallButton("既定 + プレイヤー + センサー##GoalTarget"))
	{
		m_targetTypeMask = static_cast<uint32_t>(Physics::CollisionType::Default)
			| static_cast<uint32_t>(Physics::CollisionType::Player)
			| static_cast<uint32_t>(Physics::CollisionType::Sensor);
	}
}

void ECS::cmp_Goal::SaveData(Json& json) const
{
	json["enabled"] = m_enabled;
	json["autoCreatePlayerSensor"] = m_autoCreatePlayerSensor;
	json["targetTypeMask"] = m_targetTypeMask;
}

void ECS::cmp_Goal::LoadData(const Json& json)
{
	m_enabled = json.value("enabled", m_enabled);
	m_autoCreatePlayerSensor = json.value("autoCreatePlayerSensor", json.value("autoCreatePlayerCollider", m_autoCreatePlayerSensor));
	m_targetTypeMask = json.value("targetTypeMask", m_targetTypeMask);
	if (m_targetTypeMask == 0u)
	{
		m_targetTypeMask = static_cast<uint32_t>(Physics::CollisionType::All);
	}

	m_reached = false;
	m_touchingPlayer = false;
	m_touchedThisFrame = false;
	m_touchingPlayerCount = 0;
	m_lastTouchedPlayer = {};
}

namespace HRGen_cmp_Goal
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_Goal);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 1010;
	static constexpr ECS::Editor::ComponentCategory kCategory =
		ECS::Editor::ComponentCategory::Gameplay;

	static bool Has(ECS::World& world, ECS::Entity entity)
	{
		return world.Has<cmp_Goal>(entity);
	}

	static void Add(ECS::World& world, ECS::Entity entity)
	{
		if (!world.Has<ECS::TransformComponent>(entity))
		{
			world.Emplace<ECS::TransformComponent>(entity);
		}

		if (!world.Has<cmp_Goal>(entity))
		{
			world.Emplace<cmp_Goal>(entity);
		}

		if (!world.Has<ECS::cmp_Collider>(entity))
		{
			if (auto* collider = world.Emplace<ECS::cmp_Collider>(entity))
			{
				ConfigureGoalTriggerCollider(*collider);
			}
		}
	}

	static void Remove(ECS::World& world, ECS::Entity entity)
	{
		world.Remove<cmp_Goal>(entity);
	}

	static void Draw(ECS::World& world, ECS::Entity entity)
	{
		if (auto* component = world.Get<cmp_Goal>(entity))
		{
			component->ExposeToEditor();
		}
	}
}

void Register_cmp_Goal(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_Goal,
		HRGen_cmp_Goal::kCategory,
		HRGen_cmp_Goal::kOrder,
		&HRGen_cmp_Goal::Has,
		&HRGen_cmp_Goal::Add,
		&HRGen_cmp_Goal::Remove,
		&HRGen_cmp_Goal::Draw);

	HOTRELOAD_REGISTER_ECS_COMPONENT_FACTORY_AUTO(cmp_Goal, HRGen_cmp_Goal::kOrder, ownerId);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_Goal::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_Goal::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
