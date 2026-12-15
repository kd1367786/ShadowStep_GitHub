#include "Pch.h"
#include "Framework/NodeGraph/NodeGraphNodeTypes.h"

#include <array>
#include <cctype>
#include <initializer_list>
#include <vector>

namespace Debug::NodeGraph
{
	namespace
	{
		// 並び順 = エディターの「+ ノード追加」メニューの並び順。
		const std::array<NodeCategoryInfo, static_cast<size_t>(NodeCategory::Count)> kCategoryInfos =
		{ {
			{ NodeCategory::Event, "Event", "イベント（開始地点）", "キー入力やコード側イベントを受け取って処理を始めるノードです。", 196, 88, 56 },
			{ NodeCategory::Flow, "Flow", "フロー制御", "分岐・待機・ループ・イベント呼び出し・更新制御など、処理の流れを決めるノードです。", 96, 104, 120 },
			{ NodeCategory::Variable, "Variable", "変数・データ", "NodeGraph内の変数やCSVなどのデータを扱うノードです。", 70, 140, 96 },
			{ NodeCategory::Audio, "Audio", "サウンド", "cmp_SoundEmitter のCueを鳴らす・止めるノードです。", 40, 140, 150 },
			{ NodeCategory::Visual, "Visual", "モーション・描画", "モーション・エフェクト・文字表示・描画設定を変えるノードです。", 132, 84, 170 },
			{ NodeCategory::Presentation, "Presentation", "演出", "アイリス・シーン遷移演出・ゴール演出などの演出ノードです。", 178, 72, 132 },
			{ NodeCategory::Scene, "Scene", "シーン・オブジェクト", "シーンの切り替えやECSオブジェクトの読込・削除を行うノードです。", 52, 96, 168 },
			{ NodeCategory::Camera, "Camera", "カメラ", "カメラの有効化・切り替え・演出カメラのノードです。", 40, 120, 184 },
			{ NodeCategory::UI, "UI", "UI", "UIの表示切り替えやUIアニメーションのノードです。", 170, 140, 40 },
			{ NodeCategory::Input, "Input", "入力", "マウスカーソルなど入力まわりのノードです。", 150, 110, 70 },
			{ NodeCategory::Physics, "Physics", "移動・当たり判定", "移動や当たり判定(Collision Cue)を制御するノードです。", 120, 100, 60 },
			{ NodeCategory::Gameplay, "Gameplay", "ゲーム・ギミック", "時間操作・ギミック・プレイヤー・ステージなどゲーム固有のノードです。", 64, 136, 64 },
			{ NodeCategory::Debug, "Debug", "ログ・コメント", "ログ出力やメモ書き用のノードです。", 88, 88, 88 },
			{ NodeCategory::Other, "Other", "その他", "上のどれにも当てはまらない登録関数です。", 80, 80, 96 },
		} };

		std::string ToLower(std::string_view text)
		{
			std::string lower(text);
			for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			return lower;
		}

		// "Time Control / Night" -> {"time","control","night"}、"Motion.PlayCue" -> {"motion","playcue"}
		std::vector<std::string> Tokenize(std::string_view text)
		{
			std::vector<std::string> tokens;
			std::string current;
			for (char c : text)
			{
				const unsigned char uc = static_cast<unsigned char>(c);
				if (std::isalnum(uc))
				{
					current.push_back(static_cast<char>(std::tolower(uc)));
				}
				else if (!current.empty())
				{
					tokens.push_back(std::move(current));
					current.clear();
				}
			}
			if (!current.empty()) tokens.push_back(std::move(current));
			return tokens;
		}

		bool AnyTokenStartsWith(const std::vector<std::string>& tokens, std::initializer_list<const char*> words)
		{
			for (const auto& token : tokens)
			{
				for (const char* word : words)
				{
					if (token.rfind(word, 0) == 0) return true;
				}
			}
			return false;
		}

		bool AnyTokenEndsWith(const std::vector<std::string>& tokens, const char* suffix)
		{
			const std::string_view s(suffix);
			for (const auto& token : tokens)
			{
				if (token.size() >= s.size() && token.compare(token.size() - s.size(), s.size(), s) == 0) return true;
			}
			return false;
		}

		NodeCategory ClassifyText(std::string_view text)
		{
			if (text.empty()) return NodeCategory::Other;
			const std::vector<std::string> tokens = Tokenize(text);
			if (tokens.empty()) return NodeCategory::Other;

			// 判定順が大事。例: StageViewCamera はステージではなくカメラ、Time.Manipulation.LockInput は入力ではなく時間操作。
			if (AnyTokenStartsWith(tokens, { "camera", "stageviewcamera", "playercamera" })) return NodeCategory::Camera;
			if (AnyTokenStartsWith(tokens, { "direction", "presentation", "iris", "scenetransition", "transition" })) return NodeCategory::Presentation;
			if (AnyTokenStartsWith(tokens, { "variable", "csv", "data" })) return NodeCategory::Variable;
			if (AnyTokenStartsWith(tokens, { "ui", "setting", "persona", "title", "menu", "hud" }) || AnyTokenEndsWith(tokens, "ui")) return NodeCategory::UI;
			if (AnyTokenStartsWith(tokens, { "time", "solar", "offset", "keyitem", "key", "chain", "gimmick", "tree", "checkpoint",
				"player", "scenestage", "stage", "nature", "wind", "night", "game" }))
			{
				// "Key Input" のような入力系は除く。
				if (!(tokens.size() >= 2 && tokens[0] == "key" && tokens[1] == "input")) return NodeCategory::Gameplay;
			}
			if (AnyTokenStartsWith(tokens, { "flow", "graph", "update" })) return NodeCategory::Flow;
			if (AnyTokenStartsWith(tokens, { "audio", "sound", "bgm" })) return NodeCategory::Audio;
			if (AnyTokenStartsWith(tokens, { "collision", "collider", "physics", "transform", "move" })) return NodeCategory::Physics;
			if (AnyTokenStartsWith(tokens, { "motion", "effect", "render", "graphics", "string", "display", "sphere", "fog",
				"plainfog", "pointfog", "light", "model", "sprite", "aura", "dissolve", "face", "terrain", "polygon", "deformable" }))
				return NodeCategory::Visual;
			if (AnyTokenStartsWith(tokens, { "scene", "runtime", "ecs", "object", "delete" })) return NodeCategory::Scene;
			if (AnyTokenStartsWith(tokens, { "mouse", "input", "keyboard", "cursor" })) return NodeCategory::Input;
			if (AnyTokenStartsWith(tokens, { "log", "debug", "comment", "hotreload" })) return NodeCategory::Debug;
			return NodeCategory::Other;
		}

		bool StartsWith(std::string_view text, std::string_view prefix)
		{
			return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
		}
	}

	int NodeCategoryCount()
	{
		return static_cast<int>(NodeCategory::Count);
	}

	const NodeCategoryInfo& GetNodeCategoryInfo(NodeCategory category)
	{
		const int index = static_cast<int>(category);
		if (index < 0 || index >= NodeCategoryCount()) return kCategoryInfos[static_cast<size_t>(NodeCategory::Other)];
		return kCategoryInfos[static_cast<size_t>(index)];
	}

	NodeCategory ClassifyNodeCategory(std::string_view registryCategory, std::string_view functionKey)
	{
		const NodeCategory fromCategory = ClassifyText(registryCategory);
		if (fromCategory != NodeCategory::Other) return fromCategory;
		return ClassifyText(functionKey);
	}

	uint32_t GetFunctionFieldGroups(std::string_view key)
	{
		uint32_t groups = NodeField_Function;
		if (key.empty()) return groups;

		if (StartsWith(key, "Flow."))
		{
			groups |= NodeField_FlowOutputs | NodeField_Cooldown;
			if (key == "Flow.WaitSeconds" || key == "Flow.Delay") groups |= NodeField_Wait;
			if (key == "Flow.ForLoop" || key == "Flow.WhileLoop") groups |= NodeField_Loop;
			if (key == "Flow.Branch" || key == "Flow.WhileLoop") groups |= NodeField_Condition | NodeField_Message;
			if (StartsWith(key, "Flow.Switch")) groups |= NodeField_Message;
		}
		else if (StartsWith(key, "Variable.")) groups |= NodeField_Condition | NodeField_Message;
		else if (StartsWith(key, "Graph.Call")) groups |= NodeField_Call;
		else if (StartsWith(key, "Scene.ChangeScene") || StartsWith(key, "SceneTransition.")) groups |= NodeField_SceneChange;
		else if (StartsWith(key, "Update.")) groups |= NodeField_UpdateControl;
		else if (StartsWith(key, "Motion.")) groups |= NodeField_Motion;
		else if (StartsWith(key, "Audio.")) groups |= NodeField_Sound | NodeField_Cooldown;
		else if (StartsWith(key, "Collision")) groups |= NodeField_Collision;
		else if (StartsWith(key, "Camera.")) groups |= NodeField_UpdateControl;
		else if (key == "ECSObject.LoadSave") groups |= NodeField_SceneChange | NodeField_Message;
		return groups;
	}

	NodeTypeSchema GetNodeTypeSchema(const NodeGraphNode& node, std::string_view registryCategory)
	{
		NodeTypeSchema schema;
		switch (node.kind)
		{
		case NodeKind::KeyInput:
			schema.category = NodeCategory::Event;
			schema.fieldGroups = NodeField_KeyInput;
			schema.typeKey = "Event.KeyInput";
			break;
		case NodeKind::ProgramSignal:
			schema.category = NodeCategory::Event;
			schema.fieldGroups = NodeField_Signal;
			schema.typeKey = "Event.Receive";
			break;
		case NodeKind::Log:
		case NodeKind::Comment:
			schema.category = NodeCategory::Debug;
			schema.fieldGroups = NodeField_Message | NodeField_Cooldown;
			schema.typeKey = node.outputToLog ? "Debug.Log" : "Debug.Comment";
			break;
		case NodeKind::PlaySound2D:
		case NodeKind::PlaySound3D:
			schema.category = NodeCategory::Audio;
			schema.fieldGroups = NodeField_Sound | NodeField_Cooldown;
			schema.typeKey = node.kind == NodeKind::PlaySound2D ? "Legacy.PlaySound2D" : "Legacy.PlaySound3D";
			break;
		case NodeKind::StopAllSounds:
			schema.category = NodeCategory::Audio;
			schema.fieldGroups = NodeField_None;
			schema.typeKey = "Legacy.StopAllSounds";
			break;
		case NodeKind::MoveTransform:
			schema.category = NodeCategory::Physics;
			schema.fieldGroups = NodeField_Move;
			schema.typeKey = "Legacy.MoveTransform";
			break;
		case NodeKind::Function:
			schema.category = ClassifyNodeCategory(registryCategory, node.functionKey);
			schema.fieldGroups = GetFunctionFieldGroups(node.functionKey);
			schema.typeKey = node.functionKey.empty() ? std::string("Function") : std::string("Function.") + node.functionKey;
			break;
		default:
			schema.category = NodeCategory::Other;
			schema.fieldGroups = NodeField_None;
			schema.typeKey = "Unknown";
			break;
		}
		return schema;
	}

	const char* NodeFieldGroupLabel(NodeFieldGroup group)
	{
		switch (group)
		{
		case NodeField_FlowOutputs: return "複数OUT";
		case NodeField_KeyInput: return "キー入力";
		case NodeField_Sound: return "サウンドCue";
		case NodeField_Cooldown: return "クールダウン";
		case NodeField_Function: return "登録関数";
		case NodeField_Signal: return "イベント名";
		case NodeField_Condition: return "条件";
		case NodeField_Call: return "イベント呼び出し";
		case NodeField_SceneChange: return "シーン切り替え";
		case NodeField_UpdateControl: return "更新制御";
		case NodeField_Wait: return "待機時間";
		case NodeField_Loop: return "ループ";
		case NodeField_Motion: return "モーションCue";
		case NodeField_Collision: return "Collision Cue";
		case NodeField_Move: return "移動";
		case NodeField_Message: return "メッセージ";
		default: return "";
		}
	}
}
