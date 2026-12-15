#include "Pch.h"
#include "Scr/Game/Player/Face/sys_PlayerFace.h"

#include "Framework/Core/ExceptionDiagnostics.h"
#include "Framework/Core/Logger.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Game/Player/Face/cmp_PlayerFace.h"
#include "Scr/Game/Player/cmp_Player.h"
#include "Scr/Game/Gimmick/cmp_KeyItem.h"
#include "Scr/Game/Gimmick/cmp_Checkpoint.h"
#include "Scr/Game/Shared/GameUpdateLimits.h"

namespace
{
	bool ShouldRunGameSimulationSafe()
	{
		try
		{
			return EditorRuntimeState::ShouldRunGameSimulation();
		}
		catch (...)
		{
			return false;
		}
	}

	float RealDeltaSeconds()
	{
		float dt = 1.0f / 60.0f;
		try { dt = static_cast<float>(FpsCounter::Instance().GetDeltaSeconds()); }
		catch (...)
		{
			static std::atomic_flag s_exceptionReported = ATOMIC_FLAG_INIT;
			Debug::LogCaughtExceptionOnceNoThrow(s_exceptionReported, "sys_PlayerFace", "フレーム計測値の取得（既定値を使用）");
		}
		if (!std::isfinite(dt) || dt < 0.0f) dt = 0.0f;
		return std::min(dt, GameUpdateLimits::kMaxDeltaSeconds);
	}

	float Random01(uint32_t& state)
	{
		// xorshift32。見た目のばらつきに使うだけなので十分。
		uint32_t x = state ? state : 0x9E3779B9u;
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		state = x;
		return static_cast<float>(x & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
	}

	float NextBlinkInterval(ECS::cmp_PlayerFace& face)
	{
		const float t = Random01(face.m_random);
		return face.blinkIntervalMin + (face.blinkIntervalMax - face.blinkIntervalMin) * t;
	}

	// まばたきの時計を進める。いま閉じている間は true。
	bool TickBlink(ECS::cmp_PlayerFace& face, float dt)
	{
		if (!face.blinkEnabled)
		{
			face.m_blinkRemaining = 0.0f;
			return false;
		}
		if (face.m_blinkRemaining > 0.0f)
		{
			face.m_blinkRemaining -= dt;
			if (face.m_blinkRemaining <= 0.0f)
			{
				face.m_blinkRemaining = 0.0f;
				// 2回目のまばたきは少しだけ間を空けてすぐ。
				face.m_blinkTimer = face.m_blinkQueued ? face.blinkSeconds * 1.2f : NextBlinkInterval(face);
				face.m_blinkQueued = false;
			}
			return face.m_blinkRemaining > 0.0f;
		}
		face.m_blinkTimer -= dt;
		if (face.m_blinkTimer <= 0.0f)
		{
			face.m_blinkRemaining = face.blinkSeconds;
			if (!face.m_blinkQueued && Random01(face.m_random) < face.doubleBlinkChance)
			{
				// 次の1回をすぐ続ける印。閉じ終わったら短い間隔で次を始める。
				face.m_blinkQueued = true;
			}
			return true;
		}
		return false;
	}

	bool SameEntity(const ECS::Entity& a, const ECS::Entity& b)
	{
		return a.index == b.index && a.generation == b.generation;
	}

	// 鍵・チェックポイント・壁・日向から影への戻りを見張って、ちょっとした反応を起こす。
	// どれもゲーム側のコードには手を入れず、状態の変化だけを見る。
	void WatchReactions(ECS::World& world, ECS::Entity e, ECS::cmp_PlayerFace& face, const cmp_Player& player, float dt)
	{
		face.m_reactionRemaining = std::max(0.0f, face.m_reactionRemaining - dt);

		int keysHeld = 0;
		int keysUsed = 0;
		world.ViewAll<cmp_KeyItem>([&](ECS::Entity, cmp_KeyItem& key)
			{
				const auto state = static_cast<cmp_KeyItem::State>(key.m_runtimeState);
				if (state == cmp_KeyItem::State::Held && SameEntity(key.m_runtimeHolder, e)) ++keysHeld;
				else if (state == cmp_KeyItem::State::Used) ++keysUsed;
			});

		CheckpointRuntime::ActiveCheckpointInfo checkpoint{};
		const bool checkpointValid = CheckpointRuntime::GetActiveCheckpoint(checkpoint);
		const bool inSun = !player.m_shadow;
		const float gauge = std::isfinite(player.m_disappearanceGauge) ? player.m_disappearanceGauge : 0.0f;
		// 日向から影へ戻った時の「ほっとした」顔は UpdateExposure が出す（一瞬の判定の揺れでは出さない）。

		if (face.m_watchInitialized && face.reactionsEnabled && !player.m_gameOver)
		{
			// 弱い反応から順に。後のものが上書きする（同じフレームなら強い方が残る）。
			if (player.m_hitWall && !face.m_prevHitWall && player.m_grounded)
				face.React(PlayerFaceExpression::Land, face.wallBumpSeconds);
			if (checkpointValid && (!face.m_prevCheckpointValid || checkpoint.revision != face.m_prevCheckpointRevision))
				face.React(PlayerFaceExpression::Happy, face.checkpointSeconds);
			if (keysHeld > face.m_prevKeysHeld)
				face.React(PlayerFaceExpression::Excited, face.keyPickupSeconds);
			if (keysUsed > face.m_prevKeysUsed)
				face.React(PlayerFaceExpression::Happy, face.keyUseSeconds);
		}

		face.m_watchInitialized = true;
		face.m_prevKeysHeld = keysHeld;
		face.m_prevKeysUsed = keysUsed;
		face.m_prevCheckpointValid = checkpointValid;
		face.m_prevCheckpointRevision = checkpoint.revision;
		face.m_prevHitWall = player.m_hitWall;
		face.m_prevInSun = inSun;
		face.m_prevGauge = gauge;
	}

	// 日向・ゲージの状態を、一瞬の判定の揺れに左右されないようにまとめる。
	//   - 影の判定（GPU の問い合わせ）は結果が届かないフレームに一瞬「影」へ倒れる（ゲージが急に増えないための安全側）。
	//     それをそのまま見ると、日向に居続けているのに焦り顔が消え、「ほっとした」顔まで出ていた。
	//   - 日向に居る、またはゲージが実際に増えている間は危険。離れても dangerHoldSeconds は危険のまま保つ。
	//   - 「ほっとした」は、日向でゲージが溜まった後、影に dangerHoldSeconds 以上居続けて、ゲージが実際に減り始めた時だけ。
	void UpdateExposure(ECS::cmp_PlayerFace& face, const cmp_Player& player, float dt)
	{
		const float gauge = std::isfinite(player.m_disappearanceGauge) ? player.m_disappearanceGauge : 0.0f;
		if (!face.m_exposureInitialized)
		{
			face.m_exposureInitialized = true;
			face.m_rateGauge = gauge;
			face.m_gaugeRate = 0.0f;
		}
		if (dt > 1.0e-5f)
		{
			const float raw = (gauge - face.m_rateGauge) / dt;
			const float k = 1.0f - std::exp(-dt / 0.2f);
			face.m_gaugeRate += (std::clamp(raw, -10.0f, 10.0f) - face.m_gaugeRate) * k;
		}
		face.m_rateGauge = gauge;

		const bool inSun = !player.m_shadow || player.m_inDangerZone || player.m_nightDamageAppliedThisFrame;
		if (inSun) { face.m_sunSeconds += dt; face.m_shadeSeconds = 0.0f; }
		else { face.m_shadeSeconds += dt; face.m_sunSeconds = 0.0f; }

		const bool exposed = inSun || face.m_gaugeRate > 0.02f;
		if (exposed)
		{
			face.m_dangerHold = face.dangerHoldSeconds;
			if (gauge >= face.reliefMinGauge) face.m_reliefArmed = true;
		}
		else
		{
			face.m_dangerHold = std::max(0.0f, face.m_dangerHold - dt);
		}

		if (face.m_reliefArmed && !player.m_gameOver && face.m_shadeSeconds >= face.dangerHoldSeconds && face.m_gaugeRate < -0.01f)
		{
			face.m_reliefArmed = false;
			if (face.reactionsEnabled) face.React(PlayerFaceExpression::Relaxed, face.reliefSeconds);
		}
		if (gauge <= 0.0f) face.m_reliefArmed = false;
	}

	// プレイヤーの状況から、自動の表情を決める。
	PlayerFaceExpression ResolveAutoExpression(ECS::cmp_PlayerFace& face, const cmp_Player& player, float dt)
	{
		const PlayerActionState state = player.m_actionState;
		const int stateInt = static_cast<int>(state);
		if (!face.m_stateInitialized)
		{
			face.m_stateInitialized = true;
			face.m_prevActionState = stateInt;
		}
		const bool inJump = (state == PlayerActionState::Jump);
		const bool wasJump = (face.m_prevActionState == static_cast<int>(PlayerActionState::Jump));
		if (wasJump && !inJump) face.m_landRemaining = face.landSeconds;
		face.m_prevActionState = stateInt;
		face.m_landRemaining = std::max(0.0f, face.m_landRemaining - dt);

		if (inJump && player.m_verticalVelocity < 0.0f && !player.m_runtimeGliding) face.m_fallSeconds += dt;
		else face.m_fallSeconds = 0.0f;

		if (state == PlayerActionState::Wait) face.m_idleSeconds += dt;
		else face.m_idleSeconds = 0.0f;

		// ---- 危険（消失ゲージ・日向・夜）----
		// 危険かどうかは UpdateExposure がまとめた値で見る（一瞬「影」と判定されても顔が戻らない）。
		const float gauge = std::isfinite(player.m_disappearanceGauge) ? player.m_disappearanceGauge : 0.0f;
		const bool danger = face.m_dangerHold > 0.0f;
		if (player.m_nightDangerActive || (danger && gauge >= face.painGauge))
			return PlayerFaceExpression::Pain;

		const bool nearEdge = face.worriedEdgeMargin > 0.0f && player.m_shadow && player.m_shadowMapQueryResultValid &&
			player.m_shadowSafetyMargin < face.worriedEdgeMargin;
		if ((danger && (face.worriedInSunlight || gauge >= face.worriedGauge)) ||
			player.m_nightWarningActive || player.m_inDangerZone || nearEdge)
			return PlayerFaceExpression::Worried;

		// ---- ちょっとした反応（鍵・チェックポイント・壁・ほっとした）----
		if (face.m_reactionRemaining > 0.0f) return face.m_reaction;

		// ---- 動き ----
		if (face.m_landRemaining > 0.0f) return PlayerFaceExpression::Land;
		if (inJump)
		{
			if (player.m_runtimeGliding) return PlayerFaceExpression::Relaxed;
			if (player.m_verticalVelocity >= 0.0f) return PlayerFaceExpression::Excited;
			if (face.longFallSeconds > 0.0f && face.m_fallSeconds >= face.longFallSeconds) return PlayerFaceExpression::Surprised;
			return PlayerFaceExpression::Excited;
		}
		if (face.idleSleepSeconds > 0.0f && face.m_idleSeconds >= face.idleSleepSeconds) return PlayerFaceExpression::Sleep;
		if (face.idleRelaxSeconds > 0.0f && face.m_idleSeconds >= face.idleRelaxSeconds) return PlayerFaceExpression::Relaxed;
		return PlayerFaceExpression::Normal;
	}

	// 表情を決める（優先順は sys_PlayerFace.h）。
	PlayerFaceExpression UpdateFace(ECS::World& world, ECS::Entity e, ECS::cmp_PlayerFace& face, const cmp_Player& player, float dt)
	{
		UpdateExposure(face, player, dt);
		WatchReactions(world, e, face, player, dt);

		if (face.m_overrideActive && face.m_overrideRemaining > 0.0f)
		{
			face.m_overrideRemaining -= dt;
			if (face.m_overrideRemaining <= 0.0f) face.ClearOverride();
		}

		face.m_auto = face.autoExpression ? ResolveAutoExpression(face, player, dt) : PlayerFaceExpression::Normal;

		PlayerFaceExpression target = face.m_auto;
		bool immediate = false;
		if (face.m_overrideActive && face.m_overrideBeatsResult) { target = face.m_override; immediate = true; }
		else if (player.m_gameOver) { target = PlayerFaceExpression::Dead; immediate = true; }
		else if (player.m_goal) { target = PlayerFaceExpression::Happy; immediate = true; }
		else if (face.m_overrideActive) { target = face.m_override; immediate = true; }

		face.m_currentSeconds += dt;
		if (target != face.m_current && (immediate || face.m_currentSeconds >= face.minHoldSeconds))
		{
			face.m_current = target;
			face.m_currentSeconds = 0.0f;
		}

		// まばたきは通常顔の時だけ、表示の上に重ねる（いまの表情そのものは変えない）。
		const bool closed = TickBlink(face, dt);
		if (closed && face.m_current == PlayerFaceExpression::Normal) return PlayerFaceExpression::Blink;
		return face.m_current;
	}

	// 顔パーツの UV offset を表情のセルへ合わせる。
	void ApplyExpression(ECS::World& world, ECS::Entity e, ECS::cmp_PlayerFace& face, PlayerFaceExpression expression)
	{
		auto* renderer = world.Get<ECS::cmp_ModelRenderer>(e);
		if (!renderer)
		{
			face.m_status = "cmp_ModelRenderer がありません";
			return;
		}
		ModelData* raw = renderer->GetModelDataRaw();
		if (!raw)
		{
			face.m_status = "モデルの読み込み待ち";
			face.m_appliedModel = nullptr;
			return;
		}
		const int part = PlayerFaceAtlas::ResolveFacePart(*raw, face.facePartIndex);
		if (part < 0)
		{
			// 顔パーツが無い古いモデルでは、体へ当ててしまわないよう何もしない。
			face.m_status = face.facePartIndex < 0
				? "顔パーツがありません（gost/make_player_face.py でモデルを作り直してください）"
				: "顔パーツ番号がモデルのパーツ数を超えています";
			return;
		}

		int cell = static_cast<int>(expression);
		if (cell < 0 || cell >= face.atlasColumns * face.atlasRows) cell = 0;
		if (raw == face.m_appliedModel && part == face.m_appliedPart && cell == face.m_appliedCell) return;

		// 同じモデルを使う他のEntity（タイトルのゴースト等）へ表情が移らないよう、このEntity専用のデータにする。
		std::shared_ptr<ModelData> data = renderer->EnsureEditableModelData();
		if (!data) return;
		if (!PlayerFaceAtlas::ApplyCell(*data, part, cell, face.atlasColumns, face.atlasRows)) return;

		face.m_appliedModel = data.get();
		face.m_appliedPart = part;
		face.m_appliedCell = cell;
		face.m_status = std::string("顔パーツ ") + std::to_string(part) + " / セル " + std::to_string(cell);
	}
}

class ECS::sys_PlayerFace::Impl
{
public:
	bool wasSimulating = false;
	const void* world = nullptr;
	uint64_t sceneSerial = 0;
};

ECS::sys_PlayerFace::sys_PlayerFace()
	: m_impl(std::make_unique<Impl>())
{
}

ECS::sys_PlayerFace::~sys_PlayerFace() = default;

void ECS::sys_PlayerFace::PreDraw(ECS::World& world)
{
	if (world.IsInitializationPass()) return;

	Impl& m = *m_impl;
	const bool simulating = ShouldRunGameSimulationSafe();
	const uint64_t serial = SceneManager::Instance().GetSceneChangeSerial();
	const bool reset = (simulating != m.wasSimulating) || m.world != &world || m.sceneSerial != serial;
	m.wasSimulating = simulating;
	m.world = &world;
	m.sceneSerial = serial;

	// F3 の Editor Play Pause 中は表情も止める。
	const float dt = GamePauseState::IsEditorPlayPaused() ? 0.0f : RealDeltaSeconds();

	world.ViewAll<cmp_Player>([&](ECS::Entity e, cmp_Player& player)
		{
			ECS::cmp_PlayerFace* face = world.Get<ECS::cmp_PlayerFace>(e);
			if (!face)
			{
				// Edit 中は勝手に付けない（シーンが変更扱いになるため）。顔パーツの既定UVは通常顔なのでそのままでよい。
				if (!simulating) return;
				// cmp_Player とは別の Storage なので、走査中に足しても走査は崩れない。
				face = world.Emplace<ECS::cmp_PlayerFace>(e);
				if (!face) return;
			}
			if (reset) face->ResetRuntime();
			if (!face->enabled)
			{
				ApplyExpression(world, e, *face, PlayerFaceExpression::Normal);
				return;
			}

			PlayerFaceExpression shown = PlayerFaceExpression::Normal;
			if (simulating)
			{
				shown = UpdateFace(world, e, *face, player, dt);
			}
			else
			{
				face->m_current = face->editorPreview >= 0
					? static_cast<PlayerFaceExpression>(face->editorPreview)
					: PlayerFaceExpression::Normal;
				shown = face->m_current;
			}
			ApplyExpression(world, e, *face, shown);
		});
}

namespace HRGen_sys_PlayerFace
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_PlayerFace);

	enum class NodeAction : int
	{
		// 表情を指定する（秒数が 0 なら「自動へ戻す」まで続く）。
		Set = 0,
		// ノードの指定をやめて、自動の表情へ戻す。
		Clear,
	};

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<sys_PlayerFace>();
	}

	static ECS::cmp_PlayerFace* FindOrAddFace(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.world) return nullptr;
		if (!context.world->Has<cmp_Player>(context.entity)) return nullptr;
		auto* face = context.world->Get<ECS::cmp_PlayerFace>(context.entity);
		if (!face) face = context.world->Emplace<ECS::cmp_PlayerFace>(context.entity);
		return face;
	}

	static void ConfigureNode(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Player Face";
		node.cooldownSeconds = 0.0f;
		if (!node.params.is_object()) node.params = Json::object();
		if (!node.params.contains("action")) node.params["action"] = static_cast<int>(NodeAction::Set);
		if (!node.params.contains("expression")) node.params["expression"] = static_cast<int>(PlayerFaceExpression::Happy);
		if (!node.params.contains("seconds")) node.params["seconds"] = 1.5f;
		if (!node.params.contains("beatsResult")) node.params["beatsResult"] = false;
	}

	static void DrawNode(Debug::NodeGraph::FunctionContext& context)
	{
		ImGui::TextWrapped("プレイヤーの表情を指定します。秒数が 0 なら「自動へ戻す」を実行するまで続きます。");
		if (context.node)
		{
			int action = std::clamp(context.node->GetParam<int>("action", 0), 0, 1);
			const char* actions[] = { "表情を指定する", "自動の表情へ戻す" };
			if (ImGui::Combo("操作###Action", &action, actions, IM_ARRAYSIZE(actions)))
				context.node->SetParam("action", action);

			ImGui::BeginDisabled(action != static_cast<int>(NodeAction::Set));
			const int count = static_cast<int>(PlayerFaceExpression::Count);
			int expression = std::clamp(context.node->GetParam<int>("expression", 0), 0, count - 1);
			if (ImGui::BeginCombo("表情###Expression", PlayerFaceExpressionLabel(static_cast<PlayerFaceExpression>(expression))))
			{
				for (int i = 0; i < count; ++i)
				{
					if (ImGui::Selectable(PlayerFaceExpressionLabel(static_cast<PlayerFaceExpression>(i)), expression == i))
						context.node->SetParam("expression", i);
				}
				ImGui::EndCombo();
			}
			float seconds = context.node->GetParam<float>("seconds", 1.5f);
			if (ImGui::DragFloat("秒数（0=ずっと）###Seconds", &seconds, 0.05f, 0.0f, 600.0f, "%.2f"))
				context.node->SetParam("seconds", std::max(0.0f, seconds));
			bool beatsResult = context.node->GetParam<bool>("beatsResult", false);
			if (ImGui::Checkbox("ゲームオーバー/クリアの顔より優先###BeatsResult", &beatsResult))
				context.node->SetParam("beatsResult", beatsResult);
			ImGui::EndDisabled();
		}

		auto* face = context.world ? context.world->Get<ECS::cmp_PlayerFace>(context.entity) : nullptr;
		ImGui::SeparatorText("実行時");
		if (!face)
		{
			ImGui::TextWrapped("cmp_PlayerFace は Play 開始時にプレイヤーへ自動で付きます。");
			return;
		}
		ImGui::Text("いまの表情: %s", PlayerFaceExpressionLabel(face->m_current));
	}

	static void ExecuteNode(Debug::NodeGraph::FunctionContext& context)
	{
		auto* face = FindOrAddFace(context);
		if (!face)
		{
			Debug::Logger::Instance().Info("NodeGraph", "Player.Face failed: cmp_Player is missing.");
			return;
		}
		const int action = context.node ? std::clamp(context.node->GetParam<int>("action", 0), 0, 1) : 0;
		if (action == static_cast<int>(NodeAction::Clear))
		{
			face->ClearOverride();
			return;
		}
		const int count = static_cast<int>(PlayerFaceExpression::Count);
		const int expression = context.node ? std::clamp(context.node->GetParam<int>("expression", 0), 0, count - 1) : 0;
		float seconds = context.node ? context.node->GetParam<float>("seconds", 1.5f) : 1.5f;
		if (!std::isfinite(seconds)) seconds = 0.0f;
		const bool beatsResult = context.node ? context.node->GetParam<bool>("beatsResult", false) : false;
		face->SetOverride(static_cast<PlayerFaceExpression>(expression), std::max(0.0f, seconds), beatsResult);
	}

	static void RegisterNodeFunctions(uint64_t ownerId)
	{
		Debug::NodeGraph::NodeGraphFunctionRegistry::Instance().RegisterRaw(
			"Player.Face",
			"Player Face",
			"Player / Presentation",
			"プレイヤーの表情を指定、または自動の表情へ戻します。ステージ演出・チュートリアル・ギミックの反応などに使います。",
			110,
			ownerId,
			&ConfigureNode,
			&DrawNode,
			&ExecuteNode,
			nullptr,
			"cmp_Player");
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

void Register_sys_PlayerFace(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_PlayerFace, 986, &HRGen_sys_PlayerFace::InstallFeature);
	}

	HRGen_sys_PlayerFace::RegisterNodeFunctions(ownerId);
	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_PlayerFace, &HRGen_sys_PlayerFace::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_PlayerFace::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_PlayerFace::kTypeKey);
		host.Log(message.c_str());
	}
}
