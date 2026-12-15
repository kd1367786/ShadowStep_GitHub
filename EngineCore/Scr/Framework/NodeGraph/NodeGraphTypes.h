#pragma once

#include "Framework/Core/EngineCoreAPI.h"

#include <cstdint>
#include <string>
#include <vector>
#include <json.hpp>

#ifndef ENGINECORE_JSON_ALIAS_DEFINED
#define ENGINECORE_JSON_ALIAS_DEFINED
using Json = nlohmann::json;
#endif

namespace Debug::NodeGraph
{
	enum class NodeKind : int
	{
		KeyInput = 0,
		PlaySound2D = 1,
		PlaySound3D = 2,
		StopAllSounds = 3,
		MoveTransform = 4,
		Log = 5,
		Comment = 6,
		Function = 7,
		ProgramSignal = 8,
	};

	enum class KeyMode : int
	{
		Pressed = 0,
		Down = 1,
		Released = 2,
	};

	struct ENGINECORE_API NodeGraphVariable
	{
		std::string name;
		bool boolValue = false;
		int intValue = 0;
		float floatValue = 0.0f;
		std::string stringValue;
	};

	struct ENGINECORE_API NodeGraphNode
	{
		int id = 0;
		NodeKind kind = NodeKind::Log;
		bool enabled = true;
		std::string title;

		float x = 40.0f;
		float y = 40.0f;
		int nextId = -1;
		// Flow.Branch 用。nextId が True OUT、falseNextId が False OUT。
		// 既存ノードは使わないため、古い保存データは nextId だけでそのまま動く。
		int falseNextId = -1;

		// Flow.Switch / Sequence N 用。nextId / falseNextId に入りきらない3番目以降のOUT。
		// outputIndex 0=nextId, 1=falseNextId, 2以降=extraNextIds[index-2]。
		std::vector<int> extraNextIds;
		int flowOutputCount = 2;
		std::vector<std::string> switchCaseValues;
		std::string switchDefaultLabel = "Default";

		int keyCode = 0x26; // VK_UP
		KeyMode keyMode = KeyMode::Pressed;

		// 互換用。新しい音ノードでは直接サウンドパスを持たず、soundCueNameでcmp_SoundEmitterを呼ぶ。
		std::string soundPath;
		bool loop = false;
		std::string soundCueName;

		// ノード側の汎用クールダウン。音そのもののクールダウンはcmp_SoundEmitter::Cue側で管理する。
		float cooldownSeconds = 0.0f;
		float runtimeCooldown = 0.0f;

		std::string functionKey;
		std::string signalKey;

		// 新規ノード用の汎用パラメータ置き場。
		// 既存ノードの互換フィールドは下に残すが、今後は専用フィールドを増やさず params に保存する。
		// SaveData/LoadData は params をそのまま保存するため、ノード別設定をNodeGraphTypes.hへ追加しなくてよい。
		Json params = Json::object();

		Json& MutableParams();
		const Json& GetParams() const;
		void ClearParams();

		template <class T>
		T GetParam(const char* key, const T& fallback) const
		{
			if (!params.is_object()) return fallback;
			return params.value(key, fallback);
		}

		template <class T>
		void SetParam(const char* key, const T& value)
		{
			if (!params.is_object()) params = Json::object();
			params[key] = value;
		}

		// Flow.Branch / Graph.CallRegisteredEvent 用。
		// NodeGraphをプログラム寄りに使うための汎用設定。
		int conditionMode = 0;       // 0=Bool,1=TargetExists,2=TargetHasComponent,3=Distance,4=PositionCompare,5=RandomPercent,6+=Variable系
		int conditionCompare = 0;    // 0<=,1>=,2<,3>,4==,5!=
		int conditionAxis = 0;       // 0=X,1=Y,2=Z
		bool conditionBoolValue = true;
		bool conditionInvert = false;
		float conditionFloat = 1.0f;
		std::string conditionTargetName;
		std::string conditionComponentKey;
		std::string callTargetName;
		std::string callSignalKey;
		bool callAllMatchingTargets = false;

		// Scene.ChangeSceneノード用。SceneFactoryに登録されたscene key / labelを保存する。
		std::string sceneKey;
		bool sceneUseTransition = true;
		bool sceneAsyncLoad = true;
		bool sceneShowLoadingBar = true;
		int sceneTransitionType = 1; // 0=Cut, 1=FadeBlack, 2=FadeWhite
		float sceneFadeOutSeconds = 0.35f;
		float sceneMinLoadingSeconds = 0.05f;
		float sceneFadeInSeconds = 0.35f;
		std::string sceneLoadingText = "Loading...";
		std::string sceneFlowSceneJsonPath;       // Data/SceneTransition/Flow/flw_*.json
		std::string sceneTransitionSceneJsonPath; // Data/SceneTransition/Transition/tra_*.json
		std::string sceneLoadingSceneJsonPath;    // Data/SceneTransition/Loading/lod_*.json
		bool sceneTransitionSceneDraw3D = true;
		bool sceneTransitionSceneDraw2D = true;
		bool sceneKeepLoadingSceneThroughFadeIn = true;
		bool sceneWaitForFadeOutSignal = false;
		bool sceneWaitForLoadingSignal = false;
		bool sceneWaitForFinishSignal = false;
		// tra/lod/flw を本編Sceneとは切り離した独立ステージとして描く。
		// true : 本編Sceneを背面に描かない。黒背景Loading画面向け。
		// false: 本編Sceneを背景に描く。アイリスアウト/インのようなオーバーレイ演出向け。
		bool sceneTransitionIsolatedStage = false;

		// Update Controlノード用。
		// action: Entity=0 Stop / 1 Resume / 2 RunOnly / 3 AllowDuringStop, Scene=0 StopAll / 1 RestorePrevious / 2 ResumeAll
		// target: 0 This Entity / 1 Named Entity
		// phaseMask: bit0 PreUpdate / bit1 Update / bit2 PostUpdate
		int updateControlAction = 0;
		int updateControlTarget = 0;
		uint32_t updateControlPhaseMask = 0x7u;
		std::string updateControlTargetName;

		// 汎用Flow/Timerノード用。
		float waitSeconds = 1.0f;
		bool runtimeWaitActive = false;
		float runtimeWaitRemaining = 0.0f;

		// Flow.ForLoop / Flow.WhileLoop 用。
		// nextId が Loop/Body OUT、falseNextId が Completed OUT。
		int loopCount = 3;
		int loopMaxIterations = 64;
		int runtimeLoopIndex = -1;
		std::string loopIndexVariableName;

		// Motion.PlayCueのOUT条件。0=すぐ実行、1=開始時、2=終了時。
		int motionOutputTiming = 0;
		bool runtimeMotionWaitActive = false;
		float runtimeMotionWaitRemaining = 0.0f;

		// CollisionNode用。cmp_CollisionNodeのCollision CueをNodeGraphから制御する。
		std::string collisionCueName;

		// Motionノード用。ModelRendererのMotion CueをNodeGraphから制御する。
		std::string motionCueName;
		// 互換用。旧Motionノードでは直接アニメーション名/Indexを保持していた。
		std::string motionName;
		int motionIndex = -1;
		bool motionLoop = true;
		bool motionRestart = true;
		float motionStartTime = 0.0f;
		float motionSpeed = 1.0f;

		float moveX = 0.0f;
		float moveY = 0.0f;
		float moveZ = 1.0f;
		float moveSpeed = 3.0f;

		std::string message;
		bool outputToLog = true;
	};

	class ENGINECORE_API NodeGraphData
	{
	public:
		std::vector<NodeGraphNode> nodes;
		std::vector<NodeGraphVariable> variables;
		int nextNodeId = 1;
		int selectedNodeId = -1;
		bool enabled = true;

		NodeGraphNode* FindNode(int id);
		const NodeGraphNode* FindNode(int id) const;

		NodeGraphVariable* FindVariable(const std::string& name);
		const NodeGraphVariable* FindVariable(const std::string& name) const;
		NodeGraphVariable& GetOrAddVariable(const std::string& name);

		NodeGraphNode& AddNode(NodeKind kind, float x, float y);
		void RemoveNode(int id);
		void Clear();
		void UpdateRuntime(float dt);

		void BuildEnterSoundPreset();
		void BuildUpMoveSoundPreset();

		void SaveData(Json& json) const;
		void LoadData(const Json& json);
	};

	ENGINECORE_API const char* ToString(NodeKind kind);
	ENGINECORE_API const char* ToString(KeyMode mode);
	ENGINECORE_API int NodeKindCount();
	ENGINECORE_API int KeyModeCount();
}
