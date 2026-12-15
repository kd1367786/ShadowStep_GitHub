#pragma once

#include <cstdint>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <vector>

#include <DirectXMath.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"
#include "Scr/Common/Particle/ScreenParticleSystem.h"
#include "Scr/Common/Particle/WorldParticleSystem.h"

class Texture;

// =====================================================================
// cmp_CpuParticleEmitter / cmp_GpuParticleEmitter の共通部分。
//
// cmp_EffectEmitter と同じく、1つのコンポーネントに名前付きの Cue（粒の出し方）を複数持てる。
// 「いつ出すか」は NodeGraph で決める（Particle.PlayCue / StopCue / BurstCue ノード）。
// 例: プレイヤーの「Walkに入った」→ Play "Trail"、「Jumpに入った」→ Burst "JumpRing"。
// 「どう出すか」（数・速さ・色・画像・CPUかGPUか）はコンポーネントの Cue が持つ。
//
// Cue の空間は2種類。
//  - 画面（Screen2D）: Entity の位置に貼り付き、画面の上を2Dで動く粒（sys_GimmickFx と同じ絵柄）。
//  - ワールド（World3D）: ワールドの中を飛ぶ光の粒（軌跡・輪・霊気）。光の広がり + 芯で描く。
//
// 動かす場所はコンポーネントの型で決まる。
//  - cmp_CpuParticleEmitter: CPUで動かす。ワールドの粒は壁や床で跳ね返せる。数百個まで。
//  - cmp_GpuParticleEmitter: Compute Shader で動かす。跳ね返らない代わりに数千〜数万個でも軽い。
// =====================================================================

struct ParticleEmitterSettings
{
	enum Space : int { Screen2D = 0, World3D = 1 };
	enum Shape : int { Scatter = 0, Ring = 1 };

	int space = Screen2D;
	bool playOnStart = false;     // Play開始時に出し始める（NodeGraph を使わずに常に出す時）
	bool loop = true;             // false なら出し始めのまとめた数だけ出して止まる
	bool previewInEditor = false; // Edit中もシーンビューで動かして確認する
	float ratePerSecond = 24.0f;  // 出し続ける数（/秒）
	float ratePerMeter = 0.0f;    // Entity が動いた距離 1m ごとに出す数（走った跡）
	float minMoveSpeed = 0.0f;    // これより遅い時は距離で出さない（m/秒）
	int burstOnPlay = 0;          // 出し始めた瞬間・Burst ノードで数を指定しない時にまとめて出す数
	int capacity = 1024;          // 同時に生きていられる粒の上限（GPUはプールの大きさ）

	std::string texturePath = "Asset/Texture/MyGame/Effect/Vfx2/Dot.png";
	bool additive = true;         // 画面の粒: 光（加算）。煙や葉など「物」は OFF

	DirectX::XMFLOAT3 offset{ 0.0f, 0.0f, 0.0f }; // Entity からのずれ（ワールド）
	float spawnRadius = 0.1f;     // 出る場所のばらつき（画面: 2Dの単位 / ワールド: m）
	float lifeMin = 0.6f;
	float lifeMax = 1.2f;
	float speedMin = 0.4f;        // 画面: 2Dの単位/秒 / ワールド: 横向きの速さ m/秒
	float speedMax = 1.2f;
	float gravity = 0.0f;         // 画面: 画面下向き / ワールド: 下向き m/秒²（負なら昇る）
	float drag = 0.5f;
	DirectX::XMFLOAT4 colorStart{ 1.0f, 0.9f, 0.6f, 1.0f };
	float colorBoost = 1.0f;      // HDR の明るさ（Bloom に拾わせる時は 1 より上）

	// ---- 画面（Screen2D）だけ ----
	float directionDeg = 90.0f;   // 0: 右, 90: 上
	float spreadDeg = 60.0f;      // 広がり（全幅）
	float sizeStart = 0.25f;
	float sizeEnd = 0.05f;
	float sizeJitter = 0.2f;
	float spinMin = -2.0f;
	float spinMax = 2.0f;
	float fadeIn = 0.1f;
	DirectX::XMFLOAT4 colorEnd{ 1.0f, 0.6f, 0.3f, 0.0f };
	bool alignToVelocity = false;
	float stretch = 0.0f;
	float screenScale = 0.78f;    // 2Dの単位の大きさ（sys_GimmickFx の粒と同じ既定値）

	// ---- ワールド（World3D）だけ ----
	int shape = Scatter;          // Scatter: ばらばらの向き / Ring: まとめて出す時に等間隔の輪
	float spawnHeightMin = 0.0f;  // 出る高さ（Entity の位置 + offset からの m）
	float spawnHeightMax = 0.0f;
	float upSpeedMin = 0.0f;      // 上向きの速さ（m/秒）
	float upSpeedMax = 0.0f;
	float inheritVelocity = 0.0f; // Entity の横の速さを引き継ぐ割合（負なら置いていかれる）
	float radiusMin = 0.025f;     // 光の芯の半径（m）
	float radiusMax = 0.05f;
	int paletteCount = 0;         // 0 なら colorStart。1〜4 なら palette から選ぶ
	DirectX::XMFLOAT4 palette[4]{
		{ 1.00f, 0.80f, 0.46f, 1.0f }, { 0.52f, 0.88f, 1.00f, 1.0f },
		{ 0.78f, 0.62f, 1.00f, 1.0f }, { 1.00f, 0.62f, 0.78f, 1.0f } };
	float whiteMix = 0.0f;        // 白へ寄せる量のばらつき（0..1）
	bool floating = false;        // 空中に漂う光（そよ風に乗る・ゆっくり灯って消える）
	float breeze = 1.0f;          // そよ風の強さ
	float swayMin = 0.0f;         // 揺れの加速度（m/秒²）
	float swayMax = 0.0f;
	float swayFrequencyMin = 0.12f;
	float swayFrequencyMax = 0.30f;
	bool bounce = false;          // 壁や床で跳ね返る（CPUだけ）
	float restitution = 0.55f;
	float brightness = 1.0f;
	float glowSizeScale = 1.0f;
	bool occlusion = true;        // 壁や床の裏の粒を深度で隠す

	void Sanitize();
	void SaveData(Json& json) const;
	void LoadData(const Json& json);
	// gpu: GPU版の説明を出すか
	void DrawEditor(bool gpu);
};

// 名前付きの粒の出し方。NodeGraph からこの名前で呼ぶ。
struct ParticleCue
{
	std::string name = "NewCue";
	ParticleEmitterSettings settings;

	// ---- Runtime only（保存しない） ----
	bool requestPlay = false;
	bool requestStop = false;
	bool requestClear = false;
	int requestBurst = 0;
	bool playing = false;
	bool started = false;
	float emitAccumulator = 0.0f;
	float distanceAccumulator = 0.0f;
	std::size_t debugParticleCount = 0;

	void ResetRuntime()
	{
		requestPlay = requestStop = requestClear = false;
		requestBurst = 0;
		playing = started = false;
		emitAccumulator = 0.0f;
		distanceAccumulator = 0.0f;
		debugParticleCount = 0;
	}
};

// 共通のコンポーネント本体。CPU / GPU は型だけ分ける（保存キー・システムが別になる）。
struct ParticleEmitterComponentBase : public ECS::IComponent
{
	bool enabled = true;
	std::vector<ParticleCue> cues;

	ParticleCue* FindCue(std::string_view name);
	const ParticleCue* FindCue(std::string_view name) const;
	std::string MakeUniqueCueName(std::string_view base) const;
	ParticleCue& AddCue(std::string_view base = "NewCue");

	// ---- ゲーム側・NodeGraph から呼ぶ ----
	bool PlayCue(std::string_view name);
	bool StopCue(std::string_view name);
	// count が 0 以下なら、その Cue の burstOnPlay の数だけ出す。
	bool BurstCue(std::string_view name, int count);
	void StopAllCues();
	void ClearAllParticles();

	void ResetRuntime()
	{
		for (ParticleCue& cue : cues) cue.ResetRuntime();
	}

	void SaveData(Json& json) const override;
	void LoadData(const Json& json) override;

protected:
	void DrawCueListEditor(bool gpu);
};

namespace ParticleEmitterRuntime
{
	// Play中か（Edit中・Play停止中は false）。
	bool ShouldRunGame();
	bool IsPaused();
	float RealDeltaSeconds();
	DirectX::XMFLOAT3 WorldPositionOf(ECS::World& world, ECS::Entity e);
	std::shared_ptr<Texture> LoadTexture(const std::string& path);
	void DeferRelease(std::shared_ptr<void> resource);

	// 演出（開始演出・ポーズ・ゲームオーバー）で画面が覆われている間に粒を薄くする割合。
	// ゲーム固有の判定なので、Game 側が登録する（Common から Game を参照しないため）。
	using AlphaProvider = float (*)(const void* world);
	void SetPresentationAlphaProvider(AlphaProvider provider);
	float PresentationAlpha(const ECS::World* world);
	// ゲームを止めている間（リトライの幕・ポーズ）の粒の時間の進み（0..1）。これもGame側が登録する。
	// 登録されていない時は、以前どおり止めた瞬間に 0 にする。
	void SetPresentationTimeScaleProvider(AlphaProvider provider);
	// 粒を進める dt。F3 の Editor Play Pause は即座に 0、ゲームの停止はなめらかに 0 へ寄せる。
	float GameplayDeltaSeconds(const ECS::World* world);

	// 壁や床で跳ね返すための当たり判定（自分の当たり判定は無視）。budget を使い切ったら当たらない扱い。
	WorldParticleRaycast MakeRaycast(ECS::World& world, ECS::Entity self, int* budget);

	ScreenParticle MakeScreenParticle(const ParticleEmitterSettings& s, const DirectX::XMFLOAT3& anchor, std::mt19937& rng);
	ScreenParticleStyle MakeStyle(const ParticleEmitterSettings& s, const ScreenParticleView& view);
	// ring: まとめて出す時の何番目か / 全部で何個か（輪の等間隔に使う）。ringStart は輪の始まりの角度。
	WorldParticle MakeWorldParticle(const ParticleEmitterSettings& s, const DirectX::XMFLOAT3& anchor,
		const DirectX::XMFLOAT3& entityVelocity, std::mt19937& rng, int ringIndex, int ringCount, float ringStart);
	float Rand(std::mt19937& rng, float lo, float hi);
}

// ---------------------------------------------------------------------
// システム本体（CPU / GPU 共通）。
// ---------------------------------------------------------------------
template <class TComponent, bool kGpu>
class ParticleEmitterSystem final : public ECS::ISystem
{
	using ScreenSystem = std::conditional_t<kGpu, GpuScreenParticleSystem, CpuScreenParticleSystem>;
	using WorldSystem = std::conditional_t<kGpu, GpuWorldParticleSystem, CpuWorldParticleSystem>;

public:
	~ParticleEmitterSystem() override
	{
		m_entities.clear();
		for (auto& [path, texture] : m_textures) ParticleEmitterRuntime::DeferRelease(std::shared_ptr<void>(texture));
		m_textures.clear();
	}

	ECS::SystemPhaseMask GetPhaseMask() const override
	{
		return ECS::PhaseBit(ECS::SystemPhase::PreDraw) | ECS::PhaseBit(ECS::SystemPhase::Sprite2D);
	}

	void PreDraw(ECS::World& world) override
	{
		const bool gameRunning = ParticleEmitterRuntime::ShouldRunGame() && !world.IsInitializationPass();
		const float dt = ParticleEmitterRuntime::GameplayDeltaSeconds(&world);
		++m_frame;
		m_time += dt;
		m_presentationAlpha = ParticleEmitterRuntime::PresentationAlpha(&world);
		// 跳ね返りのレイは1フレームにこの本数まで（以前の sys_AmbientMotes と同じ）。
		int rayBudget = 384;

		world.View<TComponent>([&](ECS::Entity entity, TComponent& emitter)
			{
				const uint64_t key = KeyOf(entity);
				bool anyPreview = false;
				for (const ParticleCue& cue : emitter.cues) anyPreview = anyPreview || cue.settings.previewInEditor;
				const bool active = emitter.enabled && (gameRunning || anyPreview);
				if (!active)
				{
					// Play を止めた・無効にした瞬間に粒を残さない。
					emitter.ResetRuntime();
					m_entities.erase(key);
					return;
				}

				EntityRuntime& er = m_entities[key];
				er.lastSeenFrame = m_frame;
				const DirectX::XMFLOAT3 base = ParticleEmitterRuntime::WorldPositionOf(world, entity);
				UpdateEntityVelocity(er, base, dt);
				const WorldParticleRaycast raycast = kGpu ? WorldParticleRaycast{} : ParticleEmitterRuntime::MakeRaycast(world, entity, &rayBudget);

				for (ParticleCue& cue : emitter.cues)
				{
					ParticleEmitterSettings& s = cue.settings;
					s.Sanitize();
					if (!gameRunning && !s.previewInEditor)
					{
						cue.ResetRuntime();
						er.cues.erase(cue.name);
						continue;
					}
					CueRuntime& cr = er.cues[cue.name];
					cr.lastSeenFrame = m_frame;
					const bool world3D = (s.space == ParticleEmitterSettings::World3D);
					if (world3D && !cr.world) cr.world = std::make_unique<WorldSystem>();
					if (!world3D && !cr.screen) cr.screen = std::make_unique<ScreenSystem>();
					if (cr.world) cr.world->SetCapacity(static_cast<decltype(cr.world->Capacity())>(s.capacity));
					if (cr.screen) cr.screen->SetCapacity(static_cast<decltype(cr.screen->Capacity())>(s.capacity));

					if (!cue.started)
					{
						cue.started = true;
						cue.playing = s.playOnStart;
						if (s.playOnStart && s.burstOnPlay > 0) cue.requestBurst += s.burstOnPlay;
					}
					if (cue.requestClear)
					{
						if (cr.world) cr.world->Clear();
						if (cr.screen) cr.screen->Clear();
						cue.requestClear = false;
					}
					if (cue.requestPlay)
					{
						if (!cue.playing && s.burstOnPlay > 0) cue.requestBurst += s.burstOnPlay;
						cue.playing = true;
						cue.requestPlay = false;
					}
					if (cue.requestStop) { cue.playing = false; cue.requestStop = false; cue.distanceAccumulator = 0.0f; }

					const DirectX::XMFLOAT3 anchor(base.x + s.offset.x, base.y + s.offset.y, base.z + s.offset.z);
					const int burst = (std::min)(cue.requestBurst, s.capacity);
					cue.requestBurst = 0;
					int continuous = 0;
					if (cue.playing && s.loop && dt > 0.0f)
					{
						cue.emitAccumulator += s.ratePerSecond * dt;
						if (s.ratePerMeter > 0.0f && !er.teleported)
						{
							const float hSpeed = std::sqrt(er.velocity.x * er.velocity.x + er.velocity.z * er.velocity.z);
							if (hSpeed >= s.minMoveSpeed) cue.distanceAccumulator += hSpeed * dt * s.ratePerMeter;
							else cue.distanceAccumulator = 0.0f;
						}
						const int n = static_cast<int>(cue.emitAccumulator);
						const int m = static_cast<int>(cue.distanceAccumulator);
						cue.emitAccumulator -= static_cast<float>(n);
						cue.distanceAccumulator -= static_cast<float>(m);
						continuous = (std::min)(n + m, s.capacity);
					}
					if (cue.playing && !s.loop) cue.playing = false;

					const float ringStart = ParticleEmitterRuntime::Rand(er.rng, 0.0f, DirectX::XM_2PI);
					for (int i = 0; i < burst + continuous; ++i)
					{
						const bool inBurst = i < burst;
						if (world3D)
						{
							cr.world->Add(ParticleEmitterRuntime::MakeWorldParticle(s, anchor, er.velocity, er.rng,
								inBurst ? i : 0, inBurst ? burst : 0, ringStart));
						}
						else
						{
							cr.screen->Add(ParticleEmitterRuntime::MakeScreenParticle(s, anchor, er.rng));
						}
					}

					if (cr.world) StepWorld(*cr.world, dt, s, raycast);
					if (cr.screen) StepScreen(*cr.screen, dt);
					cue.debugParticleCount = (cr.world ? Count(*cr.world) : 0) + (cr.screen ? Count(*cr.screen) : 0);
				}

				// 消えた Cue の分を片付ける。
				for (auto it = er.cues.begin(); it != er.cues.end();)
				{
					if (it->second.lastSeenFrame != m_frame) it = er.cues.erase(it);
					else ++it;
				}
			});

		// コンポーネントが外れた・Entity が消えた分を片付ける。
		for (auto it = m_entities.begin(); it != m_entities.end();)
		{
			if (it->second.lastSeenFrame != m_frame) it = m_entities.erase(it);
			else ++it;
		}
	}

	void DrawSprite2D(ECS::World& world) override
	{
		if (m_entities.empty()) return;
		ScreenParticleView screenView{};
		if (!screenView.BuildFromActiveCamera()) return;
		screenView.alphaScale = m_presentationAlpha;
		GlowView glowView{};
		const bool glowReady = glowView.BuildFromActiveCamera();

		world.View<TComponent>([&](ECS::Entity entity, TComponent& emitter)
			{
				const auto eit = m_entities.find(KeyOf(entity));
				if (eit == m_entities.end()) return;
				for (const ParticleCue& cue : emitter.cues)
				{
					const auto cit = eit->second.cues.find(cue.name);
					if (cit == eit->second.cues.end()) continue;
					const ParticleEmitterSettings& s = cue.settings;
					Texture* texture = ResolveTexture(s.texturePath);
					if (!texture) continue;

					if (cit->second.screen)
					{
						ScreenParticleDrawPass pass{};
						pass.key = 0;
						pass.texture = texture;
						pass.additive = s.additive;
						pass.style = ParticleEmitterRuntime::MakeStyle(s, screenView);
						cit->second.screen->Draw(screenView, &pass, 1);
					}
					if (cit->second.world && glowReady)
					{
						WorldGlowStyle style{};
						style.brightness = s.brightness * m_presentationAlpha;
						style.sizeScale = s.glowSizeScale;
						style.occlusion = s.occlusion;
						DrawWorld(*cit->second.world, glowView, *texture, style, s.breeze);
					}
				}
			});
	}

private:
	struct CueRuntime
	{
		std::unique_ptr<ScreenSystem> screen;
		std::unique_ptr<WorldSystem> world;
		uint64_t lastSeenFrame = 0;
	};

	struct EntityRuntime
	{
		std::unordered_map<std::string, CueRuntime> cues;
		std::mt19937 rng{ 0x5eed1234u };
		DirectX::XMFLOAT3 lastPosition{};
		DirectX::XMFLOAT3 velocity{};
		bool hasLast = false;
		bool teleported = true;
		uint64_t lastSeenFrame = 0;
	};

	static uint64_t KeyOf(ECS::Entity e)
	{
		return (static_cast<uint64_t>(e.index) << 32) | static_cast<uint64_t>(e.generation);
	}

	// Entity の速さ（走った跡・速さの引き継ぎに使う）。1フレームの差は揺れるので少しならす。
	static void UpdateEntityVelocity(EntityRuntime& er, const DirectX::XMFLOAT3& pos, float dt)
	{
		er.teleported = !er.hasLast;
		if (er.hasLast && dt > 1.0e-5f)
		{
			const DirectX::XMFLOAT3 d(pos.x - er.lastPosition.x, pos.y - er.lastPosition.y, pos.z - er.lastPosition.z);
			const float len = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
			if (len > 3.0f)
			{
				// ワープ（リスタート・チェックポイント）。
				er.teleported = true;
				er.velocity = DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f);
			}
			else
			{
				const float a = (std::min)(1.0f, dt * 18.0f);
				er.velocity.x += (d.x / dt - er.velocity.x) * a;
				er.velocity.y += (d.y / dt - er.velocity.y) * a;
				er.velocity.z += (d.z / dt - er.velocity.z) * a;
			}
		}
		er.lastPosition = pos;
		er.hasLast = true;
	}

	void StepWorld(CpuWorldParticleSystem& p, float dt, const ParticleEmitterSettings& s, const WorldParticleRaycast& raycast)
	{
		p.Simulate(dt, m_time, s.breeze, s.bounce ? &raycast : nullptr);
	}
	void StepWorld(GpuWorldParticleSystem& p, float dt, const ParticleEmitterSettings&, const WorldParticleRaycast&) { p.Advance(dt); }
	static void StepScreen(CpuScreenParticleSystem& p, float dt) { p.Simulate(dt); }
	static void StepScreen(GpuScreenParticleSystem& p, float dt) { p.Advance(dt); }
	static std::size_t Count(const CpuScreenParticleSystem& p) { return p.Count(); }
	static std::size_t Count(const GpuScreenParticleSystem& p) { return p.ApproxCount(); }
	static std::size_t Count(const CpuWorldParticleSystem& p) { return p.Count(); }
	static std::size_t Count(const GpuWorldParticleSystem& p) { return p.ApproxCount(); }
	static void DrawWorld(CpuWorldParticleSystem& p, const GlowView& v, Texture& t, const WorldGlowStyle& st, float) { p.Draw(v, t, st); }
	static void DrawWorld(GpuWorldParticleSystem& p, const GlowView& v, Texture& t, const WorldGlowStyle& st, float breeze) { p.Draw(v, t, st, breeze); }

	Texture* ResolveTexture(const std::string& path)
	{
		if (path.empty()) return nullptr;
		auto it = m_textures.find(path);
		if (it == m_textures.end())
		{
			it = m_textures.emplace(path, ParticleEmitterRuntime::LoadTexture(path)).first;
		}
		return it->second.get();
	}

	std::unordered_map<uint64_t, EntityRuntime> m_entities;
	std::unordered_map<std::string, std::shared_ptr<Texture>> m_textures;
	uint64_t m_frame = 0;
	float m_time = 0.0f;
	float m_presentationAlpha = 1.0f;
};
