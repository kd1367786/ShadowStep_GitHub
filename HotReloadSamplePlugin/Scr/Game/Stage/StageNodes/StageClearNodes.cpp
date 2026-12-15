#include "Pch.h"
#include "Scr/Game/Stage/StageNodes/StageClearNodes.h"
#include "Scr/Common/Node/SceneNodes/SceneNodeShared.h"
#include "Scr/Common/Node/SceneNodes/UpdateControlNodes.h"
#include "Scr/Common/Node/SceneNodes/SceneChangeNodes.h"
// ゲーム固有の型は Common の SceneNodeShared.h からではなく、ここで直接 include する。
#include "Scr/Game/Player/cmp_Player.h"
#include "Scr/Game/Player/cmp_PlayerCamera.h"
#include "Scr/Game/Stage/cmp_Goal.h"
#include "Scr/Game/Stage/cmp_StageViewCamera.h"
#include "Scr/Game/Stage/sys_GoalCelebration.h"
#include "Scr/Game/Stage/StageProgressContext.h"

namespace SceneNodes
{
	enum class MoveEntityDestinationMode : int
	{
		WorldPosition = 0,
		NamedEntity = 1,
	};

	enum class MoveEntityEaseMode : int
	{
		Linear = 0,
		SmoothStep = 1,
		EaseOutCubic = 2,
	};

	struct TransformMoveRequest
	{
		ECS::World* world = nullptr;
		uint64_t sceneSerial = 0;
		ECS::Entity ownerEntity{};
		int nodeId = -1;
		ECS::Entity targetEntity{};
		Math::Vector3 startWorld = Math::Vector3::Zero;
		Math::Vector3 targetWorld = Math::Vector3::Zero;
		float durationSeconds = 0.0f;
		float elapsedSeconds = 0.0f;
		int easeMode = static_cast<int>(MoveEntityEaseMode::SmoothStep);
		bool faceMoveDirection = false;

	};

	static std::vector<TransformMoveRequest>& TransformMoveRequests()
	{
		static std::vector<TransformMoveRequest> requests;
		return requests;
	}

	static bool SameNodeGraphEntity(ECS::Entity a, ECS::Entity b)
	{
		return a.index == b.index && a.generation == b.generation;
	}

	static bool IsFiniteMoveVector(const Math::Vector3& value)
	{
		return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
	}

	static Math::Vector3 SanitizeMoveVector(const Math::Vector3& value, const Math::Vector3& fallback = Math::Vector3::Zero)
	{
		if (!IsFiniteMoveVector(value)) return fallback;
		constexpr float kCoordinateLimit = 100000.0f;
		return Math::Vector3(
			std::clamp(value.x, -kCoordinateLimit, kCoordinateLimit),
			std::clamp(value.y, -kCoordinateLimit, kCoordinateLimit),
			std::clamp(value.z, -kCoordinateLimit, kCoordinateLimit));
	}

	static Math::Vector3 WorldPositionFromNodeTransform(ECS::World& world, const ECS::TransformComponent& tr)
	{
		Math::Matrix worldMatrix = tr.transform.GetLocalMatrixSM();
		if (tr.hasParent && tr.parent.IsValid() && world.IsAlive(tr.parent))
		{
			if (const auto* parentTr = world.Get<ECS::TransformComponent>(tr.parent))
			{
				worldMatrix = worldMatrix * parentTr->world;
			}
		}
		return SanitizeMoveVector(Math::Vector3(worldMatrix._41, worldMatrix._42, worldMatrix._43), tr.transform.position);
	}

	static Math::Vector3 LocalPositionFromNodeWorld(ECS::World& world, const ECS::TransformComponent& tr, const Math::Vector3& worldPosition)
	{
		if (!tr.hasParent || !tr.parent.IsValid() || !world.IsAlive(tr.parent))
		{
			return SanitizeMoveVector(worldPosition);
		}

		const auto* parentTr = world.Get<ECS::TransformComponent>(tr.parent);
		if (!parentTr)
		{
			return SanitizeMoveVector(worldPosition);
		}

		Math::Matrix invParent = parentTr->world.Invert();
		const Math::Vector3 local = Math::Vector3::Transform(worldPosition, invParent);
		return SanitizeMoveVector(local, worldPosition);
	}

	static void RefreshNodeTransformWorld(ECS::World& world, ECS::TransformComponent& tr)
	{
		Math::Matrix worldMatrix = tr.transform.GetLocalMatrixSM();
		if (tr.hasParent && tr.parent.IsValid() && world.IsAlive(tr.parent))
		{
			if (const auto* parentTr = world.Get<ECS::TransformComponent>(tr.parent))
			{
				worldMatrix = worldMatrix * parentTr->world;
			}
		}
		tr.world = worldMatrix;
	}

	static void WriteNodeTransformWorldPosition(ECS::World& world, ECS::TransformComponent& tr, const Math::Vector3& worldPosition)
	{
		tr.transform.position = LocalPositionFromNodeWorld(world, tr, worldPosition);
		tr.transform.matrixMode = false;
		tr.transform.MarkDirty();
		tr.dirty = true;
		RefreshNodeTransformWorld(world, tr);
	}

	static void WriteNodeTransformWorldMatrix(ECS::World& world, ECS::TransformComponent& tr, const Math::Matrix& worldMatrix)
	{
		Math::Matrix localMatrix = worldMatrix;
		if (tr.hasParent && tr.parent.IsValid() && world.IsAlive(tr.parent))
		{
			if (const auto* parentTr = world.Get<ECS::TransformComponent>(tr.parent))
			{
				localMatrix = worldMatrix * parentTr->world.Invert();
			}
		}

		tr.transform.SetLocalMatrix(localMatrix);
		tr.dirty = true;
		RefreshNodeTransformWorld(world, tr);
	}

	static Math::Matrix BuildNodeCameraLookAtWorld(const Math::Vector3& eye, const Math::Vector3& target)
	{
		const DirectX::XMVECTOR eyeVector = DirectX::XMVectorSet(eye.x, eye.y, eye.z, 1.0f);
		const DirectX::XMVECTOR targetVector = DirectX::XMVectorSet(target.x, target.y, target.z, 1.0f);
		const DirectX::XMVECTOR upVector = DirectX::XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
		Math::Matrix viewMatrix(DirectX::XMMatrixLookAtLH(eyeVector, targetVector, upVector));
		return viewMatrix.Invert();
	}

	static Math::Vector3 FlatNormalizedDirection(const Math::Vector3& from, const Math::Vector3& to, const Math::Vector3& fallback = Math::Vector3::Forward)
	{
		Math::Vector3 direction = to - from;
		direction.y = 0.0f;
		if (!IsFiniteMoveVector(direction) || direction.LengthSquared() <= 0.000001f)
		{
			direction = fallback;
			direction.y = 0.0f;
		}
		if (direction.LengthSquared() <= 0.000001f)
		{
			direction = Math::Vector3::Forward;
		}
		direction.Normalize();
		return direction;
	}

	static float ApplyMoveEntityEase(float t, int easeMode)
	{
		t = std::clamp(t, 0.0f, 1.0f);
		switch (static_cast<MoveEntityEaseMode>(easeMode))
		{
		case MoveEntityEaseMode::Linear:
			return t;
		case MoveEntityEaseMode::EaseOutCubic:
		{
			const float inv = 1.0f - t;
			return 1.0f - inv * inv * inv;
		}
		case MoveEntityEaseMode::SmoothStep:
		default:
			return t * t * (3.0f - 2.0f * t);
		}
	}

	static ECS::Entity ResolveMoveTargetEntity(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.world || !context.node) return {};
		if (context.node->updateControlTarget == 0)
		{
			return context.entity.IsValid() && context.world->IsAlive(context.entity) ? context.entity : ECS::Entity{};
		}
		return ResolveUpdateControlTargetEntity(context.world, *context.node);
	}

	static std::string ResolveNamedEntityParam(const Debug::NodeGraph::NodeGraphNode& node, const char* key)
	{
		return TrimSpacesAndQuotes(node.GetParam<std::string>(key, std::string()));
	}

	static void DrawNamedEntityParamSelector(Debug::NodeGraph::FunctionContext& context, const char* key, const char* label)
	{
		if (!context.node || !key || !label) return;
		auto& node = *context.node;
		std::string value = ResolveNamedEntityParam(node, key);
		if (ImGui::InputText(label, &value))
		{
			node.SetParam(key, value);
		}

		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		const std::string preview = value.empty() ? std::string("未設定") : value;
		std::string comboLabel = std::string(label) + " 一覧";
		if (scene && ImGui::BeginCombo(comboLabel.c_str(), preview.c_str()))
		{
			for (auto& obj : scene->GetECSGameObjects())
			{
				if (!obj.IsAlive() || obj.GetName().empty()) continue;
				const ECS::Entity handle = obj.Handle();
				const std::string itemLabel = obj.GetName() + " [" + std::to_string(handle.index) + ":" + std::to_string(handle.generation) + "]";
				const bool selected = obj.GetName() == value;
				if (ImGui::Selectable(itemLabel.c_str(), selected))
				{
					value = obj.GetName();
					node.SetParam(key, value);
				}
				if (selected) ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}
	}

	static void SetMoveParamVector3(Debug::NodeGraph::NodeGraphNode& node, const char* prefix, const float values[3])
	{
		node.SetParam((std::string(prefix) + "X").c_str(), values[0]);
		node.SetParam((std::string(prefix) + "Y").c_str(), values[1]);
		node.SetParam((std::string(prefix) + "Z").c_str(), values[2]);
	}

	static Math::Vector3 GetMoveParamVector3(const Debug::NodeGraph::NodeGraphNode& node, const char* prefix, const Math::Vector3& fallback)
	{
		return Math::Vector3(
			node.GetParam<float>((std::string(prefix) + "X").c_str(), fallback.x),
			node.GetParam<float>((std::string(prefix) + "Y").c_str(), fallback.y),
			node.GetParam<float>((std::string(prefix) + "Z").c_str(), fallback.z));
	}

	static void ConfigureMoveEntityTo(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Move Entity To";
		node.updateControlTarget = 0;
		node.updateControlTargetName.clear();
		node.waitSeconds = 0.75f;
		node.cooldownSeconds = 0.0f;
		node.SetParam("destinationMode", static_cast<int>(MoveEntityDestinationMode::WorldPosition));
		node.SetParam("destinationEntityName", std::string());
		node.SetParam("destinationX", 0.0f);
		node.SetParam("destinationY", 0.0f);
		node.SetParam("destinationZ", 0.0f);
		node.SetParam("offsetX", 0.0f);
		node.SetParam("offsetY", 0.0f);
		node.SetParam("offsetZ", 0.0f);
		node.SetParam("easeMode", static_cast<int>(MoveEntityEaseMode::SmoothStep));
		node.SetParam("faceMoveDirection", false);
		node.SetParam("frontViewCameraEnabled", false);
		node.SetParam("frontViewCameraName", std::string());
		node.SetParam("frontViewDistance", 6.0f);
		node.SetParam("frontViewHeight", 3.0f);
		node.SetParam("frontViewSideOffset", 0.0f);
		node.SetParam("frontViewLookAtHeight", 1.25f);
	}

	static void DrawMoveEntityToInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;

		ImGui::TextWrapped("Entityをワールド座標、または別Entityの位置へ滑らかに移動します。親子関係があるEntityもワールド座標基準で正しく移動します。移動完了後にOUTへ進みます。");

		static const char* kTargetModes[] = { "このEntity", "名前で指定したEntity" };
		node.updateControlTarget = std::clamp(node.updateControlTarget, 0, 1);
		ImGui::Combo("移動対象###Move Target", &node.updateControlTarget, kTargetModes, IM_ARRAYSIZE(kTargetModes));
		if (node.updateControlTarget == 1)
		{
			DrawUpdateControlTargetSelector(context);
		}

		int destinationMode = node.GetParam<int>("destinationMode", 0);
		destinationMode = std::clamp(destinationMode, 0, 1);
		static const char* kDestinationModes[] = { "ワールド位置", "指定Entityの位置" };
		if (ImGui::Combo("移動先###Destination", &destinationMode, kDestinationModes, IM_ARRAYSIZE(kDestinationModes)))
		{
			node.SetParam("destinationMode", destinationMode);
		}

		if (destinationMode == static_cast<int>(MoveEntityDestinationMode::NamedEntity))
		{
			DrawNamedEntityParamSelector(context, "destinationEntityName", "Destination Entity");
		}
		else
		{
			const Math::Vector3 destination = GetMoveParamVector3(node, "destination", Math::Vector3::Zero);
			float values[3] = { destination.x, destination.y, destination.z };
			if (ImGui::DragFloat3("ワールド位置###World Position", values, 0.05f))
			{
				SetMoveParamVector3(node, "destination", values);
			}
		}

		const Math::Vector3 offset = GetMoveParamVector3(node, "offset", Math::Vector3::Zero);
		float offsetValues[3] = { offset.x, offset.y, offset.z };
		if (ImGui::DragFloat3("移動先オフセット###Destination Offset", offsetValues, 0.05f))
		{
			SetMoveParamVector3(node, "offset", offsetValues);
		}

		ImGui::DragFloat("移動秒###Move Seconds", &node.waitSeconds, 0.01f, 0.0f, 60.0f, "%.2f sec");
		int easeMode = node.GetParam<int>("easeMode", static_cast<int>(MoveEntityEaseMode::SmoothStep));
		easeMode = std::clamp(easeMode, 0, 2);
		static const char* kEaseModes[] = { "線形", "滑らかな補間", "3次の減速補間" };
		if (ImGui::Combo("イージング###Ease", &easeMode, kEaseModes, IM_ARRAYSIZE(kEaseModes)))
		{
			node.SetParam("easeMode", easeMode);
		}

		bool faceMoveDirection = node.GetParam<bool>("faceMoveDirection", false);
		if (ImGui::Checkbox("Face 移動方向###Face Move Direction", &faceMoveDirection))
		{
			node.SetParam("faceMoveDirection", faceMoveDirection);
		}

		ImGui::SeparatorText("演出用の前方カメラ");
		bool frontViewCameraEnabled = node.GetParam<bool>("frontViewCameraEnabled", false);
		if (ImGui::Checkbox("Place カメラ中前方 Of 移動対象###Place Camera In Front Of Move Target", &frontViewCameraEnabled))
		{
			node.SetParam("frontViewCameraEnabled", frontViewCameraEnabled);
		}
		if (frontViewCameraEnabled)
		{
			DrawNamedEntityParamSelector(context, "frontViewCameraName", "Presentation Camera");

			float frontDistance = node.GetParam<float>("frontViewDistance", 6.0f);
			float frontHeight = node.GetParam<float>("frontViewHeight", 3.0f);
			float frontSideOffset = node.GetParam<float>("frontViewSideOffset", 0.0f);
			float frontLookAtHeight = node.GetParam<float>("frontViewLookAtHeight", 1.25f);
			if (ImGui::DragFloat("前方距離###Front Distance", &frontDistance, 0.05f, 0.1f, 100.0f, "%.2f"))
			{
				node.SetParam("frontViewDistance", frontDistance);
			}
			if (ImGui::DragFloat("カメラ高さ###Camera Height", &frontHeight, 0.05f, -100.0f, 100.0f, "%.2f"))
			{
				node.SetParam("frontViewHeight", frontHeight);
			}
			if (ImGui::DragFloat("横オフセット###Side Offset", &frontSideOffset, 0.05f, -100.0f, 100.0f, "%.2f"))
			{
				node.SetParam("frontViewSideOffset", frontSideOffset);
			}
			if (ImGui::DragFloat("見るに高さ###Look At Height", &frontLookAtHeight, 0.05f, -100.0f, 100.0f, "%.2f"))
			{
				node.SetParam("frontViewLookAtHeight", frontLookAtHeight);
			}
			ImGui::TextDisabled("移動方向の正面側へCameraを置き、移動後のEntity中心を自動で向きます。ゴール位置を変えてもCamera回転の手直しは不要です。");
		}

		ImGui::TextDisabled("0秒なら瞬間移動し、そのフレームで次のノードへ進みます。");
	}

	static bool TryResolveMoveDestination(Debug::NodeGraph::FunctionContext& context, Math::Vector3& outDestination)
	{
		if (!context.world || !context.node) return false;
		const auto& node = *context.node;
		const int destinationMode = std::clamp(node.GetParam<int>("destinationMode", 0), 0, 1);

		if (destinationMode == static_cast<int>(MoveEntityDestinationMode::NamedEntity))
		{
			Debug::NodeGraph::NodeGraphNode lookupNode = node;
			lookupNode.updateControlTargetName = ResolveNamedEntityParam(node, "destinationEntityName");
			const ECS::Entity destinationEntity = ResolveUpdateControlTargetEntity(context.world, lookupNode);
			if (!destinationEntity.IsValid() || !context.world->IsAlive(destinationEntity)) return false;
			const auto* destinationTr = context.world->Get<ECS::TransformComponent>(destinationEntity);
			if (!destinationTr) return false;
			outDestination = WorldPositionFromNodeTransform(*context.world, *destinationTr);
		}
		else
		{
			outDestination = GetMoveParamVector3(node, "destination", Math::Vector3::Zero);
		}

		outDestination += GetMoveParamVector3(node, "offset", Math::Vector3::Zero);
		outDestination = SanitizeMoveVector(outDestination);
		return IsFiniteMoveVector(outDestination);
	}

	static void AddOrReplaceTransformMoveRequest(const TransformMoveRequest& request)
	{
		auto& requests = TransformMoveRequests();
		for (auto& existing : requests)
		{
			if (existing.world == request.world &&
				existing.sceneSerial == request.sceneSerial &&
				SameNodeGraphEntity(existing.ownerEntity, request.ownerEntity) &&
				existing.nodeId == request.nodeId)
			{
				existing = request;
				return;
			}
		}
		requests.push_back(request);
	}

	static void PrepareMoveFrontViewCamera(
		Debug::NodeGraph::FunctionContext& context,
		const Math::Vector3& startWorld,
		const Math::Vector3& targetWorld)
	{
		if (!context.world || !context.node) return;
		auto& node = *context.node;
		if (!node.GetParam<bool>("frontViewCameraEnabled", false)) return;

		const std::string cameraName = ResolveNamedEntityParam(node, "frontViewCameraName");
		if (cameraName.empty()) return;

		Debug::NodeGraph::NodeGraphNode cameraLookup = node;
		cameraLookup.updateControlTargetName = cameraName;
		const ECS::Entity cameraEntity = ResolveUpdateControlTargetEntity(context.world, cameraLookup);
		if (!cameraEntity.IsValid() || !context.world->IsAlive(cameraEntity))
		{
			Debug::Logger::Instance().Info("NodeGraph", "Move Entity To front camera failed: camera '%s' was not found.", cameraName.c_str());
			return;
		}

		auto* cameraTransform = context.world->Get<ECS::TransformComponent>(cameraEntity);
		if (!cameraTransform || !context.world->Get<cmp_Camera>(cameraEntity))
		{
			Debug::Logger::Instance().Info("NodeGraph", "Move Entity To front camera failed: '%s' needs TransformComponent and cmp_Camera.", cameraName.c_str());
			return;
		}

		const Math::Vector3 moveDirection = FlatNormalizedDirection(startWorld, targetWorld);
		Math::Vector3 rightDirection(moveDirection.z, 0.0f, -moveDirection.x);
		if (rightDirection.LengthSquared() > 0.000001f)
		{
			rightDirection.Normalize();
		}

		const float distance = (std::max)(0.1f, node.GetParam<float>("frontViewDistance", 6.0f));
		const float height = node.GetParam<float>("frontViewHeight", 3.0f);
		const float sideOffset = node.GetParam<float>("frontViewSideOffset", 0.0f);
		const float lookAtHeight = node.GetParam<float>("frontViewLookAtHeight", 1.25f);

		const Math::Vector3 lookTarget = targetWorld + Math::Vector3(0.0f, lookAtHeight, 0.0f);
		const Math::Vector3 eye =
			targetWorld +
			moveDirection * distance +
			rightDirection * sideOffset +
			Math::Vector3(0.0f, height, 0.0f);

		if ((lookTarget - eye).LengthSquared() <= 0.000001f) return;
		WriteNodeTransformWorldMatrix(*context.world, *cameraTransform, BuildNodeCameraLookAtWorld(eye, lookTarget));
	}

	static void ExecuteMoveEntityTo(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.world || !context.node) return;
		auto& node = *context.node;

		const ECS::Entity target = ResolveMoveTargetEntity(context);
		auto* targetTr = target.IsValid() && context.world->IsAlive(target)
			? context.world->Get<ECS::TransformComponent>(target)
			: nullptr;
		if (!targetTr)
		{
			Debug::Logger::Instance().Info("NodeGraph", "Move Entity To failed: target Entity/Transform was not found.");
			return;
		}

		Math::Vector3 destination = Math::Vector3::Zero;
		if (!TryResolveMoveDestination(context, destination))
		{
			Debug::Logger::Instance().Info("NodeGraph", "Move Entity To failed: destination was not found.");
			return;
		}

		const Math::Vector3 startWorld = WorldPositionFromNodeTransform(*context.world, *targetTr);
		PrepareMoveFrontViewCamera(context, startWorld, destination);

		const float duration = (std::max)(0.0f, node.waitSeconds);
		if (duration <= 0.0001f)
		{
			WriteNodeTransformWorldPosition(*context.world, *targetTr, destination);
			return;
		}

		TransformMoveRequest request{};
		request.world = context.world;
		request.sceneSerial = SceneManager::Instance().GetSceneChangeSerial();
		request.ownerEntity = context.entity;
		request.nodeId = node.id;
		request.targetEntity = target;
		request.startWorld = startWorld;
		request.targetWorld = destination;
		request.durationSeconds = duration;
		request.easeMode = std::clamp(node.GetParam<int>("easeMode", static_cast<int>(MoveEntityEaseMode::SmoothStep)), 0, 2);
		request.faceMoveDirection = node.GetParam<bool>("faceMoveDirection", false);
		AddOrReplaceTransformMoveRequest(request);

		node.runtimeWaitActive = true;
		node.runtimeWaitRemaining = duration;
		context.continueExecution = false;
	}

	// ---------------------------------------------------------------------
	// Presentation.GoalCelebration
	// カメラワーク・跳躍・決めポーズ・パーティクル・STAGE CLEAR の文字をまとめて再生し、終わるまで待つ。
	// 本体は sys_GoalCelebration。以前の Blend To Clear Camera / Move Player To Goal / Play StageClear / Wait の4ノード分。
	// ---------------------------------------------------------------------
	static void ConfigureGoalCelebration(Debug::NodeGraph::NodeGraphNode& node)
	{
		const GoalCelebration::Params defaults{};
		node.title = "Goal Celebration";
		node.waitSeconds = defaults.durationSeconds;
		node.cooldownSeconds = 0.0f;
		node.SetParam("goalEntityName", std::string("ゴール"));
		node.SetParam("cameraName", std::string("クリア演出カメラ"));
		node.SetParam("orbitDegrees", defaults.orbitDegrees);
		node.SetParam("endDistance", defaults.endDistance);
		node.SetParam("endEyeHeight", defaults.endEyeHeight);
		node.SetParam("hopHeight", defaults.hopHeight);
		node.SetParam("landDistance", defaults.landDistance);
		node.SetParam("showBanner", defaults.showBanner);
		node.SetParam("title", defaults.title);
		node.SetParam("fontPath", defaults.fontPath);
		node.SetParam("enterCoffin", defaults.enterCoffin);
		node.SetParam("coffinSeconds", defaults.coffinSeconds);
	}

	static void DrawGoalCelebrationInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		ImGui::TextWrapped("ゴールした瞬間の演出を再生し、終わったらOUTへ進みます。このノードを置いたEntity（通常はプレイヤー）が跳んで決めポーズを取り、指定Cameraが回り込みながら寄ります。");

		DrawNamedEntityParamSelector(context, "goalEntityName", "Goal Entity");
		DrawNamedEntityParamSelector(context, "cameraName", "Presentation Camera");
		ImGui::DragFloat("所要時間###Duration", &node.waitSeconds, 0.01f, 1.5f, 15.0f, "%.2f sec");

		auto dragParam = [&](const char* key, const char* label, float fallback, float speed, float lo, float hi, const char* fmt)
			{
				float v = node.GetParam<float>(key, fallback);
				if (ImGui::DragFloat(label, &v, speed, lo, hi, fmt)) node.SetParam(key, v);
			};
		const GoalCelebration::Params defaults{};
		ImGui::SeparatorText("カメラ");
		dragParam("orbitDegrees", "Orbit Degrees (min)", defaults.orbitDegrees, 0.5f, 0.0f, 170.0f, "%.0f deg");
		dragParam("endDistance", "End Distance (x body height)", defaults.endDistance, 0.01f, 0.8f, 10.0f, "%.2f");
		dragParam("endEyeHeight", "End Eye Height from chest (x body height)", defaults.endEyeHeight, 0.01f, -1.0f, 3.0f, "%.2f");
		ImGui::SeparatorText("プレイヤー");
		dragParam("hopHeight", "Hop Height (x body height)", defaults.hopHeight, 0.01f, 0.0f, 3.0f, "%.2f");
		dragParam("landDistance", "Land Distance From Goal", defaults.landDistance, 0.02f, 0.0f, 10.0f, "%.2f");
		ImGui::SeparatorText("バナー");
		bool showBanner = node.GetParam<bool>("showBanner", defaults.showBanner);
		if (ImGui::Checkbox("Bannerを表示###Show Banner", &showBanner)) node.SetParam("showBanner", showBanner);
		std::string title = node.GetParam<std::string>("title", defaults.title);
		if (ImGui::InputText("タイトル###Title", &title)) node.SetParam("title", title);
		std::string fontPath = node.GetParam<std::string>("fontPath", defaults.fontPath);
		if (ImGui::InputText("フォント###Font", &fontPath)) node.SetParam("fontPath", fontPath);
		ImGui::SeparatorText("棺");
		bool enterCoffin = node.GetParam<bool>("enterCoffin", defaults.enterCoffin);
		if (ImGui::Checkbox("Enter Coffin 後クリア###Enter Coffin After Clear", &enterCoffin)) node.SetParam("enterCoffin", enterCoffin);
		dragParam("coffinSeconds", "Coffin Seconds", defaults.coffinSeconds, 0.01f, 0.6f, 4.0f, "%.2f sec");
		ImGui::TextDisabled("Durationの後に、ふたが開いて入り、閉まるまでの時間です（OUTへ進むのはその後）。");
		ImGui::TextDisabled("カメラは現在のゲームカメラ位置から始まり、ゴールを背にしたプレイヤーの斜め前へ回り込みます。ステージごとの手直しは不要です。");
	}

	static ECS::Entity FindFirstGoalEntity(ECS::World& world)
	{
		ECS::Entity found{};
		world.ViewAll<cmp_Goal>([&](ECS::Entity e, cmp_Goal& goal)
			{
				if (!found.IsValid() && goal.m_enabled) found = e;
			});
		return found;
	}

	static void ExecuteGoalCelebration(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.world || !context.node) return;
		auto& node = *context.node;
		ECS::World& world = *context.world;

		// 演出の主役: ノードを置いたEntityがプレイヤーならそれ、違えば最初のプレイヤー。
		ECS::Entity player = (context.entity.IsValid() && world.IsAlive(context.entity) && world.Get<cmp_Player>(context.entity))
			? context.entity : ECS::Entity{};
		if (!player.IsValid())
		{
			world.ViewAll<cmp_Player>([&](ECS::Entity e, cmp_Player&) { if (!player.IsValid()) player = e; });
		}

		auto resolveNamed = [&](const char* key) -> ECS::Entity
			{
				const std::string name = ResolveNamedEntityParam(node, key);
				if (name.empty()) return {};
				Debug::NodeGraph::NodeGraphNode lookup = node;
				lookup.updateControlTargetName = name;
				const ECS::Entity e = ResolveUpdateControlTargetEntity(&world, lookup);
				return (e.IsValid() && world.IsAlive(e)) ? e : ECS::Entity{};
			};
		ECS::Entity goal = resolveNamed("goalEntityName");
		if (!goal.IsValid()) goal = FindFirstGoalEntity(world);
		const ECS::Entity camera = resolveNamed("cameraName");

		GoalCelebration::Params params{};
		params.durationSeconds = node.waitSeconds;
		params.orbitDegrees = node.GetParam<float>("orbitDegrees", params.orbitDegrees);
		params.endDistance = node.GetParam<float>("endDistance", params.endDistance);
		params.endEyeHeight = node.GetParam<float>("endEyeHeight", params.endEyeHeight);
		params.hopHeight = node.GetParam<float>("hopHeight", params.hopHeight);
		params.landDistance = node.GetParam<float>("landDistance", params.landDistance);
		params.showBanner = node.GetParam<bool>("showBanner", params.showBanner);
		params.title = node.GetParam<std::string>("title", params.title);
		params.fontPath = node.GetParam<std::string>("fontPath", params.fontPath);
		params.enterCoffin = node.GetParam<bool>("enterCoffin", params.enterCoffin);
		params.coffinSeconds = node.GetParam<float>("coffinSeconds", params.coffinSeconds);

		if (!GoalCelebration::Start(world, player, goal, camera, params))
		{
			Debug::Logger::Instance().Info("NodeGraph", "Goal Celebration skipped: player Entity/Transform was not found.");
			return;
		}

		// 演出の長さ（棺桶に入る時間を含む）だけ待ってから後続（クリア記録 → ステージ選択へ）へ進む。
		node.runtimeWaitActive = true;
		node.runtimeWaitRemaining = std::clamp(GoalCelebration::TotalSeconds(), 1.5f, 20.0f);
		context.continueExecution = false;
	}

	static std::string InferStagePointNameFromJsonPath(const std::string& path, const std::string& prefix)
	{
		const std::string normalized = TrimSpacesAndQuotes(Win32PathUtils::NormalizeSlashes(path));
		if (normalized.empty()) return std::string();

		size_t end = normalized.size();
		while (end > 0 && !std::isdigit(static_cast<unsigned char>(normalized[end - 1]))) --end;
		if (end == 0) return std::string();
		size_t begin = end;
		while (begin > 0 && std::isdigit(static_cast<unsigned char>(normalized[begin - 1]))) --begin;
		if (begin == end) return std::string();

		try
		{
			const int stageNumber = std::stoi(normalized.substr(begin, end - begin));
			if (stageNumber <= 0) return std::string();
			return prefix + std::to_string(stageNumber);
		}
		catch (...)
		{
			return std::string();
		}
	}

	static void ConfigureReturnToStageSelect(Debug::NodeGraph::NodeGraphNode& node)
	{
		ConfigureSceneTransitionDefaults(node);
		node.title = "Return To Stage Select";
		node.sceneKey = "scn_StageSelect";
		node.message.clear();
		node.SetParam("stagePointName", std::string());
		node.SetParam("stagePointPrefix", std::string("ステージポイント"));
		node.SetParam("autoResolveWorld", true);
	}

	static void DrawReturnToStageSelectInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;

		ImGui::TextWrapped("クリア元のStage JSONを記録してステージセレクトへ戻します。Stage1-1 -> ステージポイント1、Stage1-2 -> ステージポイント2 のように番号を自動対応させます。");

		std::string explicitPoint = node.GetParam<std::string>("stagePointName", std::string());
		if (ImGui::InputText("ステージ点名前上書き###Stage Point Name Override", &explicitPoint))
		{
			node.SetParam("stagePointName", explicitPoint);
		}
		ImGui::TextDisabled("空欄ならStage JSON名の末尾番号から自動判定します。遷移先SceneのEntity名なので、現在Sceneの一覧には依存しません。");

		std::string prefix = node.GetParam<std::string>("stagePointPrefix", std::string("ステージポイント"));
		if (ImGui::InputText("自動名前 Prefix###Auto Name Prefix", &prefix))
		{
			node.SetParam("stagePointPrefix", prefix);
		}

		SceneManager& manager = SceneManager::Instance();
		const std::string currentJson = ResolveEffectiveSceneJsonPath(manager.GetCurrentSceneId(), manager.GetCurrentSceneJsonPath());
		const StageProgress::Context stageContext = StageProgress::ResolveFromNameOrPath(currentJson);
		const std::string inferred = stageContext.IsStage()
			? StageProgress::StagePointName(stageContext.stageIndex, prefix)
			: InferStagePointNameFromJsonPath(currentJson, prefix);
		ImGui::TextDisabled("現在のステージJSON: %s", currentJson.c_str());
		ImGui::TextDisabled("自動ステージ地点: %s", inferred.empty() ? "推測不可" : inferred.c_str());

		bool autoResolveWorld = node.GetParam<bool>("autoResolveWorld", true);
		if (ImGui::Checkbox("自動補正 Return ワールド###Auto Resolve Return World", &autoResolveWorld))
			node.SetParam("autoResolveWorld", autoResolveWorld);
		if (autoResolveWorld && stageContext.IsStage())
		{
			ImGui::TextDisabled("対象 Scene: %s", StageProgress::StageSelectSceneKey(stageContext.worldIndex).c_str());
			ImGui::TextDisabled("対象 JSON : %s", StageProgress::StageSelectJsonPath(stageContext.worldIndex).c_str());
		}
		ImGui::TextWrapped("Auto ResolveがONなら scn_Stage<World>-<Stage>.json から復帰先Worldを自動決定します。World1/World2を個別指定する必要はありません。");

		if (!autoResolveWorld)
			DrawSceneSelector(context);
		node.title = "Return To Stage Select";
	}

	static void ExecuteReturnToStageSelect(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;

		SceneManager& manager = SceneManager::Instance();
		const std::string currentJson = ResolveEffectiveSceneJsonPath(manager.GetCurrentSceneId(), manager.GetCurrentSceneJsonPath());
		const StageProgress::Context stageContext = StageProgress::ResolveFromNameOrPath(currentJson);
		const bool autoResolveWorld = node.GetParam<bool>("autoResolveWorld", true);

		std::string sceneKey = ResolveNodeSceneKey(node);
		std::string sceneJsonPath = ResolveSceneJsonOverridePath(node);
		if (autoResolveWorld && stageContext.IsStage())
		{
			sceneKey = StageProgress::StageSelectSceneKey(stageContext.worldIndex);
			sceneJsonPath = StageProgress::StageSelectJsonPath(stageContext.worldIndex);
		}

		SceneId targetId{};
		if (sceneKey.empty() || !SceneFactory::Instance().TryFindIdByKey(sceneKey, targetId))
		{
			Debug::Logger::Instance().Info("NodeGraph", "Return To Stage Select failed: scene '%s' is not registered.", sceneKey.c_str());
			return;
		}

		std::string pointName = TrimSpacesAndQuotes(node.GetParam<std::string>("stagePointName", std::string()));
		if (pointName.empty())
		{
			const std::string prefix = node.GetParam<std::string>("stagePointPrefix", std::string("ステージポイント"));
			pointName = stageContext.IsStage()
				? StageProgress::StagePointName(stageContext.stageIndex, prefix)
				: InferStagePointNameFromJsonPath(currentJson, prefix);
		}

		const bool hasStagePoint = !pointName.empty();

		const StageProgress::FreshClearRuntimeState freshClear =
			StageProgress::GetFreshClearRuntimeState();
		const bool freshlyClearedThisStageRun =
			hasStagePoint &&
			stageContext.IsStage() &&
			freshClear.active &&
			freshClear.worldIndex == stageContext.worldIndex &&
			freshClear.stageIndex == stageContext.stageIndex &&
			freshClear.sceneSerial == manager.GetSceneChangeSerial();

		if (!freshlyClearedThisStageRun)
		{
			// 既クリアStageを再プレイして戻る場合、過去の中断などで残った
			// 「初回クリア=1」は再演出させずここで消費する。Clear自体は保持する。
			if (hasStagePoint && stageContext.IsStage())
			{
				const StageProgress::State progress =
					StageProgress::ReadState(stageContext.worldIndex, stageContext.stageIndex);
				if (progress.cleared && progress.firstClearPending)
				{
					StageProgress::SetFirstClearPending(
						stageContext.worldIndex, stageContext.stageIndex, false);
				}
			}
		}
		StageProgress::ClearFreshClearRuntimeState();
		if (stageContext.IsStage())
			StageProgress::SetLastPlayedStage(stageContext.worldIndex, stageContext.stageIndex);

		if (!hasStagePoint)
		{
			Debug::Logger::Instance().Info("NodeGraph", "Return To Stage Select: stage point could not be inferred from '%s'. Scene change continues without return spawn.", currentJson.c_str());
		}

		const SceneTransitionDesc desc = BuildSceneTransitionDescFromNode(node);
		SceneManager::Instance().RequestChangeSceneWithJson(targetId, sceneJsonPath, desc);
	}

	static void ForceFinishMoveNodeWait(ECS::World& world, ECS::Entity ownerEntity, int nodeId)
	{
		if (!ownerEntity.IsValid() || !world.IsAlive(ownerEntity)) return;
		auto* graphComponent = world.Get<cmp_NodeGraph>(ownerEntity);
		if (!graphComponent) return;
		for (auto& node : graphComponent->graph.nodes)
		{
			if (node.id != nodeId) continue;
			node.runtimeWaitRemaining = 0.0f;
			return;
		}
	}

	static void FaceTransformMoveDirection(ECS::World& world, ECS::Entity entity, ECS::TransformComponent& tr, const Math::Vector3& from, const Math::Vector3& to)
	{
		Math::Vector3 direction = to - from;
		direction.y = 0.0f;
		if (direction.LengthSquared() <= 0.000001f) return;
		direction.Normalize();

		float yaw = std::atan2(direction.x, direction.z);
		if (const auto* player = world.Get<cmp_Player>(entity))
		{
			yaw += DirectX::XM_PI + DirectX::XMConvertToRadians(player->m_modelForwardYawOffsetDeg);
		}
		tr.transform.rotation.y = yaw;
		tr.transform.matrixMode = false;
		tr.transform.MarkDirty();
		tr.dirty = true;
		RefreshNodeTransformWorld(world, tr);
	}

	void StageClearNodes::UpdateTransformMoveRuntime(ECS::World& world, float dt)
	{
		auto& requests = TransformMoveRequests();
		const uint64_t currentSerial = SceneManager::Instance().GetSceneChangeSerial();
		const float safeDt = std::isfinite(dt) ? (std::max)(0.0f, dt) : 0.0f;

		for (size_t i = 0; i < requests.size();)
		{
			auto& request = requests[i];
			if (request.world != &world)
			{
				++i;
				continue;
			}

			bool remove = false;
			if (request.sceneSerial != currentSerial ||
				!request.targetEntity.IsValid() || !world.IsAlive(request.targetEntity))
			{
				ForceFinishMoveNodeWait(world, request.ownerEntity, request.nodeId);
				remove = true;
			}
			else if (auto* tr = world.Get<ECS::TransformComponent>(request.targetEntity))
			{
				request.elapsedSeconds += safeDt;
				const float duration = (std::max)(0.0001f, request.durationSeconds);
				const float normalized = std::clamp(request.elapsedSeconds / duration, 0.0f, 1.0f);
				const float eased = ApplyMoveEntityEase(normalized, request.easeMode);
				const Math::Vector3 position = Math::Vector3::Lerp(request.startWorld, request.targetWorld, eased);
				WriteNodeTransformWorldPosition(world, *tr, position);

				if (request.faceMoveDirection)
				{
					FaceTransformMoveDirection(world, request.targetEntity, *tr, request.startWorld, request.targetWorld);
				}

				if (normalized >= 1.0f)
				{
					WriteNodeTransformWorldPosition(world, *tr, request.targetWorld);
					remove = true;
				}
			}
			else
			{
				ForceFinishMoveNodeWait(world, request.ownerEntity, request.nodeId);
				remove = true;
			}

			if (remove)
			{
				requests.erase(requests.begin() + i);
			}
			else
			{
				++i;
			}
		}
	}

	void StageClearNodes::Register(Debug::NodeGraph::NodeGraphFunctionRegistry& registry, uint64_t ownerId)
	{
		registry.RegisterRaw(
			"SceneStage.ReturnToStageSelect",
			"Return To Stage Select",
			"Scene Stage",
			"クリア元Stage JSONを記録してStageSelectへ戻し、対応するステージポイント復帰情報を引き継ぎます。",
			30,
			ownerId,
			&ConfigureReturnToStageSelect,
			&DrawReturnToStageSelectInspector,
			&ExecuteReturnToStageSelect,
			nullptr,
			std::string_view{});

		registry.RegisterRaw(
			"Transform.MoveEntityTo",
			"Move Entity To",
			"Transform",
			"Entityを指定ワールド座標または別Entity位置へ、親子関係を考慮して指定秒数で移動します。",
			35,
			ownerId,
			&ConfigureMoveEntityTo,
			&DrawMoveEntityToInspector,
			&ExecuteMoveEntityTo,
			nullptr,
			std::string_view{});

		registry.RegisterRaw(
			"Presentation.GoalCelebration",
			"Goal Celebration",
			"Presentation",
			"ゴール演出（回り込むカメラ・跳躍と決めポーズ・紙吹雪と光・STAGE CLEARの文字）を再生し、終わったらOUTへ進みます。",
			36,
			ownerId,
			&ConfigureGoalCelebration,
			&DrawGoalCelebrationInspector,
			&ExecuteGoalCelebration,
			nullptr,
			std::string_view{});
	}
}
