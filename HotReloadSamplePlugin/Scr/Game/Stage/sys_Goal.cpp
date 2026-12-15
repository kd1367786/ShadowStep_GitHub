#include "Pch.h"
#include "sys_Goal.h"
#include "Framework/Core/ExceptionDiagnostics.h"

#include "Framework/Debug/CpuScopeProfiler.h"
#include <cstdlib>

#include "Framework/Core/Logger.h"
#include "Framework/Runtime/GamePauseState.h"

#include "Scr/Game/Stage/cmp_Goal.h"
#include "Scr/Game/Player/cmp_Player.h"
#include "Scr/Common/Physics/cmp_Collider.h"
#include "Scr/Common/Render/Light/cmp_Light.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Physics/sys_PhysicsCollider.h"
#include "Framework/Platform/Win32AppWindow.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Scr/Game/Stage/StageProgressContext.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"

namespace
{
	void ConfigurePlayerGoalSensorColliderForGoalSystem(ECS::cmp_Collider& collider, const cmp_Player& player)
	{
		collider.enabled = true;
		collider.bodyMode = ECS::ColliderBodyMode::Trigger;
		collider.isTrigger = true;
		// Player側に自動で作るSensorもRay Groupへ置き、
		// Playerの移動・壁判定・押し出し対象にならないようにする。
		collider.group = Physics::CollisionGroup::Ray;
		collider.mask = Physics::CollisionGroup::All;
		collider.typeMask = static_cast<uint32_t>(Physics::CollisionType::Player);
		collider.shape = Physics::ShapeDesc::MakeCapsule(player.m_capsuleRadius, player.m_capsuleHeight);
		collider.uiShapeDraft = collider.shape;
		collider.uiShapeDraftValid = true;
		++collider.version;
	}

	void EnsurePlayerGoalSensors(ECS::World& world)
	{
		std::vector<ECS::Entity> playersWithoutCollider;
		playersWithoutCollider.reserve(8);

		world.View<cmp_Player>(
			[&](ECS::Entity entity, cmp_Player& player)
			{
				(void)player;
				if (!world.Has<ECS::cmp_Collider>(entity))
				{
					playersWithoutCollider.push_back(entity);
				}
			});

		for (ECS::Entity entity : playersWithoutCollider)
		{
			if (!world.IsAlive(entity)) continue;

			if (!world.Has<ECS::TransformComponent>(entity))
			{
				world.Emplace<ECS::TransformComponent>(entity);
			}

			cmp_Player* player = world.Get<cmp_Player>(entity);
			if (!player) continue;

			if (auto* collider = world.Emplace<ECS::cmp_Collider>(entity))
			{
				ConfigurePlayerGoalSensorColliderForGoalSystem(*collider, *player);
			}
		}
	}

	// 古いステージの Goal Collider は「原点に置いた 0.75 の箱」のままで、細長い棺桶の一部しか覆っていなかった。
	// モデルがあるゴールは、モデルの頂点から作る凸包（＝見た目の形そのもの）へ置き換える。
	bool IsLegacyDefaultGoalBox(const Physics::ShapeDesc& shape)
	{
		return shape.type == Physics::ShapeType::Box &&
			std::fabs(shape.halfExtents.x - 0.75f) < 1.0e-3f &&
			std::fabs(shape.halfExtents.y - 0.75f) < 1.0e-3f &&
			std::fabs(shape.halfExtents.z - 0.75f) < 1.0e-3f;
	}

	void EnsureGoalColliderQueryOnly(ECS::cmp_Collider& collider, bool hasModel)
	{
		bool changed = false;
		if (hasModel && IsLegacyDefaultGoalBox(collider.shape))
		{
			collider.shape.type = Physics::ShapeType::ConvexHull;
			collider.uiShapeDraft = collider.shape;
			collider.uiShapeDraftValid = true;
			changed = true;
		}
		else if (!hasModel && collider.shape.type == Physics::ShapeType::ConvexHull)
		{
			// モデルの無いゴールでは凸包を作れない。元の箱へ戻す。
			collider.shape.type = Physics::ShapeType::Box;
			changed = true;
		}
		if (collider.bodyMode != ECS::ColliderBodyMode::Trigger)
		{
			collider.bodyMode = ECS::ColliderBodyMode::Trigger;
			changed = true;
		}
		if (!collider.isTrigger)
		{
			collider.isTrigger = true;
			changed = true;
		}
		if (collider.group != Physics::CollisionGroup::Ray)
		{
			collider.group = Physics::CollisionGroup::Ray;
			changed = true;
		}
		if (collider.mask != Physics::CollisionGroup::All)
		{
			collider.mask = Physics::CollisionGroup::All;
			changed = true;
		}
		if (changed)
		{
			++collider.version;
		}
	}

	void ClearGoalRuntime(cmp_Goal& goal)
	{
		goal.m_touchingPlayer = false;
		goal.m_touchedThisFrame = false;
		goal.m_touchingPlayerCount = 0;
		goal.m_lastTouchedPlayer = {};
	}

	void SyncGoalHighlightLight(ECS::World& world, ECS::Entity goalEntity, const cmp_Goal& goal)
	{
		auto* light = world.Get<ECS::cmp_Light>(goalEntity);
		if (!light) return;

		// Goalと同じEntityに付けたPoint Lightは、Goalの表示状態と同期する。
		// Boss戦などでGoalを隠している間に光だけ先に見えてしまうのを防ぐ。
		bool shouldBeVisible = goal.m_enabled;
		if (const auto* renderer = world.Get<ECS::cmp_ModelRenderer>(goalEntity))
		{
			shouldBeVisible = shouldBeVisible && renderer->enabled;
		}

		light->enabled = shouldBeVisible;
	}

	// 見た目どおりの当たり判定: Goal のモデル（棺桶）の箱に、プレイヤーのカプセルが触れたか。
	// 保存済みの Goal Collider は原点に置いた小さな箱のままで、細長い棺桶の端や横に触れても反応しなかった。
	// モデルの境界（回転・拡縮込み）を使うので、ステージごとに Collider を手直しする必要がない。
	// 物理の凸包（見た目の形）で取りこぼした時の保険。箱は角の分だけ凸包より大きいので、余白は小さくする。
	constexpr float kGoalTouchMargin = 0.05f; // 表面からこれだけ手前で触れたことにする（m）

	bool PlayerTouchesGoalModel(ECS::World& world, ECS::Entity goalEntity, ECS::Entity playerEntity, const cmp_Player& player)
	{
		const auto* goalTr = world.Get<ECS::TransformComponent>(goalEntity);
		const auto* renderer = world.Get<ECS::cmp_ModelRenderer>(goalEntity);
		const auto* playerTr = world.Get<ECS::TransformComponent>(playerEntity);
		if (!goalTr || !renderer || !renderer->enabled || !playerTr) return false;
		const auto data = renderer->GetModelDataShared();
		if (!data || !data->HasBounds()) return false;

		const Math::Matrix& goalWorld = goalTr->world;
		const float axisScale[3] = {
			Math::Vector3(goalWorld._11, goalWorld._12, goalWorld._13).Length(),
			Math::Vector3(goalWorld._21, goalWorld._22, goalWorld._23).Length(),
			Math::Vector3(goalWorld._31, goalWorld._32, goalWorld._33).Length() };
		if (axisScale[0] < 1.0e-5f || axisScale[1] < 1.0e-5f || axisScale[2] < 1.0e-5f) return false;
		const Math::Matrix toLocal = goalWorld.Invert();

		const DirectX::XMFLOAT3 c = data->GetBoundsCenter();
		const DirectX::XMFLOAT3 h = data->GetBoundsExtents();
		const float center[3] = { c.x, c.y, c.z };
		const float half[3] = { h.x, h.y, h.z };

		// カプセルの芯（両端の球の中心を結ぶ線分）を数点に分けて、半径ぶん膨らませた箱と比べる。
		const float radius = (std::max)(player.m_capsuleRadius, 0.05f);
		const float cylinder = (std::max)(player.m_capsuleHeight, 0.0f);
		const Math::Vector3 origin = playerTr->world.Translation();
		const float bottomY = player.m_useFootPositionAsOrigin ? radius : -0.5f * cylinder;
		const float reach = radius + kGoalTouchMargin;
		constexpr int kSamples = 5;
		for (int i = 0; i < kSamples; ++i)
		{
			const float k = static_cast<float>(i) / static_cast<float>(kSamples - 1);
			const Math::Vector3 p = origin + Math::Vector3(0.0f, bottomY + cylinder * k, 0.0f);
			const Math::Vector3 local = Math::Vector3::Transform(p, toLocal);
			const float v[3] = { local.x, local.y, local.z };
			bool inside = true;
			for (int a = 0; a < 3 && inside; ++a)
			{
				inside = std::fabs(v[a] - center[a]) <= half[a] + reach / axisScale[a];
			}
			if (inside) return true;
		}
		return false;
	}

	Math::Matrix BuildFreshWorldMatrix(ECS::World& world, ECS::Entity entity, int depth = 0)
	{
		const auto* transform = world.Get<ECS::TransformComponent>(entity);
		if (!transform)
		{
			return Math::Matrix::Identity;
		}

		const Math::Matrix local = transform->transform.GetLocalMatrixSM();
		const bool hasValidParent =
			depth < 64 &&
			transform->hasParent &&
			transform->parent.IsValid() &&
			transform->parent != entity &&
			world.IsAlive(transform->parent) &&
			world.Has<ECS::TransformComponent>(transform->parent);

		if (!hasValidParent)
		{
			return local;
		}
		return local * BuildFreshWorldMatrix(world, transform->parent, depth + 1);
	}

	Math::Vector3 LocalPositionFromWorld(
		ECS::World& world,
		const ECS::TransformComponent& transform,
		const Math::Vector3& worldPosition)
	{
		if (!transform.hasParent ||
			!transform.parent.IsValid() ||
			!world.IsAlive(transform.parent) ||
			!world.Has<ECS::TransformComponent>(transform.parent))
		{
			return worldPosition;
		}

		Math::Matrix inverseParent = BuildFreshWorldMatrix(world, transform.parent).Invert();
		return Math::Vector3::Transform(worldPosition, inverseParent);
	}

	void MarkTransformDirty(ECS::TransformComponent& transform)
	{
		transform.transform.matrixMode = false;
		transform.transform.MarkDirty();
		transform.dirty = true;
		transform.hasPrevWorld = false;
		transform.prevWorld = Math::Matrix::Identity;
	}

	bool IsDebugGoalKeyPressed()
	{
		// GetAsyncKeyStateベースのKEYは非アクティブ中も入力を拾えるため、
		// Play中かつゲームウィンドウが前面にある場合だけPキーを有効にする。
		try
		{
			if (!EditorRuntimeState::IsPlayMode())
			{
				return false;
			}

			const HWND gameWindow = Win32AppWindow::GetMainWindow();
			if (gameWindow && ::GetForegroundWindow() != gameWindow)
			{
				return false;
			}
		}
		catch (...)
		{
			// Editor状態を確認できない場合は、保存データを誤変更しないよう無効化する。
			return false;
		}

		// ImGuiのテキスト入力中に文字としてPを入力した場合は発動させない。
		if (ImGui::GetCurrentContext() && ImGui::GetIO().WantTextInput)
		{
			return false;
		}

		return KEY.ButtonOne('P');
	}

	// 自動テスト用: 環境変数 PROJECT1_AUTO_GOAL=<秒> がある時だけ、Stage を Play してから指定秒後に
	// P キーと同じゴールワープを 1 回だけ行う（ゴール演出の確認・撮影用。通常起動では何もしない）。
	bool IsAutoGoalDue(float dt)
	{
		static const float s_autoGoalSeconds = []()
		{
			char buf[32]{};
			const DWORD len = ::GetEnvironmentVariableA("PROJECT1_AUTO_GOAL", buf, static_cast<DWORD>(sizeof(buf)));
			if (len == 0 || len >= sizeof(buf)) return -1.0f;
			return static_cast<float>(std::atof(buf));
		}();
		static float s_elapsed = 0.0f;
		static bool s_fired = false;
		if (s_autoGoalSeconds <= 0.0f || s_fired) return false;
		static float s_diagTimer = 0.0f;
		s_diagTimer += (std::max)(0.0f, dt);
		const bool isStage = StageProgress::ResolveCurrent().IsStage();
		bool playMode = false;
		try { playMode = EditorRuntimeState::IsPlayMode(); }
		catch (...)
		{
			static std::atomic_flag s_exceptionReported = ATOMIC_FLAG_INIT;
			Debug::LogCaughtExceptionOnceNoThrow(s_exceptionReported, "sys_Goal", "エディタ実行状態の取得");
		}
		if (!isStage || !playMode)
		{
			if (s_diagTimer > 3.0f)
			{
				s_diagTimer = 0.0f;
				Debug::Logger::Instance().Info("DebugGameplay", "PROJECT1_AUTO_GOAL waiting: stage=%d play=%d", isStage ? 1 : 0, playMode ? 1 : 0);
			}
			return false;
		}
		s_elapsed += (std::max)(0.0f, dt);
		if (s_elapsed < s_autoGoalSeconds) return false;
		s_fired = true;
		Debug::Logger::Instance().Info("DebugGameplay", "PROJECT1_AUTO_GOAL: warping to goal after %.2f s of play.", s_elapsed);
		// 撮影スクリプトが発火の瞬間を知るための目印。
		FILE* marker = nullptr;
		if (fopen_s(&marker, "AssetCache/auto_goal_fired.txt", "w") == 0 && marker)
		{
			std::fputs("fired\n", marker);
			std::fclose(marker);
		}
		return true;
	}

	void TriggerDebugGoal(ECS::World& world, float dt)
	{
		if (!IsDebugGoalKeyPressed() && !IsAutoGoalDue(dt))
		{
			return;
		}

		// Pキーは単にGoalフラグを立てるのではなく、実際のGoal EntityへPlayerを移動する。
		// 親子Transformを含むWorld座標を解決し、物理Ownerも同じフレームで同期する。
		ECS::Entity goalEntity{};
		Math::Vector3 goalWorldPosition = Math::Vector3::Zero;
		world.View<cmp_Goal, ECS::TransformComponent>(
			[&](ECS::Entity entity, cmp_Goal& goal, ECS::TransformComponent&)
			{
				if (goalEntity.IsValid() || !goal.m_enabled)
				{
					return;
				}

				const Math::Matrix goalWorld = BuildFreshWorldMatrix(world, entity);
				goalWorldPosition = { goalWorld._41, goalWorld._42, goalWorld._43 };
				goalEntity = entity;
			});

		if (!goalEntity.IsValid())
		{
			Debug::Logger::Instance().Warn(
				"DebugGameplay",
				"P Goal Warp skipped: enabled cmp_Goal with TransformComponent was not found.");
			return;
		}

		int warpedPlayerCount = 0;
		world.View<cmp_Player, ECS::TransformComponent>(
			[&](ECS::Entity playerEntity, cmp_Player& player, ECS::TransformComponent& transform)
			{
				transform.transform.position = LocalPositionFromWorld(world, transform, goalWorldPosition);
				MarkTransformDirty(transform);
				transform.world = BuildFreshWorldMatrix(world, playerEntity);

				player.m_verticalVelocity = 0.0f;
				player.m_grounded = false;
				player.m_gameOver = false;
				player.m_disappearanceGauge = 0.0f;
				// sys_Playerが次のUpdateで通常のGameClear処理を通す。
				player.m_goal = true;
				++warpedPlayerCount;
			});

		if (warpedPlayerCount <= 0)
		{
			Debug::Logger::Instance().Warn(
				"DebugGameplay",
				"P Goal Warp skipped: cmp_Player with TransformComponent was not found.");
			return;
		}

		Physics::PhysicsWorld::Instance().SynchronizeOwnerTransforms(false);
		Debug::Logger::Instance().Info(
			"DebugGameplay",
			"P Goal Warp: %d player(s) -> Goal %u:%u at %.3f / %.3f / %.3f.",
			warpedPlayerCount,
			goalEntity.index,
			goalEntity.generation,
			goalWorldPosition.x,
			goalWorldPosition.y,
			goalWorldPosition.z);
	}

	int QueueCurrentStageClear(ECS::World& world)
	{
		const StageProgress::Context context = StageProgress::ResolveCurrent();
		if (!context.IsStage()) return 0;

		int affected = 0;
		world.View<cmp_Player>(
			[&](ECS::Entity, cmp_Player& player)
			{
				if (player.m_goal) return;
				player.m_gameOver = false;
				player.m_disappearanceGauge = 0.0f;
				player.m_goal = true;
				++affected;
			});

		if (affected > 0)
		{
			Debug::Logger::Instance().Info(
				"DebugGameplay",
				"Stage Clear queued through normal flow: World%d Stage%d (%d player).",
				context.worldIndex,
				context.stageIndex,
				affected);
		}
		return affected;
	}

	void DrawStageProgressDebugPanel(ECS::World& world)
	{
		if (!ImGui::GetCurrentContext()) return;
		try
		{
			if (!EditorRuntimeState::IsEditorUiFrameVisible()) return;
		}
		catch (...)
		{
			return;
		}

		// 新しいImGuiウィンドウは作らず、既存のGameplay Debug Keysへ追記する。
		// ImGuiは同名Beginを複数回呼ぶと同一ウィンドウへappendされるため、
		// 他のシステムが同じウィンドウへ書き足しても1つにまとまる。
		if (!ImGui::Begin("ゲームプレイ・デバッグキー###Gameplay Debug Keys"))
		{
			ImGui::End();
			return;
		}

		if (!ImGui::CollapsingHeader("ステージ進行度 / クリア###Stage Progress / Clear", ImGuiTreeNodeFlags_DefaultOpen))
		{
			ImGui::End();
			return;
		}

		const StageProgress::Context context = StageProgress::ResolveCurrent();
		if (!context.HasWorld())
		{
			ImGui::TextDisabled("現在のシーンはWorld/Stageシーンではありません。");
			ImGui::TextDisabled("想定形式: scn_Stage<World>-<ステージ>.json or scn_World<World>.json");
			ImGui::End();
			return;
		}

		ImGui::Text("ワールド: %d", context.worldIndex);
		if (context.IsStage()) ImGui::Text("現在のステージ: %d", context.stageIndex);
		ImGui::TextDisabled("進捗CSV: %s", StageProgress::ProgressCsvPath(context.worldIndex).c_str());
		ImGui::TextDisabled("戻り先シーン: %s", StageProgress::StageSelectSceneKey(context.worldIndex).c_str());
		ImGui::TextDisabled("戻り先JSON : %s", StageProgress::StageSelectJsonPath(context.worldIndex).c_str());

		if (!context.IsStage()) ImGui::BeginDisabled();
		if (ImGui::Button("現在のステージをクリア###Clear Current Stage"))
		{
			QueueCurrentStageClear(world);
		}
		if (!context.IsStage()) ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::TextDisabled("通常のゴール・クリア処理");

		ImGui::Separator();
		int stageCount = StageProgress::DetectStageCount(context.worldIndex);
		if (stageCount <= 0 && context.stageIndex > 0) stageCount = context.stageIndex;
		stageCount = std::clamp(stageCount, 0, 32);

		if (stageCount <= 0)
		{
			ImGui::TextDisabled("このWorldのステージJSON／進捗行は見つかりません。");
			ImGui::End();
			return;
		}

		if (ImGui::BeginTable(
			"##GenericStageProgressTable",
			3,
			ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp))
		{
			ImGui::TableSetupColumn("ステージ###Stage");
			ImGui::TableSetupColumn("クリア###Clear");
			ImGui::TableSetupColumn("初回クリア未達成###First Clear Pending");
			ImGui::TableHeadersRow();

			for (int stage = 1; stage <= stageCount; ++stage)
			{
				StageProgress::State state = StageProgress::ReadState(context.worldIndex, stage);
				ImGui::PushID(stage);
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				ImGui::Text("ステージ%d-%d", context.worldIndex, stage);

				ImGui::TableSetColumnIndex(1);
				bool cleared = state.cleared;
				if (ImGui::Checkbox("##Clear", &cleared))
				{
					if (!StageProgress::SetCleared(context.worldIndex, stage, cleared))
						Debug::Logger::Instance().Warn("DebugGameplay", "Failed to update stage clear state.");
					state = StageProgress::ReadState(context.worldIndex, stage);
				}

				ImGui::TableSetColumnIndex(2);
				bool pending = state.firstClearPending;
				if (ImGui::Checkbox("##FirstClear", &pending))
				{
					if (!StageProgress::SetFirstClearPending(context.worldIndex, stage, pending))
						Debug::Logger::Instance().Warn("DebugGameplay", "Failed to update first-clear pending state.");
				}
				ImGui::PopID();
			}
			ImGui::EndTable();
		}

		if (ImGui::Button("ワールド Progressをリセット###Reset World Progress"))
		{
			for (int stage = 1; stage <= stageCount; ++stage)
				StageProgress::WriteState(context.worldIndex, stage, false, false);
		}
		ImGui::SameLine();
		if (ImGui::Button("固定解除すべて (no reveal)###Unlock All (no reveal)"))
		{
			for (int stage = 1; stage <= stageCount; ++stage)
				StageProgress::WriteState(context.worldIndex, stage, true, false);
		}

		ImGui::TextWrapped(
			"World/Stage番号は現在のJSON名から自動取得します。World1・World2専用の分岐はありません。"
			"同じ命名規則ならWorld3以降もWorldN_Clear.csvを自動使用します。");
		ImGui::End();
	}

}





ECS::SystemPhaseMask ECS::sys_Goal::GetPhaseMask() const
{
	return ECS::PhaseBit(ECS::SystemPhase::PostUpdate)
		| ECS::PhaseBit(ECS::SystemPhase::ExportToEditor);
}

void ECS::sys_Goal::PostUpdate(ECS::World& world, float dt)
{
	// 時間操作の停止・巻き戻し中も動く（sys_Goal.h）。ただし Esc メニューの一時停止中はゴールにしない。
	if (GamePauseState::IsStopPaused()) return;

	TriggerDebugGoal(world, dt);

	bool shouldEnsurePlayerColliders = false;
	world.View<cmp_Goal>(
		[&](ECS::Entity goalEntity, cmp_Goal& goal)
		{
			SyncGoalHighlightLight(world, goalEntity, goal);

			if (goal.m_enabled && goal.m_autoCreatePlayerSensor)
			{
				shouldEnsurePlayerColliders = true;
			}
		});

	if (shouldEnsurePlayerColliders)
	{
		EnsurePlayerGoalSensors(world);
	}

	auto* physicsSystem = world.GetSystem<ECS::sys_PhysicsCollider>();
	if (!physicsSystem)
	{
		world.View<cmp_Goal>(
			[&](ECS::Entity, cmp_Goal& goal)
			{
				ClearGoalRuntime(goal);
			});
		return;
	}

	world.View<cmp_Goal>(
		[&](ECS::Entity goalEntity, cmp_Goal& goal)
		{
			ClearGoalRuntime(goal);

			if (!goal.m_enabled)
			{
				return;
			}

			auto* goalCollider = world.Get<ECS::cmp_Collider>(goalEntity);
			if (!goalCollider || !goalCollider->enabled)
			{
				return;
			}

			// 既に保存済みのGoal ColliderがTrigger Groupのままだと、
			// Player移動のCapsuleCastが壁として拾ってしまう。
			// Goalは重なり検出だけにするため、毎フレームRay Groupへ正規化する。
			const auto* goalRenderer = world.Get<ECS::cmp_ModelRenderer>(goalEntity);
			EnsureGoalColliderQueryOnly(*goalCollider, goalRenderer && goalRenderer->HasModel());

			const uint32_t targetTypeMask = (goal.m_targetTypeMask != 0u)
				? goal.m_targetTypeMask
				: static_cast<uint32_t>(Physics::CollisionType::All);

			auto markTouched = [&](ECS::Entity other, cmp_Player& player)
			{
				if (goal.m_lastTouchedPlayer == other && goal.m_touchedThisFrame) return; // 同じフレームに二重計上しない
				if (!player.m_goal && Debug::CpuScopeProfiler::IsEnabled()) Debug::CpuScopeProfiler::Record("Event/Goal touched", 1.0);
				player.m_goal = true;
				goal.m_touchingPlayer = true;
				goal.m_touchedThisFrame = true;
				goal.m_reached = true;
				goal.m_lastTouchedPlayer = other;
				++goal.m_touchingPlayerCount;
			};

			// 重なりの問い合わせ（凸包と周りのメッシュの接触計算）は重い。Player が近くにいる時だけ行う。
			// 棺が封印の箱や高台のメッシュに埋まっていると、毎フレーム数 ms かかっていた。
			const auto* goalTr = world.Get<ECS::TransformComponent>(goalEntity);
			bool playerNear = (goalTr == nullptr);
			if (goalTr)
			{
				const Math::Vector3 goalPos = goalTr->world.Translation();
				float reach = 4.0f;
				if (goalRenderer)
				{
					if (const auto data = goalRenderer->GetModelDataShared(); data && data->HasBounds())
					{
						const DirectX::XMFLOAT3 e = data->GetBoundsExtents();
						const float s = (std::max)({ Math::Vector3(goalTr->world._11, goalTr->world._12, goalTr->world._13).Length(),
							Math::Vector3(goalTr->world._21, goalTr->world._22, goalTr->world._23).Length(),
							Math::Vector3(goalTr->world._31, goalTr->world._32, goalTr->world._33).Length() });
						reach += Math::Vector3(e.x, e.y, e.z).Length() * s;
					}
				}
				world.View<cmp_Player>([&](ECS::Entity other, cmp_Player&)
					{
						if (const auto* tr = world.Get<ECS::TransformComponent>(other))
							if (Math::Vector3::DistanceSquared(tr->world.Translation(), goalPos) <= reach * reach) playerNear = true;
					});
			}
			if (!playerNear) return;

			const std::vector<ECS::Entity> overlaps = physicsSystem->GetOverlappingEntities(goalEntity, targetTypeMask);
			for (ECS::Entity other : overlaps)
			{
				if (cmp_Player* player = world.Get<cmp_Player>(other))
				{
					markTouched(other, *player);
				}
			}

			// 物理の Trigger に加えて、見た目（モデルの箱）に触れた時もゴールにする。
			world.View<cmp_Player>(
				[&](ECS::Entity other, cmp_Player& player)
				{
					if (player.m_goal || player.m_gameOver) return;
					if (PlayerTouchesGoalModel(world, goalEntity, other, player))
					{
						markTouched(other, player);
					}
				});
		});
}

void ECS::sys_Goal::ExportToEditor(ECS::World& world)
{
	DrawStageProgressDebugPanel(world);
}

namespace HRGen_sys_Goal
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_Goal);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<sys_Goal>();
	}

	static void Cmd_Rebuild(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		if (host.RebuildScenePipelines) host.RebuildScenePipelines(scene);
		if (host.Log)
		{
			const std::string message = HotReload::MakeCommandLabel(kTypeKey, ": rebuild requested");
			host.Log(message.c_str());
		}
	}
}

void Register_sys_Goal(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_Goal, 220, &HRGen_sys_Goal::InstallFeature);
	}


	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_Goal, &HRGen_sys_Goal::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_Goal::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_Goal::kTypeKey);
		host.Log(message.c_str());
	}
}
