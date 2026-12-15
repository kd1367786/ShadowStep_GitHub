#pragma once

#include <memory>
#include <vector>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Scr/Game/Gimmick/cmp_TreeGrowth.h"

namespace ECS
{
	class sys_TreeGrowth final : public ISystem
	{
	public:
		sys_TreeGrowth();
		~sys_TreeGrowth() override;

		// 時間操作のダイヤルを回している間、Gameplay dt は 0 になるが時刻は動いている。
		// 木はその時刻だけを見て育つので、停止中も巻き戻し中も走らせる必要がある。
		// ここをfalseにすると、一番育ってほしい瞬間に成長が止まる。
		bool RunsDuringTimePause() const override { return true; }
		bool RunsDuringTimeRewind() const override { return true; }

		SystemPhaseMask GetPhaseMask() const override
		{
			// TransformHierarchySystem(order 0)より前のPreUpdateでScaleを書き換える。
			// 影ゾーンは同じフレームのworld行列を見るので、ここで書けば1フレーム遅れない。
			// 時計UIは Sprite2D で描く。
			return PhaseBit(SystemPhase::PreUpdate)
				| PhaseBit(SystemPhase::EditorPreview)
				| PhaseBit(SystemPhase::Sprite2D);
		}

		void PreUpdate(World& world, float dt) override;
		void EditorPreview(World& world, float dt) override;
		void DrawSprite2D(World& world) override;

	private:
		static void InitializeRuntime(World& world, Entity entity, cmp_TreeGrowth& tree, TransformComponent& transform);
		static void RestoreRuntime(World& world, Entity entity, cmp_TreeGrowth& tree, TransformComponent& transform);
		static void CaptureBaseState(World& world, Entity entity, cmp_TreeGrowth& tree, TransformComponent& transform);
		static void ProcessCaptureRequest(World& world, cmp_TreeGrowth& tree, TransformComponent& transform);
		static void EnsureStageMorphs(World& world, Entity entity, cmp_TreeGrowth& tree);
		static void AccumulateHours(cmp_TreeGrowth& tree);
		// allowMorph=false の時は段階を即座に切り替える（Editorプレビュー用）。
		// forcedStage>=0 なら成長度に関係なくその段階を表示する（Solo用）。
		static void ApplyGrowth(World& world, Entity entity, cmp_TreeGrowth& tree, TransformComponent& transform,
			float progress, bool allowMorph, int forcedStage = -1);
		static void UpdateStageDisplay(World& world, Entity entity, cmp_TreeGrowth& tree, int logicalStage, float progress, bool allowMorph);
		// 次の変化までの時間・超過分・時計の弧と印を計算する。
		static void UpdateClockInfo(World& world, Entity entity, cmp_TreeGrowth& tree, TransformComponent& transform);
		// 幹のカプセル判定を、今見えている段階に合わせて出し入れする。Play中だけ。
		void UpdateTrunkCollider(World& world, Entity entity, cmp_TreeGrowth& tree);
		// 作った幹の判定Entityのうち、どの木からも使われていないものを消す（all=true なら全部）。
		void DestroyStaleTrunkColliders(World& world, bool all);
		// PreUpdate の段階。
		void PrewarmClockIfNeeded(World& world);
		void WriteTreeTimeLogSample(World& world);
		void RecordTreeClockProfile(World& world);
		void UpdateTreeEntity(World& world, Entity entity, cmp_TreeGrowth& tree, TransformComponent& transform);

	public:
		// 時計の描画。シーンをまたいで共有する（sys_TreeGrowth.cpp）。
		class ClockRenderer;

	private:
		std::shared_ptr<ClockRenderer> m_clockRenderer;
		float m_lastClockDrawSeconds = 0.0f;
		// TreeTimeLog の記録回数と次に記録する時刻（steady_clock 秒）。
		int m_timeLogSamples = 40;
		double m_timeLogNextSeconds = 0.0;
		// Play中に作った幹の判定Entity。Play停止のスナップショット復元はシーンのEntityしか戻さず、
		// 木の側の控え（runtimeTrunkEntity）だけが消えて判定が残るため、ここでも控えて後で消す。
		std::vector<Entity> m_trunkEntities;
	};
}

void Register_sys_TreeGrowth(HotReload::HostContext& host, HotReload::SceneContext& scene);
