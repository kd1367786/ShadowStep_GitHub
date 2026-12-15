#include "Pch.h"
#include "Scr/Game/Stage/cmp_GpuMoteField.h"
#include <imgui_stdlib.h>

#include "Framework/Core/Logger.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Scr/Common/Particle/ParticleEmitterCommon.h"
#include "Scr/Game/Presentation/PresentationRuntime.h"

using namespace DirectX;

namespace
{
	constexpr int kMaxMotes = 1200;
	// プレイヤーの胸の高さ。粒を押しのける中心。
	constexpr float kChestHeight = 0.9f;
	// 1フレームでこれより大きく動いたら、ワープ（リスタート・チェックポイント）とみなす。
	constexpr float kTeleportDistance = 3.0f;

	// 色は4色に絞る。宇宙背景の星雲（青紫）に、金と水色が映える。
	const XMFLOAT4 kPalette[4] = {
		XMFLOAT4(1.00f, 0.80f, 0.46f, 1.0f), // 金
		XMFLOAT4(0.52f, 0.88f, 1.00f, 1.0f), // 水色
		XMFLOAT4(0.78f, 0.62f, 1.00f, 1.0f), // 藤色
		XMFLOAT4(1.00f, 0.62f, 0.78f, 1.0f), // 桃
	};
	// 粒の色の出やすさ（合計1）。金と水色を主役にする。
	constexpr float kPaletteWeights[4] = { 0.42f, 0.34f, 0.14f, 0.10f };

	XMFLOAT3 Add(const XMFLOAT3& a, const XMFLOAT3& b) { return XMFLOAT3(a.x + b.x, a.y + b.y, a.z + b.z); }
	XMFLOAT3 Sub(const XMFLOAT3& a, const XMFLOAT3& b) { return XMFLOAT3(a.x - b.x, a.y - b.y, a.z - b.z); }
	XMFLOAT3 Scale(const XMFLOAT3& a, float s) { return XMFLOAT3(a.x * s, a.y * s, a.z * s); }
	float Length(const XMFLOAT3& a) { return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z); }
	float Finite(float v, float fallback) { return std::isfinite(v) ? v : fallback; }

	ScreenParticleRenderer& Renderer() { return ShaderManager::Instance().ScreenParticles(); }
}

// =====================================================================
// コンポーネント
// =====================================================================
void ECS::cmp_GpuMoteField::Shockwave(const XMFLOAT3& at, float strength, float radius)
{
	if (!std::isfinite(strength) || !std::isfinite(radius) || radius <= 0.0f) return;
	if (pendingShockCount >= 4)
	{
		// 1フレームに5回以上は来ないはずだが、来たら一番古いものを捨てる。
		for (int i = 1; i < 4; ++i) pendingShocks[i - 1] = pendingShocks[i];
		pendingShockCount = 3;
	}
	pendingShocks[pendingShockCount++] = PendingShock{ at, strength, radius };
}

void ECS::cmp_GpuMoteField::SaveData(Json& json) const
{
	json["version"] = 1;
	json["enabled"] = enabled;
	json["count"] = count;
	json["fieldRadius"] = fieldRadius;
	json["fieldHeight"] = fieldHeight;
	json["sizeScale"] = sizeScale;
	json["brightness"] = brightness;
	json["interaction"] = interaction;
	json["interactionRadius"] = interactionRadius;
	json["timeReact"] = timeReact;
	json["occlusion"] = occlusion;
	json["texturePath"] = texturePath;
}

void ECS::cmp_GpuMoteField::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	count = std::clamp(json.value("count", count), 0, kMaxMotes);
	fieldRadius = std::clamp(Finite(json.value("fieldRadius", fieldRadius), 16.0f), 2.0f, 60.0f);
	fieldHeight = std::clamp(Finite(json.value("fieldHeight", fieldHeight), 7.0f), 1.0f, 40.0f);
	sizeScale = std::clamp(Finite(json.value("sizeScale", sizeScale), 1.0f), 0.01f, 10.0f);
	brightness = std::clamp(Finite(json.value("brightness", brightness), 1.0f), 0.0f, 10.0f);
	interaction = std::clamp(Finite(json.value("interaction", interaction), 1.0f), 0.0f, 10.0f);
	interactionRadius = std::clamp(Finite(json.value("interactionRadius", interactionRadius), 2.8f), 0.1f, 20.0f);
	timeReact = json.value("timeReact", timeReact);
	occlusion = json.value("occlusion", occlusion);
	if (json.contains("texturePath") && json["texturePath"].is_string()) texturePath = json["texturePath"].get<std::string>();
}

void ECS::cmp_GpuMoteField::ExposeToEditor()
{
	ImGui::TextWrapped("空中を漂う光の粒（GPUパーティクル）。プレイヤーのまわりに浮かび、近くを通ると押しのけられて光ります。");
	ImGui::TextDisabled("ジャンプ・着地の衝撃波は NodeGraph の Particle.MoteShockwave ノードで出します。");
	if (!Renderer().IsReady())
		ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.3f, 1.0f), "この環境ではGPUの経路を初期化できなかったため描かれません。");
	ImGui::Checkbox("有効###Enabled", &enabled);
	ImGui::SliderInt("粒の数###Count", &count, 0, kMaxMotes);
	ImGui::DragFloat("広がり（横）###FieldRadius", &fieldRadius, 0.1f, 2.0f, 60.0f, "%.1f m");
	ImGui::DragFloat("広がり（縦）###FieldHeight", &fieldHeight, 0.1f, 1.0f, 40.0f, "%.1f m");
	ImGui::DragFloat("粒の大きさ###SizeScale", &sizeScale, 0.01f, 0.01f, 10.0f, "x%.2f");
	ImGui::DragFloat("明るさ###Brightness", &brightness, 0.01f, 0.0f, 10.0f, "x%.2f");
	ImGui::DragFloat("かき回す強さ###Interaction", &interaction, 0.01f, 0.0f, 10.0f, "x%.2f");
	ImGui::DragFloat("かき回す範囲###InteractionRadius", &interactionRadius, 0.05f, 0.1f, 20.0f, "%.2f m");
	ImGui::Checkbox("時間操作に反応###TimeReact", &timeReact);
	ImGui::SameLine();
	ImGui::Checkbox("壁の裏を隠す（深度）###Occlusion", &occlusion);
	ImGui::InputText("画像###Texture", &texturePath);
	ImGui::Text("粒: %d / 流れ: x%.2f", debugMoteCount, debugTimeScale);
	if (ImGui::Button("衝撃波を試す###TestShock"))
	{
		// 位置はシステムが次のフレームにプレイヤーの足元へ置き換える。
		Shockwave(XMFLOAT3(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f), 4.0f, 3.5f);
	}
}

// =====================================================================
// システム
// =====================================================================
namespace ECS
{
	class sys_GpuMoteField final : public ISystem
	{
	public:
		~sys_GpuMoteField() override
		{
			for (auto& [key, rt] : m_runtimes) DestroyPool(rt);
			m_runtimes.clear();
			ParticleEmitterRuntime::DeferRelease(std::shared_ptr<void>(m_texture));
		}

		SystemPhaseMask GetPhaseMask() const override
		{
			return PhaseBit(SystemPhase::PreDraw) | PhaseBit(SystemPhase::Sprite2D);
		}

		void PreDraw(World& world) override
		{
			const bool running = ParticleEmitterRuntime::ShouldRunGame() && !world.IsInitializationPass();
			// F3 の Editor Play Pause 中は即座に、ポーズ・リトライの幕の間はなめらかに止める。
			const float dt = ParticleEmitterRuntime::GameplayDeltaSeconds(&world);
			m_presentationAlpha = PresentationRuntime::GameplayFxAlpha(&world);
			++m_frame;

			const Camera* camera = Camera::GetActiveCamera();
			XMFLOAT3 cameraForward(0.0f, 0.0f, 1.0f);
			if (camera)
			{
				const auto& m = camera->GetCameraMatrix();
				cameraForward = XMFLOAT3(m._31, m._32, m._33);
			}

			world.View<cmp_GpuMoteField>([&](Entity entity, cmp_GpuMoteField& field)
				{
					const uint64_t key = (static_cast<uint64_t>(entity.index) << 32) | entity.generation;
					if (!running || !field.enabled || !camera)
					{
						// Edit中は何も出さない。Playを止めた瞬間に粒が残らないよう全部消す。
						auto it = m_runtimes.find(key);
						if (it != m_runtimes.end()) { DestroyPool(it->second); m_runtimes.erase(it); }
						field.pendingShockCount = 0;
						return;
					}
					Runtime& rt = m_runtimes[key];
					rt.lastSeenFrame = m_frame;

					// プレイヤー（この ECS オブジェクト）の位置と速さ。
					const XMFLOAT3 pos = ParticleEmitterRuntime::WorldPositionOf(world, entity);
					bool teleported = !rt.hasPrev;
					if (rt.hasPrev && dt > 1.0e-5f)
					{
						const XMFLOAT3 delta = Sub(pos, rt.playerPos);
						if (Length(delta) > kTeleportDistance)
						{
							teleported = true;
							rt.playerVelocity = XMFLOAT3(0.0f, 0.0f, 0.0f);
						}
						else
						{
							// 1フレームの差は揺れるので少しならす。
							const XMFLOAT3 raw = Scale(delta, 1.0f / dt);
							const float a = (std::min)(1.0f, dt * 18.0f);
							rt.playerVelocity = Add(rt.playerVelocity, Scale(Sub(raw, rt.playerVelocity), a));
						}
					}
					(void)teleported;
					rt.playerPos = pos;
					rt.hasPrev = true;

					// 時間操作（早送りで速く流れ、巻き戻しで逆へ流れ、停止で止まる）。
					float target = 1.0f;
					if (field.timeReact)
					{
						if (GamePauseState::IsTimeRewinding()) target = -3.0f;
						else if (GamePauseState::IsTimeFastForwarding()) target = 4.0f;
						else if (GamePauseState::IsTimePaused()) target = 0.0f;
					}
					rt.timeScale += (target - rt.timeScale) * (std::min)(1.0f, dt * 5.0f);
					rt.flowTime += dt * rt.timeScale;
					rt.time += dt;
					rt.pendingDt = (std::min)(rt.pendingDt + dt, 0.1f);
					rt.pendingFlowDt += dt * rt.timeScale;
					rt.pendingFlowDt = std::clamp(rt.pendingFlowDt, -0.4f, 0.4f);

					// 箱の中心。プレイヤーより少しカメラの向いている側へずらし、見えている側に粒を多く置く。
					const XMFLOAT3 ext((std::max)(field.fieldRadius, 2.0f), (std::max)(field.fieldHeight, 1.0f), (std::max)(field.fieldRadius, 2.0f));
					XMFLOAT3 center = pos;
					center.y += 1.5f;
					XMFLOAT3 f(cameraForward.x, 0.0f, cameraForward.z);
					const float len = Length(f);
					if (len > 1.0e-3f) center = Add(center, Scale(f, ext.x * 0.35f / len));

					const int count = std::clamp(field.count, 0, kMaxMotes);
					// 箱の外まで飛んだら（ステージの最初・リスタート）、数を変えたら、まいた粒をまき直す。
					if (!rt.seeded || count != rt.seededCount || Length(Sub(center, rt.fieldCenter)) > ext.x * 2.0f)
					{
						rt.needsSeed = true;
						rt.seeded = true;
						rt.seededCount = count;
					}
					rt.fieldCenter = center;
					rt.fieldExtents = ext;

					// NodeGraph から来た衝撃波を受け取る。
					rt.shockCount = 0;
					for (int i = 0; i < field.pendingShockCount && i < 4; ++i)
					{
						XMFLOAT3 at = field.pendingShocks[i].at;
						if (!std::isfinite(at.x)) at = pos;
						rt.shocks[rt.shockCount] = XMFLOAT4(at.x, at.y, at.z, field.pendingShocks[i].strength);
						rt.shockRadius[rt.shockCount] = field.pendingShocks[i].radius;
						++rt.shockCount;
					}
					field.pendingShockCount = 0;
					field.debugMoteCount = count;
					field.debugTimeScale = rt.timeScale;
				});

			for (auto it = m_runtimes.begin(); it != m_runtimes.end();)
			{
				if (it->second.lastSeenFrame != m_frame) { DestroyPool(it->second); it = m_runtimes.erase(it); }
				else ++it;
			}
		}

		void DrawSprite2D(World& world) override
		{
			if (m_runtimes.empty()) return;
			auto& renderer = Renderer();
			if (!renderer.IsReady()) return;
			GlowView view{};
			if (!view.BuildFromActiveCamera()) return;

			world.View<cmp_GpuMoteField>([&](Entity entity, cmp_GpuMoteField& field)
				{
					const uint64_t key = (static_cast<uint64_t>(entity.index) << 32) | entity.generation;
					auto it = m_runtimes.find(key);
					if (it == m_runtimes.end()) return;
					Runtime& rt = it->second;
					Texture* texture = ResolveTexture(field.texturePath);
					if (!texture) return;
					if (rt.pool == ScreenParticleRenderer::kInvalidPool)
					{
						rt.pool = renderer.CreateGpuPool(kMaxMotes, GpuPoolKind::Mote);
						if (rt.pool == ScreenParticleRenderer::kInvalidPool) return;
						rt.needsSeed = true;
					}
					if (rt.needsSeed)
					{
						GpuMoteSeedParams seed{};
						seed.count = static_cast<std::uint32_t>(rt.seededCount);
						seed.center = rt.fieldCenter;
						seed.extents = rt.fieldExtents;
						seed.seed = ++m_seedCounter;
						for (int i = 0; i < 4; ++i) seed.paletteWeights[i] = kPaletteWeights[i];
						renderer.SeedMotePool(rt.pool, seed);
						rt.needsSeed = false;
					}

					// 動かす（Compute Shader）。押しのけ・漂い・回り込み・衝撃波・壁の裏の判定まで GPU で行う。
					GpuMoteSimParams sim{};
					sim.dt = rt.pendingDt;
					sim.flowDt = rt.pendingFlowDt;
					sim.flowTime = rt.flowTime;
					sim.time = rt.time;
					sim.fieldCenter = rt.fieldCenter;
					sim.fieldExtents = rt.fieldExtents;
					sim.hasPlayer = true;
					sim.chest = Add(rt.playerPos, XMFLOAT3(0.0f, kChestHeight, 0.0f));
					sim.playerVelocity = rt.playerVelocity;
					sim.interaction = field.interaction;
					sim.interactionRadius = field.interactionRadius;
					sim.shockCount = static_cast<std::uint32_t>(rt.shockCount);
					for (int i = 0; i < 4; ++i)
					{
						sim.shocks[i] = rt.shocks[i];
						sim.shockRadius[i] = rt.shockRadius[i];
					}
					sim.viewProjection = view.viewProjection;
					sim.proj33 = view.proj33;
					sim.proj43 = view.proj43;
					sim.occlusion = field.occlusion;
					renderer.SimulateMotePool(rt.pool, sim);
					rt.pendingDt = 0.0f;
					rt.pendingFlowDt = 0.0f;
					rt.shockCount = 0;

					// 開始演出・ポーズ・ゲームオーバーの間は、演出の上に出さないよう消す。
					if (m_presentationAlpha > 0.002f)
					{
						GlowDrawParams params{};
						view.FillDrawParams(params);
						params.brightness = (std::max)(field.brightness, 0.0f) * m_presentationAlpha;
						params.sizeScale = (std::max)(field.sizeScale, 0.01f);
						params.time = rt.time;
						params.fieldCenter = rt.fieldCenter;
						params.fieldExtents = rt.fieldExtents;
						params.flowTime = rt.flowTime;
						for (int i = 0; i < 4; ++i) params.palette[i] = kPalette[i];
						renderer.DrawMotePool(rt.pool, *texture, params);
					}
					renderer.EndBatch();
				});
		}

	private:
		struct Runtime
		{
			ScreenParticleRenderer::PoolHandle pool = ScreenParticleRenderer::kInvalidPool;
			bool seeded = false;
			bool needsSeed = true;
			int seededCount = 0;
			XMFLOAT3 fieldCenter{};
			XMFLOAT3 fieldExtents{ 16.0f, 7.0f, 16.0f };
			XMFLOAT3 playerPos{};
			XMFLOAT3 playerVelocity{};
			bool hasPrev = false;
			float timeScale = 1.0f;
			float flowTime = 0.0f;
			float time = 0.0f;
			float pendingDt = 0.0f;
			float pendingFlowDt = 0.0f;
			XMFLOAT4 shocks[4]{};
			float shockRadius[4]{};
			int shockCount = 0;
			uint64_t lastSeenFrame = 0;
		};

		static void DestroyPool(Runtime& rt)
		{
			if (rt.pool == ScreenParticleRenderer::kInvalidPool) return;
			try { Renderer().DestroyGpuPool(rt.pool); }
			catch (...) {}
			rt.pool = ScreenParticleRenderer::kInvalidPool;
		}

		Texture* ResolveTexture(const std::string& path)
		{
			if (path != m_texturePath)
			{
				ParticleEmitterRuntime::DeferRelease(std::shared_ptr<void>(m_texture));
				m_texture = ParticleEmitterRuntime::LoadTexture(path);
				m_texturePath = path;
			}
			return m_texture.get();
		}

		std::unordered_map<uint64_t, Runtime> m_runtimes;
		std::shared_ptr<Texture> m_texture;
		std::string m_texturePath;
		float m_presentationAlpha = 1.0f;
		uint64_t m_frame = 0;
		uint32_t m_seedCounter = 20261009u;
	};
}

// =====================================================================
// NodeGraph: Particle.MoteShockwave
// =====================================================================
namespace HRGen_cmp_GpuMoteFieldNodeGraph
{
	using Debug::NodeGraph::FunctionContext;
	using Debug::NodeGraph::NodeGraphNode;

	// 強さは conditionFloat、半径は moveSpeed に入れる。
	static void Configure(NodeGraphNode& node)
	{
		node.title = "Mote Shockwave";
		node.conditionFloat = 3.0f;
		node.moveSpeed = 3.0f;
		node.cooldownSeconds = 0.0f;
	}

	static void DrawInspector(FunctionContext& context)
	{
		ImGui::TextWrapped("同じECSオブジェクトの cmp_GpuMoteField の漂う光を、この位置（足元）から外へ弾いて光らせます。ジャンプ・着地の瞬間などに使います。");
		if (context.world && context.entity.IsValid() && !context.world->Get<ECS::cmp_GpuMoteField>(context.entity))
			ImGui::TextWrapped("このECSオブジェクトには cmp_GpuMoteField がありません。");
		if (!context.node) return;
		ImGui::DragFloat("強さ", &context.node->conditionFloat, 0.05f, 0.0f, 50.0f);
		ImGui::DragFloat("半径 (m)", &context.node->moveSpeed, 0.05f, 0.1f, 30.0f);
		ImGui::DragFloat("ノード側クールダウン", &context.node->cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
	}

	static void Execute(FunctionContext& context)
	{
		if (!context.world || !context.entity.IsValid() || !context.node) return;
		auto* field = context.world->Get<ECS::cmp_GpuMoteField>(context.entity);
		if (!field)
		{
			Debug::Logger::Instance().Info("NodeGraph", "Mote Shockwave failed: cmp_GpuMoteField is missing.");
			return;
		}
		field->Shockwave(ParticleEmitterRuntime::WorldPositionOf(*context.world, context.entity),
			context.node->conditionFloat, context.node->moveSpeed);
	}
}

namespace HRGen_cmp_GpuMoteField
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_GpuMoteField);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 268;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Effect;

	static bool Has(ECS::World& w, ECS::Entity e) { return w.Has<ECS::cmp_GpuMoteField>(e); }

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e)) w.Emplace<ECS::TransformComponent>(e);
		if (!w.Has<ECS::cmp_GpuMoteField>(e)) w.Emplace<ECS::cmp_GpuMoteField>(e);
	}

	static void Remove(ECS::World& w, ECS::Entity e) { w.Remove<ECS::cmp_GpuMoteField>(e); }

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_GpuMoteField>(e)) c->ExposeToEditor();
	}

	static bool Save(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_GpuMoteField>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_GpuMoteField>(e);
		if (!c) c = w.Emplace<ECS::cmp_GpuMoteField>(e);
		if (c) c->LoadData(in);
	}

	static void InstallSystem(ECS::World& world) { world.AddSystem<ECS::sys_GpuMoteField>(); }
}

void Register_cmp_GpuMoteField(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_GpuMoteField,
		HRGen_cmp_GpuMoteField::kCategory,
		HRGen_cmp_GpuMoteField::kOrder,
		&HRGen_cmp_GpuMoteField::Has,
		&HRGen_cmp_GpuMoteField::Add,
		&HRGen_cmp_GpuMoteField::Remove,
		&HRGen_cmp_GpuMoteField::Draw);

	bool systemRegistered = false;
	if (host.RegisterEcsInstaller)
	{
		// プレイヤーが動いた後で位置を読む。sys_GimmickFx（1020）より先に描いて、ギミックの光を手前に出す（以前の sys_AmbientMotes と同じ順）。
		systemRegistered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_GpuMoteField, 1015, &HRGen_cmp_GpuMoteField::InstallSystem);
	}

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_GpuMoteField::kTypeKey,
		HRGen_cmp_GpuMoteField::kOrder,
		ownerId,
		&HRGen_cmp_GpuMoteField::Has,
		&HRGen_cmp_GpuMoteField::Add,
		&HRGen_cmp_GpuMoteField::Save,
		&HRGen_cmp_GpuMoteField::Load);

	Debug::NodeGraph::NodeGraphFunctionRegistry::Instance().RegisterRaw(
		"Particle.MoteShockwave", "Mote Shockwave", "Particle",
		"cmp_GpuMoteField の漂う光を、この位置から外へ弾いて光らせます（ジャンプ・着地の衝撃波）。",
		50, ownerId,
		&HRGen_cmp_GpuMoteFieldNodeGraph::Configure,
		&HRGen_cmp_GpuMoteFieldNodeGraph::DrawInspector,
		&HRGen_cmp_GpuMoteFieldNodeGraph::Execute,
		nullptr,
		HRGen_cmp_GpuMoteField::kTypeKey);

	// 演出（開始演出・ポーズ・ゲームオーバー）で画面が覆われている間は、Particle Emitter の粒も薄くする。
	ParticleEmitterRuntime::SetPresentationAlphaProvider(&PresentationRuntime::GameplayFxAlpha);
	// ゲームを止めた瞬間に粒がぴたりと止まらないよう、時間の進みもなめらかにする。
	ParticleEmitterRuntime::SetPresentationTimeScaleProvider(&PresentationRuntime::GameplayFxTimeScale);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_GpuMoteField::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_GpuMoteField::kTypeKey);
		host.Log(message.c_str());
		if (systemRegistered) host.Log("Registered HotReload ECS system: sys_GpuMoteField");
	}
}
