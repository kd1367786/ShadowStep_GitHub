#include "Pch.h"
#include "Scr/Game/Gimmick/sys_MovingWall.h"
#include "Scr/Game/Shared/GameUpdateLimits.h"

#include "ImGuizmo.h"

#include "Scr/Game/Gimmick/cmp_ChainLock.h"
#include "Scr/Common/Physics/cmp_Collider.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Move/EntityTransformUtility.h"
#include "Scr/Game/Gimmick/MoverOffsetUtility.h"
#include "Scr/Game/Gimmick/MoverRiderUtility.h"
#include "Scr/Common/Physics/sys_PhysicsCollider.h"
#include "Framework/Runtime/EditorBridge.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/NodeGraph/NodeGraphSignalRegistry.h"

// 動く壁が動き出した・止まった（往復の折り返しで待つ時・開始待ちの後・終点で止まった時）。
// 受信ノードから Audio.PlayCue / Effect.PlayCue / Particle.* をつなぐと、音・エフェクトをノードで出せる。
// エフェクトのノードをつなぐと、コードの土煙（sys_GimmickFx）は出さなくなる。
NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(MovingWallStarted, cmp_MovingWall, "MovingWall.Started", "動く壁が動き出した", "Moving Wall",
	"待っていた壁が動き出した瞬間に発火します。")
NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(MovingWallStopped, cmp_MovingWall, "MovingWall.Stopped", "動く壁が止まった", "Moving Wall",
	"動いていた壁が止まった瞬間（折り返しで待つ時・終点に着いた時）に発火します。")

void BenchNoteMoverStart(ECS::World& world, ECS::Entity entity);
void BenchNoteMoverArrival(ECS::World& world, ECS::Entity entity, const DirectX::XMFLOAT3& offset, const char* kind);

namespace
{
	// 1フレームで進める上限。ウィンドウドラッグやブレークポイント復帰の
	// 大きなdtで、壁がPlayerをすり抜けて反対側へ飛ぶのを防ぐ。

	bool ShouldRunGameSimulationSafe()
	{
		try
		{
			return EditorRuntimeState::ShouldRunGameSimulation();
		}
		catch (...)
		{
			// 判定できない時にTransformを書き換えると配置データを壊すため、
			// 安全側でEdit中として扱う。
			return false;
		}
	}

	// Move Offset（ワールドでの移動量）を、ローカル位置へ足す量へ直す（MoverOffsetUtility.h）。
	// 親の回転・拡縮を打ち消すので Inspector の数字どおりに動く。
	// 「自分の回転で方向を決める」は world 行列の向きで回す（TRSの回転値は行列モードで古いことがある）。
	DirectX::XMFLOAT3 ResolveMoveOffset(ECS::World& world, const cmp_MovingWall& wall, const ECS::TransformComponent& transform)
	{
		return MoverOffsetUtility::OffsetToLocal(world, transform, wall.m_moveOffset, wall.m_offsetUsesRotation);
	}

	// 親のworld行列。親が無ければ単位行列。
	// ローカル(Move Offsetが乗る空間)とワールド(Gizmoが動く空間)を往復するために使う。
	Math::Matrix ResolveParentWorld(ECS::World& world, const ECS::TransformComponent& transform)
	{
		if (transform.hasParent && transform.parent.IsValid() && world.IsAlive(transform.parent))
		{
			return ECS::EntityTransformUtility::BuildFreshWorld(world, transform.parent);
		}
		return Math::Matrix::Identity;
	}

	DirectX::XMFLOAT3 TransformPoint(const DirectX::XMFLOAT3& point, const Math::Matrix& matrix)
	{
		const DirectX::XMVECTOR v = DirectX::XMVector3Transform(
			DirectX::XMVectorSet(point.x, point.y, point.z, 1.0f),
			static_cast<DirectX::XMMATRIX>(matrix));
		DirectX::XMFLOAT3 out{};
		DirectX::XMStoreFloat3(&out, v);
		return out;
	}

	void ApplyLocalPosition(ECS::World& world, ECS::Entity entity, ECS::TransformComponent& transform,
		const DirectX::XMFLOAT3& localPosition)
	{
		// Kinematic Bodyの同期はworld行列を見るので、位置を書いた後にworldも作り直す。
		//
		// 行列モードを崩さずに平行移動だけ差し替える。TRSモードへ戻すと、
		// 回して置いた床や天井の姿勢がDecomposeで戻せずに傾く。
		transform.transform.SetLocalPositionPreservingMatrix(
			Math::Vector3(localPosition.x, localPosition.y, localPosition.z));
		transform.world = ECS::EntityTransformUtility::BuildFreshWorld(world, entity);
		transform.dirty = true;
	}

	// ---- ここから下は Editor 専用の編集補助 ----

	void CopyMatrixToFloatArray(const Math::Matrix& matrix, float out[16])
	{
		out[0] = matrix._11;  out[1] = matrix._12;  out[2] = matrix._13;  out[3] = matrix._14;
		out[4] = matrix._21;  out[5] = matrix._22;  out[6] = matrix._23;  out[7] = matrix._24;
		out[8] = matrix._31;  out[9] = matrix._32;  out[10] = matrix._33; out[11] = matrix._34;
		out[12] = matrix._41; out[13] = matrix._42; out[14] = matrix._43; out[15] = matrix._44;
	}

	bool ProjectWorldPoint(const EditorRuntimeState::GameViewport& viewport,
		const DirectX::XMFLOAT3& worldPoint, ImVec2& outScreen)
	{
		const Camera* camera = Camera::GetActiveCamera();
		if (!camera || !viewport.valid) return false;

		const DirectX::XMMATRIX view = static_cast<DirectX::XMMATRIX>(camera->GetCameraViewMatrix());
		const DirectX::XMMATRIX projection = static_cast<DirectX::XMMATRIX>(camera->GetProjMatrix());
		const DirectX::XMVECTOR projected = DirectX::XMVector3Project(
			DirectX::XMLoadFloat3(&worldPoint), viewport.x, viewport.y, viewport.width, viewport.height,
			0.0f, 1.0f, projection, view, DirectX::XMMatrixIdentity());

		DirectX::XMFLOAT3 screen{};
		DirectX::XMStoreFloat3(&screen, projected);
		if (!std::isfinite(screen.x) || !std::isfinite(screen.y) || !std::isfinite(screen.z) ||
			screen.z < 0.0f || screen.z > 1.0f)
		{
			return false;
		}
		outScreen = { screen.x, screen.y };
		return true;
	}

	BaseScene* CurrentSceneForWorld(ECS::World& world)
	{
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene || &scene->GetECS() != &world) return nullptr;
		return scene;
	}

	Json CaptureSnapshot(ECS::World& world, ECS::Entity entity)
	{
		BaseScene* scene = CurrentSceneForWorld(world);
		return scene ? scene->CaptureEditorECSObjectSnapshot(entity) : Json{};
	}

	void RecordEdit(ECS::World& world, ECS::Entity entity, const Json& before, const char* label)
	{
		BaseScene* scene = CurrentSceneForWorld(world);
		if (!scene || before.is_null() || before.empty()) return;

		const Json after = scene->CaptureEditorECSObjectSnapshot(entity);
		if (after == before) return;

		std::vector<ECS::Entity> entities{ entity };
		std::vector<Json> beforeList{ before };
		std::vector<Json> afterList{ after };
		EditorBridge::Undo::RecordGroupedEcsObjectEdits(scene, entities, beforeList, afterList, label);
	}

	// 移動先マーカー。開始位置からの破線 + 円 + ラベルで「どこまで動くか」を出す。
	// Transform Gizmo の実線と見分けが付くよう破線にする。
	void DrawDestinationMarker(const EditorRuntimeState::GameViewport& viewport, ImDrawList* drawList,
		const DirectX::XMFLOAT3& startWorld, const DirectX::XMFLOAT3& destinationWorld,
		bool gizmoActive)
	{
		ImVec2 startScreen{};
		ImVec2 destinationScreen{};
		const bool startValid = ProjectWorldPoint(viewport, startWorld, startScreen);
		if (!ProjectWorldPoint(viewport, destinationWorld, destinationScreen)) return;

		const ImU32 color = gizmoActive
			? IM_COL32(255, 200, 40, 235)
			: IM_COL32(90, 200, 255, 205);

		if (startValid)
		{
			constexpr int kDashCount = 14;
			for (int i = 0; i < kDashCount; i += 2)
			{
				const float t0 = static_cast<float>(i) / static_cast<float>(kDashCount);
				const float t1 = static_cast<float>(i + 1) / static_cast<float>(kDashCount);
				const ImVec2 a{ startScreen.x + (destinationScreen.x - startScreen.x) * t0,
								startScreen.y + (destinationScreen.y - startScreen.y) * t0 };
				const ImVec2 b{ startScreen.x + (destinationScreen.x - startScreen.x) * t1,
								startScreen.y + (destinationScreen.y - startScreen.y) * t1 };
				drawList->AddLine(a, b, color, 1.8f);
			}
			drawList->AddCircle(startScreen, 5.0f, color, 0, 1.6f);
			drawList->AddText({ startScreen.x + 10.0f, startScreen.y - 6.0f }, color, "Start");
		}

		drawList->AddCircleFilled(destinationScreen, 5.0f, color);
		drawList->AddCircle(destinationScreen, 9.0f, color, 0, 1.8f);

		char label[128] = {};
		std::snprintf(label, sizeof(label), "移動先 (%.2f, %.2f, %.2f)",
			destinationWorld.x, destinationWorld.y, destinationWorld.z);
		drawList->AddText({ destinationScreen.x + 12.0f, destinationScreen.y - 7.0f }, color, label);

		// 本体を動かしたい時にどうするかが分からないと詰まるので、その場に出す。
		if (gizmoActive)
		{
			drawList->AddText({ destinationScreen.x + 12.0f, destinationScreen.y + 9.0f },
				IM_COL32(255, 255, 255, 150), "Alt+M: 本体のGizmoへ切り替え");
		}
	}

	// 移動先での大きさを、視点に正対する3本のリングで出す。
	// 「そこまで動いた時に何と当たるか」を線1本より掴みやすくする。
	void DrawDestinationVolume(const EditorRuntimeState::GameViewport& viewport, ImDrawList* drawList,
		const DirectX::XMFLOAT3& center, float radius, ImU32 color)
	{
		if (!(radius > 0.01f)) return;

		constexpr int kSegments = 28;
		const DirectX::XMFLOAT3 axes[3][2] = {
			{ { 1.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f } },
			{ { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f } },
			{ { 0.0f, 0.0f, 1.0f }, { 0.0f, 1.0f, 0.0f } },
		};
		for (const auto& ring : axes)
		{
			ImVec2 previousScreen{};
			bool previousValid = false;
			for (int i = 0; i <= kSegments; ++i)
			{
				const float angle = DirectX::XM_2PI * static_cast<float>(i) / static_cast<float>(kSegments);
				const float c = std::cos(angle) * radius;
				const float sn = std::sin(angle) * radius;
				const DirectX::XMFLOAT3 point{
					center.x + ring[0].x * c + ring[1].x * sn,
					center.y + ring[0].y * c + ring[1].y * sn,
					center.z + ring[0].z * c + ring[1].z * sn };
				ImVec2 screen{};
				const bool valid = ProjectWorldPoint(viewport, point, screen);
				if (valid && previousValid) drawList->AddLine(previousScreen, screen, color, 1.2f);
				previousScreen = screen;
				previousValid = valid;
			}
		}
	}

	// 移動先の当たり範囲の目安。ColliderがBoxならその大きさ、そうでなければモデルの境界球。
	float ResolveDestinationRadius(ECS::World& world, ECS::Entity entity, const ECS::TransformComponent& transform)
	{
		const Math::Vector3 scale = transform.transform.scale;
		const float maxScale = (std::max)({ std::fabs(scale.x), std::fabs(scale.y), std::fabs(scale.z) });

		if (const auto* collider = world.Get<ECS::cmp_Collider>(entity))
		{
			if (collider->shape.type == Physics::ShapeType::Box)
			{
				const auto& half = collider->shape.halfExtents;
				return (std::max)({ half.x, half.y, half.z }) * maxScale;
			}
		}
		if (const auto* renderer = world.Get<ECS::cmp_ModelRenderer>(entity))
		{
			if (auto data = renderer->GetModelDataShared())
			{
				return data->GetBoundsRadius() * maxScale;
			}
		}
		return 0.0f;
	}
}

void ECS::sys_MovingWall::PreUpdate(World& world, float dt)
{
	if (!ShouldRunGameSimulationSafe()) return;
	if (!std::isfinite(dt)) return;

	const float step = std::clamp(dt, 0.0f, GameUpdateLimits::kMaxDeltaSeconds);

	world.View<cmp_MovingWall, TransformComponent>(
		[&](Entity entity, cmp_MovingWall& wall, TransformComponent& transform)
		{
			wall.SanitizeValues();

			if (!wall.m_runtimeInitialized)
			{
				// Play開始時のローカル位置が往復の基準。以後この値は動かさない。
				wall.m_runtimeStartPosition = {
					transform.transform.position.x,
					transform.transform.position.y,
					transform.transform.position.z
				};
				wall.m_runtimeInitialized = true;
				wall.m_runtimeFinished = false;
				// 開始位相は「1周のどこから始めるか」。並べた壁を互い違いに動かすために使う。
				const float cycle = wall.CycleSeconds();
				wall.m_runtimeCycleSeconds = -wall.m_startDelaySeconds + wall.m_startPhase01 * cycle;
				wall.m_runtimeStatus = "開始位置を記録";
				BenchNoteMoverStart(world, entity);
			}

			if (!wall.m_enabled)
			{
				wall.m_runtimeStatus = "無効";
				return;
			}

			const float cycle = wall.CycleSeconds();
			if (cycle <= 0.0f)
			{
				wall.m_runtimeStatus = "Move Offsetが0 / 動きません";
				return;
			}

			// 鎖で施錠中は往復の時間を進めない。今の位置で止まり、外れたら続きから動く。
			const bool wasWaiting = wall.m_runtimeWaiting;
			if (!cmp_ChainLock::IsGimmickFrozen(world, entity)) wall.m_runtimeCycleSeconds += step;

			// 開始遅延中は負の時間で待つ。開始位置に留めたまま進行度だけ0にする。
			if (wall.m_runtimeCycleSeconds < 0.0f)
			{
				wall.m_runtimeProgress01 = 0.0f;
				wall.m_runtimeWaiting = true;
				wall.m_runtimeStatus = "開始待ち";
			}
			else if (static_cast<cmp_MovingWall::LoopMode>(wall.m_loopMode) == cmp_MovingWall::LoopMode::Once
				&& wall.m_runtimeCycleSeconds >= cycle)
			{
				wall.m_runtimeCycleSeconds = cycle;
				wall.m_runtimeProgress01 = 1.0f;
				wall.m_runtimeWaiting = true;
				wall.m_runtimeFinished = true;
				wall.m_runtimeStatus = "終点で停止";
			}
			else
			{
				wall.m_runtimeCycleSeconds = std::fmod(wall.m_runtimeCycleSeconds, cycle);
				bool waiting = false;
				bool finished = false;
				wall.m_runtimeProgress01 = wall.EvaluateProgress(wall.m_runtimeCycleSeconds, waiting, finished);
				wall.m_runtimeWaiting = waiting;
				wall.m_runtimeStatus = waiting ? "待機中" : "移動中";
			}
			if (wasWaiting && !wall.m_runtimeWaiting) NODEGRAPH_SIGNAL(world, entity, MovingWallStarted);
			else if (!wasWaiting && wall.m_runtimeWaiting) NODEGRAPH_SIGNAL(world, entity, MovingWallStopped);

			const float previousProgress = m_benchPreviousProgress[entity.index];
			const DirectX::XMFLOAT3 offset = ResolveMoveOffset(world, wall, transform);
			const DirectX::XMFLOAT3 target =
				wall.ResolveLocalPosition(wall.m_runtimeStartPosition, offset, wall.m_runtimeProgress01);
			const Math::Matrix previousWorld = ECS::EntityTransformUtility::BuildFreshWorld(world, entity);
			ApplyLocalPosition(world, entity, transform, target);

			// 乗っている Player を一緒に運び、ぶつかった Player を押し出す（cmp_OffsetMover と同じ処理）。
			const Math::Vector3 delta = transform.world.Translation() - previousWorld.Translation();
			if (delta.LengthSquared() > 1.0e-10f)
			{
				MoverRider::RiderSettings rider{};
				rider.carryRiders = wall.m_carryRiders;
				rider.pushPadding = wall.m_pushPadding;
				rider.maxSubstepDistance = wall.m_maxSubstepDistance;
				// 同じフレームの sys_Player が、新しい位置の床・壁を相手に判定できるようにする。
				// 同期は、運ぶ量を周りの地形で止める処理の途中で行う（MoverRiderUtility.h）。
				MoverRider::ResolvePlayersAgainstMover(world, entity, rider, previousWorld, delta,
					[&]()
					{
						if (auto* physics = world.GetSystem<ECS::sys_PhysicsCollider>())
						{
							physics->SyncMovedTransformNow(entity, transform.world);
						}
					});
			}
			// 自動計測: 端（進行度1）へ着いた瞬間の、実際に動いた量。
			if (wall.m_runtimeProgress01 >= 1.0f && previousProgress < 1.0f)
				BenchNoteMoverArrival(world, entity, wall.m_moveOffset, "MovingWall");
			m_benchPreviousProgress[entity.index] = wall.m_runtimeProgress01;
		});
}

void ECS::sys_MovingWall::EditorPreview(World& world, float /*dt*/)
{
	if (ShouldRunGameSimulationSafe()) return;

	// Playを止めた直後の1回だけ、動かした位置を開始位置へ戻す。
	// 毎フレーム書き戻すとGizmoでの配置編集と競合するため、初期化済みフラグで1回に絞る。
	world.View<cmp_MovingWall, TransformComponent>(
		[&](Entity entity, cmp_MovingWall& wall, TransformComponent& transform)
		{
			if (!wall.m_runtimeInitialized) return;

			ApplyLocalPosition(world, entity, transform, wall.m_runtimeStartPosition);
			wall.ResetRuntimeState();
		});
}

namespace
{
	// 3Dの経路線。選択していない壁にも出す。Game Viewを開いていない時でも、この線だけは描ける。
	void DrawMovingWallPathLines(ECS::World& world, ECS::Entity selected)
	{
		world.ViewAll<cmp_MovingWall>([&](ECS::Entity entity, cmp_MovingWall& wall)
			{
				wall.SanitizeValues();
				if (!wall.m_showPathInEditor) return;
				const auto* transform = world.Get<ECS::TransformComponent>(entity);
				if (!transform) return;

				// Play中は開始位置、Edit中は現在位置が経路の起点。
				const DirectX::XMFLOAT3 startLocal = wall.m_runtimeInitialized
					? wall.m_runtimeStartPosition
					: DirectX::XMFLOAT3{ transform->transform.position.x, transform->transform.position.y, transform->transform.position.z };
				const DirectX::XMFLOAT3 endLocal = wall.ResolveLocalPosition(startLocal, ResolveMoveOffset(world, wall, *transform), 1.0f);
				const Math::Matrix parentWorld = ResolveParentWorld(world, *transform);
				const DirectX::XMFLOAT3 from = TransformPoint(startLocal, parentWorld);
				const DirectX::XMFLOAT3 to = TransformPoint(endLocal, parentWorld);

				const DirectX::XMFLOAT4 lineColor = (selected.IsValid() && selected == entity)
					? DirectX::XMFLOAT4{ 1.00f, 0.78f, 0.05f, 1.0f }
					: DirectX::XMFLOAT4{ 0.08f, 0.78f, 1.00f, 0.65f };
				auto& physics = Physics::PhysicsWorld::Instance();
				physics.QueueDebugLine(from, to, lineColor);

				// 端がどこかを見やすくするため、両端に小さな十字を出す。
				constexpr float kMarker = 0.35f;
				for (const DirectX::XMFLOAT3& point : { from, to })
				{
					physics.QueueDebugLine({ point.x - kMarker, point.y, point.z }, { point.x + kMarker, point.y, point.z }, lineColor);
					physics.QueueDebugLine({ point.x, point.y - kMarker, point.z }, { point.x, point.y + kMarker, point.z }, lineColor);
					physics.QueueDebugLine({ point.x, point.y, point.z - kMarker }, { point.x, point.y, point.z + kMarker }, lineColor);
				}
			});
	}

	// Game View 上で Gizmo を操作してよいか。描けないなら null。
	const EditorRuntimeState::GameViewport* ResolveEditableGameViewport()
	{
		if (!ImGui::GetCurrentContext() || !EditorRuntimeState::IsEditorUiFrameVisible() ||
			!EditorRuntimeState::IsEditorUiVisible() || EditorRuntimeState::IsPlayMode())
			return nullptr;
		// 仲介から受け取るのは値のコピーなので、このフレームの間だけ有効な置き場所に保持する。
		static EditorRuntimeState::GameViewport s_viewport{};
		s_viewport = EditorRuntimeState::GetGameViewport();
		if (!EditorRuntimeState::HasCurrentFrameDrawTarget(s_viewport)) return nullptr;
		if (!s_viewport.drawList || !s_viewport.window) return nullptr;
		return &s_viewport;
	}

	// Inspector の「始点と移動先を入れ替える」要求を、World座標を解決できる所で処理する。
	void SwapMovingWallStartAndDestination(ECS::World& world, ECS::Entity entity, cmp_MovingWall& wall,
		ECS::TransformComponent& transform, const DirectX::XMFLOAT3& startLocal)
	{
		wall.m_editorRequestSwapStartAndDestination = false;
		const Json before = CaptureSnapshot(world, entity);
		const DirectX::XMFLOAT3 swapEndLocal = wall.ResolveLocalPosition(startLocal, ResolveMoveOffset(world, wall, transform), 1.0f);
		ApplyLocalPosition(world, entity, transform, swapEndLocal);
		wall.m_moveOffset = { -wall.m_moveOffset.x, -wall.m_moveOffset.y, -wall.m_moveOffset.z };
		RecordEdit(world, entity, before, "Swap Moving Wall Start And Destination");
	}

	// Gizmo で動かした移動先 (ワールド) を Move Offset へ戻す。変わったら true。
	bool ApplyMovedDestination(ECS::World& world, cmp_MovingWall& wall, ECS::TransformComponent& transform,
		const Math::Matrix& parentWorld, const DirectX::XMFLOAT3& startLocal, const DirectX::XMFLOAT3& movedWorld)
	{
		if (!cmp_MovingWall::IsFinite3(movedWorld)) return false;
		// Gizmoはワールドで動く。Move Offsetはローカル量なので、
		// 親行列 -> 自分の回転 の順に逆変換して戻す。
		DirectX::XMVECTOR determinant{};
		const DirectX::XMMATRIX inverseParent = DirectX::XMMatrixInverse(&determinant, static_cast<DirectX::XMMATRIX>(parentWorld));
		DirectX::XMFLOAT3 movedLocal = movedWorld;
		if (!DirectX::XMVector4Equal(determinant, DirectX::XMVectorZero()))
		{
			const Math::Matrix inverseParentMatrix = inverseParent;
			movedLocal = TransformPoint(movedWorld, inverseParentMatrix);
		}

		// ローカル位置の差 → Move Offset（ワールドの量）。移動と同じ式の逆変換。
		const DirectX::XMFLOAT3 newOffset = MoverOffsetUtility::LocalDeltaToOffset(world, transform,
			DirectX::XMFLOAT3{ movedLocal.x - startLocal.x, movedLocal.y - startLocal.y, movedLocal.z - startLocal.z },
			wall.m_offsetUsesRotation);
		if (!cmp_MovingWall::IsFinite3(newOffset)) return false;
		const float dx = wall.m_moveOffset.x - newOffset.x;
		const float dy = wall.m_moveOffset.y - newOffset.y;
		const float dz = wall.m_moveOffset.z - newOffset.z;
		if (dx * dx + dy * dy + dz * dz <= 1.0e-10f) return false;
		wall.m_moveOffset = newOffset;
		return true;
	}

	// 選択中の壁の移動先マーカーと移動先Gizmo。Gizmo を出したら true。
	bool DrawDestinationGizmo(ECS::World& world, ECS::Entity entity, cmp_MovingWall& wall, ECS::TransformComponent& transform,
		const DirectX::XMFLOAT3& startLocal, const EditorRuntimeState::GameViewport& viewport, bool& gizmoStillUsing,
		ECS::Entity& dragEntity, Json& dragBefore, bool& dragChanged)
	{
		const Math::Matrix parentWorld = ResolveParentWorld(world, transform);
		const DirectX::XMFLOAT3 endLocal = wall.ResolveLocalPosition(startLocal, ResolveMoveOffset(world, wall, transform), 1.0f);
		const DirectX::XMFLOAT3 startWorld = TransformPoint(startLocal, parentWorld);
		const DirectX::XMFLOAT3 destinationWorld = TransformPoint(endLocal, parentWorld);

		// Alt+M で「移動先Gizmo」と「通常のTransform Gizmo」を往復させる。
		// 本体の配置と移動先を交互に触るため、キー1つで戻れるようにする。
		const ImGuiIO& io = ImGui::GetIO();
		if (io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_M, false) && !io.WantTextInput)
			wall.m_editDestinationInViewport = !wall.m_editDestinationInViewport;
		const bool gizmoEnabled = wall.m_editDestinationInViewport && wall.MoveDistance() > 1.0e-4f;

		if (wall.m_showDestinationMarker)
		{
			DrawDestinationMarker(viewport, viewport.drawList, startWorld, destinationWorld, gizmoEnabled);
			DrawDestinationVolume(viewport, viewport.drawList, destinationWorld,
				ResolveDestinationRadius(world, entity, transform),
				gizmoEnabled ? IM_COL32(255, 200, 40, 130) : IM_COL32(90, 200, 255, 110));
		}
		if (!gizmoEnabled) return false;
		const Camera* camera = Camera::GetActiveCamera();
		if (!camera) return false;

		float view[16]{};
		float projection[16]{};
		CopyMatrixToFloatArray(camera->GetCameraViewMatrix(), view);
		CopyMatrixToFloatArray(camera->GetProjMatrix(), projection);
		float translation[3]{ destinationWorld.x, destinationWorld.y, destinationWorld.z };
		float rotation[3]{ 0.0f, 0.0f, 0.0f };
		float scale[3]{ 1.0f, 1.0f, 1.0f };
		float model[16]{};
		ImGuizmo::RecomposeMatrixFromComponents(translation, rotation, scale, model);

		const bool cameraNavigation = ImGui::IsMouseDown(ImGuiMouseButton_Right) || ImGui::IsMouseDown(ImGuiMouseButton_Middle);
		ImGuizmo::SetDrawlist(viewport.drawList);
		ImGuizmo::SetAlternativeWindow(viewport.window);
		ImGuizmo::SetRect(viewport.x, viewport.y, viewport.width, viewport.height);
		ImGuizmo::SetOrthographic(false);
		ImGuizmo::AllowAxisFlip(false);
		ImGuizmo::Enable((viewport.hovered && !cameraNavigation && !io.WantTextInput) || ImGuizmo::IsUsing());
		// 移動先は位置だけを持つ点なので、回転・拡縮ハンドルは出さない。
		const bool manipulated = ImGuizmo::Manipulate(view, projection, ImGuizmo::TRANSLATE, ImGuizmo::WORLD, model, nullptr, nullptr);
		if (ImGuizmo::IsOver() || ImGuizmo::IsUsing()) EditorBridge::Selection::BlockViewportPickForCurrentFrame();
		if (ImGuizmo::IsUsing()) gizmoStillUsing = true;

		if (manipulated)
		{
			if (dragEntity != entity)
			{
				dragEntity = entity;
				dragBefore = CaptureSnapshot(world, entity);
				dragChanged = false;
			}
			float movedTranslation[3]{};
			float movedRotation[3]{};
			float movedScale[3]{};
			ImGuizmo::DecomposeMatrixToComponents(model, movedTranslation, movedRotation, movedScale);
			const DirectX::XMFLOAT3 movedWorld{ movedTranslation[0], movedTranslation[1], movedTranslation[2] };
			if (ApplyMovedDestination(world, wall, transform, parentWorld, startLocal, movedWorld))
				dragChanged = true;
		}

		ImGuizmo::Enable(true);
		ImGuizmo::SetAlternativeWindow(nullptr);
		return true;
	}
}

void ECS::sys_MovingWall::ExportToEditor(World& world)
{
	// Gizmoを持っていたEntityが消えた場合に、抑制フラグを掴んだままにしない。
	if (m_destinationGizmoEntity.IsValid() &&
		(!world.IsAlive(m_destinationGizmoEntity) || !world.Has<cmp_MovingWall>(m_destinationGizmoEntity)))
	{
		ResetDestinationGizmoDrag();
	}

	const Entity selected = EditorBridge::Selection::HasEcs() ? EditorBridge::Selection::GetEcs() : Entity{};
	DrawMovingWallPathLines(world, selected);

	// ---- ここから Game View 上のマーカーと移動先Gizmo ----
	const EditorRuntimeState::GameViewport* viewport = ResolveEditableGameViewport();
	if (!viewport)
	{
		ReleaseTransformGizmo();
		return;
	}

	bool wantsSuppressTransformGizmo = false;
	bool gizmoStillUsing = false;
	world.ViewAll<cmp_MovingWall, TransformComponent>(
		[&](Entity entity, cmp_MovingWall& wall, TransformComponent& transform)
		{
			wall.m_runtimeDestinationGizmoActive = false;
			const DirectX::XMFLOAT3 startLocal{ transform.transform.position.x, transform.transform.position.y, transform.transform.position.z };
			if (wall.m_editorRequestSwapStartAndDestination)
			{
				SwapMovingWallStartAndDestination(world, entity, wall, transform, startLocal);
				return;
			}
			if (!selected.IsValid() || selected != entity || !wall.m_enabled) return;
			if (!DrawDestinationGizmo(world, entity, wall, transform, startLocal, *viewport, gizmoStillUsing,
				m_destinationGizmoEntity, m_destinationGizmoBeforeSnapshot, m_destinationGizmoChanged)) return;
			wantsSuppressTransformGizmo = true;
			wall.m_runtimeDestinationGizmoActive = true;
		});

	// ドラッグを離したフレームで、1回分の編集としてUndoへ積む。
	if (!gizmoStillUsing && m_destinationGizmoEntity.IsValid())
	{
		if (m_destinationGizmoChanged)
			RecordEdit(world, m_destinationGizmoEntity, m_destinationGizmoBeforeSnapshot, "Move Moving Wall Destination");
		ResetDestinationGizmoDrag();
	}

	if (wantsSuppressTransformGizmo)
	{
		EditorBridge::Selection::SetTransformGizmoSuppressed(true);
		m_suppressedTransformGizmo = true;
	}
	else
	{
		ReleaseTransformGizmo();
	}
}

// 抑制を掛けたのが自分の時だけ解除する。
// 他のEditor系Systemが抑制している場合に、こちらが勝手に戻さないようにする。
void ECS::sys_MovingWall::ReleaseTransformGizmo()
{
	if (!m_suppressedTransformGizmo) return;
	EditorBridge::Selection::SetTransformGizmoSuppressed(false);
	m_suppressedTransformGizmo = false;
}

void ECS::sys_MovingWall::ResetDestinationGizmoDrag()
{
	m_destinationGizmoEntity = {};
	m_destinationGizmoBeforeSnapshot = Json{};
	m_destinationGizmoChanged = false;
}

namespace HRGen_sys_MovingWall
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_MovingWall);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_MovingWall>();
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

void Register_sys_MovingWall(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		// sys_Player(1000) より前に壁の位置を確定させる。
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(
			host, "Default", sys_MovingWall, 900, &HRGen_sys_MovingWall::InstallFeature);
	}

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_MovingWall, &HRGen_sys_MovingWall::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_MovingWall::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_MovingWall::kTypeKey);
		host.Log(message.c_str());
	}
}
