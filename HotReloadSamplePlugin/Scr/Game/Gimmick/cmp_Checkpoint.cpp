#include "Pch.h"
#include "Scr/Game/Gimmick/cmp_Checkpoint.h"

#include <imgui_stdlib.h>

#include "Scr/Game/Player/cmp_Player.h"
#include "Scr/Common/Node/cmp_NodeGraph.h"
#include "Scr/Common/Physics/cmp_CollisionNode.h"
#include "Framework/Core/Logger.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Scr/Game/Presentation/GameSe.h"

// 新しいチェックポイントが有効になった。チェックポイントには NodeGraph が無いことが多いので、
// 今のシーンでこのイベントの受信ノードを持つEntity（例: プレイヤー）へ送る。
NODEGRAPH_DEFINE_SIGNAL_KEY(kCheckpointActivated, "Checkpoint.Activated", "チェックポイントが有効になった", "Checkpoint",
	"新しいチェックポイントを通った瞬間に発火します（同じ地点を通り直した時は送りません）。")

namespace
{
	struct RuntimeCheckpointState
	{
		CheckpointRuntime::ActiveCheckpointInfo active;
		uint64_t nextRevision = 1;
	};

	static RuntimeCheckpointState& CheckpointState()
	{
		// Scene Worldの寿命とは分離したPlugin Runtime状態。
		// Scene ReloadでECS/Componentが再生成されても、この値はClearノードまで保持される。
		static RuntimeCheckpointState state;
		return state;
	}

	static bool IsFinite3(const Math::Vector3& v)
	{
		return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
	}

	static Math::Vector3 QuaternionToEuler(const Math::Quaternion& q)
	{
		const float sinp = 2.0f * (q.w * q.x - q.y * q.z);
		const float pitch = std::fabs(sinp) >= 1.0f
			? std::copysign(DirectX::XM_PI / 2.0f, sinp)
			: std::asin(sinp);

		const float sinyCosp = 2.0f * (q.w * q.y + q.x * q.z);
		const float cosyCosp = 1.0f - 2.0f * (q.x * q.x + q.y * q.y);
		const float yaw = std::atan2(sinyCosp, cosyCosp);

		const float sinrCosp = 2.0f * (q.w * q.z + q.x * q.y);
		const float cosrCosp = 1.0f - 2.0f * (q.x * q.x + q.z * q.z);
		const float roll = std::atan2(sinrCosp, cosrCosp);
		return { pitch, yaw, roll };
	}

	static bool HasValidTransformParent(
		ECS::World& world,
		ECS::Entity self,
		const ECS::TransformComponent& tr)
	{
		return tr.hasParent
			&& tr.parent.IsValid()
			&& tr.parent != self
			&& world.IsAlive(tr.parent)
			&& world.Has<ECS::TransformComponent>(tr.parent);
	}

	static Math::Matrix BuildFreshWorldMatrix(
		ECS::World& world,
		ECS::Entity entity,
		int depth = 0)
	{
		const auto* tr = world.Get<ECS::TransformComponent>(entity);
		if (!tr) return Math::Matrix::Identity;

		const Math::Matrix local = tr->transform.GetLocalMatrixSM();
		if (depth >= 64 || !HasValidTransformParent(world, entity, *tr))
		{
			return local;
		}

		return local * BuildFreshWorldMatrix(world, tr->parent, depth + 1);
	}

	static Math::Matrix ResolveWorldMatrix(
		ECS::World& world,
		ECS::Entity entity,
		const ECS::TransformComponent& tr)
	{
		if (entity.IsValid() && world.IsAlive(entity))
		{
			return BuildFreshWorldMatrix(world, entity);
		}
		return tr.transform.GetLocalMatrixSM();
	}

	static Math::Vector3 ResolveWorldPosition(ECS::World& world, ECS::Entity entity, const ECS::TransformComponent& tr)
	{
		const Math::Matrix worldMatrix = ResolveWorldMatrix(world, entity, tr);
		const Math::Vector3 worldPosition(worldMatrix._41, worldMatrix._42, worldMatrix._43);
		return IsFinite3(worldPosition) ? worldPosition : tr.transform.position;
	}

	static Math::Vector3 ResolveWorldRotation(ECS::World& world, ECS::Entity entity, const ECS::TransformComponent& tr)
	{
		Math::Vector3 scale = Math::Vector3::One;
		Math::Quaternion rotation = Math::Quaternion::Identity;
		Math::Vector3 translation = Math::Vector3::Zero;
		Math::Matrix worldMatrix = ResolveWorldMatrix(world, entity, tr);
		if (!worldMatrix.Decompose(scale, rotation, translation))
		{
			return tr.transform.rotation;
		}

		rotation.Normalize();
		const Math::Vector3 euler = QuaternionToEuler(rotation);
		return IsFinite3(euler) ? euler : tr.transform.rotation;
	}

	static Math::Vector3 LocalPositionFromWorld(
		ECS::World& world,
		const ECS::TransformComponent& tr,
		const Math::Vector3& worldPosition)
	{
		if (!tr.hasParent || !tr.parent.IsValid() || !world.IsAlive(tr.parent))
		{
			return worldPosition;
		}

		if (!world.Get<ECS::TransformComponent>(tr.parent))
		{
			return worldPosition;
		}

		Math::Matrix invParent = BuildFreshWorldMatrix(world, tr.parent);
		invParent = invParent.Invert();
		const Math::Vector3 local = Math::Vector3::Transform(worldPosition, invParent);
		return IsFinite3(local) ? local : worldPosition;
	}

	static Math::Vector3 LocalRotationFromWorld(
		ECS::World& world,
		const ECS::TransformComponent& tr,
		const Math::Vector3& worldEuler)
	{
		if (!tr.hasParent || !tr.parent.IsValid() || !world.IsAlive(tr.parent))
		{
			return worldEuler;
		}

		if (!world.Get<ECS::TransformComponent>(tr.parent)) return worldEuler;

		Math::Vector3 parentScale = Math::Vector3::One;
		Math::Quaternion parentRotation = Math::Quaternion::Identity;
		Math::Vector3 parentTranslation = Math::Vector3::Zero;
		Math::Matrix parentWorld = BuildFreshWorldMatrix(world, tr.parent);
		if (!parentWorld.Decompose(parentScale, parentRotation, parentTranslation))
		{
			return worldEuler;
		}
		parentRotation.Normalize();

		Math::Matrix parentRotationMatrix = Math::Matrix::CreateFromQuaternion(parentRotation);
		parentRotationMatrix = parentRotationMatrix.Invert();
		const Math::Matrix worldRotationMatrix = Math::Matrix::CreateFromYawPitchRoll(
			worldEuler.y, worldEuler.x, worldEuler.z);
		Math::Matrix localRotationMatrix = worldRotationMatrix * parentRotationMatrix;

		Math::Vector3 localScale = Math::Vector3::One;
		Math::Quaternion localRotation = Math::Quaternion::Identity;
		Math::Vector3 localTranslation = Math::Vector3::Zero;
		if (!localRotationMatrix.Decompose(localScale, localRotation, localTranslation))
		{
			return worldEuler;
		}
		localRotation.Normalize();
		const Math::Vector3 localEuler = QuaternionToEuler(localRotation);
		return IsFinite3(localEuler) ? localEuler : worldEuler;
	}

	static void MarkTransformDirty(ECS::TransformComponent& tr)
	{
		tr.transform.matrixMode = false;
		tr.transform.MarkDirty();
		tr.dirty = true;
		tr.hasPrevWorld = false;
		tr.prevWorld = Math::Matrix::Identity;
	}

	static void ConfigureCheckpointCollisionCue(ECS::cmp_CollisionNode& collisionNode)
	{
		auto& cue = collisionNode.EnsureCue("Checkpoint");
		cue.enabled = true;
		cue.startActive = true;
		cue.active = true;
		cue.shape = Physics::ShapeDesc::MakeBox(0.9f, 1.0f, 0.9f);
		cue.localOffset = { 0.0f, 1.0f, 0.0f };
		cue.localEuler = { 0.0f, 0.0f, 0.0f };
		cue.localScale = { 1.0f, 1.0f, 1.0f };
		cue.followModelNode = false;
		cue.modelNodeName.clear();
		cue.group = Physics::CollisionGroup::Trigger;
		cue.mask = Physics::CollisionGroup::All;
		cue.typeMask = static_cast<uint32_t>(Physics::CollisionType::Event)
			| static_cast<uint32_t>(Physics::CollisionType::Sensor);
		cue.targetTypeMask = static_cast<uint32_t>(Physics::CollisionType::Player);
		cue.hitProgramColliders = true;
		cue.hitCollisionCues = false;
		cue.durationSeconds = 0.0f;
		cue.cooldownSeconds = 0.0f;
		cue.repeatHit = true;
		cue.emitSignals = true;
		cue.debugDraw = true;
		++cue.version;
	}

	static void ResetPlayerRuntimeState(cmp_Player& player)
	{
		player.m_grounded = false;
		player.m_hitWall = false;
		player.m_groundNormal = { 0.0f, 1.0f, 0.0f };
		player.m_wallNormal = { 0.0f, 0.0f, 0.0f };
		player.m_wallContactTimer = 0.0f;
		player.m_verticalVelocity = 0.0f;
		player.m_lastGroundHitDistance = -1.0f;
		player.m_stableGroundYValid = false;
		player.m_stableGroundY = 0.0f;
		player.m_actionState = PlayerActionState::Wait;
		player.m_lastActionState = PlayerActionState::Wait;
		player.m_actionStateInitialized = false;
		player.m_actionStateChanged = false;
		player.m_goal = false;
		player.m_shadow = true;
		player.m_shadowHitDistance = -1.0f;
		player.m_shadowBlockedSamples = 0;
		player.m_shadowTotalSamples = 0;
		player.m_disappearanceGauge = 0.0f;
		player.m_gameOver = false;
	}

	enum class NodeTargetMode : int
	{
		ThisEntity = 0,
		NamedEntity = 1,
	};

	template <class TComponent>
	static ECS::Entity ResolveNodeTarget(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node || !context.world) return {};

		const int modeValue = context.node->GetParam<int>("targetMode", static_cast<int>(NodeTargetMode::ThisEntity));
		const NodeTargetMode mode = modeValue == static_cast<int>(NodeTargetMode::NamedEntity)
			? NodeTargetMode::NamedEntity
			: NodeTargetMode::ThisEntity;

		if (mode == NodeTargetMode::ThisEntity)
		{
			if (!context.entity.IsValid() || !context.world->IsAlive(context.entity)) return {};
			return context.world->Get<TComponent>(context.entity) ? context.entity : ECS::Entity{};
		}

		const std::string targetName = context.node->GetParam<std::string>("targetName", std::string());
		if (targetName.empty()) return {};

		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene || &scene->GetECS() != context.world) return {};

		for (auto& obj : scene->GetECSGameObjects())
		{
			if (!obj.IsAlive() || obj.GetName() != targetName) continue;
			const ECS::Entity entity = obj.Handle();
			if (context.world->Get<TComponent>(entity)) return entity;
		}
		return {};
	}

	template <class TComponent>
	static void DrawNodeTargetSelector(
		Debug::NodeGraph::FunctionContext& context,
		const char* label,
		const char* componentLabel)
	{
		if (!context.node) return;
		auto& node = *context.node;
		if (!node.params.is_object()) node.params = Json::object();

		int targetMode = node.GetParam<int>("targetMode", static_cast<int>(NodeTargetMode::ThisEntity));
		targetMode = std::clamp(targetMode, 0, 1);
		const char* targetModes[] = { "このEntity", "名前で指定したEntity" };
		if (ImGui::Combo("対象モード###Target Mode", &targetMode, targetModes, IM_ARRAYSIZE(targetModes)))
		{
			node.SetParam("targetMode", targetMode);
		}

		if (targetMode == static_cast<int>(NodeTargetMode::NamedEntity))
		{
			std::string targetName = node.GetParam<std::string>("targetName", std::string());
			const std::string preview = targetName.empty() ? std::string("未設定") : targetName;

			BaseScene* scene = SceneManager::Instance().GetCurrentScene();
			if (scene && context.world && &scene->GetECS() == context.world && ImGui::BeginCombo(label, preview.c_str()))
			{
				for (auto& obj : scene->GetECSGameObjects())
				{
					if (!obj.IsAlive() || obj.GetName().empty()) continue;
					const ECS::Entity entity = obj.Handle();
					if (!context.world->Get<TComponent>(entity)) continue;

					std::string itemLabel = obj.GetName();
					itemLabel += " [" + std::to_string(entity.index) + ":" + std::to_string(entity.generation) + "]";
					const bool selected = obj.GetName() == targetName;
					if (ImGui::Selectable(itemLabel.c_str(), selected))
					{
						targetName = obj.GetName();
						node.SetParam("targetName", targetName);
					}
					if (selected) ImGui::SetItemDefaultFocus();
				}
				ImGui::EndCombo();
			}
			else
			{
				ImGui::TextDisabled("シーン／Worldの準備が完了するまでEntity一覧は利用できません。");
			}

			ImGui::InputText("対象名###Target Name", &targetName);
			if (ImGui::IsItemDeactivatedAfterEdit())
			{
				node.SetParam("targetName", targetName);
			}
		}

		const ECS::Entity resolved = ResolveNodeTarget<TComponent>(context);
		if (resolved.IsValid())
		{
			ImGui::TextDisabled("解決済み %s: %u:%u", componentLabel, resolved.index, resolved.generation);
		}
		else
		{
			ImGui::TextDisabled("%s を持つ対象Entityが見つかりません。", componentLabel);
		}
	}

	static void ConfigureActivateCheckpointNode(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Activate Checkpoint";
		node.cooldownSeconds = 0.0f;
		node.params = Json::object();
		node.SetParam("targetMode", static_cast<int>(NodeTargetMode::ThisEntity));
		node.SetParam("targetName", std::string());
	}

	static void DrawActivateCheckpointNode(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		context.node->title = "Activate Checkpoint";
		ImGui::TextWrapped("指定したcmp_CheckpointをRuntimeの有効復帰地点として記録します。Scene Reloadとは独立しており、CollisionCue.Checkpoint.Hitから接続するのが基本です。");
		DrawNodeTargetSelector<cmp_Checkpoint>(context, "Checkpoint Entity", "cmp_Checkpoint");
		ImGui::DragFloat("ノード側クールダウン", &context.node->cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");

		CheckpointRuntime::ActiveCheckpointInfo info{};
		if (CheckpointRuntime::GetActiveCheckpoint(info))
		{
			ImGui::SeparatorText("現在有効チェックポイント");
			ImGui::Text("%s", info.checkpointName.c_str());
			ImGui::Text("ワールド位置: %.2f / %.2f / %.2f", info.worldPosition.x, info.worldPosition.y, info.worldPosition.z);
		}
		else
		{
			ImGui::TextDisabled("有効なCheckpointはありません。Activate Checkpointがまだ実行されていません。");
		}
	}

	static void ExecuteActivateCheckpointNode(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.world) return;
		const ECS::Entity target = ResolveNodeTarget<cmp_Checkpoint>(context);
		if (!target.IsValid() || !CheckpointRuntime::Activate(*context.world, target))
		{
			Debug::Logger::Instance().Info("Checkpoint", "Activate Checkpoint failed: valid cmp_Checkpoint target was not found or disabled.");
		}
	}

	static void ConfigureRespawnPlayerNode(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Respawn Player At Checkpoint";
		node.cooldownSeconds = 0.0f;
		node.params = Json::object();
		node.SetParam("targetMode", static_cast<int>(NodeTargetMode::ThisEntity));
		node.SetParam("targetName", std::string());
	}

	static void DrawRespawnPlayerNode(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		context.node->title = "Respawn Player At Checkpoint";
		ImGui::TextWrapped("最後にActivateされたCheckpointへPlayerを移動します。SceneIdやStage JSONパスは参照しません。Playerの落下速度、GameOver、消失ゲージ、Goal状態も初期化します。");
		ImGui::TextWrapped("Reload Current Stage の右OUTへ直接つなぐのが基本です。Reload OUTはScene再生成後の新しいNodeGraphで再開されるため、Reload -> Respawn を1本のFlowとして組めます。Checkpoint未通過なら位置は変更しません。");
		DrawNodeTargetSelector<cmp_Player>(context, "Player Entity", "cmp_Player");
		ImGui::DragFloat("ノード側クールダウン", &context.node->cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");

		CheckpointRuntime::ActiveCheckpointInfo info{};
		if (CheckpointRuntime::GetActiveCheckpoint(info))
		{
			ImGui::SeparatorText("Respawn 移動先");
			ImGui::Text("チェックポイント: %s", info.checkpointName.c_str());
			ImGui::Text("ワールド位置: %.2f / %.2f / %.2f", info.worldPosition.x, info.worldPosition.y, info.worldPosition.z);
			ImGui::Text("回転を適用: %s", info.applyRotation ? "true" : "false");
		}
		else
		{
			ImGui::TextDisabled("Checkpoint未通過です。実行してもPlayer位置は変更しません。");
		}
	}

	static void ExecuteRespawnPlayerNode(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.world) return;
		const ECS::Entity playerEntity = ResolveNodeTarget<cmp_Player>(context);
		if (!playerEntity.IsValid())
		{
			Debug::Logger::Instance().Info("Checkpoint", "Respawn Player At Checkpoint failed: cmp_Player target was not found.");
			return;
		}

		if (!CheckpointRuntime::RespawnPlayer(*context.world, playerEntity))
		{
			Debug::Logger::Instance().Info("Checkpoint", "Respawn Player At Checkpoint skipped: Activate Checkpoint has not stored an active checkpoint.");
		}
	}

	static void ConfigureClearCheckpointNode(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Clear Active Checkpoint";
		node.cooldownSeconds = 0.0f;
		node.params = Json::object();
	}

	static void DrawClearCheckpointNode(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		context.node->title = "Clear Active Checkpoint";
		ImGui::TextWrapped("Runtimeに保存されている有効Checkpointを破棄します。Scene/Reload側は呼びません。ステージ初回開始時は SceneStage.FirstStart -> Clear Active Checkpoint と接続してください。");
		ImGui::DragFloat("ノード側クールダウン", &context.node->cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");

		CheckpointRuntime::ActiveCheckpointInfo info{};
		ImGui::TextDisabled("現在 有効: %s", CheckpointRuntime::GetActiveCheckpoint(info) ? info.checkpointName.c_str() : "none");
	}

	static void ExecuteClearCheckpointNode(Debug::NodeGraph::FunctionContext& context)
	{
		CheckpointRuntime::ClearActive(context.world);
	}
}

bool CheckpointRuntime::Activate(ECS::World& world, ECS::Entity checkpointEntity)
{
	if (!checkpointEntity.IsValid() || !world.IsAlive(checkpointEntity)) return false;

	auto* checkpoint = world.Get<cmp_Checkpoint>(checkpointEntity);
	const auto* transform = world.Get<ECS::TransformComponent>(checkpointEntity);
	if (!checkpoint || !transform || !checkpoint->m_enabled) return false;

	const Math::Vector3 baseWorld = ResolveWorldPosition(world, checkpointEntity, *transform);
	const Math::Vector3 respawnWorld(
		baseWorld.x + checkpoint->m_respawnOffset.x,
		baseWorld.y + checkpoint->m_respawnOffset.y,
		baseWorld.z + checkpoint->m_respawnOffset.z);
	if (!IsFinite3(respawnWorld)) return false;

	// 同じWorld内の表示状態だけを切り替える。
	// 復帰情報そのものは下のRuntimeCheckpointStateへ保存する。
	world.ViewAll<cmp_Checkpoint>([](ECS::Entity, cmp_Checkpoint& c)
	{
		c.m_isActive = false;
		if (c.m_runtimeStatus == "現在の有効復帰地点")
		{
			c.m_runtimeStatus = "別のCheckpointが有効";
		}
	});

	checkpoint->m_isActive = true;
	++checkpoint->m_activationCount;
	checkpoint->m_runtimeStatus = "現在の有効復帰地点";

	RuntimeCheckpointState& state = CheckpointState();
	ActiveCheckpointInfo info{};
	info.valid = true;
	info.revision = state.nextRevision++;
	info.checkpointName = checkpoint->m_checkpointName.empty()
		? (std::string("Checkpoint ") + std::to_string(checkpointEntity.index) + ":" + std::to_string(checkpointEntity.generation))
		: checkpoint->m_checkpointName;
	info.worldPosition = { respawnWorld.x, respawnWorld.y, respawnWorld.z };

	const Math::Vector3 checkpointWorldRotation = ResolveWorldRotation(world, checkpointEntity, *transform);
	info.rotationRadians = {
		checkpointWorldRotation.x,
		checkpointWorldRotation.y,
		checkpointWorldRotation.z };
	info.applyRotation = checkpoint->m_applyRotation;

	// 新しい地点が有効になった時だけ鐘を鳴らす。リトライでシーンが読み直され、
	// 同じ地点をもう一度通った時（Scene Reloadをまたいで同じ地点が有効のまま）は鳴らさない。
	if (!(state.active.valid && state.active.checkpointName == info.checkpointName))
	{
		// 音などはこのイベントの受信ノード（例: プレイヤー）が出す。
		NodeGraphSignalRouting::Broadcast(world, kCheckpointActivated);
	}

	// ここが唯一の保存地点。SceneManager、SceneId、JSONパス、Reload状態は参照しない。
	state.active = info;

	Debug::Logger::Instance().Info(
		"Checkpoint",
		"Activated checkpoint '%s' revision=%llu at %.3f / %.3f / %.3f.",
		state.active.checkpointName.c_str(),
		static_cast<unsigned long long>(state.active.revision),
		state.active.worldPosition.x,
		state.active.worldPosition.y,
		state.active.worldPosition.z);
	return true;
}

bool CheckpointRuntime::RespawnPlayer(ECS::World& world, ECS::Entity playerEntity)
{
	if (!playerEntity.IsValid() || !world.IsAlive(playerEntity)) return false;

	auto* player = world.Get<cmp_Player>(playerEntity);
	auto* transform = world.Get<ECS::TransformComponent>(playerEntity);
	if (!player || !transform) return false;

	ActiveCheckpointInfo info{};
	if (!GetActiveCheckpoint(info)) return false;

	const Math::Vector3 worldPosition(info.worldPosition.x, info.worldPosition.y, info.worldPosition.z);
	transform->transform.position = LocalPositionFromWorld(world, *transform, worldPosition);
	if (info.applyRotation)
	{
		const Math::Vector3 worldRotation(
			info.rotationRadians.x,
			info.rotationRadians.y,
			info.rotationRadians.z);
		transform->transform.rotation = LocalRotationFromWorld(world, *transform, worldRotation);
	}

	MarkTransformDirty(*transform);
	// NodeGraphのReload OUT継続直後でも、後続Systemが古いworld行列を読まないよう即時更新する。
	transform->world = BuildFreshWorldMatrix(world, playerEntity);
	ResetPlayerRuntimeState(*player);
	Physics::PhysicsWorld::Instance().SynchronizeOwnerTransforms(false);

	Debug::Logger::Instance().Info(
		"Checkpoint",
		"Respawned Player %u:%u at checkpoint '%s' revision=%llu -> %.3f / %.3f / %.3f.",
		playerEntity.index,
		playerEntity.generation,
		info.checkpointName.c_str(),
		static_cast<unsigned long long>(info.revision),
		info.worldPosition.x,
		info.worldPosition.y,
		info.worldPosition.z);
	return true;
}

void CheckpointRuntime::ClearActive(ECS::World* world)
{
	RuntimeCheckpointState& state = CheckpointState();
	const uint64_t clearedRevision = state.active.revision;
	state.active = {};

	if (world)
	{
		world->ViewAll<cmp_Checkpoint>([](ECS::Entity, cmp_Checkpoint& checkpoint)
		{
			checkpoint.m_isActive = false;
			checkpoint.m_runtimeStatus = "Clear Active Checkpointで記録をクリア";
		});
	}

	Debug::Logger::Instance().Info(
		"Checkpoint",
		"Cleared active checkpoint revision=%llu.",
		static_cast<unsigned long long>(clearedRevision));
}

bool CheckpointRuntime::GetActiveCheckpoint(ActiveCheckpointInfo& outInfo)
{
	outInfo = {};
	const ActiveCheckpointInfo& active = CheckpointState().active;
	if (!active.valid) return false;
	outInfo = active;
	return true;
}


// ---- エディタ表示・保存/読込 ----

namespace ECS
{
void cmp_Checkpoint::ExposeToEditor()
{
	ImGui::Checkbox("チェックポイント有効###Checkpoint Enabled", &m_enabled);
	ImGui::InputText("チェックポイント名前###Checkpoint Name", &m_checkpointName);
	ImGui::DragFloat3("Respawn オフセット###Respawn Offset", &m_respawnOffset.x, 0.05f);
	ImGui::Checkbox("Checkpoint Rotationを適用###Apply Checkpoint Rotation", &m_applyRotation);

	ImGui::SeparatorText("実行時の状態");
	ImGui::Text("このWorldで有効: %s", m_isActive ? "true" : "false");
	ImGui::Text("有効化回数: %u", static_cast<unsigned>(m_activationCount));
	ImGui::TextWrapped("状態: %s", m_runtimeStatus.c_str());
	ImGui::TextDisabled("CollisionCue.Checkpoint.Hit -> Activate Checkpoint を接続してください。");
}

void cmp_Checkpoint::SaveData(Json& json) const
{
	json["enabled"] = m_enabled;
	json["checkpointName"] = m_checkpointName;
	json["respawnOffset"] = Json::array({ m_respawnOffset.x, m_respawnOffset.y, m_respawnOffset.z });
	json["applyRotation"] = m_applyRotation;
}

void cmp_Checkpoint::LoadData(const Json& json)
{
	m_enabled = json.value("enabled", m_enabled);
	m_checkpointName = json.value("checkpointName", m_checkpointName);
	m_applyRotation = json.value("applyRotation", m_applyRotation);

	if (json.contains("respawnOffset") && json["respawnOffset"].is_array() && json["respawnOffset"].size() >= 3)
	{
		m_respawnOffset.x = json["respawnOffset"][0].get<float>();
		m_respawnOffset.y = json["respawnOffset"][1].get<float>();
		m_respawnOffset.z = json["respawnOffset"][2].get<float>();
	}

	// Scene再生成時にComponent表示は初期化する。
	// 有効な復帰情報はCheckpointRuntimeが別管理するため、Reloadで失われない。
	m_isActive = false;
	m_activationCount = 0;
	m_runtimeStatus = "未有効化";
}
} // namespace ECS

namespace HRGen_cmp_Checkpoint
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_Checkpoint);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 1005;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Gameplay;

	static bool Has(ECS::World& world, ECS::Entity entity)
	{
		return world.Has<cmp_Checkpoint>(entity);
	}

	static void Add(ECS::World& world, ECS::Entity entity)
	{
		if (!world.Has<ECS::TransformComponent>(entity))
		{
			world.Emplace<ECS::TransformComponent>(entity);
		}

		if (!world.Has<cmp_Checkpoint>(entity))
		{
			world.Emplace<cmp_Checkpoint>(entity);
		}

		ECS::cmp_CollisionNode* collisionNode = world.Get<ECS::cmp_CollisionNode>(entity);
		if (!collisionNode)
		{
			collisionNode = world.Emplace<ECS::cmp_CollisionNode>(entity);
		}
		if (collisionNode)
		{
			ConfigureCheckpointCollisionCue(*collisionNode);
		}

		if (!world.Has<cmp_NodeGraph>(entity))
		{
			world.Emplace<cmp_NodeGraph>(entity);
		}
	}

	static void Remove(ECS::World& world, ECS::Entity entity)
	{
		world.Remove<cmp_Checkpoint>(entity);
	}

	static void Draw(ECS::World& world, ECS::Entity entity)
	{
		auto* component = world.Get<cmp_Checkpoint>(entity);
		if (!component) return;

		component->ExposeToEditor();

		ImGui::SeparatorText("チェックポイント操作");
		if (ImGui::Button("Activate This Checkpoint 今すぐ###Activate This Checkpoint Now"))
		{
			CheckpointRuntime::Activate(world, entity);
		}
		ImGui::SameLine();
		if (ImGui::Button("有効 Checkpointをクリア###Clear Active Checkpoint"))
		{
			CheckpointRuntime::ClearActive(&world);
		}

		auto* collisionNode = world.Get<ECS::cmp_CollisionNode>(entity);
		const auto* cue = collisionNode ? collisionNode->FindCue("Checkpoint") : nullptr;
		if (!cue)
		{
			ImGui::TextWrapped("Checkpoint Collision Cueがありません。");
			if (collisionNode && ImGui::Button("Checkpoint Collision Cueを作成###Create Checkpoint Collision Cue"))
			{
				ConfigureCheckpointCollisionCue(*collisionNode);
			}
		}
		else
		{
			ImGui::Text("Cue Checkpoint: 有効=%s / 重なり数=%d", cue->active ? "true" : "false", cue->runtimeOverlapCount);
			ImGui::TextDisabled("プログラム信号: CollisionCue.Checkpoint.Hit");
		}
	}
}

void Register_cmp_Checkpoint(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_Checkpoint,
		HRGen_cmp_Checkpoint::kCategory,
		HRGen_cmp_Checkpoint::kOrder,
		&HRGen_cmp_Checkpoint::Has,
		&HRGen_cmp_Checkpoint::Add,
		&HRGen_cmp_Checkpoint::Remove,
		&HRGen_cmp_Checkpoint::Draw);

	HOTRELOAD_REGISTER_ECS_COMPONENT_FACTORY_AUTO(cmp_Checkpoint, HRGen_cmp_Checkpoint::kOrder, ownerId);

	auto& registry = Debug::NodeGraph::NodeGraphFunctionRegistry::Instance();
	registry.RegisterRaw(
		"Checkpoint.Activate",
		"Activate Checkpoint",
		"Checkpoint",
		"指定したcmp_CheckpointをRuntimeの有効復帰地点として記録します。",
		1000,
		ownerId,
		&ConfigureActivateCheckpointNode,
		&DrawActivateCheckpointNode,
		&ExecuteActivateCheckpointNode,
		nullptr,
		std::string_view{});

	registry.RegisterRaw(
		"Checkpoint.RespawnPlayer",
		"Respawn Player At Checkpoint",
		"Checkpoint",
		"Reload Current StageのOUTなどから、最後に有効化されたCheckpointへcmp_Playerを移動します。",
		1010,
		ownerId,
		&ConfigureRespawnPlayerNode,
		&DrawRespawnPlayerNode,
		&ExecuteRespawnPlayerNode,
		nullptr,
		std::string_view{});

	registry.RegisterRaw(
		"Checkpoint.ClearCurrent",
		"Clear Active Checkpoint",
		"Checkpoint",
		"Runtimeの有効Checkpoint記録を破棄します。",
		1020,
		ownerId,
		&ConfigureClearCheckpointNode,
		&DrawClearCheckpointNode,
		&ExecuteClearCheckpointNode,
		nullptr,
		std::string_view{});

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_Checkpoint::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_Checkpoint::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
