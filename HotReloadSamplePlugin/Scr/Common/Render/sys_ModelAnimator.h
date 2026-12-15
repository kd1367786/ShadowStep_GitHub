#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Render/cmp_DeformableModelRenderer.h"
#include "Scr/Common/Render/AnimationPlaybackHooks.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Framework/Debug/FPSCounter.h"

// ModelWork / ModelData のメソッドを使うために必要。
#include "Framework/Graphics/Geometry/Model.h"
#include "Framework/Core/JobSystem.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <variant>
#include <vector>
#include <type_traits>

namespace ECS
{
	// ModelWork のアニメーションと、変形メッシュのシェーダー用時間を更新する。
	// ゲーム固有の判断（どのEntityを管理Entityとして扱うか・接地状態・時間制御モード）は
	// AnimationPlaybackHooks に登録された Provider から受け取り、ここでは値だけを処理する。
	class sys_ModelAnimator final : public ISystem
	{
	public:
		SystemPhaseMask GetPhaseMask() const override
		{
			return PhaseBit(SystemPhase::Update) | PhaseBit(SystemPhase::PostUpdate) | PhaseBit(SystemPhase::EditorPreview);
		}

		bool RunsDuringTimeRewind() const override { return true; }

		void Update(World& world, float dt) override
		{
			const bool useUnscaledDt = AnimationPlaybackHooks::UseUnscaledDtForControlled(world);
			const float controlledDt = ResolveControlledRuntimeDt(dt, useUnscaledDt);

			cmp_DeformableModelRenderer::UpdateGlobalWind(dt);

			m_pendingModelUpdates.clear();
			world.ViewAll<cmp_DeformableModelRenderer>([this, &world, dt, controlledDt, useUnscaledDt](Entity e, cmp_DeformableModelRenderer& mr)
				{
					AnimationPlaybackHooks::EntityPlayback playback{};
					const bool isControlled = AnimationPlaybackHooks::QueryEntity(world, e, playback) && playback.controlled;
					const float entityDt = useUnscaledDt && isControlled ? controlledDt : dt;
					const bool entityUpdateAllowed = world.ShouldRunEntity(e, SystemPhase::Update);
					if (!entityUpdateAllowed && !mr.ShouldAdvanceRuntimeDeformWhenStopped())
					{
						return;
					}

					// 実行中はDraw内で分割メッシュを作らない。
					// 初回・設定変更分はUpdate側で一度だけ処理し、描画スレッドの停止を避ける。
					if (entityUpdateAllowed)
					{
						mr.EnsureSplitMeshCurrentForRuntime();
					}
					mr.UpdateDeform(entityDt);
					if (entityUpdateAllowed)
					{
						QueueModelWorkUpdate(m_pendingModelUpdates, mr.model, entityDt);
					}
				});

			// 管理Entity（ゲーム側 Provider が指定）の見た目のY依存処理は、移動/重力の後の PostUpdate まで遅らせる。
			// ModelWork 自体はここで進める。
			UpdateModelRendererPreview(world, dt, controlledDt, true, true, m_pendingModelUpdates);

			// ボーン評価（ModelWork::Update）はモデルごとに独立しているので、まとめてジョブスレッドで回す。
			FlushModelWorkUpdates(m_pendingModelUpdates);
		}

		void PostUpdate(World& world, float dt) override
		{
			const bool useUnscaledDt = AnimationPlaybackHooks::UseUnscaledDtForControlled(world);
			const float controlledDt = ResolveControlledRuntimeDt(dt, useUnscaledDt);
			UpdateControlledVisualAfterMovement(world, controlledDt);
		}

		void EditorPreview(World& world, float dt) override
		{
			cmp_DeformableModelRenderer::UpdateGlobalWind(dt);

			// Edit中はゲームロジック/物理を進めない。
			// ただしModelRendererの「Play Motion」「Cue再生」テストと、
			// DeformableModelRendererの風・波デバッグプレビューだけは見た目確認として進める。
			m_pendingModelUpdates.clear();
			world.View<cmp_DeformableModelRenderer>([this, dt](Entity, cmp_DeformableModelRenderer& mr)
				{
					mr.UpdateEditorDebugPreview(dt);
					if (mr.debugPreviewPlaying)
					{
						const float previewDt = (std::max)(0.0f, dt) * std::clamp(mr.debugPreviewSpeed, 0.0f, 16.0f);
						QueueModelWorkUpdate(m_pendingModelUpdates, mr.model, previewDt);
					}
				});

			UpdateModelRendererPreview(world, dt, dt, false, false, m_pendingModelUpdates);
			FlushModelWorkUpdates(m_pendingModelUpdates);
		}

	private:
		// 後でまとめて評価する ModelWork::Update。ECS の View 中は並列化せず、ここへ積むだけにする。
		struct PendingModelWorkUpdate
		{
			ModelWork* work = nullptr;
			float dt = 0.0f;
		};

		template<class TModelHandle>
		static void QueueModelWorkUpdate(std::vector<PendingModelWorkUpdate>& pending, TModelHandle& handle, float dt)
		{
			std::visit([&pending, dt](auto&& m)
				{
					using T = std::decay_t<decltype(m)>;
					if constexpr (std::is_same_v<T, std::shared_ptr<ModelWork>>)
					{
						if (m) pending.push_back({ m.get(), dt });
					}
				}, handle);
		}

		// 積んだ ModelWork::Update をジョブスレッドで並列実行する。
		// ModelWork::Update は共有の ModelData を読むだけで、書き込むのは自インスタンスの姿勢だけなので
		// 別インスタンス同士は並列に回せる。同じ ModelWork を複数 Entity が共有している場合は、
		// 同じジョブ内で積んだ順に更新して、逐次版と同じ結果（dt が順に進む）にする。
		static void FlushModelWorkUpdates(std::vector<PendingModelWorkUpdate>& pending)
		{
			if (pending.empty()) return;

			std::stable_sort(pending.begin(), pending.end(),
				[](const PendingModelWorkUpdate& a, const PendingModelWorkUpdate& b) { return a.work < b.work; });

			// 同じ ModelWork の連続区間の先頭位置。末尾に番兵として size を入れる。
			std::vector<uint32_t> groupStarts;
			groupStarts.reserve(pending.size() + 1);
			for (uint32_t i = 0; i < static_cast<uint32_t>(pending.size()); ++i)
			{
				if (i == 0 || pending[i].work != pending[i - 1].work)
					groupStarts.push_back(i);
			}
			const uint32_t groupCount = static_cast<uint32_t>(groupStarts.size());
			groupStarts.push_back(static_cast<uint32_t>(pending.size()));

			JobSystem::Instance().ParallelFor(groupCount, 1, [&](uint32_t beginGroup, uint32_t endGroup)
				{
					for (uint32_t g = beginGroup; g < endGroup; ++g)
					{
						for (uint32_t i = groupStarts[g]; i < groupStarts[g + 1]; ++i)
						{
							pending[i].work->Update(pending[i].dt);
						}
					}
				});
			pending.clear();
		}

		std::vector<PendingModelWorkUpdate> m_pendingModelUpdates;

		static float ResolveControlledRuntimeDt(float fallbackDt, bool useUnscaledDt)
		{
			float rawDt = static_cast<float>(FpsCounter::Instance().GetRawDeltaSeconds());
			if (!std::isfinite(rawDt) || rawDt <= 0.0f) rawDt = fallbackDt;
			rawDt = std::clamp(rawDt, 0.0f, 0.10f);
			if (useUnscaledDt) return rawDt;
			return std::clamp(GamePauseState::ScaleGameplayDelta(rawDt), 0.0f, 0.10f);
		}

		static void UpdateControlledVisualAfterMovement(World& world, float controlledDt)
		{
			world.View<cmp_ModelRenderer>([&world, controlledDt](Entity e, cmp_ModelRenderer& mr)
				{
					if (world.Has<cmp_DeformableModelRenderer>(e)) return;

					AnimationPlaybackHooks::EntityPlayback playback{};
					if (!AnimationPlaybackHooks::QueryEntity(world, e, playback) || !playback.controlled) return;

					if (playback.holdAmbientMotion)
					{
						// 揺れの位相を止める。見た目が物理的な落下へ上下の速度を足さないようにする。
						mr.FreezeAmbientVisualForHeldPose(controlledDt);
					}
					else
					{
						mr.UpdateAmbientVisualGroundBlend(1.0f, controlledDt);
						mr.UpdateAmbientVisualTime(controlledDt);
					}

					if (world.ShouldRunEntity(e, SystemPhase::Update))
					{
						DirectX::XMFLOAT3 worldPosition{};
						if (TryGetFreshWorldPosition(world, e, worldPosition))
						{
							mr.UpdateAutoMotionFromWorldPosition(worldPosition, controlledDt);
						}
					}
				});
		}

		static Math::Matrix BuildFreshWorldMatrix(World& world, Entity entity, int depth = 0)
		{
			const auto* transform = world.Get<TransformComponent>(entity);
			if (!transform) return Math::Matrix::Identity;

			const Math::Matrix local = transform->transform.GetLocalMatrixSM();
			if (depth >= 64) return local;

			const bool validParent =
				transform->hasParent &&
				transform->parent.IsValid() &&
				transform->parent != entity &&
				world.IsAlive(transform->parent) &&
				world.Has<TransformComponent>(transform->parent);
			if (!validParent) return local;

			return local * BuildFreshWorldMatrix(world, transform->parent, depth + 1);
		}

		static bool TryGetFreshWorldPosition(World& world, Entity entity, DirectX::XMFLOAT3& outPosition)
		{
			if (!world.Has<TransformComponent>(entity)) return false;
			const Math::Matrix worldMatrix = BuildFreshWorldMatrix(world, entity);
			outPosition = { worldMatrix._41, worldMatrix._42, worldMatrix._43 };
			return std::isfinite(outPosition.x) && std::isfinite(outPosition.y) && std::isfinite(outPosition.z);
		}

		static void UpdateModelRendererPreview(
			World& world,
			float dt,
			float controlledDt,
			bool updateAutoMotion,
			bool deferControlledVisuals,
			std::vector<PendingModelWorkUpdate>& pendingModelUpdates)
		{
			world.View<cmp_ModelRenderer>([&world, &pendingModelUpdates, dt, controlledDt, updateAutoMotion, deferControlledVisuals](Entity e, cmp_ModelRenderer& mr)
				{
					if (world.Has<cmp_DeformableModelRenderer>(e)) return;

					AnimationPlaybackHooks::EntityPlayback playback{};
					const bool isControlled = AnimationPlaybackHooks::QueryEntity(world, e, playback) && playback.controlled;
					const bool holdAmbientMotion = isControlled && playback.holdAmbientMotion;
					const bool holdAnimation = isControlled && playback.holdAnimation;
					const float entityDt = isControlled ? controlledDt : dt;
					mr.UpdateMotionCues(entityDt);

					// 管理Entityの見た目のY依存処理は、移動処理が接地状態を確定した後の PostUpdate で評価する。
					if (!(deferControlledVisuals && isControlled))
					{
						if (holdAmbientMotion)
						{
							mr.FreezeAmbientVisualForHeldPose(entityDt);
						}
						else
						{
							mr.UpdateAmbientVisualGroundBlend(1.0f, entityDt);
							mr.UpdateAmbientVisualTime(entityDt);
						}

						if (updateAutoMotion && world.ShouldRunEntity(e, SystemPhase::Update))
						{
							DirectX::XMFLOAT3 worldPosition{};
							if (TryGetFreshWorldPosition(world, e, worldPosition))
							{
								mr.UpdateAutoMotionFromWorldPosition(worldPosition, entityDt);
							}
						}
					}

					// クリップに含まれるルート/骨のYが物理移動に混ざらないよう、保持中は dt=0 で評価する。
					// どのモーション中は保持しないか（演出モーション等）はゲーム側 Provider が決める。
					if (holdAnimation)
					{
						QueueModelWorkUpdate(pendingModelUpdates, mr.model, 0.0f);
					}
					else
					{
						QueueModelWorkUpdate(pendingModelUpdates, mr.model, entityDt);
					}
				});
		}

	};
}
namespace ECS { using ModelAnimatorSystemDX12 = sys_ModelAnimator; }
