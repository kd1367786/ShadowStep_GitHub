#pragma once

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/ECS/Systems/Move/ParallelTransformHierarchy.h"

namespace ECS
{
	// TRS と親子階層から TransformComponent::world を再計算する。
	class TransformHierarchySystem final : public ISystem
	{
		static constexpr int kMaxHierarchyDepth = 64;
		static constexpr float kMinScaleAbs = 0.0001f;
		static constexpr float kMaxScaleAbs = 1000.0f;

		static bool IsFiniteFloat(float v)
		{
			return std::isfinite(v);
		}

		static bool IsFiniteVector(const Math::Vector3& v)
		{
			return IsFiniteFloat(v.x) && IsFiniteFloat(v.y) && IsFiniteFloat(v.z);
		}

		static bool IsFiniteMatrix(const Math::Matrix& m)
		{
			DirectX::XMFLOAT4X4 stored{};
			DirectX::XMStoreFloat4x4(&stored, static_cast<DirectX::XMMATRIX>(m));
			const float* values = &stored._11;
			for (int i = 0; i < 16; ++i)
			{
				if (!IsFiniteFloat(values[i])) return false;
			}
			return true;
		}

		static Math::Vector3 SafeScale(const Math::Vector3& value)
		{
			auto sanitize = [](float v) -> float
			{
				if (!std::isfinite(v)) return 1.0f;
				if (std::fabs(v) < kMinScaleAbs) return (v < 0.0f) ? -kMinScaleAbs : kMinScaleAbs;
				if (v > kMaxScaleAbs) return kMaxScaleAbs;
				if (v < -kMaxScaleAbs) return -kMaxScaleAbs;
				return v;
			};
			return Math::Vector3(sanitize(value.x), sanitize(value.y), sanitize(value.z));
		}

		static void SanitizeTransform(TransformComponent& tr)
		{
			if (!IsFiniteVector(tr.transform.position)) tr.transform.position = Math::Vector3::Zero;
			if (!IsFiniteVector(tr.transform.rotation)) tr.transform.rotation = Math::Vector3::Zero;
			tr.transform.scale = SafeScale(tr.transform.scale);
		}

		static Math::Matrix MakeFallbackWorld(const TransformComponent& tr)
		{
			Math::Vector3 pos = tr.transform.position;
			if (!IsFiniteVector(pos)) pos = Math::Vector3::Zero;
			return Math::Matrix::CreateTranslation(pos.x, pos.y, pos.z);
		}

	public:
		// 自動巻き戻し中もPlayer操作と、復元済みEntityの親子world行列を更新する。
		bool RunsDuringTimeRewind() const override { return true; }
		// 時間停止中（ステージ開始演出・停止の時間操作など）も prevWorld を毎フレーム前へ送る。
		// ここが止まると prevWorld が停止直前の値で固まり、
		//   ・止まっている物体: 停止直前の動きが速度として出続ける
		//   ・停止中も動く物体（sys_SpaceDrift の岩など）: 古い位置からの大きな速度になる
		// となって、FSR3/TAA に誤ったモーションベクトルが渡り残像が出る。
		// world は描画側（sys_RenderTransform）も毎フレーム local から作り直すので、増えるのは prevWorld の更新だけ。
		bool RunsDuringTimePause() const override { return true; }

		void Update(World& world, float /*dt*/) override
		{
			// 逐次: 前フレーム world の退避・値の健全化・親子リスト作成。
			m_hierarchy.Build(world, [](Entity, TransformComponent& tr)
				{
					if (!IsFiniteMatrix(tr.world))
					{
						tr.world = MakeFallbackWorld(tr);
					}
					tr.prevWorld = tr.world;
					tr.hasPrevWorld = true;
					SanitizeTransform(tr);
				});

			// 並列: 親 world が確定した部分木ごとに local * parent を計算する。
			// nodeFn は自分の TransformComponent だけを書き換えるので、別の部分木と競合しない。
			m_hierarchy.Traverse([](TransformComponent& tr, const Math::Matrix& parentWorld)
				{
					Math::Matrix safeParent = parentWorld;
					if (!IsFiniteMatrix(safeParent)) safeParent = Math::Matrix::Identity;

					Math::Matrix local = tr.transform.GetLocalMatrixSM();
					if (!IsFiniteMatrix(local))
					{
						tr.transform.position = Math::Vector3::Zero;
						tr.transform.rotation = Math::Vector3::Zero;
						tr.transform.scale = Math::Vector3(1.0f, 1.0f, 1.0f);
						tr.transform.matrixMode = false;
						tr.transform.MarkDirty();
						local = tr.transform.GetLocalMatrixSM();
					}

					tr.world = local * safeParent;
					if (!IsFiniteMatrix(tr.world)) tr.world = MakeFallbackWorld(tr);
					tr.dirty = false;
				}, kMaxHierarchyDepth);

			// 循環参照や壊れた親子関係でrootから辿れないEntityは、親を外して安全なローカルworldへ戻す。
			m_hierarchy.ForEachUnreached([](Entity, TransformComponent& tr)
				{
					tr.hasParent = false;
					tr.parent = {};
					SanitizeTransform(tr);
					tr.world = tr.transform.GetLocalMatrixSM();
					if (!IsFiniteMatrix(tr.world)) tr.world = MakeFallbackWorld(tr);
					tr.prevWorld = tr.world;
					tr.hasPrevWorld = true;
					tr.dirty = false;
				});
		}

		void EditorPreview(World& world, float dt) override
		{
			// Edit中も描画直前のワールド行列と前フレーム行列を更新する。
			Update(world, dt);
		}

	private:
		// 作業領域はフレーム間で使い回し、毎フレームの確保をなくす。
		ParallelTransformHierarchy m_hierarchy;
	};
}
