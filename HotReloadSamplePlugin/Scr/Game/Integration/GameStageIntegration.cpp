#include "Pch.h"
#include "Scr/Game/Integration/GameCommonIntegration.h"

#include "Framework/Core/Logger.h"
#include "Framework/Debug/CpuScopeProfiler.h"
#include "Scr/Common/Audio/SoundCueHooks.h"
#include "Scr/Common/Data/CsvDatabaseHooks.h"
#include "Scr/Common/Node/NodeGraphExtensionHooks.h"
#include "Scr/Common/Render/Light/LightVisibilityHooks.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Game/Stage/StageNodes/StageClearNodes.h"
#include "Scr/Game/Stage/StageProgressContext.h"
#include "Scr/Game/Stage/cmp_Goal.h"

// ステージ進行(StageProgress)・ゴール・チュートリアルといったゲーム固有の条件を、
// 汎用機能(CSV / Sound / Light / NodeGraph)のフックへ登録する。
// 以前は各 Common ファイルが StageProgressContext.h などを直接 include していた処理をここへ移した。

// ---------------------------------------------------------------------
// CSV: 「Mark Cleared」の自動解決（旧: fn_CsvDatabase.cpp に直書き）
// ---------------------------------------------------------------------
namespace GameStageCsv
{
	static bool TryMarkCleared(Debug::NodeGraph::FunctionContext& context, bool& outOk)
	{
		(void)context;
		const StageProgress::Context stageContext = StageProgress::ResolveCurrent();
		if (Debug::CpuScopeProfiler::IsEnabled())
		{
			char info[200];
			std::snprintf(info, sizeof(info), "world=%d stage=%d src=%s", stageContext.worldIndex, stageContext.stageIndex, stageContext.source.c_str());
			Debug::CpuScopeProfiler::Record("Event/MarkStageCleared node", 1.0, info);
		}
		char line[240];
		std::snprintf(line, sizeof(line), "MarkStageCleared node world=%d stage=%d src=%s", stageContext.worldIndex, stageContext.stageIndex, stageContext.source.c_str());
		StageProgress::AppendLog(line);
		if (!stageContext.IsStage()) return false;

		outOk = StageProgress::MarkStageCleared(stageContext);
		if (!outOk)
		{
			Debug::Logger::Instance().Warn("CSV", "CSV.Settings auto MarkStageCleared failed: world=%d stage=%d csv=%s",
				stageContext.worldIndex, stageContext.stageIndex, StageProgress::ProgressCsvPath(stageContext.worldIndex).c_str());
		}
		return true;
	}

	static void DrawResolvedInfo(Debug::NodeGraph::FunctionContext& context)
	{
		(void)context;
		const StageProgress::Context stageContext = StageProgress::ResolveCurrent();
		if (stageContext.IsStage())
		{
			ImGui::TextDisabled("解決済み: World%d / ステージ%d", stageContext.worldIndex, stageContext.stageIndex);
			ImGui::TextDisabled("CSV: %s", StageProgress::ProgressCsvPath(stageContext.worldIndex).c_str());
			ImGui::TextDisabled("キー: %s", StageProgress::StageKey(stageContext.stageIndex).c_str());
		}
		else
		{
			ImGui::TextDisabled("現在のシーンはscn_Stage<World>-<Stage>ではありません。手動設定を代替として使います。");
		}
	}
}

// ---------------------------------------------------------------------
// Sound / Light / Scene Key
// ---------------------------------------------------------------------
namespace GameStageMisc
{
	// チュートリアルはステージと同じノードグラフ（クリアで Goal_Clear を鳴らす）を使っているが、
	// 棺に入るゴール演出が無いので、達成の音だけが浮いて聞こえる。チュートリアルでは鳴らさない。
	static bool SoundPlayFilter(ECS::World*, ECS::Entity, const std::string& cueName)
	{
		if (cueName == "Goal_Clear" && StageProgress::ResolveCurrent().tutorial) return false;
		return true;
	}

	// ゴールが無効/非表示ならゴールに付いたライトも消す。
	static bool GoalLightFilter(ECS::World& world, ECS::Entity entity, const char** outStatus)
	{
		const auto* goal = world.Get<cmp_Goal>(entity);
		if (!goal) return true;
		const auto* goalRenderer = world.Get<ECS::cmp_ModelRenderer>(entity);
		const bool goalVisible = !goalRenderer || goalRenderer->enabled;
		if (goal->m_enabled && goalVisible) return true;
		if (outStatus) *outStatus = "Goal非表示に同期してLight OFF";
		return false;
	}

	// scn_StageSelect<N> を scn_StageSelect に寄せる。
	static std::string NormalizeSceneKey(const std::string& sceneKey)
	{
		return StageProgress::NormalizeSceneKey(sceneKey);
	}
}

void GameCommonIntegration::Detail::InstallStage(Debug::NodeGraph::NodeGraphFunctionRegistry& nodeRegistry, uint64_t ownerId)
{
	CsvDatabaseHooks::AutoMarkClearedHandler csv{};
	csv.tryMarkCleared = &GameStageCsv::TryMarkCleared;
	csv.drawResolvedInfo = &GameStageCsv::DrawResolvedInfo;
	CsvDatabaseHooks::RegisterAutoMarkClearedHandler(ownerId, csv);

	SoundCueHooks::RegisterPlayFilter(ownerId, &GameStageMisc::SoundPlayFilter);
	LightVisibilityHooks::RegisterFilter(ownerId, &GameStageMisc::GoalLightFilter);
	NodeGraphExtensionHooks::RegisterSceneKeyNormalizer(ownerId, &GameStageMisc::NormalizeSceneKey);
	// シーンJSON選択リストにステージJSONのフォルダを追加する。
	NodeGraphExtensionHooks::RegisterSceneJsonFolder(ownerId, "Data/Stage", "Data/Stage");

	// ゲーム固有ノード（旧: sys_SceneNodeGraph が直接登録し、sys_NodeGraphExecutor が直接更新していた）。
	SceneNodes::StageClearNodes::Register(nodeRegistry, ownerId);
	NodeGraphExtensionHooks::RegisterRuntimeUpdate(ownerId, &SceneNodes::StageClearNodes::UpdateTransformMoveRuntime);
}
