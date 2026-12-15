#include "Pch.h"
#include "Framework/NodeGraph/NodeGraphTypes.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Framework/NodeGraph/NodeGraphNodeTypes.h"

namespace Debug::NodeGraph
{
	Json& NodeGraphNode::MutableParams()
	{
		if (!params.is_object()) params = Json::object();
		return params;
	}

	const Json& NodeGraphNode::GetParams() const
	{
		static const Json kEmptyParams = Json::object();
		return params.is_object() ? params : kEmptyParams;
	}

	void NodeGraphNode::ClearParams()
	{
		params = Json::object();
	}

	namespace
	{
		int ToInt(NodeKind kind) { return static_cast<int>(kind); }
		int ToInt(KeyMode mode) { return static_cast<int>(mode); }

		NodeKind NodeKindFromInt(int value)
		{
			if (value < 0 || value >= NodeKindCount()) return NodeKind::Log;
			return static_cast<NodeKind>(value);
		}

		KeyMode KeyModeFromInt(int value)
		{
			if (value < 0 || value >= KeyModeCount()) return KeyMode::Pressed;
			return static_cast<KeyMode>(value);
		}

		int MaxUpdateControlActionForFunction(const std::string& functionKey)
		{
			// updateControlAction は複数の汎用ノードで共有しているため、
			// 保存データ読込時のクランプは functionKey ごとに分ける。
			// UI.GroupControl は Switch All(8) / Set All Entity Active(10) まで使う。
			if (functionKey == "Update.EntityControl") return 3;
			if (functionKey == "Update.SceneControl") return 2;
			if (functionKey == "UI.GroupControl") return 10;
			if (functionKey == "Camera.Control") return 2;
			if (functionKey == "StringRender.Visibility") return 2;
			if (functionKey == "StringRender.Gradient") return 2;
			return 10;
		}

		void SaveVariable(Json& json, const NodeGraphVariable& variable)
		{
			json["name"] = variable.name;
			json["boolValue"] = variable.boolValue;
			json["intValue"] = variable.intValue;
			json["floatValue"] = variable.floatValue;
			json["stringValue"] = variable.stringValue;
		}

		NodeGraphVariable LoadVariable(const Json& json)
		{
			NodeGraphVariable variable;
			variable.name = json.value("name", variable.name);
			variable.boolValue = json.value("boolValue", variable.boolValue);
			variable.intValue = json.value("intValue", variable.intValue);
			variable.floatValue = json.value("floatValue", variable.floatValue);
			variable.stringValue = json.value("stringValue", variable.stringValue);
			return variable;
		}

		// ノードの種類 (NodeTypeSchema) が使う項目だけを書き出す。
		// 種類に含まれない項目でも、既定値から変わっていれば書き出す (登録関数が項目を流用していても値を失わない)。
		// 読込側 (LoadNode) は無いキーを既定値で埋めるので、旧形式 (全項目入り) も新形式もそのまま読める。
		void SaveNode(Json& json, const NodeGraphNode& node)
		{
			static const NodeGraphNode kDefault{};
			std::string registryCategory;
			if (node.kind == NodeKind::Function && !node.functionKey.empty())
			{
				registryCategory = NodeGraphFunctionRegistry::Instance().Find(node.functionKey).category;
			}
			const NodeTypeSchema schema = GetNodeTypeSchema(node, registryCategory);
			const uint32_t groups = schema.fieldGroups;
			auto uses = [groups](uint32_t group) { return (groups & group) != 0u; };

#define NODEGRAPH_SAVE_FIELD(group, jsonKey, field) \
			if (uses(group) || !(node.field == kDefault.field)) json[jsonKey] = node.field

			// 共通項目
			json["id"] = node.id;
			json["kind"] = ToInt(node.kind);
			json["type"] = schema.typeKey;
			json["category"] = GetNodeCategoryInfo(schema.category).key;
			json["enabled"] = node.enabled;
			json["title"] = node.title;
			json["pos"] = Json::array({ node.x, node.y });
			json["nextId"] = node.nextId;
			NODEGRAPH_SAVE_FIELD(NodeField_FlowOutputs | NodeField_Condition | NodeField_Loop, "falseNextId", falseNextId);

			// 複数OUT (Sequence / Switch)
			NODEGRAPH_SAVE_FIELD(NodeField_FlowOutputs, "extraNextIds", extraNextIds);
			NODEGRAPH_SAVE_FIELD(NodeField_FlowOutputs, "flowOutputCount", flowOutputCount);
			NODEGRAPH_SAVE_FIELD(NodeField_FlowOutputs, "switchCaseValues", switchCaseValues);
			NODEGRAPH_SAVE_FIELD(NodeField_FlowOutputs, "switchDefaultLabel", switchDefaultLabel);

			// キー入力
			NODEGRAPH_SAVE_FIELD(NodeField_KeyInput, "keyCode", keyCode);
			if (uses(NodeField_KeyInput) || node.keyMode != kDefault.keyMode) json["keyMode"] = ToInt(node.keyMode);

			// サウンド
			NODEGRAPH_SAVE_FIELD(NodeField_Sound, "soundPath", soundPath);
			NODEGRAPH_SAVE_FIELD(NodeField_Sound, "loop", loop);
			NODEGRAPH_SAVE_FIELD(NodeField_Sound, "soundCueName", soundCueName);
			NODEGRAPH_SAVE_FIELD(NodeField_Cooldown, "cooldownSeconds", cooldownSeconds);

			// 登録関数 / イベント
			NODEGRAPH_SAVE_FIELD(NodeField_Function, "functionKey", functionKey);
			NODEGRAPH_SAVE_FIELD(NodeField_Signal, "signalKey", signalKey);
			if (node.params.is_object() && !node.params.empty())
			{
				json["params"] = node.params;
			}

			// 条件
			NODEGRAPH_SAVE_FIELD(NodeField_Condition, "conditionMode", conditionMode);
			NODEGRAPH_SAVE_FIELD(NodeField_Condition, "conditionCompare", conditionCompare);
			NODEGRAPH_SAVE_FIELD(NodeField_Condition, "conditionAxis", conditionAxis);
			NODEGRAPH_SAVE_FIELD(NodeField_Condition, "conditionBoolValue", conditionBoolValue);
			NODEGRAPH_SAVE_FIELD(NodeField_Condition, "conditionInvert", conditionInvert);
			NODEGRAPH_SAVE_FIELD(NodeField_Condition, "conditionFloat", conditionFloat);
			NODEGRAPH_SAVE_FIELD(NodeField_Condition, "conditionTargetName", conditionTargetName);
			NODEGRAPH_SAVE_FIELD(NodeField_Condition, "conditionComponentKey", conditionComponentKey);

			// イベント呼び出し
			NODEGRAPH_SAVE_FIELD(NodeField_Call, "callTargetName", callTargetName);
			NODEGRAPH_SAVE_FIELD(NodeField_Call, "callSignalKey", callSignalKey);
			NODEGRAPH_SAVE_FIELD(NodeField_Call, "callAllMatchingTargets", callAllMatchingTargets);

			// シーン切り替え
			NODEGRAPH_SAVE_FIELD(NodeField_SceneChange, "sceneKey", sceneKey);
			NODEGRAPH_SAVE_FIELD(NodeField_SceneChange, "sceneUseTransition", sceneUseTransition);
			NODEGRAPH_SAVE_FIELD(NodeField_SceneChange, "sceneAsyncLoad", sceneAsyncLoad);
			NODEGRAPH_SAVE_FIELD(NodeField_SceneChange, "sceneShowLoadingBar", sceneShowLoadingBar);
			NODEGRAPH_SAVE_FIELD(NodeField_SceneChange, "sceneTransitionType", sceneTransitionType);
			NODEGRAPH_SAVE_FIELD(NodeField_SceneChange, "sceneFadeOutSeconds", sceneFadeOutSeconds);
			NODEGRAPH_SAVE_FIELD(NodeField_SceneChange, "sceneMinLoadingSeconds", sceneMinLoadingSeconds);
			NODEGRAPH_SAVE_FIELD(NodeField_SceneChange, "sceneFadeInSeconds", sceneFadeInSeconds);
			NODEGRAPH_SAVE_FIELD(NodeField_SceneChange, "sceneLoadingText", sceneLoadingText);
			NODEGRAPH_SAVE_FIELD(NodeField_SceneChange, "sceneFlowSceneJsonPath", sceneFlowSceneJsonPath);
			NODEGRAPH_SAVE_FIELD(NodeField_SceneChange, "sceneTransitionSceneJsonPath", sceneTransitionSceneJsonPath);
			NODEGRAPH_SAVE_FIELD(NodeField_SceneChange, "sceneLoadingSceneJsonPath", sceneLoadingSceneJsonPath);
			NODEGRAPH_SAVE_FIELD(NodeField_SceneChange, "sceneTransitionSceneDraw3D", sceneTransitionSceneDraw3D);
			NODEGRAPH_SAVE_FIELD(NodeField_SceneChange, "sceneTransitionSceneDraw2D", sceneTransitionSceneDraw2D);
			NODEGRAPH_SAVE_FIELD(NodeField_SceneChange, "sceneKeepLoadingSceneThroughFadeIn", sceneKeepLoadingSceneThroughFadeIn);
			NODEGRAPH_SAVE_FIELD(NodeField_SceneChange, "sceneWaitForFadeOutSignal", sceneWaitForFadeOutSignal);
			NODEGRAPH_SAVE_FIELD(NodeField_SceneChange, "sceneWaitForLoadingSignal", sceneWaitForLoadingSignal);
			NODEGRAPH_SAVE_FIELD(NodeField_SceneChange, "sceneWaitForFinishSignal", sceneWaitForFinishSignal);
			NODEGRAPH_SAVE_FIELD(NodeField_SceneChange, "sceneTransitionIsolatedStage", sceneTransitionIsolatedStage);

			// 更新制御
			NODEGRAPH_SAVE_FIELD(NodeField_UpdateControl, "updateControlAction", updateControlAction);
			NODEGRAPH_SAVE_FIELD(NodeField_UpdateControl, "updateControlTarget", updateControlTarget);
			NODEGRAPH_SAVE_FIELD(NodeField_UpdateControl, "updateControlPhaseMask", updateControlPhaseMask);
			NODEGRAPH_SAVE_FIELD(NodeField_UpdateControl, "updateControlTargetName", updateControlTargetName);

			// ECSObject.LoadSave は NodeGraphNode のABIを変えないため、既存フィールドに保存する。
			// 以前の修正版で保存されたJSONとの互換用に旧キーも出力しておく。
			if (node.functionKey == "ECSObject.LoadSave")
			{
				json["ecsObjectLibraryFolder"] = node.message;
				json["ecsObjectSavePath"] = node.sceneKey;
				json["ecsObjectUseCallerTransform"] = node.sceneUseTransition;
			}

			// 待機 / ループ
			NODEGRAPH_SAVE_FIELD(NodeField_Wait, "waitSeconds", waitSeconds);
			NODEGRAPH_SAVE_FIELD(NodeField_Loop, "loopCount", loopCount);
			NODEGRAPH_SAVE_FIELD(NodeField_Loop, "loopMaxIterations", loopMaxIterations);
			NODEGRAPH_SAVE_FIELD(NodeField_Loop, "loopIndexVariableName", loopIndexVariableName);

			// モーション / Collision Cue
			NODEGRAPH_SAVE_FIELD(NodeField_Motion, "motionOutputTiming", motionOutputTiming);
			NODEGRAPH_SAVE_FIELD(NodeField_Collision, "collisionCueName", collisionCueName);
			NODEGRAPH_SAVE_FIELD(NodeField_Motion, "motionCueName", motionCueName);
			NODEGRAPH_SAVE_FIELD(NodeField_Motion, "motionName", motionName);
			NODEGRAPH_SAVE_FIELD(NodeField_Motion, "motionIndex", motionIndex);
			NODEGRAPH_SAVE_FIELD(NodeField_Motion, "motionLoop", motionLoop);
			NODEGRAPH_SAVE_FIELD(NodeField_Motion, "motionRestart", motionRestart);
			NODEGRAPH_SAVE_FIELD(NodeField_Motion, "motionStartTime", motionStartTime);
			NODEGRAPH_SAVE_FIELD(NodeField_Motion, "motionSpeed", motionSpeed);

			// 移動
			if (uses(NodeField_Move) || node.moveX != kDefault.moveX || node.moveY != kDefault.moveY || node.moveZ != kDefault.moveZ)
			{
				json["move"] = Json::array({ node.moveX, node.moveY, node.moveZ });
			}
			NODEGRAPH_SAVE_FIELD(NodeField_Move, "moveSpeed", moveSpeed);

			// メッセージ
			NODEGRAPH_SAVE_FIELD(NodeField_Message, "message", message);
			NODEGRAPH_SAVE_FIELD(NodeField_Message, "outputToLog", outputToLog);
#undef NODEGRAPH_SAVE_FIELD
		}

		// 旧Update Controlノード (機能ごとに別キー) を、Entity / Scene の2種類の統合ノードへ移行する。
		// 旧版はsceneUseTransition / sceneAsyncLoad / sceneShowLoadingBarをフェーズ選択に再利用していた。
		void MigrateLegacyUpdateControlNode(const Json& json, NodeGraphNode& node)
		{
			struct LegacyUpdateControl
			{
				const char* legacyKey;
				bool entityControl;  // false なら Scene Control
				int action;
				int target;          // -1 なら Target を持たない (Scene Control)
			};
			static const LegacyUpdateControl kLegacy[] = {
				{ "Update.StopThisEntity", true, 0, 0 },
				{ "Update.ResumeThisEntity", true, 1, 0 },
				{ "Update.StopTargetEntity", true, 0, 1 },
				{ "Update.ResumeTargetEntity", true, 1, 1 },
				{ "Update.StopAll", false, 0, -1 },
				{ "Update.StopAllExceptThisEntity", true, 2, 0 },
				{ "Update.RunOnlyThisEntity", true, 2, 0 },
				{ "Update.RunOnlyTargetEntity", true, 2, 1 },
				{ "Update.RestorePrevious", false, 1, -1 },
				{ "Update.ResumeAll", false, 2, -1 },
			};
			const auto it = std::find_if(std::begin(kLegacy), std::end(kLegacy),
				[&](const LegacyUpdateControl& legacy) { return node.functionKey == legacy.legacyKey; });
			if (it == std::end(kLegacy)) return;

			if (!json.contains("updateControlPhaseMask"))
			{
				node.updateControlPhaseMask = 0u;
				if (node.sceneUseTransition) node.updateControlPhaseMask |= 0x1u;
				if (node.sceneAsyncLoad) node.updateControlPhaseMask |= 0x2u;
				if (node.sceneShowLoadingBar) node.updateControlPhaseMask |= 0x4u;
			}
			node.functionKey = it->entityControl ? "Update.EntityControl" : "Update.SceneControl";
			node.updateControlAction = it->action;
			if (it->target >= 0) node.updateControlTarget = it->target;
			// 旧Target系は対象名を sceneKey に入れていた。
			if (it->target == 1 && node.updateControlTargetName.empty()) node.updateControlTargetName = node.sceneKey;
			node.title = it->entityControl ? "Entity Update Control" : "Scene Update Control";
		}

		// 旧 CollisionNode2D.Mouse* Signal を Collision2D.Pointer* へ改名する。既定タイトルのままならタイトルも直す。
		void MigrateLegacyCollisionSignal(NodeGraphNode& node)
		{
			struct Rename { const char* oldKey; const char* newKey; const char* oldTitle; const char* newTitle; };
			static const Rename kRenames[] = {
				{ "CollisionNode2D.MouseEnter", "Collision2D.PointerEnter", "CollisionNode2D Mouse Enter", "Collision2D Pointer Enter" },
				{ "CollisionNode2D.MouseHover", "Collision2D.PointerHover", "CollisionNode2D Mouse Hover", "Collision2D Pointer Hover" },
				{ "CollisionNode2D.MouseExit", "Collision2D.PointerExit", "CollisionNode2D Mouse Exit", "Collision2D Pointer Exit" },
			};
			for (const Rename& rename : kRenames)
			{
				if (node.signalKey != rename.oldKey) continue;
				node.signalKey = rename.newKey;
				if (node.title == rename.oldTitle) node.title = rename.newTitle;
				return;
			}
		}

		void LoadNodeFlowLinks(const Json& json, NodeGraphNode& node)
		{
			node.nextId = json.value("nextId", node.nextId);
			node.falseNextId = json.value("falseNextId", node.falseNextId);
			if (auto it = json.find("extraNextIds"); it != json.end() && it->is_array())
			{
				node.extraNextIds.clear();
				for (const auto& value : *it)
				{
					if (value.is_number_integer()) node.extraNextIds.push_back(value.get<int>());
				}
			}
			node.flowOutputCount = std::clamp(json.value("flowOutputCount", node.flowOutputCount), 1, 8);
			if (auto it = json.find("switchCaseValues"); it != json.end() && it->is_array())
			{
				node.switchCaseValues.clear();
				for (const auto& value : *it)
				{
					if (value.is_string()) node.switchCaseValues.push_back(value.get<std::string>());
				}
			}
			node.switchDefaultLabel = json.value("switchDefaultLabel", node.switchDefaultLabel);
		}

		void LoadNodeCondition(const Json& json, NodeGraphNode& node)
		{
			node.conditionMode = json.value("conditionMode", node.conditionMode);
			node.conditionCompare = json.value("conditionCompare", node.conditionCompare);
			node.conditionAxis = json.value("conditionAxis", node.conditionAxis);
			node.conditionBoolValue = json.value("conditionBoolValue", node.conditionBoolValue);
			node.conditionInvert = json.value("conditionInvert", node.conditionInvert);
			node.conditionFloat = json.value("conditionFloat", node.conditionFloat);
			node.conditionTargetName = json.value("conditionTargetName", node.conditionTargetName);
			node.conditionComponentKey = json.value("conditionComponentKey", node.conditionComponentKey);
			node.callTargetName = json.value("callTargetName", node.callTargetName);
			node.callSignalKey = json.value("callSignalKey", node.callSignalKey);
			node.callAllMatchingTargets = json.value("callAllMatchingTargets", node.callAllMatchingTargets);
			if (node.conditionMode < 0 || node.conditionMode > 12) node.conditionMode = 0;
			if (node.conditionCompare < 0 || node.conditionCompare > 5) node.conditionCompare = 0;
			if (node.conditionAxis < 0 || node.conditionAxis > 2) node.conditionAxis = 0;
		}

		void LoadNodeSceneChange(const Json& json, NodeGraphNode& node)
		{
			node.sceneKey = json.value("sceneKey", node.sceneKey);
			node.sceneUseTransition = json.value("sceneUseTransition", node.sceneUseTransition);
			node.sceneAsyncLoad = json.value("sceneAsyncLoad", node.sceneAsyncLoad);
			node.sceneShowLoadingBar = json.value("sceneShowLoadingBar", node.sceneShowLoadingBar);
			node.sceneTransitionType = json.value("sceneTransitionType", node.sceneTransitionType);
			if (node.sceneTransitionType < 0 || node.sceneTransitionType > 2) node.sceneTransitionType = 1;
			node.sceneFadeOutSeconds = json.value("sceneFadeOutSeconds", node.sceneFadeOutSeconds);
			node.sceneMinLoadingSeconds = json.value("sceneMinLoadingSeconds", node.sceneMinLoadingSeconds);
			node.sceneFadeInSeconds = json.value("sceneFadeInSeconds", node.sceneFadeInSeconds);
			node.sceneLoadingText = json.value("sceneLoadingText", node.sceneLoadingText);
			node.sceneFlowSceneJsonPath = json.value("sceneFlowSceneJsonPath", node.sceneFlowSceneJsonPath);
			node.sceneTransitionSceneJsonPath = json.value("sceneTransitionSceneJsonPath", node.sceneTransitionSceneJsonPath);
			node.sceneLoadingSceneJsonPath = json.value("sceneLoadingSceneJsonPath", node.sceneLoadingSceneJsonPath);
			node.sceneTransitionSceneDraw3D = json.value("sceneTransitionSceneDraw3D", node.sceneTransitionSceneDraw3D);
			node.sceneTransitionSceneDraw2D = json.value("sceneTransitionSceneDraw2D", node.sceneTransitionSceneDraw2D);
			node.sceneKeepLoadingSceneThroughFadeIn = json.value("sceneKeepLoadingSceneThroughFadeIn", node.sceneKeepLoadingSceneThroughFadeIn);
			node.sceneWaitForFadeOutSignal = json.value("sceneWaitForFadeOutSignal", node.sceneWaitForFadeOutSignal);
			node.sceneWaitForLoadingSignal = json.value("sceneWaitForLoadingSignal", node.sceneWaitForLoadingSignal);
			node.sceneWaitForFinishSignal = json.value("sceneWaitForFinishSignal", node.sceneWaitForFinishSignal);
			node.sceneTransitionIsolatedStage = json.value("sceneTransitionIsolatedStage", node.sceneTransitionIsolatedStage);
		}

		void LoadNodeUpdateControl(const Json& json, NodeGraphNode& node)
		{
			node.updateControlAction = json.value("updateControlAction", node.updateControlAction);
			node.updateControlTarget = json.value("updateControlTarget", node.updateControlTarget);
			node.updateControlPhaseMask = json.value("updateControlPhaseMask", node.updateControlPhaseMask) & 0x7u;
			node.updateControlTargetName = json.value("updateControlTargetName", node.updateControlTargetName);
			MigrateLegacyUpdateControlNode(json, node);

			const int maxUpdateControlAction = MaxUpdateControlActionForFunction(node.functionKey);
			if (node.updateControlAction < 0 || node.updateControlAction > maxUpdateControlAction) node.updateControlAction = 0;
			if (node.updateControlTarget < 0 || node.updateControlTarget > 1) node.updateControlTarget = 0;
		}

		// 以前の修正版は NodeGraphNode に ecsObject* フィールドを追加していた。
		// ここではABIを変えず、既存フィールドへ移して読み込む。
		void LoadNodeEcsObjectLoadSave(const Json& json, NodeGraphNode& node)
		{
			if (node.functionKey != "ECSObject.LoadSave") return;
			node.sceneKey = json.value("ecsObjectSavePath", node.sceneKey);
			node.message = json.value("ecsObjectLibraryFolder", node.message);
			node.sceneUseTransition = json.value("ecsObjectUseCallerTransform", node.sceneUseTransition);
			if (!node.sceneKey.empty() && (node.title.empty() || node.title == "Function" || node.title == "Load ECS Object Save"))
				node.title = "Load ECS Object Save";
		}

		void LoadNodeWaitAndLoop(const Json& json, NodeGraphNode& node)
		{
			node.waitSeconds = json.value("waitSeconds", node.waitSeconds);
			node.loopCount = (std::max)(json.value("loopCount", node.loopCount), 0);
			node.loopMaxIterations = std::clamp(json.value("loopMaxIterations", node.loopMaxIterations), 1, 4096);
			node.loopIndexVariableName = json.value("loopIndexVariableName", node.loopIndexVariableName);
		}

		void LoadNodeMotion(const Json& json, NodeGraphNode& node)
		{
			node.motionOutputTiming = json.value("motionOutputTiming", node.motionOutputTiming);
			if (node.motionOutputTiming < 0 || node.motionOutputTiming > 2) node.motionOutputTiming = 0;
			node.collisionCueName = json.value("collisionCueName", node.collisionCueName);
			node.motionCueName = json.value("motionCueName", node.motionCueName);
			node.motionName = json.value("motionName", node.motionName);
			if (node.motionCueName.empty()) node.motionCueName = node.motionName;
			// 旧 Motion.Play / Motion.Stop は Cue 版へ置き換わった。
			if (node.functionKey == "Motion.Play") node.functionKey = "Motion.PlayCue";
			else if (node.functionKey == "Motion.Stop") node.functionKey = node.motionCueName.empty() ? "Motion.StopAllCues" : "Motion.StopCue";
			node.motionIndex = json.value("motionIndex", node.motionIndex);
			node.motionLoop = json.value("motionLoop", node.motionLoop);
			node.motionRestart = json.value("motionRestart", node.motionRestart);
			node.motionStartTime = json.value("motionStartTime", node.motionStartTime);
			node.motionSpeed = json.value("motionSpeed", node.motionSpeed);
		}

		NodeGraphNode LoadNode(const Json& json)
		{
			NodeGraphNode node;
			node.id = json.value("id", node.id);
			const NodeKind loadedKind = NodeKindFromInt(json.value("kind", ToInt(node.kind)));
			node.kind = loadedKind;
			node.enabled = json.value("enabled", node.enabled);
			node.title = json.value("title", node.title);
			if (auto it = json.find("pos"); it != json.end() && it->is_array() && it->size() >= 2)
			{
				node.x = (*it)[0].get<float>();
				node.y = (*it)[1].get<float>();
			}
			LoadNodeFlowLinks(json, node);
			node.keyCode = json.value("keyCode", node.keyCode);
			node.keyMode = KeyModeFromInt(json.value("keyMode", ToInt(node.keyMode)));
			node.soundPath = json.value("soundPath", node.soundPath);
			node.loop = json.value("loop", node.loop);
			node.soundCueName = json.value("soundCueName", node.soundCueName);
			node.cooldownSeconds = json.value("cooldownSeconds", node.cooldownSeconds);
			node.functionKey = json.value("functionKey", node.functionKey);
			node.signalKey = json.value("signalKey", node.signalKey);
			if (auto it = json.find("params"); it != json.end() && it->is_object()) node.params = *it;
			else node.params = Json::object();

			LoadNodeCondition(json, node);
			MigrateLegacyCollisionSignal(node);
			LoadNodeSceneChange(json, node);
			LoadNodeUpdateControl(json, node);
			LoadNodeEcsObjectLoadSave(json, node);
			LoadNodeWaitAndLoop(json, node);
			LoadNodeMotion(json, node);
			if (auto it = json.find("move"); it != json.end() && it->is_array() && it->size() >= 3)
			{
				node.moveX = (*it)[0].get<float>();
				node.moveY = (*it)[1].get<float>();
				node.moveZ = (*it)[2].get<float>();
			}
			node.moveSpeed = json.value("moveSpeed", node.moveSpeed);
			// ECSObject.LoadSave はライブラリフォルダを message に入れているので、その後に読む (キーが無ければ残る)。
			node.message = json.value("message", node.message);
			node.outputToLog = json.value("outputToLog", node.outputToLog);
			// 旧 Comment ノードは、ログへ出さない Log ノードとして扱う。
			if (loadedKind == NodeKind::Comment)
			{
				node.kind = NodeKind::Log;
				node.outputToLog = false;
				if (node.title.empty() || node.title == "Comment") node.title = "Comment";
			}
			node.runtimeCooldown = 0.0f;
			node.runtimeWaitActive = false;
			node.runtimeWaitRemaining = 0.0f;
			node.runtimeLoopIndex = -1;
			node.runtimeMotionWaitActive = false;
			node.runtimeMotionWaitRemaining = 0.0f;
			return node;
		}
	}

	const char* ToString(NodeKind kind)
	{
		switch (kind)
		{
		case NodeKind::KeyInput: return "Key Input";
		case NodeKind::PlaySound2D: return "Play Sound Cue 2D";
		case NodeKind::PlaySound3D: return "Play Sound Cue 3D";
		case NodeKind::StopAllSounds: return "Stop Sound Cues";
		case NodeKind::MoveTransform: return "Move Transform";
		case NodeKind::Log: return "Log / Comment";
		case NodeKind::Function: return "Function";
		case NodeKind::ProgramSignal: return "Register / Receive Event";
		case NodeKind::Comment: return "Comment (Legacy)";
		default: return "Unknown";
		}
	}

	const char* ToString(KeyMode mode)
	{
		switch (mode)
		{
		case KeyMode::Pressed: return "Pressed One Frame";
		case KeyMode::Down: return "While Down";
		case KeyMode::Released: return "Released";
		default: return "Unknown";
		}
	}

	int NodeKindCount()
	{
		return 9;
	}

	int KeyModeCount()
	{
		return 3;
	}

	NodeGraphNode* NodeGraphData::FindNode(int id)
	{
		for (auto& node : nodes)
		{
			if (node.id == id) return &node;
		}
		return nullptr;
	}

	const NodeGraphNode* NodeGraphData::FindNode(int id) const
	{
		for (const auto& node : nodes)
		{
			if (node.id == id) return &node;
		}
		return nullptr;
	}

	NodeGraphVariable* NodeGraphData::FindVariable(const std::string& name)
	{
		for (auto& variable : variables)
		{
			if (variable.name == name) return &variable;
		}
		return nullptr;
	}

	const NodeGraphVariable* NodeGraphData::FindVariable(const std::string& name) const
	{
		for (const auto& variable : variables)
		{
			if (variable.name == name) return &variable;
		}
		return nullptr;
	}

	NodeGraphVariable& NodeGraphData::GetOrAddVariable(const std::string& name)
	{
		if (NodeGraphVariable* variable = FindVariable(name)) return *variable;
		NodeGraphVariable variable;
		variable.name = name;
		variables.push_back(std::move(variable));
		return variables.back();
	}

	NodeGraphNode& NodeGraphData::AddNode(NodeKind kind, float x, float y)
	{
		NodeGraphNode node;
		node.id = nextNodeId++;
		node.kind = kind;
		node.title = ToString(kind);
		node.x = x;
		node.y = y;

		switch (kind)
		{
		case NodeKind::KeyInput:
			node.keyCode = 0x26; // VK_UP
			node.keyMode = KeyMode::Pressed;
			break;
		case NodeKind::PlaySound2D:
		case NodeKind::PlaySound3D:
			node.soundCueName.clear();
			node.cooldownSeconds = 0.0f;
			break;
		case NodeKind::MoveTransform:
			node.moveX = 0.0f;
			node.moveY = 0.0f;
			node.moveZ = 1.0f;
			node.moveSpeed = 3.0f;
			break;
		case NodeKind::Log:
			node.title = "Log / Comment";
			node.message = "NodeGraph event";
			node.outputToLog = true;
			break;
		case NodeKind::Function:
			node.title = "Function";
			node.message = "";
			node.cooldownSeconds = 0.0f;
			node.waitSeconds = 1.0f;
			node.loopCount = 3;
			node.loopMaxIterations = 64;
			node.runtimeLoopIndex = -1;
			node.loopIndexVariableName.clear();
			node.extraNextIds.clear();
			node.flowOutputCount = 2;
			node.switchCaseValues.clear();
			node.switchDefaultLabel = "Default";
			node.motionOutputTiming = 0;
			node.sceneKey.clear();
			node.sceneUseTransition = true;
			node.sceneAsyncLoad = true;
			node.sceneShowLoadingBar = true;
			node.sceneTransitionType = 1;
			node.sceneFadeOutSeconds = 0.35f;
			node.sceneMinLoadingSeconds = 0.05f;
			node.sceneFadeInSeconds = 0.35f;
			node.sceneLoadingText = "Loading...";
			node.sceneFlowSceneJsonPath.clear();
			node.sceneTransitionSceneJsonPath.clear();
			node.sceneLoadingSceneJsonPath.clear();
			node.sceneTransitionSceneDraw3D = true;
			node.sceneTransitionSceneDraw2D = true;
			node.sceneKeepLoadingSceneThroughFadeIn = true;
			node.sceneWaitForFadeOutSignal = false;
			node.sceneWaitForLoadingSignal = false;
			node.sceneWaitForFinishSignal = false;
			node.sceneTransitionIsolatedStage = false;
			break;
		case NodeKind::ProgramSignal:
			node.title = "Register / Receive Event";
			node.signalKey.clear();
			break;
		default:
			break;
		}

		nodes.push_back(std::move(node));
		selectedNodeId = nodes.back().id;
		return nodes.back();
	}

	void NodeGraphData::RemoveNode(int id)
	{
		nodes.erase(std::remove_if(nodes.begin(), nodes.end(), [id](const NodeGraphNode& node)
			{
				return node.id == id;
			}), nodes.end());

		for (auto& node : nodes)
		{
			if (node.nextId == id) node.nextId = -1;
			if (node.falseNextId == id) node.falseNextId = -1;
			for (int& extraNextId : node.extraNextIds)
			{
				if (extraNextId == id) extraNextId = -1;
			}
		}
		if (selectedNodeId == id) selectedNodeId = -1;
	}

	void NodeGraphData::Clear()
	{
		nodes.clear();
		variables.clear();
		nextNodeId = 1;
		selectedNodeId = -1;
	}

	void NodeGraphData::UpdateRuntime(float dt)
	{
		if (dt < 0.0f) dt = 0.0f;
		for (auto& node : nodes)
		{
			if (node.runtimeCooldown > 0.0f)
			{
				node.runtimeCooldown -= dt;
				if (node.runtimeCooldown < 0.0f) node.runtimeCooldown = 0.0f;
			}
			if (node.runtimeWaitActive && node.runtimeWaitRemaining > 0.0f)
			{
				node.runtimeWaitRemaining -= dt;
				if (node.runtimeWaitRemaining < 0.0f) node.runtimeWaitRemaining = 0.0f;
			}
			if (node.runtimeMotionWaitActive && node.runtimeMotionWaitRemaining > 0.0f)
			{
				node.runtimeMotionWaitRemaining -= dt;
				if (node.runtimeMotionWaitRemaining < 0.0f) node.runtimeMotionWaitRemaining = 0.0f;
			}
			if (node.runtimeLoopIndex < -1) node.runtimeLoopIndex = -1;
		}
	}

	void NodeGraphData::BuildEnterSoundPreset()
	{
		Clear();
		NodeGraphNode& key = AddNode(NodeKind::KeyInput, 40.0f, 80.0f);
		key.title = "Enter Key";
		key.keyCode = 0x0D; // VK_RETURN
		key.keyMode = KeyMode::Pressed;

		NodeGraphNode& sound = AddNode(NodeKind::Function, 300.0f, 80.0f);
		sound.title = "Play Cue";
		sound.functionKey = "Audio.PlayCue";
		sound.soundCueName.clear();
		sound.cooldownSeconds = 0.0f;
		key.nextId = sound.id;
		selectedNodeId = key.id;
	}

	void NodeGraphData::BuildUpMoveSoundPreset()
	{
		Clear();
		NodeGraphNode& key = AddNode(NodeKind::KeyInput, 40.0f, 80.0f);
		key.title = "Up Key Down";
		key.keyCode = 0x26; // VK_UP
		key.keyMode = KeyMode::Down;

		NodeGraphNode& log = AddNode(NodeKind::Log, 300.0f, 80.0f);
		log.title = "Log";
		log.message = "Up key event";
		log.outputToLog = true;

		NodeGraphNode& sound = AddNode(NodeKind::Function, 560.0f, 80.0f);
		sound.title = "Play Sound Cue";
		sound.functionKey = "Audio.PlayCue";
		sound.soundCueName.clear();
		sound.cooldownSeconds = 0.0f;

		key.nextId = log.id;
		log.nextId = sound.id;
		selectedNodeId = key.id;
	}

	void NodeGraphData::SaveData(Json& json) const
	{
		// 14: ノード種類ごとに必要な項目だけを保存する形式 (type / category キーを追加)。
		json["version"] = 14;
		json["enabled"] = enabled;
		json["nextNodeId"] = nextNodeId;
		json["selectedNodeId"] = selectedNodeId;
		json["nodes"] = Json::array();
		for (const auto& node : nodes)
		{
			Json nodeJson = Json::object();
			SaveNode(nodeJson, node);
			json["nodes"].push_back(std::move(nodeJson));
		}
		json["variables"] = Json::array();
		for (const auto& variable : variables)
		{
			if (variable.name.empty()) continue;
			Json variableJson = Json::object();
			SaveVariable(variableJson, variable);
			json["variables"].push_back(std::move(variableJson));
		}
	}

	void NodeGraphData::LoadData(const Json& json)
	{
		Clear();
		enabled = json.value("enabled", enabled);
		nextNodeId = json.value("nextNodeId", nextNodeId);
		selectedNodeId = json.value("selectedNodeId", selectedNodeId);

		if (json.contains("variables") && json["variables"].is_array())
		{
			variables.reserve(json["variables"].size());
			for (const auto& variableJson : json["variables"])
			{
				if (!variableJson.is_object()) continue;
				NodeGraphVariable variable = LoadVariable(variableJson);
				if (!variable.name.empty()) variables.push_back(std::move(variable));
			}
		}

		if (json.contains("nodes") && json["nodes"].is_array())
		{
			nodes.reserve(json["nodes"].size());
			int maxId = 0;
			for (const auto& nodeJson : json["nodes"])
			{
				if (!nodeJson.is_object()) continue;
				NodeGraphNode node = LoadNode(nodeJson);
				if (node.id <= 0) node.id = ++maxId;
				maxId = (std::max)(maxId, node.id);
				nodes.push_back(std::move(node));
			}
			nextNodeId = (std::max)(nextNodeId, maxId + 1);
		}

		// KeyInput / Register/Receive Event は開始地点専用。
		// Load時にFindNode(linear)を各edgeごとに呼ぶとGraphサイズに対して二次的に増える。
		// id -> kind を一度だけ構築して接続検証をO(nodes + edges)へする。
		std::unordered_map<int, NodeKind> kindById;
		kindById.reserve(nodes.size() * 2u + 1u);
		for (const auto& node : nodes) kindById[node.id] = node.kind;

		auto canReceiveInput = [](NodeKind kind)
		{
			return kind != NodeKind::KeyInput && kind != NodeKind::ProgramSignal;
		};
		auto pointsToStartOnlyNode = [&](int id)
		{
			const auto it = kindById.find(id);
			return it != kindById.end() && !canReceiveInput(it->second);
		};
		for (auto& node : nodes)
		{
			if (pointsToStartOnlyNode(node.nextId)) node.nextId = -1;
			if (pointsToStartOnlyNode(node.falseNextId)) node.falseNextId = -1;
			for (int& extraNextId : node.extraNextIds)
			{
				if (pointsToStartOnlyNode(extraNextId)) extraNextId = -1;
			}
		}

		if (selectedNodeId >= 0 && kindById.find(selectedNodeId) == kindById.end())
		{
			selectedNodeId = nodes.empty() ? -1 : nodes.front().id;
		}
	}
}
