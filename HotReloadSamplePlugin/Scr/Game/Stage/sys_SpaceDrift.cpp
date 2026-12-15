#include "Pch.h"
#include "sys_SpaceDrift.h"
#include "Framework/Core/ExceptionDiagnostics.h"
#include "Framework/Core/AppMath.h"

#include "Framework/Runtime/GamePauseState.h"
#include "Scr/Game/Player/cmp_Player.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Game/Stage/StageProgressContext.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/Core/Logger.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"

namespace
{
	using Vec3 = Math::Vector3;
	constexpr float kPi = kAppPi;
	constexpr float kTwoPi = 2.0f * kPi;

	constexpr int kRockModels = 6;
	constexpr int kIsleModels = 2;

	enum class Kind { Belt, Isle, Stream };

	struct Drifter
	{
		ECS::Entity entity{};
		Kind kind = Kind::Belt;
		float scale = 1.0f;
		// 帯・浮島: 中心のまわりを回る
		float radius = 100.0f;
		float angle = 0.0f;
		float angSpeed = 0.0f;
		float height = 0.0f;
		// 流れる破片: 直線で横切る
		Vec3 origin{};
		Vec3 dir{};
		float travel = 0.0f;
		float span = 160.0f;
		float speed = 4.0f;
		// 共通: 自転と上下の揺れ
		Vec3 spinAxis{ 0.0f, 1.0f, 0.0f };
		float spinSpeed = 0.1f;
		float spin = 0.0f;
		float bobAmp = 0.0f;
		float bobFreq = 0.1f;
		float bobPhase = 0.0f;
		float growIn = 0.0f; // 出てくる時に 0 から大きくなる
	};

	struct Runtime
	{
		ECS::World* world = nullptr;
		uint64_t serial = 0;
		bool spawned = false;
		Vec3 center{};
		std::vector<Drifter> drifters;
		std::mt19937 rng{ 20261014u };
		float timeFactor = 1.0f; // 時間操作に合わせた進み方（なめらかに追う）
		float clock = 0.0f;      // 時間操作込みの経過秒
	};

	Runtime& R()
	{
		static Runtime runtime;
		return runtime;
	}

	float Rand(float lo, float hi)
	{
		std::uniform_real_distribution<float> d(lo, hi);
		return d(R().rng);
	}

	bool IsAlive(ECS::World& world, ECS::Entity e) { return e.IsValid() && world.IsAlive(e); }

	// このシステムの状態は1つだけなので、今のシーンの World でだけ動かす。
	// リトライの読み込み中は、古いステージと新しいステージの World が交互に更新される。両方で動くと、
	// 毎フレーム「別のシーンになった」と判断して作り直し、岩や光の粒が大量に生まれ続けていた。
	bool IsCurrentSceneWorld(ECS::World& world)
	{
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		return scene && &scene->GetECS() == &world;
	}

	bool IsGameSimulationRunning()
	{
		try { return EditorRuntimeState::ShouldRunGameSimulation(); }
		catch (...) { return false; }
	}

	float RealDeltaSeconds()
	{
		float dt = 1.0f / 60.0f;
		try { dt = static_cast<float>(FpsCounter::Instance().GetDeltaSeconds()); }
		catch (...)
		{
			static std::atomic_flag s_exceptionReported = ATOMIC_FLAG_INIT;
			Debug::LogCaughtExceptionOnceNoThrow(s_exceptionReported, "sys_SpaceDrift", "フレーム計測値の取得（既定値を使用）");
		}
		if (!std::isfinite(dt) || dt < 0.0f) dt = 0.0f;
		return (std::min)(dt, 0.1f);
	}

	// 時間操作の状態から、漂うものの進み方を決める。停止で止まり、早送りで速く、巻き戻しで逆へ。
	float TargetTimeFactor()
	{
		if (GamePauseState::IsStopPaused()) return 0.0f;
		switch (GamePauseState::GetTimeFlowMode())
		{
		case GamePauseState::TimeFlowMode::Paused: return 0.0f;
		case GamePauseState::TimeFlowMode::FastForward: return std::clamp(GamePauseState::GetFastForwardScale(), 1.0f, 8.0f) * 1.6f;
		case GamePauseState::TimeFlowMode::Rewind: return -2.0f;
		default: return 1.0f;
		}
	}

	ECS::Entity MakeModel(ECS::World& world, const std::string& path)
	{
		const ECS::Entity e = world.Create();
		auto* tr = world.Emplace<ECS::TransformComponent>(e);
		auto* mr = world.Emplace<ECS::cmp_ModelRenderer>(e);
		if (!tr || !mr)
		{
			world.Destroy(e);
			return {};
		}
		// 遠くの背景なので影は落とさず、受けもしない（ステージの影の判定にも関わらない）。
		mr->drawPhase = DrawPhase3D::Lit;
		mr->receiveShadow = false;
		mr->path = path;
		if (!mr->LoadModelFromPath(mr->path))
		{
			world.Destroy(e);
			return {};
		}
		return e;
	}

	constexpr const char* kRockDir = "Asset/Model/MyGame/エフェクト/SpaceRocks/";
	std::string RockPath(int i) { return std::string(kRockDir) + "Rock_" + std::to_string(i) + ".gltf"; }
	std::string IslePath(int i) { return std::string(kRockDir) + "Isle_" + std::to_string(i) + ".gltf"; }

	// この World に残っている岩（このシステムが作ったモデル）をすべて消す。数を返す。
	// リトライ（同じステージの読み込み直し）では、Play 中に作った Entity が新しいシーンへ持ち越されることがある。
	// 持っている Entity の番号だけで消そうとすると、持ち越された岩を見失って、読み込むたびに岩が増え続ける
	// （重くなる）。なのでモデルのパスで見つけて消す。
	int DestroyAllRocksInWorld(ECS::World& world)
	{
		std::vector<ECS::Entity> doomed;
		world.ViewAll<ECS::cmp_ModelRenderer>([&](ECS::Entity e, ECS::cmp_ModelRenderer& mr)
			{
				if (mr.path.rfind(kRockDir, 0) == 0) doomed.push_back(e);
			});
		for (ECS::Entity e : doomed)
		{
			if (world.IsAlive(e)) world.Destroy(e);
		}
		return static_cast<int>(doomed.size());
	}

	Vec3 RandomAxis()
	{
		Vec3 a(Rand(-1.0f, 1.0f), Rand(-1.0f, 1.0f), Rand(-1.0f, 1.0f));
		if (a.LengthSquared() < 1.0e-4f) a = Vec3(0.0f, 1.0f, 0.0f);
		a.Normalize();
		return a;
	}

	// 流れる破片の通り道を決め直す（中心の横を、ある程度離れて横切る）。
	void ResetStream(Drifter& d, bool randomProgress)
	{
		const float heading = Rand(0.0f, kTwoPi);
		d.dir = Vec3(std::cos(heading), Rand(-0.12f, 0.12f), std::sin(heading));
		d.dir.Normalize();
		const Vec3 side(-d.dir.z, 0.0f, d.dir.x);
		const float offset = Rand(38.0f, 75.0f) * (Rand(0.0f, 1.0f) < 0.5f ? -1.0f : 1.0f);
		d.span = Rand(170.0f, 230.0f);
		d.origin = side * offset + Vec3(0.0f, Rand(-25.0f, 30.0f), 0.0f) - d.dir * (0.5f * d.span);
		d.travel = randomProgress ? Rand(0.0f, d.span) : 0.0f;
		d.speed = Rand(3.0f, 7.0f);
		d.growIn = randomProgress ? 1.0f : 0.0f;
	}

	void Spawn(ECS::World& world, const Vec3& center)
	{
		Runtime& r = R();
		r.spawned = true;
		r.center = center;
		r.drifters.clear();
		// 作る前に、前のシーン（リトライ前など）から残っている岩を必ず片付ける。
		const int stray = DestroyAllRocksInWorld(world);

		// ---- 岩塊の帯: 遠巻きに 3 層。下側にも置くので、ステージを見下ろした時も背景に動きが出る ----
		for (int i = 0; i < 40; ++i)
		{
			Drifter d;
			d.kind = Kind::Belt;
			d.entity = MakeModel(world, RockPath(i % kRockModels));
			if (!d.entity.IsValid()) continue;
			const float layer = static_cast<float>(i % 3);
			d.radius = Rand(55.0f, 95.0f) + layer * 55.0f;
			d.angle = Rand(0.0f, kTwoPi);
			const float linear = Rand(0.5f, 1.6f); // m/s
			d.angSpeed = linear / d.radius * (i % 5 == 0 ? -1.0f : 1.0f);
			d.height = Rand(-55.0f, 60.0f) + (layer - 1.0f) * 10.0f;
			d.scale = (i % 7 == 0) ? Rand(9.0f, 15.0f) : Rand(1.8f, 7.0f);
			d.spinAxis = RandomAxis();
			d.spinSpeed = Rand(0.04f, 0.25f) * (Rand(0.0f, 1.0f) < 0.5f ? -1.0f : 1.0f);
			d.spin = Rand(0.0f, kTwoPi);
			d.bobAmp = Rand(0.5f, 2.5f);
			d.bobFreq = Rand(0.04f, 0.10f);
			d.bobPhase = Rand(0.0f, kTwoPi);
			d.growIn = 1.0f;
			r.drifters.push_back(d);
		}

		// ---- 浮島: 遠くにいくつか。上向きのまま、ゆっくり回って上下する ----
		for (int i = 0; i < 5; ++i)
		{
			Drifter d;
			d.kind = Kind::Isle;
			d.entity = MakeModel(world, IslePath(i % kIsleModels));
			if (!d.entity.IsValid()) continue;
			d.radius = Rand(170.0f, 260.0f);
			d.angle = kTwoPi * static_cast<float>(i) / 5.0f + Rand(-0.3f, 0.3f);
			d.angSpeed = Rand(0.25f, 0.5f) / d.radius;
			d.height = Rand(-30.0f, 45.0f);
			d.scale = Rand(9.0f, 18.0f);
			d.spinAxis = Vec3(0.0f, 1.0f, 0.0f);
			d.spinSpeed = Rand(0.01f, 0.03f);
			d.spin = Rand(0.0f, kTwoPi);
			d.bobAmp = Rand(1.5f, 3.5f);
			d.bobFreq = Rand(0.03f, 0.06f);
			d.bobPhase = Rand(0.0f, kTwoPi);
			d.growIn = 1.0f;
			r.drifters.push_back(d);
		}

		// ---- 流れる破片: 小さな岩の群れが、ステージの横を横切っていく ----
		for (int i = 0; i < 16; ++i)
		{
			Drifter d;
			d.kind = Kind::Stream;
			d.entity = MakeModel(world, RockPath(3 + i % 3));
			if (!d.entity.IsValid()) continue;
			d.scale = Rand(0.35f, 1.4f);
			d.spinAxis = RandomAxis();
			d.spinSpeed = Rand(0.4f, 1.4f) * (Rand(0.0f, 1.0f) < 0.5f ? -1.0f : 1.0f);
			d.spin = Rand(0.0f, kTwoPi);
			ResetStream(d, true);
			r.drifters.push_back(d);
		}
		Debug::Logger::Instance().Info("SpaceDrift", "Spawned %d drifters (removed %d left over).",
			static_cast<int>(r.drifters.size()), stray);
	}

	void DestroyAll(ECS::World& world)
	{
		Runtime& r = R();
		if (r.world == &world && r.serial == SceneManager::Instance().GetSceneChangeSerial())
		{
			for (Drifter& d : r.drifters)
			{
				if (IsAlive(world, d.entity)) world.Destroy(d.entity);
			}
		}
		r.drifters.clear();
		r.spawned = false;
		r.world = nullptr;
		DestroyAllRocksInWorld(world);
	}

	bool FindPlayer(ECS::World& world, Vec3& out)
	{
		bool found = false;
		world.ViewAll<cmp_Player>([&](ECS::Entity e, cmp_Player&)
			{
				if (found) return;
				if (const auto* tr = world.Get<ECS::TransformComponent>(e))
				{
					out = tr->world.Translation();
					found = std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
				}
			});
		return found;
	}

	void Place(ECS::World& world, Drifter& d, const Vec3& pos, const Math::Matrix& rotation)
	{
		auto* tr = IsAlive(world, d.entity) ? world.Get<ECS::TransformComponent>(d.entity) : nullptr;
		if (!tr) return;
		const float s = (std::max)(d.scale * d.growIn, 1.0e-3f);
		const Math::Matrix m = Math::Matrix::CreateScale(s) * rotation * Math::Matrix::CreateTranslation(pos);
		tr->transform.SetLocalMatrix(m);
		tr->world = m;
		tr->dirty = true;
	}
}

void ECS::sys_SpaceDrift::Update(ECS::World& world, float dt)
{
	(void)dt;
	if (world.IsInitializationPass() || !IsCurrentSceneWorld(world)) return;
	Runtime& r = R();
	const uint64_t serial = SceneManager::Instance().GetSceneChangeSerial();
	if (r.world != &world || r.serial != serial)
	{
		// 別のシーン: 古い World の Entity には触らずに覚え直す。
		r.drifters.clear();
		r.spawned = false;
		r.world = &world;
		r.serial = serial;
		r.clock = 0.0f;
	}
	if (!IsGameSimulationRunning() || !StageProgress::ResolveCurrent().IsStage()) return;

	if (!r.spawned)
	{
		Vec3 center;
		if (!FindPlayer(world, center)) return;
		Spawn(world, center);
	}

	const float step = RealDeltaSeconds();
	r.timeFactor += (TargetTimeFactor() - r.timeFactor) * (1.0f - std::exp(-step * 3.0f));
	const float t = step * r.timeFactor;
	r.clock += t;

	for (Drifter& d : r.drifters)
	{
		if (!IsAlive(world, d.entity)) continue;
		d.spin += d.spinSpeed * t;
		Vec3 pos;
		if (d.kind == Kind::Stream)
		{
			d.travel += d.speed * t;
			if (d.travel > d.span || d.travel < 0.0f) ResetStream(d, false);
			d.growIn = (std::min)(1.0f, d.growIn + step * 0.8f);
			// 端に近づくほど小さくして、出入りでぱっと現れたり消えたりしないようにする。
			const float edge = (std::min)(d.travel, d.span - d.travel);
			const float fade = std::clamp(edge / 18.0f, 0.0f, 1.0f);
			pos = r.center + d.origin + d.dir * d.travel;
			const float keep = d.growIn;
			d.growIn = keep * fade;
			Place(world, d, pos, Math::Matrix::CreateFromAxisAngle(d.spinAxis, d.spin));
			d.growIn = keep;
			continue;
		}
		d.angle += d.angSpeed * t;
		const float bob = d.bobAmp * std::sin(r.clock * d.bobFreq * kTwoPi + d.bobPhase);
		pos = r.center + Vec3(std::cos(d.angle) * d.radius, d.height + bob, std::sin(d.angle) * d.radius);
		const Math::Matrix rotation = (d.kind == Kind::Isle)
			? Math::Matrix::CreateRotationY(d.spin) * Math::Matrix::CreateRotationZ(0.06f * std::sin(r.clock * 0.07f + d.bobPhase))
			: Math::Matrix::CreateFromAxisAngle(d.spinAxis, d.spin);
		Place(world, d, pos, rotation);
	}
}

void ECS::sys_SpaceDrift::EditorPreview(ECS::World& world, float dt)
{
	(void)dt;
	if (IsGameSimulationRunning() || !IsCurrentSceneWorld(world)) return;
	// Play をやめた: 作った Entity をすべて消す（Edit のシーンに残さない）。
	if (R().spawned) DestroyAll(world);
}

namespace HRGen_sys_SpaceDrift
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_SpaceDrift);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<sys_SpaceDrift>();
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

void Register_sys_SpaceDrift(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_SpaceDrift, 30520, &HRGen_sys_SpaceDrift::InstallFeature);
	}

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_SpaceDrift, &HRGen_sys_SpaceDrift::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_SpaceDrift::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_SpaceDrift::kTypeKey);
		host.Log(message.c_str());
	}
}
