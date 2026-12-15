#include "Pch.h"
#include "sys_StageSelectSpace.h"
#include "Framework/Core/ExceptionDiagnostics.h"
#include "Framework/Core/AppMath.h"
#include "Framework/Core/Easing.h"

#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"
#include "Framework/Shader/PostProcessShader/PostProcessShader.h"
#include "Scr/Game/StageSelect/cmp_StageSelectCarousel.h"
#include "Scr/Common/Render/Light/cmp_Light.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"

namespace
{
	using Vec3 = Math::Vector3;
	constexpr float kPi = kAppPi;
	constexpr float kTwoPi = 2.0f * kPi;

	// ---- 名前（Docs/tools/build_stageselect_space.py と合わせる） ----
	constexpr const char* kRockPrefix = "宇宙_浮き岩_";
	constexpr const char* kIslandPrefix = "宇宙_遠くの島_";
	constexpr const char* kLightName = "宇宙_島の光";
	const std::string kThemePath = "Data/StageSelect/StageSpaceThemes.json";
	const std::string kGlowTexture = "Asset/Texture/UI/Settings/circle_glow.png";
	const std::string kStreakTexture = "Asset/Texture/UI/Settings/line_fade.png";

	// ---- 動き ----
	constexpr float kThemeFollow = 2.0f;        // 色が次のステージへ寄る速さ（1/秒）
	constexpr float kLayoutFollow = 0.9f;       // 遠くの島が組み変わる速さ（1/秒）
	constexpr float kRockOrbit = 0.018f;        // 浮き岩が島のまわりを回る速さ（rad/秒）
	constexpr float kIslandOrbit = 0.006f;
	constexpr float kSwingPerStep = 0.30f;      // ステージを1つ動かした時に、宇宙が流れる勢い（rad/秒）
	constexpr float kSwingPerWorld = 0.75f;
	constexpr float kSwingDecay = 1.3f;
	constexpr float kLightPulse = 0.55f;        // 選び直した瞬間に、島の光がふっと明るくなる量
	constexpr float kGradeTint = 0.28f;         // 3D の景色（草・岩・空）をステージの色へ寄せる量。水晶とUIは2Dなので変わらない
	constexpr float kGradeTintPulse = 0.12f;    // 選び直した瞬間に、少し強く寄せる
	constexpr float kMoteSpawnPerSecond = 24.0f;
	constexpr size_t kMaxMotes = 160;
	constexpr size_t kMaxShootingStars = 6;

	struct Theme
	{
		DirectX::XMFLOAT3 nebulaA{ 0.26f, 0.10f, 0.48f };
		DirectX::XMFLOAT3 nebulaB{ 0.08f, 0.16f, 0.48f };
		DirectX::XMFLOAT3 deep{ 0.008f, 0.006f, 0.022f };
		DirectX::XMFLOAT3 light{ 0.72f, 0.78f, 1.00f };
		DirectX::XMFLOAT3 accent{ 0.78f, 0.62f, 1.00f };
		float nebulaStrength = 1.0f;
		float starDensity = 1.2f;
		int mote = 0;
		float moteRate = 1.0f;
		float shootingStars = 0.2f;
		int layout = 1;
	};

	struct Orbiter
	{
		ECS::Entity entity{};
		Transform base{};
		bool island = false;
		int index = 0;
		float angle = 0.0f;      // 中心から見た向き（+Z から +X へ）
		float distance = 0.0f;
		float height = 0.0f;     // 中心からの高さ
		float layoutAngle = 0.0f; // ステージごとの並びのずれ（なめらかに寄せる）
		float layoutHeight = 0.0f;
		float phase = 0.0f;
		float spin = 0.0f;
	};

	struct Mote
	{
		Vec3 pos{};
		Vec3 vel{};
		float age = 0.0f;
		float life = 1.0f;
		float size = 0.1f;   // m
		float phase = 0.0f;
		int kind = 0;
	};

	struct ShootingStar
	{
		Vec3 pos{};
		Vec3 vel{};
		float age = 0.0f;
		float life = 0.8f;
		float length = 6.0f; // m
	};

	struct Runtime
	{
		ECS::World* world = nullptr;
		uint64_t serial = 0;
		bool active = false;
		std::mt19937 rng{ 20261015u };

		std::vector<std::vector<Theme>> themes;
		bool themesLoaded = false;

		Vec3 center{};
		std::vector<Orbiter> orbiters;
		ECS::Entity light{};
		float lightBaseIntensity = 1.2f;

		Theme current{};
		Theme target{};
		int shownWorld = -1;
		int shownStage = -1;
		float swing = 0.0f;
		float pulse = 0.0f;
		float clock = 0.0f;

		std::vector<Mote> motes;
		std::vector<ShootingStar> stars;
		float moteBudget = 0.0f;
		float starBudget = 0.0f;
		bool overrideApplied = false;
		bool gradeApplied = false;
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

	float Sat(float v) { return EngineMath::Clamp01(v); }
	float SmoothStep01(float t) { return EngineMath::SmoothStep01(t); }
	float Follow(float rate, float step) { return 1.0f - std::exp(-rate * step); }
	float Lerp(float a, float b, float t) { return a + (b - a) * t; }
	DirectX::XMFLOAT3 Lerp3(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b, float t)
	{
		return { Lerp(a.x, b.x, t), Lerp(a.y, b.y, t), Lerp(a.z, b.z, t) };
	}

	// 決まった種から、-1〜1 の値を出す（ステージごとの島の並び）。
	float Hash11(int seed, int index, int salt)
	{
		uint32_t h = static_cast<uint32_t>(seed) * 73856093u ^ static_cast<uint32_t>(index + 1) * 19349663u ^ static_cast<uint32_t>(salt + 7) * 83492791u;
		h ^= h >> 13;
		h *= 0x5bd1e995u;
		h ^= h >> 15;
		return static_cast<float>(h & 0xFFFFu) / 32767.5f - 1.0f;
	}

	bool IsAlive(ECS::World& world, ECS::Entity e) { return e.IsValid() && world.IsAlive(e); }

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
			Debug::LogCaughtExceptionOnceNoThrow(s_exceptionReported, "sys_StageSelectSpace", "フレーム計測値の取得（既定値を使用）");
		}
		if (!std::isfinite(dt) || dt < 0.0f) dt = 0.0f;
		return (std::min)(dt, 0.1f);
	}

	std::shared_ptr<Texture> LoadTex(const std::string& path)
	{
		try { return AssetsDX12::Instance().LoadTexture(Win32PathUtils::Utf8ToFsPath(path)); }
		catch (...) { return nullptr; }
	}

	// ---------------- テーマ ----------------
	DirectX::XMFLOAT3 ReadColor(const Json& j, const char* key, const DirectX::XMFLOAT3& fallback)
	{
		const auto it = j.find(key);
		if (it == j.end() || !it->is_array() || it->size() < 3) return fallback;
		try { return { (*it)[0].get<float>(), (*it)[1].get<float>(), (*it)[2].get<float>() }; }
		catch (...) { return fallback; }
	}

	void LoadThemes()
	{
		Runtime& r = R();
		r.themes.clear();
		r.themesLoaded = true;
		try
		{
			std::ifstream in(Win32PathUtils::Utf8ToFsPath(kThemePath), std::ios::binary);
			if (!in) return;
			const Json root = Json::parse(in, nullptr, false);
			if (!root.is_object() || !root.contains("worlds") || !root["worlds"].is_array()) return;
			for (const auto& w : root["worlds"])
			{
				std::vector<Theme> stages;
				if (w.is_object() && w.contains("stages") && w["stages"].is_array())
				{
					for (const auto& s : w["stages"])
					{
						if (!s.is_object()) continue;
						Theme t{};
						t.nebulaA = ReadColor(s, "nebulaA", t.nebulaA);
						t.nebulaB = ReadColor(s, "nebulaB", t.nebulaB);
						t.deep = ReadColor(s, "deep", t.deep);
						t.light = ReadColor(s, "light", t.light);
						t.accent = ReadColor(s, "accent", t.accent);
						t.nebulaStrength = s.value("nebulaStrength", t.nebulaStrength);
						t.starDensity = s.value("starDensity", t.starDensity);
						t.mote = std::clamp(s.value("mote", t.mote), 0, 2);
						t.moteRate = (std::max)(s.value("moteRate", t.moteRate), 0.0f);
						t.shootingStars = (std::max)(s.value("shootingStars", t.shootingStars), 0.0f);
						t.layout = s.value("layout", t.layout);
						stages.push_back(t);
					}
				}
				r.themes.push_back(std::move(stages));
			}
		}
		catch (...)
		{
			r.themes.clear();
		}
	}

	Theme ThemeFor(int worldIndex, int stageIndex)
	{
		const Runtime& r = R();
		if (r.themes.empty()) return Theme{};
		const auto& world = r.themes[static_cast<size_t>(std::clamp(worldIndex - 1, 0, static_cast<int>(r.themes.size()) - 1))];
		if (world.empty()) return Theme{};
		return world[static_cast<size_t>(std::clamp(stageIndex, 0, static_cast<int>(world.size()) - 1))];
	}

	void BlendTheme(Theme& cur, const Theme& target, float t)
	{
		cur.nebulaA = Lerp3(cur.nebulaA, target.nebulaA, t);
		cur.nebulaB = Lerp3(cur.nebulaB, target.nebulaB, t);
		cur.deep = Lerp3(cur.deep, target.deep, t);
		cur.light = Lerp3(cur.light, target.light, t);
		cur.accent = Lerp3(cur.accent, target.accent, t);
		cur.nebulaStrength = Lerp(cur.nebulaStrength, target.nebulaStrength, t);
		cur.starDensity = Lerp(cur.starDensity, target.starDensity, t);
		cur.moteRate = Lerp(cur.moteRate, target.moteRate, t);
		cur.shootingStars = Lerp(cur.shootingStars, target.shootingStars, t);
		// 種類と並びは切り替える（漂う光は古い種類のものが寿命まで残るので、急には変わらない）
		cur.mote = target.mote;
		cur.layout = target.layout;
	}

	// ---------------- 始める / 戻す ----------------
	void SetLocalTRS(ECS::World& world, ECS::Entity e, const Vec3& pos, const Vec3& rot, const Vec3& scale)
	{
		auto* tr = IsAlive(world, e) ? world.Get<ECS::TransformComponent>(e) : nullptr;
		if (!tr) return;
		tr->transform.matrixMode = false;
		tr->transform.position = pos;
		tr->transform.rotation = rot;
		tr->transform.scale = scale;
		tr->transform.MarkDirty();
		tr->dirty = true;
	}

	void Restore(ECS::World& world)
	{
		Runtime& r = R();
		for (const Orbiter& o : r.orbiters)
		{
			auto* tr = IsAlive(world, o.entity) ? world.Get<ECS::TransformComponent>(o.entity) : nullptr;
			if (!tr) continue;
			tr->transform = o.base;
			tr->transform.MarkDirty();
			tr->dirty = true;
		}
		if (auto* light = IsAlive(world, r.light) ? world.Get<ECS::cmp_Light>(r.light) : nullptr) light->intensity = r.lightBaseIntensity;
		r.orbiters.clear();
		r.motes.clear();
		r.stars.clear();
		r.active = false;
		if (r.overrideApplied)
		{
			StandardShader::ClearSpaceSkyOverride();
			r.overrideApplied = false;
		}
		if (r.gradeApplied)
		{
			ShaderManager::Instance().PostProcess().SetSceneGradeOverride(PostProcessShader::SceneGradeOverride{});
			r.gradeApplied = false;
		}
	}

	cmp_StageSelectCarousel* FindCarousel(ECS::World& world, ECS::Entity* outEntity)
	{
		cmp_StageSelectCarousel* found = nullptr;
		world.ViewAll<cmp_StageSelectCarousel>([&](ECS::Entity e, cmp_StageSelectCarousel& c)
			{
				if (!found && c.enabled && c.worldSwitchEnabled) { found = &c; if (outEntity) *outEntity = e; }
			});
		return found;
	}

	bool Begin(ECS::World& world, ECS::Entity carouselEntity, const cmp_StageSelectCarousel& carousel)
	{
		Runtime& r = R();
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene) return false;
		if (!r.themesLoaded) LoadThemes();

		const auto* ctr = world.Get<ECS::TransformComponent>(carouselEntity);
		if (!ctr) return false;
		const Vec3 c = ctr->world.Translation();
		r.center = Vec3(c.x, c.y + carousel.ringHeightOffset, c.z);

		r.orbiters.clear();
		r.light = {};
		for (auto& object : scene->GetECSGameObjects())
		{
			if (!object.IsAlive()) continue;
			const std::string& name = object.GetName();
			const auto* tr = object.TryGet<ECS::TransformComponent>();
			if (!tr) continue;
			const bool rock = name.rfind(kRockPrefix, 0) == 0;
			const bool island = name.rfind(kIslandPrefix, 0) == 0;
			if (rock || island)
			{
				Orbiter o{};
				o.entity = object.Handle();
				o.base = tr->transform;
				o.island = island;
				o.index = static_cast<int>(r.orbiters.size());
				const Vec3 p = tr->world.Translation() - r.center;
				o.angle = std::atan2(p.x, p.z);
				o.distance = std::sqrt(p.x * p.x + p.z * p.z);
				o.height = p.y;
				o.phase = Rand(0.0f, kTwoPi);
				o.spin = Rand(0.04f, 0.10f) * (Rand(0.0f, 1.0f) < 0.5f ? -1.0f : 1.0f);
				r.orbiters.push_back(o);
			}
			else if (name == kLightName)
			{
				r.light = object.Handle();
				if (const auto* light = object.TryGet<ECS::cmp_Light>()) r.lightBaseIntensity = light->intensity;
			}
		}

		r.shownWorld = (std::max)(carousel.runtimeWorldIndex, 1);
		r.shownStage = carousel.runtimeSelectedIndex;
		r.target = ThemeFor(r.shownWorld, r.shownStage);
		r.current = r.target;
		r.swing = 0.0f;
		r.pulse = 0.0f;
		r.clock = 0.0f;
		r.motes.clear();
		r.stars.clear();
		r.moteBudget = 0.0f;
		r.starBudget = 0.0f;
		// 最初から並びを合わせておく（いきなり組み変わらないように）
		for (Orbiter& o : r.orbiters)
		{
			o.layoutAngle = o.island ? 0.45f * Hash11(r.current.layout, o.index, 1) : 0.0f;
			o.layoutHeight = o.island ? 7.0f * Hash11(r.current.layout, o.index, 2) : 0.0f;
		}
		r.active = true;
		return true;
	}

	// ---------------- 毎フレーム ----------------
	void UpdateTheme(ECS::World& world, const cmp_StageSelectCarousel& carousel, float step)
	{
		Runtime& r = R();
		const int worldIndex = (std::max)(carousel.runtimeWorldIndex, 1);
		const int stage = carousel.runtimeSelectedIndex;
		if (worldIndex != r.shownWorld || stage != r.shownStage)
		{
			// 動かした向きへ、宇宙がすっと流れる（ワールドを替えた時は大きく）。
			if (worldIndex != r.shownWorld) r.swing += (worldIndex > r.shownWorld ? 1.0f : -1.0f) * kSwingPerWorld;
			else r.swing += (stage > r.shownStage ? 1.0f : -1.0f) * kSwingPerStep;
			r.pulse = 1.0f;
			r.shownWorld = worldIndex;
			r.shownStage = stage;
			r.target = ThemeFor(worldIndex, stage);
		}
		BlendTheme(r.current, r.target, Follow(kThemeFollow, step));
		r.pulse = (std::max)(0.0f, r.pulse - step * 1.6f);

		StandardShader::SetSpaceSkyOverride(1.0f, r.current.nebulaA, r.current.nebulaB, r.current.deep,
			r.current.nebulaStrength, r.current.starDensity);
		r.overrideApplied = true;

		if (auto* light = IsAlive(world, r.light) ? world.Get<ECS::cmp_Light>(r.light) : nullptr)
		{
			light->color = r.current.light;
			light->intensity = r.lightBaseIntensity * (1.0f + kLightPulse * SmoothStep01(r.pulse));
		}

		// 3D の景色を、ステージの色へ寄せる（明るさは保ったまま）。
		PostProcessShader::SceneGradeOverride grade{};
		const DirectX::XMFLOAT3& a = r.current.accent;
		const float m = (std::max)({ a.x, a.y, a.z, 0.001f });
		grade.tint = DirectX::XMFLOAT3(a.x / m, a.y / m, a.z / m);
		grade.tintAmount = kGradeTint + kGradeTintPulse * SmoothStep01(r.pulse);
		grade.contrast = 0.08f;
		ShaderManager::Instance().PostProcess().SetSceneGradeOverride(grade);
		r.gradeApplied = true;
	}

	void UpdateOrbiters(ECS::World& world, float step)
	{
		Runtime& r = R();
		r.swing *= std::exp(-kSwingDecay * step);
		const float lf = Follow(kLayoutFollow, step);
		for (Orbiter& o : r.orbiters)
		{
			const float base = o.island ? kIslandOrbit : kRockOrbit;
			// 遠いものほど、流れはゆっくり見える（手前の岩が大きく流れて、奥行きが出る）。
			const float swingScale = o.island ? 0.35f : 1.0f;
			o.angle += (base + r.swing * swingScale) * step;
			if (o.island)
			{
				o.layoutAngle = Lerp(o.layoutAngle, 0.45f * Hash11(r.current.layout, o.index, 1), lf);
				o.layoutHeight = Lerp(o.layoutHeight, 7.0f * Hash11(r.current.layout, o.index, 2), lf);
			}
			const float bob = (o.island ? 0.9f : 0.6f) * std::sin(r.clock * (o.island ? 0.12f : 0.25f) + o.phase);
			const float a = o.angle + o.layoutAngle;
			const Vec3 pos = r.center + Vec3(std::sin(a) * o.distance, o.height + o.layoutHeight + bob, std::cos(a) * o.distance);
			Vec3 rot = o.base.rotation;
			if (o.island) rot.y += o.layoutAngle * 0.6f;
			else rot += Vec3(0.12f * std::sin(r.clock * 0.07f + o.phase), o.spin * r.clock, 0.0f);
			SetLocalTRS(world, o.entity, pos, rot, o.base.scale);
		}
	}

	void SpawnMote(const Theme& theme)
	{
		Runtime& r = R();
		if (r.motes.size() >= kMaxMotes) return;
		Mote m{};
		m.kind = theme.mote;
		const float a = Rand(0.0f, kTwoPi);
		const float d = std::sqrt(Rand(0.0f, 1.0f)) * 13.0f;
		m.pos = r.center + Vec3(std::sin(a) * d, Rand(0.1f, m.kind == 0 ? 3.5f : 1.0f), std::cos(a) * d);
		m.phase = Rand(0.0f, kTwoPi);
		switch (m.kind)
		{
		case 1: // 泡: 揺れながらゆっくり昇る
			m.vel = Vec3(0.0f, Rand(0.35f, 0.6f), 0.0f);
			m.life = Rand(5.0f, 7.5f);
			m.size = Rand(0.05f, 0.11f);
			break;
		case 2: // 火の粉: まっすぐ昇って、ちらつきながら消える
			m.vel = Vec3(Rand(-0.15f, 0.15f), Rand(0.8f, 1.4f), Rand(-0.15f, 0.15f));
			m.life = Rand(2.5f, 4.0f);
			m.size = Rand(0.03f, 0.07f);
			break;
		default: // 蛍: ふわふわさまよう
			m.vel = Vec3(Rand(-0.2f, 0.2f), Rand(-0.05f, 0.12f), Rand(-0.2f, 0.2f));
			m.life = Rand(5.0f, 9.0f);
			m.size = Rand(0.05f, 0.10f);
			break;
		}
		r.motes.push_back(m);
	}

	void SpawnShootingStar()
	{
		Runtime& r = R();
		if (r.stars.size() >= kMaxShootingStars) return;
		const Camera* camera = Camera::GetActiveCamera();
		if (!camera) return;
		const auto& cam = camera->GetCameraMatrix();
		const Vec3 camPos(cam._41, cam._42, cam._43);
		Vec3 forward(cam._31, cam._32, cam._33);
		Vec3 right(cam._11, cam._12, cam._13);
		forward.Normalize();
		right.Normalize();
		ShootingStar s{};
		// 画面の上の方の、遠い空。右上から左下へ（たまに逆）。
		const float side = Rand(-0.9f, 0.9f);
		s.pos = camPos + forward * 140.0f + right * (side * 110.0f) + Vec3(0.0f, Rand(35.0f, 75.0f), 0.0f);
		const float dir = Rand(0.0f, 1.0f) < 0.75f ? -1.0f : 1.0f;
		s.vel = (right * (dir * Rand(70.0f, 110.0f))) + Vec3(0.0f, -Rand(25.0f, 45.0f), 0.0f);
		s.life = Rand(0.55f, 0.9f);
		s.length = Rand(9.0f, 16.0f);
		r.stars.push_back(s);
	}

	void UpdateParticles(float step)
	{
		Runtime& r = R();
		r.moteBudget += step * kMoteSpawnPerSecond * r.current.moteRate;
		while (r.moteBudget >= 1.0f)
		{
			r.moteBudget -= 1.0f;
			SpawnMote(r.current);
		}
		r.starBudget += step * r.current.shootingStars;
		while (r.starBudget >= 1.0f)
		{
			r.starBudget -= 1.0f;
			SpawnShootingStar();
		}
		// 流れ星はたまにしか来ないので、少しばらつかせる
		if (Rand(0.0f, 1.0f) < step * r.current.shootingStars * 0.3f) SpawnShootingStar();

		for (Mote& m : r.motes)
		{
			m.age += step;
			if (m.kind == 0)
			{
				// 蛍: 向きをゆっくり変えながら漂う
				m.vel += Vec3(std::sin(r.clock * 0.7f + m.phase) * 0.25f, std::cos(r.clock * 0.5f + m.phase * 1.3f) * 0.08f, std::cos(r.clock * 0.6f + m.phase) * 0.25f) * step;
				m.vel *= std::exp(-0.4f * step);
			}
			else if (m.kind == 1)
			{
				m.pos.x += std::sin(r.clock * 1.4f + m.phase) * 0.25f * step;
				m.pos.z += std::cos(r.clock * 1.1f + m.phase) * 0.25f * step;
			}
			m.pos += m.vel * step;
		}
		r.motes.erase(std::remove_if(r.motes.begin(), r.motes.end(), [](const Mote& m) { return m.age >= m.life; }), r.motes.end());

		for (ShootingStar& s : r.stars)
		{
			s.age += step;
			s.pos += s.vel * step;
		}
		r.stars.erase(std::remove_if(r.stars.begin(), r.stars.end(), [](const ShootingStar& s) { return s.age >= s.life; }), r.stars.end());
	}
}

void ECS::sys_StageSelectSpace::Update(ECS::World& world, float dt)
{
	(void)dt;
	if (world.IsInitializationPass() || !IsCurrentSceneWorld(world)) return;
	Runtime& r = R();
	const uint64_t serial = SceneManager::Instance().GetSceneChangeSerial();
	if (r.world != &world || r.serial != serial)
	{
		// 別のシーン: 古い World の Entity には触らずに覚え直す。空の色の差し替えはやめる。
		r.orbiters.clear();
		r.motes.clear();
		r.stars.clear();
		r.active = false;
		r.themesLoaded = false; // シーンを開き直したら色の表も読み直す（調整しやすいように）
		if (r.overrideApplied) { StandardShader::ClearSpaceSkyOverride(); r.overrideApplied = false; }
		if (r.gradeApplied) { ShaderManager::Instance().PostProcess().SetSceneGradeOverride(PostProcessShader::SceneGradeOverride{}); r.gradeApplied = false; }
		r.world = &world;
		r.serial = serial;
	}

	ECS::Entity carouselEntity{};
	cmp_StageSelectCarousel* carousel = FindCarousel(world, &carouselEntity);
	if (!carousel || !IsGameSimulationRunning())
	{
		if (r.active) Restore(world);
		return;
	}
	if (carousel->runtimeWorldIndex <= 0) return; // カルーセルがまだワールドを決めていない
	if (!r.active && !Begin(world, carouselEntity, *carousel)) return;

	const float step = RealDeltaSeconds();
	r.clock += step;
	UpdateTheme(world, *carousel, step);
	UpdateOrbiters(world, step);
	UpdateParticles(step);
}

void ECS::sys_StageSelectSpace::EditorPreview(ECS::World& world, float dt)
{
	(void)dt;
	if (IsGameSimulationRunning() || !IsCurrentSceneWorld(world)) return;
	// Play をやめた: 動かした物を置いた位置へ戻し、空の色を元に戻す。
	if (R().active && R().world == &world) Restore(world);
}

void ECS::sys_StageSelectSpace::DrawSprite2D(ECS::World& world)
{
	Runtime& r = R();
	if (!r.active || r.world != &world) return;
	const Camera* camera = Camera::GetActiveCamera();
	if (!camera) return;

	using namespace DirectX;
	const XMMATRIX viewProjection =
		static_cast<XMMATRIX>(camera->GetCameraViewMatrix()) * static_cast<XMMATRIX>(camera->GetProjMatrix());
	const auto& proj = camera->GetProjMatrix();
	if (!(std::fabs(proj._22) > 1.0e-6f)) return;
	const float tanHalfY = 1.0f / proj._22;
	const float width = Sprite2DCanvas::Width();
	const float height = Sprite2DCanvas::Height();
	auto& sprite = ShaderManager::Instance().Sprite2D();

	struct Screen { float x, y, depth; bool ok; };
	auto project = [&](const Vec3& p)
	{
		const XMVECTOR clip = XMVector4Transform(XMVectorSet(p.x, p.y, p.z, 1.0f), viewProjection);
		const float w = XMVectorGetW(clip);
		if (!std::isfinite(w) || w < 0.2f) return Screen{ 0, 0, 0, false };
		return Screen{ XMVectorGetX(clip) / w * width * 0.5f, XMVectorGetY(clip) / w * height * 0.5f, w, true };
	};
	const XMFLOAT4 fullUv(0.0f, 0.0f, 1.0f, 1.0f);

	// 漂う光
	if (const auto glow = LoadTex(kGlowTexture))
	{
		for (const Mote& m : r.motes)
		{
			const Screen s = project(m.pos);
			if (!s.ok) continue;
			// カメラのすぐ前に来たものは、ぼやけた大きな玉にならないよう薄くして、大きさも抑える。
			const float nearFade = SmoothStep01((s.depth - 2.0f) / 3.0f);
			if (nearFade <= 0.01f) continue;
			const float sizePx = (std::min)(m.size / (s.depth * tanHalfY) * height * 0.5f * 3.4f, 24.0f);
			if (sizePx < 0.8f) continue;
			const float t = m.age / m.life;
			float a = SmoothStep01(t / 0.15f) * (1.0f - SmoothStep01((t - 0.6f) / 0.4f));
			if (m.kind == 0) a *= 0.55f + 0.45f * std::sin(r.clock * 2.2f + m.phase * 3.0f);       // 蛍は明滅
			else if (m.kind == 2) a *= 0.7f + 0.3f * std::sin(r.clock * 13.0f + m.phase * 7.0f);   // 火の粉はちらつく
			a *= nearFade;
			if (a <= 0.01f) continue;
			const XMFLOAT4 rect(0.0f, 0.0f, sizePx, sizePx);
			const XMFLOAT4 color(r.current.accent.x, r.current.accent.y, r.current.accent.z, a * 0.9f);
			sprite.DrawRegionVfx(*glow, &rect, &fullUv, &color, XMMatrixTranslation(s.x, s.y, 0.0f), false);
			// 芯
			const XMFLOAT4 core(0.0f, 0.0f, sizePx * 0.35f, sizePx * 0.35f);
			const XMFLOAT4 coreColor(1.0f, 1.0f, 1.0f, a * 0.8f);
			sprite.DrawRegionVfx(*glow, &core, &fullUv, &coreColor, XMMatrixTranslation(s.x, s.y, 0.0f), false);
		}
	}

	// 流れ星
	if (const auto streak = LoadTex(kStreakTexture))
	{
		for (const ShootingStar& st : r.stars)
		{
			Vec3 dir = st.vel;
			dir.Normalize();
			const Screen head = project(st.pos);
			const Screen tail = project(st.pos - dir * st.length);
			if (!head.ok || !tail.ok) continue;
			const float dx = head.x - tail.x, dy = head.y - tail.y;
			const float len = std::sqrt(dx * dx + dy * dy);
			if (len < 2.0f) continue;
			const float t = st.age / st.life;
			const float a = SmoothStep01(t / 0.2f) * (1.0f - SmoothStep01((t - 0.5f) / 0.5f));
			const XMFLOAT4 rect(0.0f, 0.0f, len, 2.2f);
			const XMFLOAT4 color(Lerp(1.0f, r.current.accent.x, 0.35f), Lerp(1.0f, r.current.accent.y, 0.35f), Lerp(1.0f, r.current.accent.z, 0.35f), a);
			const XMMATRIX m = XMMatrixRotationZ(std::atan2(dy, dx)) * XMMatrixTranslation((head.x + tail.x) * 0.5f, (head.y + tail.y) * 0.5f, 0.0f);
			sprite.DrawRegionVfx(*streak, &rect, &fullUv, &color, m, false);
		}
	}
}

namespace HRGen_sys_StageSelectSpace
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_StageSelectSpace);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<sys_StageSelectSpace>();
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

void Register_sys_StageSelectSpace(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		// 2D は ペルソナ背景(505) より前に描く。漂う光と流れ星が、背景の白い帯の「窓」の中だけに見える。
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_StageSelectSpace, 500, &HRGen_sys_StageSelectSpace::InstallFeature);
	}

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_StageSelectSpace, &HRGen_sys_StageSelectSpace::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_StageSelectSpace::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_StageSelectSpace::kTypeKey);
		host.Log(message.c_str());
	}
}
