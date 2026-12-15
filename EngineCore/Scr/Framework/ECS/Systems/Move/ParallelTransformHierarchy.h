#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
#include <vector>

#include "Framework/Core/JobSystem.h"
#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"

namespace ECS
{
	// 親子階層を「親 world -> 子 world」の順に計算するための平坦な作業領域と、その並列走査。
	//
	// 使い方:
	//   1. Build(world, preFn)            … 逐次。全 Transform を集め、親子リストを作る。
	//   2. Traverse(nodeFn, maxDepth)     … 並列。nodeFn(tr, parentWorld) が tr.world を決める。
	//   3. ForEachUnreached(fn)           … 逐次。循環参照などでルートから辿れなかった Transform の後始末。
	//
	// 並列化の考え方:
	//   子は親を 1 つしか持たないので、別々の部分木は書き込み先が重ならない。
	//   ルートが少ない（大きな親に全部ぶら下がっている）シーンでも並列にできるよう、
	//   上の階層を逐次で数段処理して十分な数の部分木に分けてから ParallelFor に渡す。
	//   並列段では World のストレージへ触らず、Build で集めた TransformComponent* だけを使う。
	class ParallelTransformHierarchy
	{
	public:
		static constexpr uint32_t kNoChild = (std::numeric_limits<uint32_t>::max)();

		// preFn(Entity, TransformComponent&) は Build 中に各 Transform へ 1 回ずつ呼ばれる（逐次）。
		template<class PreFn>
		void Build(World& world, PreFn&& preFn)
		{
			m_entities.clear();
			m_roots.clear();
			m_childNext.clear();
			m_childEntity.clear();

			// 実行停止マスク（NodeGraph の「Run Only This Entity」など）に関係なく、全 Transform を集める。
			// 親子 world と prevWorld の更新はゲーム処理ではなく描画のための管理処理なので、止めてはいけない。
			// View() だと System の Update 中は止められた Entity が飛ばされ、prevWorld が停止した時の値で固まる。
			// 止められていても位置を動かす処理（sys_SpaceDrift の岩など、world.Get で直接書く物）があると、
			// 「固まった古い位置 → 今の位置」という誤った速度が FSR3 に渡り、ステージ開始の見渡し演出の間だけ
			// 岩が粒々に崩れて残像になっていた（操作開始の Resume All で直っていた）。
			// 止められた物は位置が変わらないので、ここで回しても prevWorld == world になり速度は 0 のまま。
			world.ViewAll<TransformComponent>([&](Entity e, TransformComponent&) { m_entities.push_back(e); });

			uint32_t maxIndex = 0;
			for (Entity e : m_entities) maxIndex = (std::max)(maxIndex, e.index);
			const size_t tableSize = m_entities.empty() ? 0u : static_cast<size_t>(maxIndex) + 1u;

			m_byIndex.assign(tableSize, nullptr);
			m_childHead.assign(tableSize, kNoChild);
			m_visited.assign(tableSize, 0u);
			m_roots.reserve(m_entities.size());
			m_childEntity.reserve(m_entities.size());
			m_childNext.reserve(m_entities.size());

			for (Entity e : m_entities)
			{
				auto* tr = world.Get<TransformComponent>(e);
				if (!tr) continue;
				m_byIndex[e.index] = tr;
				preFn(e, *tr);

				const bool hasValidParent =
					tr->hasParent &&
					tr->parent.IsValid() &&
					world.IsAlive(tr->parent) &&
					world.Has<TransformComponent>(tr->parent) &&
					tr->parent != e &&
					tr->parent.index < tableSize;

				if (hasValidParent)
				{
					// 子リストへ先頭挿入。兄弟の順序は変わるが、子の world は兄弟に依存しない。
					const uint32_t slot = static_cast<uint32_t>(m_childEntity.size());
					m_childEntity.push_back(e);
					m_childNext.push_back(m_childHead[tr->parent.index]);
					m_childHead[tr->parent.index] = slot;
				}
				else
				{
					m_roots.push_back(e);
				}
			}
		}

		// nodeFn(TransformComponent& tr, const Math::Matrix& parentWorld) で tr.world を確定させる。
		// 親の nodeFn は必ず子より先に完了している。
		template<class NodeFn>
		void Traverse(NodeFn&& nodeFn, int maxDepth, uint32_t parallelThreshold = 256)
		{
			static const Math::Matrix kIdentity = Math::Matrix::Identity;

			m_frontier.clear();
			m_frontier.reserve(m_roots.size());
			for (Entity r : m_roots) m_frontier.push_back({ r, &kIdentity, 0 });

			auto& jobs = JobSystem::Instance();
			const bool parallel =
				jobs.IsRunning() && jobs.IsEnabled() &&
				m_entities.size() >= parallelThreshold;

			if (parallel)
			{
				// 部分木がワーカー数の数倍になるまで、上の階層を逐次で処理して展開する。
				const size_t targetItems = static_cast<size_t>(jobs.GetWorkerCount() + 1u) * 8u;
				for (int level = 0; level < 6 && !m_frontier.empty() && m_frontier.size() < targetItems; ++level)
				{
					m_nextFrontier.clear();
					for (const Item& item : m_frontier)
					{
						TransformComponent* tr = Visit(item, nodeFn, maxDepth);
						if (!tr) continue;
						for (uint32_t slot = m_childHead[item.entity.index]; slot != kNoChild; slot = m_childNext[slot])
							m_nextFrontier.push_back({ m_childEntity[slot], &tr->world, item.depth + 1 });
					}
					m_frontier.swap(m_nextFrontier);
				}

				jobs.ParallelFor(static_cast<uint32_t>(m_frontier.size()), 4,
					[&](uint32_t begin, uint32_t end)
					{
						for (uint32_t i = begin; i < end; ++i)
							VisitSubtree(m_frontier[i], nodeFn, maxDepth);
					});
			}
			else
			{
				for (const Item& item : m_frontier)
					VisitSubtree(item, nodeFn, maxDepth);
			}
		}

		// ルートから到達できなかった Transform（循環参照・深すぎる階層など）を逐次で処理する。
		template<class Fn>
		void ForEachUnreached(Fn&& fn)
		{
			for (Entity e : m_entities)
			{
				if (e.index < m_visited.size() && m_visited[e.index] != 0u) continue;
				TransformComponent* tr = (e.index < m_byIndex.size()) ? m_byIndex[e.index] : nullptr;
				if (!tr) continue;
				fn(e, *tr);
			}
		}

		size_t GetEntityCount() const { return m_entities.size(); }

	private:
		struct Item
		{
			Entity entity;
			const Math::Matrix* parentWorld = nullptr;
			int depth = 0;
		};

		template<class NodeFn>
		TransformComponent* Visit(const Item& item, NodeFn& nodeFn, int maxDepth)
		{
			const Entity e = item.entity;
			if (item.depth > maxDepth) return nullptr;
			if (e.index >= m_visited.size() || m_visited[e.index] != 0u) return nullptr;
			m_visited[e.index] = 1u;

			TransformComponent* tr = m_byIndex[e.index];
			if (!tr) return nullptr;
			nodeFn(*tr, *item.parentWorld);
			return tr;
		}

		template<class NodeFn>
		void VisitSubtree(const Item& item, NodeFn& nodeFn, int maxDepth)
		{
			TransformComponent* tr = Visit(item, nodeFn, maxDepth);
			if (!tr) return;
			for (uint32_t slot = m_childHead[item.entity.index]; slot != kNoChild; slot = m_childNext[slot])
				VisitSubtree({ m_childEntity[slot], &tr->world, item.depth + 1 }, nodeFn, maxDepth);
		}

		std::vector<Entity> m_entities;
		std::vector<Entity> m_roots;
		std::vector<TransformComponent*> m_byIndex;
		std::vector<uint32_t> m_childHead;
		std::vector<uint32_t> m_childNext;
		std::vector<Entity> m_childEntity;
		std::vector<uint8_t> m_visited;
		std::vector<Item> m_frontier;
		std::vector<Item> m_nextFrontier;
	};
}
