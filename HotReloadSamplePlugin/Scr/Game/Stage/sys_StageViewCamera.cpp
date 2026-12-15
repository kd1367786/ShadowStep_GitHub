#include "Pch.h"
#include "sys_StageViewCamera.h"
#include "Framework/Core/Easing.h"

#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include "Scr/Game/Stage/cmp_StageViewCamera.h"
#include "Scr/Game/Stage/cmp_GrassField.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Scr/Common/Camera/sys_Camera.h"
#include "Framework/Runtime/RuntimeDisplaySettings.h"

namespace Math = DirectX::SimpleMath;

namespace HRGen_sys_StageViewCamera
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_StageViewCamera);
	static constexpr const char* kFinishedSignalKey = "StageViewCamera.Finished";
	static constexpr const char* kSkippedSignalKey = "StageViewCamera.Skipped";
	// 再生の最初で、ステージの草（cmp_GrassField）が出そろうまで最初の視点で待つ。待つのは最長でこの秒数。
	// 草の最初の生成はロード画面の裏で待つようになった（SceneManager::HoldCurrentScenePresentation）ので、
	// ここは念のための短い待ちだけにする。以前は 10 秒で、初回起動では周回カメラが止まったまま見えていた。
	static constexpr float kMaxGrassWaitSeconds = 1.5f;
	static float g_grassWaitSeconds = 0.0f;

	// スキップ案内を出す矩形。Editor表示中はGame View、それ以外はメインビューポート。
	struct HintViewport
	{
		float x = 0.0f;
		float y = 0.0f;
		float width = 0.0f;
		float height = 0.0f;
		bool valid = false;
		ImDrawList* drawList = nullptr;
	};

	static HintViewport ResolveHintViewport()
	{
		HintViewport out{};
		if (!ImGui::GetCurrentContext()) return out;

		if (EditorRuntimeState::IsEditorUiVisible())
		{
			const EditorRuntimeState::GameViewport gameViewport = EditorRuntimeState::GetGameViewport();
			if (gameViewport.IsValid())
			{
				const auto& vp = gameViewport;
				out.x = vp.x;
				out.y = vp.y;
				out.width = vp.width;
				out.height = vp.height;
				out.valid = vp.width > 1.0f && vp.height > 1.0f;
				// GameScreen::DrawUI() がこのImGuiフレームで確定したdrawListだけを使う。
				// 前フレームのImDrawList*へ書くと内部状態が壊れる。
				out.drawList = EditorRuntimeState::HasCurrentFrameDrawTarget(gameViewport) ? vp.drawList : nullptr;
				return out;
			}
		}

		ImGuiViewport* mainVp = ImGui::GetMainViewport();
		out.x = mainVp ? mainVp->Pos.x : 0.0f;
		out.y = mainVp ? mainVp->Pos.y : 0.0f;
		out.width = mainVp ? mainVp->Size.x : ImGui::GetIO().DisplaySize.x;
		out.height = mainVp ? mainVp->Size.y : ImGui::GetIO().DisplaySize.y;
		out.valid = out.width > 1.0f && out.height > 1.0f;

		// ImGui 1.92系はCurrentWindowがnullptrだとGetForegroundDrawList()で落ちる。
		// F1でEditor UIを畳んでいる間はWindowが1つもBeginされないため必ずガードする。
		if (mainVp && GImGui && GImGui->CurrentWindow)
		{
			out.drawList = ImGui::GetForegroundDrawList(mainVp);
		}
		return out;
	}

	// 画面下中央に、薄い黒帯 + テキストで案内を出す。
	// 演出中は他のHUDを出していないので、これだけで十分読める。
	static void DrawSkipHint(const cmp_StageViewCamera& camera)
	{
		// スキップできない設定で案内だけ出ると嘘になるので、両方ONの時だけ描く。
		if (!camera.m_allowSkip || !camera.m_showSkipHint || camera.m_skipHintText.empty()) return;

		const HintViewport viewport = ResolveHintViewport();
		if (!viewport.valid || !viewport.drawList) return;

		// パッドで操作している間は、ボタンの名前で案内する。
		const char* text = KEY.IsGamepadActive() ? "A ボタンでスキップ" : camera.m_skipHintText.c_str();
		const ImVec2 textSize = ImGui::CalcTextSize(text);
		const ImVec2 center{
			viewport.x + viewport.width * 0.5f,
			viewport.y + viewport.height * 0.88f };

		const ImVec2 padding{ 18.0f, 8.0f };
		const ImVec2 boxMin{ center.x - textSize.x * 0.5f - padding.x, center.y - textSize.y * 0.5f - padding.y };
		const ImVec2 boxMax{ center.x + textSize.x * 0.5f + padding.x, center.y + textSize.y * 0.5f + padding.y };

		viewport.drawList->AddRectFilled(boxMin, boxMax, IM_COL32(0, 0, 0, 110), 6.0f);
		viewport.drawList->AddText(
			{ center.x - textSize.x * 0.5f, center.y - textSize.y * 0.5f },
			IM_COL32(255, 255, 255, 225), text);
	}

	// スキップ入力。ImGuiのテキスト入力中は拾わない。
	static bool WantsSkip(const cmp_StageViewCamera& camera)
	{
		if (!camera.m_allowSkip) return false;
		if (camera.m_runtimeElapsed < camera.m_skipGuardSeconds) return false;
		if (ImGui::GetCurrentContext() && ImGui::GetIO().WantTextInput) return false;
		// パッドは A / START でスキップ。
		return KEY.ButtonOne(camera.m_skipKey)
			|| KEY.ControllerButtonOne(XINPUT_GAMEPAD_A)
			|| KEY.ControllerButtonOne(XINPUT_GAMEPAD_START);
	}

	static bool ShouldRunGameSimulation()
	{
		try
		{
			return EditorRuntimeState::ShouldRunGameSimulation();
		}
		catch (...)
		{
			return true;
		}
	}

	static float ClampFinite(float value, float fallback, float minValue, float maxValue)
	{
		if (!std::isfinite(value)) return fallback;
		return std::clamp(value, minValue, maxValue);
	}

	static Math::Vector3 SanitizeVector(Math::Vector3 value, const Math::Vector3& fallback)
	{
		if (!std::isfinite(value.x) || !std::isfinite(value.y) || !std::isfinite(value.z)) return fallback;
		return value;
	}

	static float SmoothStep(float t)
	{
		return EngineMath::SmoothStep01(t);
	}

	static Math::Matrix MakeCameraWorld(const Math::Vector3& cameraPosition, const Math::Vector3& lookAt)
	{
		Math::Vector3 up = Math::Vector3::Up;
		Math::Vector3 forward = lookAt - cameraPosition;
		if (forward.LengthSquared() < 1.0e-6f)
		{
			forward = Math::Vector3::Forward;
		}
		forward.Normalize();
		if (std::fabs(forward.Dot(up)) > 0.98f)
		{
			up = Math::Vector3::Right;
		}

		const DirectX::XMVECTOR eye = DirectX::XMVectorSet(cameraPosition.x, cameraPosition.y, cameraPosition.z, 1.0f);
		const DirectX::XMVECTOR target = DirectX::XMVectorSet(lookAt.x, lookAt.y, lookAt.z, 1.0f);
		const DirectX::XMVECTOR upVector = DirectX::XMVectorSet(up.x, up.y, up.z, 0.0f);
		const Math::Matrix view(DirectX::XMMatrixLookAtLH(eye, target, upVector));
		return view.Invert();
	}

	static bool HasMoveSegmentAfter(const cmp_StageViewCamera& camera, size_t segmentIndex)
	{
		for (size_t i = segmentIndex + 1; i + 1 < camera.m_route.size(); ++i)
		{
			if (!camera.IsWarpSegment(i)) return true;
		}
		return false;
	}

	// 使う軌道の Group を覚え、替わった（ワープした）フレームでテンポラル履歴を捨てさせる。
	// 同じカメラのまま視点が飛ぶので、FrameRenderer はカメラ切替として気づけない。
	// 履歴を持ち越すと、FSR3 の再構築とフレーム生成が前後の視点の間を補間して、
	// 引き伸ばされた残像や点滅になる。
	static void NoteRouteGroup(cmp_StageViewCamera& camera, int groupId)
	{
		if (camera.m_runtimeRouteGroupValid && camera.m_runtimeRouteGroup != groupId)
		{
			RuntimeDisplaySettings::RequestTemporalHistoryReset();
		}
		camera.m_runtimeRouteGroup = groupId;
		camera.m_runtimeRouteGroupValid = true;
	}

	static void ApplyRoutePoint(cmp_StageViewCamera& camera, const cmp_StageViewCamera::RoutePoint& point)
	{
		NoteRouteGroup(camera, point.groupId);
		const Math::Vector3 position = SanitizeVector(point.position, Math::Vector3(0.0f, 10.0f, -20.0f));
		const Math::Vector3 lookAt = SanitizeVector(point.lookAt, Math::Vector3::Zero);
		const float routeFov = ClampFinite(point.fovDeg, camera.fovDeg, 1.0f, 170.0f);
		if (std::fabs(camera.fovDeg - routeFov) > 0.0001f)
		{
			camera.fovDeg = routeFov;
			camera.projectionDirty = true;
		}
		camera.m_runtimeCameraPosition = position;
		camera.m_runtimeLookAt = lookAt;
		camera.m_runtimeCameraWorld = MakeCameraWorld(position, lookAt);
		camera.m_runtimeCameraValid = true;
	}

	static void EvaluateRoute(cmp_StageViewCamera& camera, float elapsed)
	{
		// 明示的に0/1点へ消したRouteは勝手にDefaultへ戻さない。
		// Default作成はComponent追加時、Reset Default Route、または古い保存データ読込時だけに限定する。
		if (camera.m_route.empty())
		{
			camera.m_runtimeCameraValid = false;
			return;
		}
		if (camera.m_route.size() == 1)
		{
			ApplyRoutePoint(camera, camera.m_route.front());
			return;
		}

		elapsed = (std::max)(0.0f, elapsed);
		float localTime = elapsed;
		size_t segmentIndex = camera.m_route.size();
		float segmentDuration = 0.0f;
		for (size_t i = 0; i + 1 < camera.m_route.size(); ++i)
		{
			if (camera.IsWarpSegment(i))
			{
				// Groupが変わる境目は時間を使わず、次のGroup先頭へワープします。
				continue;
			}

			segmentDuration = camera.CalculateSegmentSeconds(i);
			const bool isLastMoveSegment = !HasMoveSegmentAfter(camera, i);
			if (localTime <= segmentDuration || isLastMoveSegment)
			{
				segmentIndex = i;
				break;
			}
			localTime -= segmentDuration;
		}

		if (segmentIndex >= camera.m_route.size() - 1)
		{
			ApplyRoutePoint(camera, camera.m_route.back());
			return;
		}

		const auto& a = camera.m_route[segmentIndex];
		const auto& b = camera.m_route[segmentIndex + 1];
		NoteRouteGroup(camera, a.groupId);
		float t = segmentDuration > 0.0f ? (localTime / segmentDuration) : 1.0f;
		t = std::clamp(t, 0.0f, 1.0f);
		if (camera.m_useSmoothStep) t = SmoothStep(t);

		const Math::Vector3 posA = SanitizeVector(a.position, Math::Vector3(0.0f, 10.0f, -20.0f));
		const Math::Vector3 posB = SanitizeVector(b.position, posA);
		const Math::Vector3 lookA = SanitizeVector(a.lookAt, Math::Vector3::Zero);
		const Math::Vector3 lookB = SanitizeVector(b.lookAt, lookA);
		const Math::Vector3 position = posA + (posB - posA) * t;
		const Math::Vector3 lookAt = lookA + (lookB - lookA) * t;
		const float routeFov = ClampFinite(a.fovDeg + (b.fovDeg - a.fovDeg) * t, camera.fovDeg, 1.0f, 170.0f);

		if (std::fabs(camera.fovDeg - routeFov) > 0.0001f)
		{
			camera.fovDeg = routeFov;
			camera.projectionDirty = true;
		}

		camera.m_runtimeCameraPosition = position;
		camera.m_runtimeLookAt = lookAt;
		camera.m_runtimeCameraWorld = MakeCameraWorld(position, lookAt);
		camera.m_runtimeCameraValid = true;
	}

	static void EmitFinishSignalIfPending(ECS::World& world, ECS::Entity entity, cmp_StageViewCamera& camera, bool emitSignal)
	{
		if (!camera.m_runtimeFinishSignalPending) return;
		if (!emitSignal || !camera.m_emitFinishSignal || camera.m_finishSignalKey.empty()) return;

		ECS::Entity receiver = camera.m_runtimeSignalReceiver;
		if (!receiver.IsValid() || !world.IsAlive(receiver)) receiver = entity;
		Debug::NodeGraph::EmitProgramSignal(world,
			receiver,
			camera.m_finishSignalKey,
			"Stage View Camera Finished",
			"Camera",
			"ステージビューカメラの軌道再生が終了した時に発火します。",
			"cmp_NodeGraph",
			__FILE__,
			__LINE__);
		camera.m_runtimeFinishSignalPending = false;
	}

	// スキップされた時だけ出す信号。終了信号より先に出し、
	// 「スキップだったので後始末を短くする」といった分岐をNodeGraph側で書けるようにする。
	static void EmitSkippedSignal(ECS::World& world, ECS::Entity entity, cmp_StageViewCamera& camera)
	{
		if (camera.m_skipSignalKey.empty()) return;

		ECS::Entity receiver = camera.m_runtimeSignalReceiver;
		if (!receiver.IsValid() || !world.IsAlive(receiver)) receiver = entity;
		Debug::NodeGraph::EmitProgramSignal(world,
			receiver,
			camera.m_skipSignalKey,
			"Stage View Camera Skipped",
			"Camera",
			"ステージビューカメラの再生がキー入力でスキップされた時に発火します。",
			"cmp_NodeGraph",
			__FILE__,
			__LINE__);
	}

	static void FinishPlayback(ECS::World& world, ECS::Entity entity, cmp_StageViewCamera& camera, bool emitSignal)
	{
		camera.m_playing = false;
		camera.m_finished = true;
		camera.m_previewInEditor = false;

		const bool emitBeforeRelease =
			camera.m_finishSignalTiming == cmp_StageViewCamera::FinishSignal_BeforeCameraRelease;
		if (emitBeforeRelease && emitSignal && camera.m_emitFinishSignal)
		{
			camera.m_runtimeFinishSignalPending = true;
			EmitFinishSignalIfPending(world, entity, camera, emitSignal);
		}

		if (!camera.m_holdLastFrameAfterFinish || camera.m_disableCameraWhenFinished)
		{
			camera.m_runtimeCameraValid = false;
			camera.ClearActiveCameraIfOwned();
		}
		if (camera.m_disableCameraWhenFinished)
		{
			camera.enabled = false;
		}

		if (!emitBeforeRelease && emitSignal && camera.m_emitFinishSignal)
		{
			camera.m_runtimeFinishSignalPending = true;
		}

		EmitFinishSignalIfPending(world, entity, camera, emitSignal);
	}

	static void UpdateOne(ECS::World& world, ECS::Entity entity, cmp_StageViewCamera& camera, float dt, bool editorPreview)
	{
		camera.m_playbackSpeed = ClampFinite(camera.m_playbackSpeed, 1.0f, 0.01f, 20.0f);

		if (!editorPreview && camera.m_playOnSceneStart && !camera.m_runtimeAutoPlayed && !world.IsInitializationPass())
		{
			camera.m_runtimeAutoPlayed = true;
			camera.RequestPlay(entity, true, false);
		}

		if (editorPreview && !camera.m_previewInEditor)
		{
			if (CameraEditorPreviewRuntime::IsEditorPreviewTarget(entity))
			{
				if (!camera.m_route.empty())
				{
					ApplyRoutePoint(camera, camera.m_route.front());
				}
				else
				{
					camera.m_runtimeCameraValid = false;
				}
			}
			return;
		}

		if (!camera.enabled && !camera.m_playing && !(editorPreview && CameraEditorPreviewRuntime::IsEditorPreviewTarget(entity)))
		{
			camera.m_runtimeCameraValid = false;
			camera.ClearActiveCameraIfOwned();
			return;
		}

		if (!camera.m_playing)
		{
			EmitFinishSignalIfPending(world, entity, camera, !editorPreview);
			if (!camera.m_holdLastFrameAfterFinish)
			{
				camera.m_runtimeCameraValid = false;
			}
			return;
		}

		if (!editorPreview && !ShouldRunGameSimulation())
		{
			return;
		}

		const float total = camera.CalculateTotalSeconds();
		camera.m_runtimeTotalSeconds = total;
		if (camera.m_route.size() < 2 || total <= 0.0f)
		{
			FinishPlayback(world, entity, camera, !editorPreview);
			return;
		}

		// スキップ。最終フレームまで飛ばしてから通常の終了処理を通す。
		// ここで直接カメラを解放せず FinishPlayback へ流すことで、
		// 終了信号のタイミングやHold Last Frameの扱いが通常再生と完全に同じになる。
		if (!editorPreview && WantsSkip(camera))
		{
			camera.m_runtimeSkipped = true;
			camera.m_runtimeElapsed = total;
			// 最後の視点へ飛ぶので、途中の視点の履歴は捨てる。
			RuntimeDisplaySettings::RequestTemporalHistoryReset();
			EvaluateRoute(camera, camera.m_runtimeElapsed);
			EmitSkippedSignal(world, entity, camera);
			FinishPlayback(world, entity, camera, true);
			return;
		}

		if (!editorPreview) DrawSkipHint(camera);

		const float safeDt = ClampFinite(dt, 0.0f, 0.0f, 0.25f);

		// 開始演出の途中から草が生えてくるのを避ける。草を作り終えるまで、最初の視点のまま止めておく。
		if (!editorPreview && camera.m_runtimeElapsed <= 0.0f)
		{
			if (GrassLoadState::IsLoading() && g_grassWaitSeconds < kMaxGrassWaitSeconds)
			{
				g_grassWaitSeconds += (std::max)(safeDt, 1.0f / 120.0f);
				EvaluateRoute(camera, 0.0f);
				return;
			}
		}
		else
		{
			g_grassWaitSeconds = 0.0f;
		}

		float nextElapsed = camera.m_runtimeElapsed + safeDt * camera.m_playbackSpeed;

		if (nextElapsed >= total)
		{
			if (camera.m_loop)
			{
				nextElapsed = std::fmod(nextElapsed, total);
				camera.m_runtimeElapsed = nextElapsed;
				EvaluateRoute(camera, camera.m_runtimeElapsed);
				return;
			}

			camera.m_runtimeElapsed = total;
			EvaluateRoute(camera, camera.m_runtimeElapsed);
			FinishPlayback(world, entity, camera, !editorPreview);
			return;
		}

		camera.m_runtimeElapsed = (std::max)(0.0f, nextElapsed);
		EvaluateRoute(camera, camera.m_runtimeElapsed);
	}

	static BaseScene* CurrentSceneForWorld(ECS::World& world)
	{
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene || &scene->GetECS() != &world) return nullptr;
		return scene;
	}

	static ECS::Entity ResolveNamedEntity(ECS::World& world, ECS::Entity self, const std::string& name)
	{
		if (name.empty() || name == "self" || name == "Self" || name == "this" || name == "This")
		{
			return self;
		}

		if (BaseScene* scene = CurrentSceneForWorld(world))
		{
			for (auto& obj : scene->GetECSGameObjects())
			{
				if (!obj.IsValid()) continue;
				const ECS::Entity e = obj.Handle();
				if (!world.IsAlive(e)) continue;
				if (obj.GetName() == name) return e;
			}
		}
		return {};
	}

	static void DrawEntityNameSelector(Debug::NodeGraph::FunctionContext& context, std::string& value, const char* label)
	{
		ImGui::PushID(label);
		const std::string preview = value.empty() ? std::string("self / this") : value;
		if (ImGui::BeginCombo(label, preview.c_str()))
		{
			const bool selfSelected = value.empty() || value == "self" || value == "this";
			if (ImGui::Selectable("自分自身###self / this", selfSelected)) value.clear();
			if (context.world)
			{
				if (BaseScene* scene = CurrentSceneForWorld(*context.world))
				{
					for (auto& obj : scene->GetECSGameObjects())
					{
						if (!obj.IsValid()) continue;
						const ECS::Entity e = obj.Handle();
						if (!context.world->IsAlive(e)) continue;

						const std::string& objectName = obj.GetName();
						if (objectName.empty())
						{
							ImGui::TextDisabled("(名前なし Entity #%u)", e.index);
							continue;
						}

						char itemLabel[256]{};
						std::snprintf(itemLabel, sizeof(itemLabel), "%s  #%u", objectName.c_str(), e.index);
						const bool selected = (value == objectName);
						if (ImGui::Selectable(itemLabel, selected)) value = objectName;
						if (selected) ImGui::SetItemDefaultFocus();
					}
				}
			}
			ImGui::EndCombo();
		}
		ImGui::InputText("直接入力", &value);
		ImGui::PopID();
	}

	static void ConfigurePlayStageViewCamera(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Play Stage View Camera";
		node.callTargetName.clear();
		node.conditionBoolValue = true;
		node.cooldownSeconds = 0.0f;
	}

	static void DrawPlayStageViewCameraInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		ImGui::TextWrapped("対象Entityの cmp_StageViewCamera を開始します。空 / self はこのNodeGraphと同じEntityです。");
		DrawEntityNameSelector(context, context.node->callTargetName, "Stage View Camera Entity");
		ImGui::Checkbox("Restart から Beginning###Restart From Beginning", &context.node->conditionBoolValue);

		if (!context.world) return;
		const ECS::Entity target = ResolveNamedEntity(*context.world, context.entity, context.node->callTargetName);
		if (!target.IsValid() || !context.world->IsAlive(target))
		{
			ImGui::TextDisabled("対象Entityが見つかりません。ECS Object名を確認してください。");
			return;
		}
		if (!context.world->Has<cmp_StageViewCamera>(target))
		{
			ImGui::TextDisabled("対象Entityには cmp_StageViewCamera がありません。");
			if (ImGui::Button("対象に cmp_StageViewCamera を追加"))
			{
				context.world->Emplace<cmp_StageViewCamera>(target);
			}
		}
		else
		{
			ImGui::TextDisabled("終了は Program Event の StageViewCamera.Finished、またはComponentの Finish Signal Key で受け取れます。");
		}
	}

	static void ExecutePlayStageViewCamera(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.world || !context.node) return;
		const ECS::Entity target = ResolveNamedEntity(*context.world, context.entity, context.node->callTargetName);
		if (!target.IsValid() || !context.world->IsAlive(target)) return;
		auto* camera = context.world->Get<cmp_StageViewCamera>(target);
		if (!camera) return;
		camera->RequestPlay(context.entity, context.node->conditionBoolValue, false);
	}

	static void ConfigureStopStageViewCamera(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Stop Stage View Camera";
		node.callTargetName.clear();
		node.conditionBoolValue = false;
		node.cooldownSeconds = 0.0f;
	}

	static void DrawStopStageViewCameraInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		ImGui::TextWrapped("対象Entityの cmp_StageViewCamera を停止します。");
		DrawEntityNameSelector(context, context.node->callTargetName, "Stage View Camera Entity");
		ImGui::Checkbox("Treat として Finished / 放出終了シグナル###Treat As Finished / Emit Finish Signal", &context.node->conditionBoolValue);
	}

	static void ExecuteStopStageViewCamera(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.world || !context.node) return;
		const ECS::Entity target = ResolveNamedEntity(*context.world, context.entity, context.node->callTargetName);
		if (!target.IsValid() || !context.world->IsAlive(target)) return;
		auto* camera = context.world->Get<cmp_StageViewCamera>(target);
		if (!camera) return;
		camera->m_runtimeSignalReceiver = context.entity;
		camera->RequestStop(context.node->conditionBoolValue);
	}

	static void RegisterNodeFunctions(uint64_t ownerId)
	{
		Debug::NodeGraph::NodeGraphFunctionRegistry::Instance().RegisterRaw(
			"StageViewCamera.Play",
			"Play Stage View Camera",
			"Camera",
			"ステージを見渡すカメラ軌道を開始します。終了はProgram Eventで受け取れます。",
			200,
			ownerId,
			&ConfigurePlayStageViewCamera,
			&DrawPlayStageViewCameraInspector,
			&ExecutePlayStageViewCamera,
			nullptr,
			std::string_view{});

		Debug::NodeGraph::NodeGraphFunctionRegistry::Instance().RegisterRaw(
			"StageViewCamera.Stop",
			"Stop Stage View Camera",
			"Camera",
			"ステージビューカメラ軌道を停止します。必要なら終了信号も発火できます。",
			201,
			ownerId,
			&ConfigureStopStageViewCamera,
			&DrawStopStageViewCameraInspector,
			&ExecuteStopStageViewCamera,
			nullptr,
			std::string_view{});
	}

	static void RegisterSignals(uint64_t ownerId)
	{
		Debug::NodeGraph::NodeGraphSignalRegistry::Instance().RegisterRaw(
			kFinishedSignalKey,
			"Stage View Camera Finished",
			"Camera",
			"ステージビューカメラの軌道再生が終了した時に発火します。",
			"cmp_NodeGraph",
			200,
			ownerId,
			__FILE__,
			__LINE__);

		Debug::NodeGraph::NodeGraphSignalRegistry::Instance().RegisterRaw(
			kSkippedSignalKey,
			"Stage View Camera Skipped",
			"Camera",
			"ステージビューカメラの再生がキー入力でスキップされた時に発火します。",
			"cmp_NodeGraph",
			201,
			ownerId,
			__FILE__,
			__LINE__);
	}

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<sys_StageViewCamera>();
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

void ECS::sys_StageViewCamera::PostUpdate(ECS::World& world, float dt)
{
	world.View<cmp_StageViewCamera>(
		[&world, dt](ECS::Entity entity, cmp_StageViewCamera& camera)
		{
			HRGen_sys_StageViewCamera::UpdateOne(world, entity, camera, dt, false);
		});
}

void ECS::sys_StageViewCamera::EditorPreview(ECS::World& world, float dt)
{
	world.View<cmp_StageViewCamera>(
		[&world, dt](ECS::Entity entity, cmp_StageViewCamera& camera)
		{
			HRGen_sys_StageViewCamera::UpdateOne(world, entity, camera, dt, true);
		});
}

void Register_sys_StageViewCamera(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_StageViewCamera, 990, &HRGen_sys_StageViewCamera::InstallFeature);
	}

	HRGen_sys_StageViewCamera::RegisterNodeFunctions(ownerId);
	HRGen_sys_StageViewCamera::RegisterSignals(ownerId);


	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_StageViewCamera, &HRGen_sys_StageViewCamera::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_StageViewCamera::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_StageViewCamera::kTypeKey);
		host.Log(message.c_str());
	}
}
