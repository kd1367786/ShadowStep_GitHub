#pragma once

// NodeGraph のノード「種類」の定義。
//
// NodeGraphNode は保存互換と HotReload DLL 間の ABI を保つため 1 つの構造体のままにしているが、
// 「どの種類のノードか」「その種類が使う項目はどれか」「エディターでどう見せるか」はこのファイルで決める。
//   - NodeCategory    : エディターのメニュー分け・ノードの色・保存時の category 表記
//   - NodeFieldGroup  : 種類ごとに使う項目のまとまり。保存時はここに含まれる項目だけを書き出す
//                       (含まれない項目でも既定値から変わっていれば、データを失わないよう書き出す)
//   - NodeTypeSchema  : 1 つのノードについて上の 2 つと型キーをまとめたもの

#include "Framework/Core/EngineCoreAPI.h"
#include "Framework/NodeGraph/NodeGraphTypes.h"

#include <cstdint>
#include <string>
#include <string_view>

namespace Debug::NodeGraph
{
	enum class NodeCategory : int
	{
		Event = 0,     // 開始地点 (キー入力 / コード側イベント受信)
		Flow,          // 分岐・待機・ループ・イベント呼び出し・更新制御
		Variable,      // 変数・CSV などのデータ
		Audio,         // サウンド
		Visual,        // モーション・エフェクト・描画
		Presentation,  // 演出 (アイリス・シーン遷移演出・ゴール演出)
		Scene,         // シーン切り替え・ECS オブジェクト
		Camera,        // カメラ
		UI,            // UI
		Input,         // マウスなどの入力
		Physics,       // 移動・当たり判定
		Gameplay,      // ゲーム固有 (時間操作・ギミック・プレイヤー・ステージ)
		Debug,         // ログ / コメント
		Other,         // どれにも当てはまらない登録関数
		Count,
	};

	struct NodeCategoryInfo
	{
		NodeCategory category = NodeCategory::Other;
		const char* key = "";          // 保存用の英字キー
		const char* label = "";        // エディター表示名
		const char* description = "";  // メニューのツールチップ
		uint8_t r = 90;
		uint8_t g = 90;
		uint8_t b = 100;
	};

	enum NodeFieldGroup : uint32_t
	{
		NodeField_None = 0u,
		NodeField_FlowOutputs = 1u << 0,   // extraNextIds / flowOutputCount / switchCaseValues / switchDefaultLabel
		NodeField_KeyInput = 1u << 1,      // keyCode / keyMode
		NodeField_Sound = 1u << 2,         // soundCueName / soundPath / loop
		NodeField_Cooldown = 1u << 3,      // cooldownSeconds
		NodeField_Function = 1u << 4,      // functionKey
		NodeField_Signal = 1u << 5,        // signalKey
		NodeField_Condition = 1u << 6,     // condition*
		NodeField_Call = 1u << 7,          // callTargetName / callSignalKey / callAllMatchingTargets
		NodeField_SceneChange = 1u << 8,   // scene*
		NodeField_UpdateControl = 1u << 9, // updateControl*
		NodeField_Wait = 1u << 10,         // waitSeconds
		NodeField_Loop = 1u << 11,         // loopCount / loopMaxIterations / loopIndexVariableName
		NodeField_Motion = 1u << 12,       // motion*
		NodeField_Collision = 1u << 13,    // collisionCueName
		NodeField_Move = 1u << 14,         // move / moveSpeed
		NodeField_Message = 1u << 15,      // message / outputToLog
		NodeField_LastBit = 15,
	};

	struct NodeTypeSchema
	{
		NodeCategory category = NodeCategory::Other;
		uint32_t fieldGroups = NodeField_None;
		// 保存・表示用の型キー。例: "Event.KeyInput" / "Event.Receive" / "Debug.Log" / "Function.Motion.PlayCue"
		std::string typeKey;
	};

	ENGINECORE_API int NodeCategoryCount();
	ENGINECORE_API const NodeCategoryInfo& GetNodeCategoryInfo(NodeCategory category);

	// 登録関数のカテゴリ名 (例: "Audio", "Time Control / Night") や functionKey (例: "Motion.PlayCue") から種類を決める。
	// registryCategory で決まらない時は functionKey で判定する。
	ENGINECORE_API NodeCategory ClassifyNodeCategory(std::string_view registryCategory, std::string_view functionKey = {});

	// functionKey だけから、その登録関数ノードが使う項目グループを返す。
	ENGINECORE_API uint32_t GetFunctionFieldGroups(std::string_view functionKey);

	// registryCategory は登録関数の Entry::category。空なら functionKey から推定する。
	ENGINECORE_API NodeTypeSchema GetNodeTypeSchema(const NodeGraphNode& node, std::string_view registryCategory = {});

	ENGINECORE_API const char* NodeFieldGroupLabel(NodeFieldGroup group);
}
