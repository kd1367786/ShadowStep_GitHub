#include "Pch.h"
#include "sys_TitleDiorama.h"
#include "Framework/Core/ExceptionDiagnostics.h"
#include "Framework/Core/AppMath.h"
#include "Framework/Core/Easing.h"

#include "Scr/Common/Camera/cmp_Camera.h"
#include "Scr/Game/Stage/cmp_Goal.h"
#include "Scr/Common/Render/cmp_ModelAura.h"
#include "Scr/Common/Render/cmp_ModelDissolve.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Game/Ui/cmp_TitleMenu.h"
#include "Scr/Game/Presentation/PresentationRuntime.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"

namespace
{
	using Vec3 = Math::Vector3;
	constexpr float kPi = kAppPi;
	constexpr float kTwoPi = 2.0f * kPi;

	// ---- 名前（Docs/tools/build_title_diorama.py と合わせる） ----
	constexpr const char* kPlayerName = "プレイヤー";
	constexpr const char* kCameraName = "カメラ";
	constexpr const char* kLaneName = "影の道";
	constexpr const char* kRockPrefix = "浮き岩_";
	constexpr const char* kGazeSpotName = "見つめる場所";
	// カメラが避ける物（名前の始まり, 半径 m（スケール 1 の時）, 背が高いか）。背の高い物ごしにはゴーストや棺桶を映さず、
	// どれにもカメラを近づけない。build_title_diorama.py の名前と合わせる。
	struct ObstacleKind { const char* prefix; float radius; bool tall; };
	constexpr ObstacleKind kObstacleKinds[] = {
		{ "影の柱", 0.85f, true },
		{ "折れた柱", 0.85f, true },
		{ "神殿", 5.5f, true },
		{ "小島の柱", 0.9f, true },
		{ "墓石_", 0.9f, false },
		{ "遺跡の土台", 2.4f, false },
		{ "倒れた柱", 2.2f, false },
		{ "ゴールの棺桶", 1.0f, false },
	};
	constexpr const char* kWallName = "影の壁"; // 長い壁は、長い向き（ローカル X）に円柱を並べて扱う
	constexpr float kWallHalfLength = 6.3f;

	// ---- ゴーストの歩み ----
	constexpr float kWalkSpeed = 0.95f;      // m/s。ゆったり
	constexpr float kEaseDistance = 1.6f;    // 歩き出しと着く前に、この距離で速さを上げ下げする
	constexpr float kAppearSeconds = 2.0f;
	constexpr float kArriveSeconds = 1.4f;   // 棺桶の前で立ち止まる
	constexpr float kVanishSeconds = 1.9f;
	// ゴーストの崩れ方では、進行度0.93を越えると体はもう0.5%も残らない（Gost2.gltf + GhostLook() で測った値）。
	// その先は何も変わらない時間になるので、ここまでを時間いっぱいに使い、最後の1フレームで1へ送る。
	constexpr float kGhostDissolveVisibleEnd = 0.93f;
	// 現れる時（足元から昇るディゾルブ）は、進行度が 0.95 を越えている間は足元もまだ現れない
	// （上下の混ぜ具合 0.88・縁の幅 0.07 で、足元の値が閾値を下回るのが約 0.953）。
	// 何も起きない待ち時間を作らないよう、0.95 から始める。
	constexpr float kGhostAppearVisibleEnd = 0.95f;
	constexpr float kTurnRate = 2.4f;        // 向きを合わせる速さ（1/秒）
	constexpr float kGazeSeconds = 9.0f;     // 見つめる場面の長さ
	constexpr float kLingerSeconds = 2.4f;   // 消えた後に光を見上げている長さ
	constexpr float kLingerAimLift = 1.8f;   // その時、どれだけ見上げるか（m）
	constexpr float kBobHeight = 0.09f;      // ふわふわ浮く高さ
	constexpr float kBobHz = 0.38f;

	// ---- カメラ（ゴーストに寄って、影の道とその先の棺桶を一緒に映す） ----
	// ゴーストを画面の左下（kGhostNdc）に、棺桶を右奥（kGoalNdcX）に置ける向きを毎フレーム探す。
	// NDC: 画面中央が 0、左右・上下の端が ±1。画面のまん中の縦の帯（|x| < 0.3 くらい）はタイトルのメニューが重なるので、
	// ゴーストはその左に置く。
	constexpr float kCamDistance = 9.5f;     // ゴーストからの水平距離
	constexpr float kCamHeight = 4.6f;
	constexpr float kAimHeight = 1.1f;       // ゴーストのどの高さを狙うか（胸のあたり）
	constexpr float kGhostNdcX = -0.48f;
	constexpr float kGhostNdcY = -0.24f;
	constexpr float kGoalNdcX = 0.62f;
	// 棺桶に近づいたら寄って、ゴーストの肩ごしに、ロゴとメニューの間に棺桶を見る。
	constexpr float kNearCamDistance = 8.0f;
	constexpr float kNearCamHeight = 3.8f;
	constexpr float kNearGhostNdcX = -0.46f;
	constexpr float kNearGhostNdcY = -0.24f;
	constexpr float kNearGoalNdcX = -0.02f;
	constexpr float kNearGoalStart = 9.0f;   // 棺桶までこの距離から寄りはじめる
	constexpr float kNearGoalEnd = 3.5f;
	// 見つめる場面: 低い位置から、ゴーストの背中ごしのアップ（ゴーストを右に、宙の向こうの棺桶と光の柱を左に）。
	// この向きだとカメラは影の側に立ち、日の当たる柱はゴーストの向こうに見える。カメラは止めたまま、ゆっくり寄るだけ。
	constexpr float kGazeCamDistanceFrom = 3.7f; // 寄りはじめ
	constexpr float kGazeCamDistanceTo = 3.0f;   // 止まっている間に、ここまでゆっくり寄る
	constexpr float kGazeCamHeight = 2.0f;     // 少し上から見下ろし、ゴーストの先の島の縁と、その下の宙が見えるように
	constexpr float kGazeAimLift = -0.35f;       // ゴーストの体のまん中を狙う（ゴーストは 1m ほど）
	constexpr float kGazeGhostNdcX = 0.50f;   // 画面のまん中の「ボタンを押してください」にかぶらない所
	constexpr float kGazeGhostNdcY = -0.34f;
	constexpr float kGazeGoalNdcX = -0.30f;
	constexpr float kFocusFollow = 1.1f;     // ゴーストを追う速さ（1/秒）。小さいほどゆったり遅れてついていく
	constexpr float kFramingFollow = 0.7f;   // 構図（距離・高さ・画面の位置）が変わる速さ
	constexpr float kAzimuthFollow = 0.6f;
	constexpr float kAzimuthFollowHidden = 1.8f; // ゴーストが隠れている時の、回り込む速さ  // 回り込む向きが変わる速さ

	// ---- 見た目（3D の景色だけに掛かる色。UI の色は変えない） ----
	constexpr float kGradeDesaturate = 0.30f;
	constexpr float kGradeContrast = 0.16f;
	constexpr float kGradeVignette = 0.40f;
	constexpr float kGradeTintAmount = 0.10f;
	// 場面の切り替えの暗転は、dip がこの値に届いた所で真っ黒になる（構図を切り替えるのも dip >= 0.9 の時）。
	// 以前は darken（リニア HDR に 94% の掛け算）で暗くしていたため、強く光る草の照り返しだけが
	// 暗い中に残って見え、切り替えの瞬間も真っ黒になり切らずに構図が飛ぶのが見えていた。
	constexpr float kDipBlackAt = 0.9f;
	constexpr float kDipRate = 2.0f;         // 暗転の入りと抜けの速さ（1/秒）
	// タイトルを開いた時の暗転明け。最初は「完全な黒」から始める。
	// 94% だとリニア HDR で強く光る草の照り返しが 6% 残り、真っ暗な中に草だけが浮いて見えていた。
	constexpr float kIntroHoldSeconds = 0.35f; // 描画の準備ができてから、真っ黒のまま待つ時間
	constexpr float kIntroFadeSeconds = 1.8f;  // 真っ黒 → 景色

	// ---- 光 ----
	const std::string kFxDir = "Asset/Model/MyGame/エフェクト/GoalFx/";
	constexpr int kLaneLights = 16;
	constexpr float kBeaconHeight = 6.5f;    // 棺桶から立つ光の柱の高さ（m）。高すぎると見つめる場面でロゴを縦に切る線に見える
	constexpr size_t kMaxGlows = 128;
	constexpr float kTrailInterval = 0.17f;  // 歩いた跡に残す光の粒の間隔（秒）

	// 一周: [見つめる場面] Gaze → ToWalk（暗転）→ [歩く場面] Appear → Walk → Arrive → Vanish → Linger → ToGaze（暗転）→ Gaze …
	// どちらの場面も、動きを終えてから暗転して切り替える。
	enum class Phase
	{
		Gaze,       // 見晴らしの小島で、宙の向こうの棺桶（光の柱）を見つめる。静かで動かない
		ToWalk,     // 暗転 → 歩く場面へ
		Appear,     // 道の始まりの影から現れる
		Walk,       // 影の道を歩く
		Arrive,     // 棺桶の前で立ち止まる
		Vanish,     // 棺桶へ吸い込まれて消える
		Linger,     // 消えた後、立ちのぼる光をしばらく見上げる
		ToGaze,     // 暗転 → 見つめる場面へ
	};

	struct Glow
	{
		ECS::Entity entity{};
		std::string path;
		bool busy = false;
		Vec3 pos{};
		Vec3 vel{};
		float age = 0.0f;
		float life = 1.0f;
		float size = 0.1f;
		Vec3 shape{ 1.0f, 1.0f, 1.0f }; // 縦長の筋などの縦横比
		float swayPhase = 0.0f;
		float swayAmp = 0.0f;
	};

	struct LaneLight
	{
		float s = 0.0f;       // 道の上の位置（m）
		float side = 0.0f;    // 道の横へのずれ
		float height = 1.0f;
		float phase = 0.0f;
		float speed = 0.2f;   // 道に沿ってゆっくり流れる
		float size = 0.07f;
		int glow = -1;
	};

	struct Saved
	{
		ECS::Entity entity{};
		Transform transform{};
	};

	struct Rock
	{
		ECS::Entity entity{};
		Transform base{};
		float phase = 0.0f;
		float bobFreq = 0.08f;
		float spinSpeed = 0.03f;
	};

	// カメラの構図。毎フレームこの値をゆっくり目標へ近づけ、そこからカメラの位置と向きを組み立てる。
	struct Framing
	{
		Vec3 focus{};          // 追っているゴーストの位置（遅れてついていく）
		float azimuth = 0.0f;  // カメラ → ゴーストの水平の向き（+Z から +X へ回る角）
		float distance = kCamDistance;
		float height = kCamHeight;
		float ndcX = kGhostNdcX;
		float ndcY = kGhostNdcY;
		float aimLift = 0.0f;  // 消える時に、立ちのぼる光を見上げる
	};

	struct Runtime
	{
		ECS::World* world = nullptr;
		uint64_t serial = 0;
		bool active = false;
		float clock = 0.0f;
		std::mt19937 rng{ 20261014u };

		ECS::Entity player{};
		ECS::Entity camera{};
		ECS::Entity goal{};
		std::vector<Saved> saved;       // Edit へ戻す時のために、動かす前の Transform を覚える
		std::vector<Rock> rocks;
		struct Obstacle { Vec3 center; float radius; bool tall; };
		std::vector<Obstacle> obstacles; // カメラが避ける物
		float cameraFov = 40.0f;

		// 影の道（Catmull-Rom を細かく折れ線にして、長さで引けるようにしたもの）
		std::vector<Vec3> path;
		std::vector<float> pathLength;  // path[i] までの長さ
		float totalLength = 0.0f;

		Phase phase = Phase::Appear;
		float phaseTime = 0.0f;
		float travel = 0.0f;
		float speed = 0.0f;             // 今の歩く速さ（カメラが先を読むのに使う）
		bool hasGazeSpot = false;
		Vec3 gazeSpot{};
		float gaze = 0.0f;              // 見つめる場面の構図か（切り替えの瞬間に 0 / 1 になる）
		float yaw = 0.0f;
		float lean = 0.0f;              // 進む時に少し前へ傾ける
		float auraIntensity = 0.9f;
		Vec3 ghostPos{};

		Framing framing{};
		float targetAzimuth = 0.0f;
		bool cameraCut = true;          // 次のフレームで構図を目標へ一気に合わせる
		int motionResetFrames = 0;      // 瞬間移動の後、自動モーションの速さの見積もりを捨て続けるフレーム数
		float dip = 0.0f;               // 場面の切り替えの暗転（0: なし 〜 1: 暗い）
		float introReadySeconds = 0.0f; // 描画の準備ができてからの時間（暗転明けを始めるまで数える）
		float introFadeTime = 0.0f;     // 暗転明けの経過時間
		bool introDone = false;
		bool gradeApplied = false;

		std::vector<Glow> glows;
		std::vector<LaneLight> laneLights;
		int beaconCore = -1;            // 棺桶から立つ光の柱（遠くからでもゴールが分かる目印）
		int beaconHalo = -1;
		float orbTimer = 0.0f;
		float streakTimer = 0.0f;
		float trailTimer = 0.0f;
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
	// 崩れる / 現れる進み方。SmoothStep だけだと両端の減速が長く、そこで「止まった」ように見えるため、
	// 等速と半々に混ぜて端の減速を浅くする。
	float GhostDissolveCurve(float t, float visibleEnd) { t = Sat(t); return visibleEnd * (0.5f * t + 0.5f * SmoothStep01(t)); }
	float Lerp(float a, float b, float t) { return a + (b - a) * t; }
	float Follow(float rate, float step) { return 1.0f - std::exp(-rate * step); }

	float WrapAngle(float a)
	{
		while (a > kPi) a -= kTwoPi;
		while (a < -kPi) a += kTwoPi;
		return a;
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
			Debug::LogCaughtExceptionOnceNoThrow(s_exceptionReported, "sys_TitleDiorama", "フレーム計測値の取得（既定値を使用）");
		}
		if (!std::isfinite(dt) || dt < 0.0f) dt = 0.0f;
		return (std::min)(dt, 0.1f);
	}

	bool IsTitleWorld(ECS::World& world)
	{
		bool found = false;
		world.View<ECS::cmp_TitleMenu>([&](ECS::Entity, ECS::cmp_TitleMenu& m) { if (m.enabled) found = true; });
		return found;
	}

	// ---------------- 3D の景色の色 ----------------
	// dip: 場面の切り替えの暗転（kDipBlackAt で真っ黒）。introDark: 開いた時の暗転（1 = 完全な黒）。
	// どちらも fade（画面に出る明るさで暗くする）で掛ける。
	// 開いた時の暗転は fade（見た目の明るさで暗くする）を使う。darken（HDR の掛け算）だと、
	// 草の照り返しのように強く光る所だけが黒の中に浮いて見えていた。
	void ApplyGrade(float dip, float introDark)
	{
		PostProcessShader::SceneGradeOverride g{};
		g.desaturate = kGradeDesaturate;
		g.contrast = kGradeContrast;
		g.vignette = Lerp(kGradeVignette, 1.0f, dip);
		const float dipFade = SmoothStep01(dip / kDipBlackAt);
		g.fade = (std::max)(introDark, dipFade);
		g.tint = DirectX::XMFLOAT3(0.86f, 0.80f, 1.0f);
		g.tintAmount = kGradeTintAmount;
		ShaderManager::Instance().PostProcess().SetSceneGradeOverride(g);
		R().gradeApplied = true;
		// タイトルの「始まりの黒」は introDark に含めて、ここで掛けている（sys_TitleMenu は黒い板を描かない）。
		PresentationRuntime::PublishTitleIntroSceneFade(R().world);
	}

	void ClearGrade()
	{
		if (PresentationRuntime::IsTitleIntroSceneFadeActive(R().world)) PresentationRuntime::PublishTitleIntroSceneFade(nullptr);
		if (!R().gradeApplied) return;
		ShaderManager::Instance().PostProcess().SetSceneGradeOverride(PostProcessShader::SceneGradeOverride{});
		R().gradeApplied = false;
	}

	// ---------------- Transform ----------------
	void SetTRS(ECS::World& world, ECS::Entity e, const Vec3& pos, const Vec3& rot, const Vec3& scale)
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

	// ワールドの位置で置く。背景は「jsonロードentityまとめ」の子なので、親の位置を差し引いてローカルにする
	// （親がエディタで動かされていても、ずれないように）。親は回さない前提なので、回転はそのまま渡す。
	void SetWorldTRS(ECS::World& world, ECS::Entity e, const Vec3& pos, const Vec3& rot, const Vec3& scale)
	{
		auto* tr = IsAlive(world, e) ? world.Get<ECS::TransformComponent>(e) : nullptr;
		if (!tr) return;
		Vec3 local = pos;
		if (tr->hasParent && IsAlive(world, tr->parent))
		{
			if (const auto* parent = world.Get<ECS::TransformComponent>(tr->parent))
			{
				local = Vec3::Transform(pos, parent->world.Invert());
			}
		}
		SetTRS(world, e, local, rot, scale);
	}

	void Remember(ECS::World& world, ECS::Entity e)
	{
		auto* tr = IsAlive(world, e) ? world.Get<ECS::TransformComponent>(e) : nullptr;
		if (!tr) return;
		R().saved.push_back({ e, tr->transform });
	}

	Vec3 WorldPos(ECS::World& world, ECS::Entity e)
	{
		const auto* tr = IsAlive(world, e) ? world.Get<ECS::TransformComponent>(e) : nullptr;
		return tr ? tr->world.Translation() : Vec3();
	}

	// ---------------- 光（GoalFx の発光メッシュ） ----------------
	int SpawnGlow(ECS::World& world, const char* shape, const char* tint)
	{
		Runtime& r = R();
		const std::string path = kFxDir + "Fx_" + shape + "_" + tint + ".gltf";
		for (size_t i = 0; i < r.glows.size(); ++i)
		{
			Glow& g = r.glows[i];
			if (g.busy || g.path != path || !IsAlive(world, g.entity)) continue;
			Glow fresh;
			fresh.entity = g.entity;
			fresh.path = path;
			fresh.busy = true;
			g = fresh;
			return static_cast<int>(i);
		}
		if (r.glows.size() >= kMaxGlows) return -1;
		const ECS::Entity e = world.Create();
		auto* tr = world.Emplace<ECS::TransformComponent>(e);
		auto* mr = world.Emplace<ECS::cmp_ModelRenderer>(e);
		if (!tr || !mr)
		{
			world.Destroy(e);
			return -1;
		}
		mr->drawPhase = DrawPhase3D::Lit; // 影は落とさない
		mr->receiveShadow = false;
		mr->path = path;
		if (!mr->LoadModelFromPath(mr->path))
		{
			world.Destroy(e);
			return -1;
		}
		Glow g;
		g.entity = e;
		g.path = path;
		g.busy = true;
		r.glows.push_back(g);
		return static_cast<int>(r.glows.size() - 1);
	}

	void PlaceGlow(ECS::World& world, Glow& g, float scale01)
	{
		auto* mr = IsAlive(world, g.entity) ? world.Get<ECS::cmp_ModelRenderer>(g.entity) : nullptr;
		if (mr) mr->enabled = g.busy && scale01 > 0.001f;
		const float s = (std::max)(g.size * scale01, 1.0e-3f);
		SetTRS(world, g.entity, g.pos, Vec3(0.0f, g.swayPhase, 0.0f), Vec3(s * g.shape.x, s * g.shape.y, s * g.shape.z));
	}

	void DestroyGlows(ECS::World& world)
	{
		for (Glow& g : R().glows)
		{
			if (IsAlive(world, g.entity)) world.Destroy(g.entity);
		}
		R().glows.clear();
		R().laneLights.clear();
		R().beaconCore = -1;
		R().beaconHalo = -1;
	}

	// ---------------- 影の道 ----------------
	Vec3 CatmullRom(const Vec3& p0, const Vec3& p1, const Vec3& p2, const Vec3& p3, float t)
	{
		const float t2 = t * t;
		const float t3 = t2 * t;
		return 0.5f * (2.0f * p1 + (p2 - p0) * t + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t2
			+ (3.0f * p1 - p0 - 3.0f * p2 + p3) * t3);
	}

	bool BuildPath(ECS::World& world, ECS::Entity lane)
	{
		(void)world;
		Runtime& r = R();
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene) return false;
		std::vector<std::pair<std::string, Vec3>> points;
		for (auto& object : scene->GetECSGameObjects())
		{
			if (!object.IsAlive()) continue;
			const auto* tr = object.TryGet<ECS::TransformComponent>();
			if (!tr || !tr->hasParent || tr->parent != lane) continue;
			points.emplace_back(object.GetName(), tr->world.Translation());
		}
		if (points.size() < 2) return false;
		std::sort(points.begin(), points.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

		r.path.clear();
		r.pathLength.clear();
		const size_t n = points.size();
		for (size_t k = 0; k + 1 < n; ++k)
		{
			const Vec3& p0 = points[k == 0 ? 0 : k - 1].second;
			const Vec3& p1 = points[k].second;
			const Vec3& p2 = points[k + 1].second;
			const Vec3& p3 = points[(std::min)(k + 2, n - 1)].second;
			for (int j = 0; j < 16; ++j) r.path.push_back(CatmullRom(p0, p1, p2, p3, static_cast<float>(j) / 16.0f));
		}
		r.path.push_back(points.back().second);
		float total = 0.0f;
		for (size_t i = 0; i < r.path.size(); ++i)
		{
			if (i > 0) total += (r.path[i] - r.path[i - 1]).Length();
			r.pathLength.push_back(total);
		}
		r.totalLength = total;
		return total > 0.5f;
	}

	// 道の上の長さ s の位置と、進む向き。
	Vec3 PathAt(float s, Vec3* tangent = nullptr)
	{
		const Runtime& r = R();
		s = std::clamp(s, 0.0f, r.totalLength);
		const auto it = std::lower_bound(r.pathLength.begin(), r.pathLength.end(), s);
		size_t i = static_cast<size_t>(std::distance(r.pathLength.begin(), it));
		i = std::clamp<size_t>(i, 1, r.path.size() - 1);
		const float a = r.pathLength[i - 1];
		const float b = r.pathLength[i];
		const float t = b > a ? (s - a) / (b - a) : 0.0f;
		if (tangent)
		{
			Vec3 d = r.path[i] - r.path[i - 1];
			d.y = 0.0f;
			if (d.LengthSquared() > 1.0e-8f) d.Normalize();
			*tangent = d;
		}
		return r.path[i - 1] + (r.path[i] - r.path[i - 1]) * t;
	}

	// ゴーストの正面はモデルのローカル -Z。向き d を向く yaw。
	float YawFacing(const Vec3& d) { return std::atan2(-d.x, -d.z); }

	// ---------------- ゴースト ----------------
	ECS::cmp_ModelDissolve::Look GhostLook(bool appearing)
	{
		// 影の色の紫で、頭から崩れて棺桶へ吸い込まれる。
		ECS::cmp_ModelDissolve::Look look{};
		look.edgeColor = { 0.72f, 0.48f, 1.00f };
		look.edgeIntensity = 5.5f;
		look.edgeWidth = 0.11f;
		look.sweepWeight = 0.6f;
		look.sweep = static_cast<int>(ECS::cmp_ModelDissolve::Sweep::TopFirst);
		look.charStrength = 0.05f;
		look.noiseDensity = 6.0f;
		if (appearing)
		{
			// 現れる時は、ゲームのステージ開始（cmp_ModelDissolve::AppearPreset）と同じく、
			// 足元から頭へ光の縁が1本の線になって昇りながら現れる。
			// 「頭から消える」を逆再生すると足元から現れる。上下の順番を強く効かせ、ノイズは縁を少し揺らす程度にする。
			look.edgeWidth = 0.07f;
			look.sweepWeight = 0.88f;
			look.sweep = static_cast<int>(ECS::cmp_ModelDissolve::Sweep::TopFirst);
			look.charStrength = 0.0f;
			look.noiseDensity = 5.0f;
		}
		return look;
	}

	void SetGhostVisibility(ECS::World& world, float dissolve, bool appearing)
	{
		Runtime& r = R();
		if (auto* d = IsAlive(world, r.player) ? world.Get<ECS::cmp_ModelDissolve>(r.player) : nullptr)
		{
			d->SetRuntimeDrive(dissolve, GhostLook(appearing));
		}
		// オーラは描画側（sys_RenderTransform::DrawAura）が進行度に合わせて薄める。ここで重ねて薄めると、
		// 崩れ始める前にオーラだけ先に消えて2段階に見える。
	}

	void SetPhase(Phase phase)
	{
		R().phase = phase;
		R().phaseTime = 0.0f;
	}

	// 棺桶へ吸い込まれる時の光の粒。
	void Burst(ECS::World& world, const Vec3& from, const Vec3& toward)
	{
		for (int i = 0; i < 16; ++i)
		{
			const int index = SpawnGlow(world, "Orb", i % 3 == 0 ? "White" : "Violet");
			if (index < 0) return;
			Glow& g = R().glows[static_cast<size_t>(index)];
			g.pos = from + Vec3(Rand(-0.4f, 0.4f), Rand(0.3f, 1.8f), Rand(-0.4f, 0.4f));
			Vec3 dir = toward - g.pos;
			dir.y = 0.0f;
			if (dir.LengthSquared() > 1.0e-6f) dir.Normalize();
			g.vel = dir * Rand(0.35f, 0.8f) + Vec3(0.0f, Rand(0.3f, 0.8f), 0.0f);
			g.life = Rand(1.8f, 2.8f);
			g.size = Rand(0.06f, 0.11f);
			g.swayAmp = 0.15f;
			g.swayPhase = Rand(0.0f, kTwoPi);
		}
	}

	// 歩いた跡に、影の中へ小さな光の粒を残す（通ってきた影の道が、しばらく淡く光って見える）。
	void Trail(ECS::World& world, const Vec3& at, const Vec3& tangent)
	{
		const int index = SpawnGlow(world, "Orb", Rand(0.0f, 1.0f) < 0.8f ? "Violet" : "White");
		if (index < 0) return;
		Glow& g = R().glows[static_cast<size_t>(index)];
		const Vec3 side(-tangent.z, 0.0f, tangent.x);
		g.pos = at + side * Rand(-0.35f, 0.35f) + Vec3(0.0f, Rand(0.15f, 1.3f), 0.0f) - tangent * Rand(0.1f, 0.4f);
		g.vel = Vec3(0.0f, Rand(0.08f, 0.2f), 0.0f) - tangent * Rand(0.02f, 0.08f);
		g.life = Rand(3.2f, 4.8f);
		g.size = Rand(0.03f, 0.055f);
		g.swayAmp = Rand(0.05f, 0.12f);
		g.swayPhase = Rand(0.0f, kTwoPi);
	}

	void UpdateGhost(ECS::World& world, float step)
	{
		Runtime& r = R();
		if (!IsAlive(world, r.player) || r.totalLength <= 0.0f) return;
		r.phaseTime += step;

		float dissolve = 0.0f;
		float speed = 0.0f;
		Vec3 tangent{};
		Vec3 pos = PathAt(r.travel, &tangent);
		Vec3 face = tangent;
		const Vec3 goalPos = WorldPos(world, r.goal);

		auto faceGoal = [&](const Vec3& from) {
			Vec3 d = goalPos - from;
			d.y = 0.0f;
			if (d.LengthSquared() > 1.0e-6f) d.Normalize(); else d = Vec3();
			return d;
		};

		switch (r.phase)
		{
		case Phase::Gaze:
		case Phase::ToWalk:
		{
			// 小島の縁で、柱の影の中に立ち、宙の向こうの棺桶をじっと見つめる。
			pos = r.gazeSpot;
			face = faceGoal(pos);
			if (r.phase == Phase::Gaze)
			{
				if (r.phaseTime >= kGazeSeconds) SetPhase(Phase::ToWalk);
			}
			else if (r.dip >= 0.9f)
			{
				// 暗くなった: 歩く場面へ。道の始まりで、見えない状態から現れる。
				r.travel = 0.0f;
				pos = PathAt(0.0f, &tangent);
				r.yaw = YawFacing(tangent);
				face = tangent;
				dissolve = 1.0f;
				r.cameraCut = true;
				SetPhase(Phase::Appear);
			}
			break;
		}
		case Phase::Appear:
		{
			r.travel = 0.0f;
			pos = PathAt(0.0f, &tangent);
			face = tangent;
			dissolve = GhostDissolveCurve(1.0f - r.phaseTime / kAppearSeconds, kGhostAppearVisibleEnd);
			if (r.phaseTime >= kAppearSeconds) SetPhase(Phase::Walk);
			break;
		}
		case Phase::Walk:
		{
			// 歩き出しと着く前は、ゆっくり速さを上げ下げする。
			const float remain = r.totalLength - r.travel;
			const float ease = (std::min)(Sat(0.2f + r.travel / kEaseDistance), Sat(0.12f + remain / kEaseDistance));
			speed = kWalkSpeed * ease;
			r.travel = (std::min)(r.totalLength, r.travel + speed * step);
			pos = PathAt(r.travel, &tangent);
			face = tangent;
			r.trailTimer -= step;
			if (r.trailTimer <= 0.0f)
			{
				r.trailTimer += kTrailInterval;
				Trail(world, pos, tangent);
			}
			if (r.travel >= r.totalLength - 0.01f) SetPhase(Phase::Arrive);
			break;
		}
		case Phase::Arrive:
		{
			pos = PathAt(r.totalLength);
			face = faceGoal(pos);
			if (r.phaseTime >= kArriveSeconds)
			{
				SetPhase(Phase::Vanish);
				Burst(world, pos, goalPos);
			}
			break;
		}
		case Phase::Vanish:
		{
			pos = PathAt(r.totalLength);
			// 少し棺桶へ引き寄せられながら崩れる。
			Vec3 pull = goalPos - pos;
			pull.y = 0.0f;
			const float t = SmoothStep01(r.phaseTime / kVanishSeconds);
			pos += pull * (0.18f * t);
			face = faceGoal(pos);
			dissolve = r.phaseTime >= kVanishSeconds ? 1.0f : GhostDissolveCurve(r.phaseTime / kVanishSeconds, kGhostDissolveVisibleEnd);
			if (r.phaseTime >= kVanishSeconds) SetPhase(Phase::Linger);
			break;
		}
		case Phase::Linger:
		case Phase::ToGaze:
		{
			pos = r.ghostPos; // 消えた場所のまま
			face = Vec3();
			dissolve = 1.0f;
			if (r.phase == Phase::Linger)
			{
				if (r.phaseTime >= kLingerSeconds) SetPhase(Phase::ToGaze);
			}
			else if (r.dip >= 0.9f)
			{
				// 暗くなった: 見つめる場面へ（小島が無ければ、歩く場面の始まりへ）。
				r.cameraCut = true;
				if (r.hasGazeSpot)
				{
					pos = r.gazeSpot;
					face = faceGoal(pos);
					if (face.LengthSquared() > 1.0e-6f) r.yaw = YawFacing(face);
					dissolve = 0.0f;
					SetPhase(Phase::Gaze);
				}
				else
				{
					r.travel = 0.0f;
					pos = PathAt(0.0f, &tangent);
					r.yaw = YawFacing(tangent);
					SetPhase(Phase::Appear);
				}
			}
			break;
		}
		}

		if (face.LengthSquared() > 1.0e-6f)
		{
			const float target = YawFacing(face);
			r.yaw += WrapAngle(target - r.yaw) * Follow(kTurnRate, step);
		}
		r.speed = speed;
		r.lean += (Sat(speed / kWalkSpeed) * 0.07f - r.lean) * Follow(2.0f, step);
		r.ghostPos = pos;

		// ふわふわ浮いて、ほんの少し左右に揺れる（幽霊らしく）。
		const float bob = kBobHeight * std::sin(r.clock * kTwoPi * kBobHz);
		const float roll = 0.035f * std::sin(r.clock * kTwoPi * kBobHz * 0.5f + 0.7f);
		// 場面の切り替え（タイトルの始まりで保存位置→小島へ、暗転中に小島→道の始まりへ）でゴーストを瞬間移動させると、
		// 自動モーションがその移動を「速く動いた」と読んで、一瞬 Walk を流していた。
		// 1フレームで歩く速さでは届かない距離を動かす時は、速さの見積もりを捨てて Idle から測り直させる。
		// Transform の world 行列が更新されるのは後段なので、自動モーションが古い位置を拾っても捨てられるよう、数フレーム続けて捨てる。
		{
			Vec3 jump = pos - WorldPos(world, r.player);
			jump.y = 0.0f;
			const float teleportDistance = (std::max)(0.5f, kWalkSpeed * step * 4.0f);
			if (jump.LengthSquared() > teleportDistance * teleportDistance) r.motionResetFrames = 3;
			if (r.motionResetFrames > 0)
			{
				--r.motionResetFrames;
				if (auto* renderer = world.Get<ECS::cmp_ModelRenderer>(r.player)) renderer->ResetAutoMotionRuntime();
			}
		}

		const auto* tr = world.Get<ECS::TransformComponent>(r.player);
		const Vec3 scale = tr ? tr->transform.scale : Vec3(1.0f, 1.0f, 1.0f);
		SetWorldTRS(world, r.player, pos + Vec3(0.0f, 0.12f + bob, 0.0f), Vec3(-r.lean, r.yaw, roll), scale);
		SetGhostVisibility(world, dissolve, r.phase == Phase::Appear);
	}

	// ---------------- 魂の光（棺桶から立ちのぼる目印）と、影の灯 ----------------
	void UpdateGlows(ECS::World& world, float step)
	{
		Runtime& r = R();
		if (IsAlive(world, r.goal))
		{
			const Vec3 base = WorldPos(world, r.goal) + Vec3(0.0f, 0.9f, 0.0f);
			r.orbTimer -= step;
			while (r.orbTimer <= 0.0f)
			{
				r.orbTimer += Rand(0.28f, 0.42f);
				const int index = SpawnGlow(world, "Orb", Rand(0.0f, 1.0f) < 0.75f ? "Violet" : "White");
				if (index < 0) break;
				Glow& g = r.glows[static_cast<size_t>(index)];
				const float a = Rand(0.0f, kTwoPi);
				const float rr = Rand(0.0f, 0.7f);
				g.pos = base + Vec3(std::cos(a) * rr, Rand(0.0f, 0.3f), std::sin(a) * rr);
				g.vel = Vec3(0.0f, Rand(0.45f, 0.75f), 0.0f);
				g.life = Rand(4.5f, 6.5f);
				g.size = Rand(0.10f, 0.19f);
				g.swayAmp = Rand(0.25f, 0.5f);
				g.swayPhase = Rand(0.0f, kTwoPi);
			}
			r.streakTimer -= step;
			while (r.streakTimer <= 0.0f)
			{
				r.streakTimer += Rand(0.55f, 0.9f);
				const int index = SpawnGlow(world, "Streak", Rand(0.0f, 1.0f) < 0.7f ? "Violet" : "White");
				if (index < 0) break;
				Glow& g = r.glows[static_cast<size_t>(index)];
				const float a = Rand(0.0f, kTwoPi);
				const float rr = Rand(0.0f, 0.45f);
				g.pos = base + Vec3(std::cos(a) * rr, 0.0f, std::sin(a) * rr);
				g.vel = Vec3(0.0f, Rand(1.3f, 1.9f), 0.0f);
				g.life = Rand(2.6f, 3.6f);
				g.size = 1.0f;
				g.shape = Vec3(Rand(0.05f, 0.08f), Rand(1.6f, 2.6f), Rand(0.05f, 0.08f));
			}
		}

		// 光の柱: 棺桶から細く高く立ちのぼり、ゆっくり息をする。見晴らしの小島からも見える。
		if (IsAlive(world, r.goal))
		{
			if (r.beaconCore < 0) r.beaconCore = SpawnGlow(world, "Streak", "White");
			if (r.beaconHalo < 0) r.beaconHalo = SpawnGlow(world, "Streak", "Violet");
			const Vec3 base = WorldPos(world, r.goal) + Vec3(0.0f, 0.4f, 0.0f);
			const float breathe = 0.85f + 0.15f * std::sin(r.clock * 0.9f);
			const float pulse = r.phase == Phase::Vanish ? 1.0f + 0.8f * std::sin(kPi * Sat(r.phaseTime / kVanishSeconds)) : 1.0f;
			const struct { int index; float width; float height; } beams[] = {
				{ r.beaconCore, 0.06f, kBeaconHeight },
				{ r.beaconHalo, 0.20f, kBeaconHeight * 0.72f },
			};
			for (const auto& b : beams)
			{
				if (b.index < 0 || b.index >= static_cast<int>(r.glows.size())) continue;
				Glow& g = r.glows[static_cast<size_t>(b.index)];
				g.life = 1.0e9f;
				g.size = 1.0f;
				g.pos = base;
				g.swayPhase = 0.0f;
				g.shape = Vec3(b.width * breathe * pulse, b.height, b.width * breathe * pulse);
				PlaceGlow(world, g, 1.0f);
			}
		}

		// 影の灯: 影の道の上を、蛍のように低くゆっくり流れて（棺桶の方へ）、息をするように明滅する。
		if (r.laneLights.empty() && r.totalLength > 0.0f)
		{
			for (int i = 0; i < kLaneLights; ++i)
			{
				LaneLight l;
				l.s = r.totalLength * (static_cast<float>(i) + Rand(0.1f, 0.9f)) / static_cast<float>(kLaneLights);
				l.side = Rand(-0.6f, 0.6f);
				l.height = Rand(0.25f, 1.4f);
				l.phase = Rand(0.0f, kTwoPi);
				l.speed = Rand(0.10f, 0.22f);
				l.size = Rand(0.04f, 0.07f);
				l.glow = SpawnGlow(world, "Orb", i % 4 == 0 ? "Gold" : "Violet");
				r.laneLights.push_back(l);
			}
		}
		for (LaneLight& l : r.laneLights)
		{
			if (l.glow < 0 || l.glow >= static_cast<int>(r.glows.size())) continue;
			l.s += l.speed * step;
			if (l.s > r.totalLength) l.s -= r.totalLength;
			Vec3 tangent{};
			const Vec3 p = PathAt(l.s, &tangent);
			const Vec3 side(-tangent.z, 0.0f, tangent.x);
			Glow& g = r.glows[static_cast<size_t>(l.glow)];
			g.life = 1.0e9f;
			g.size = l.size;
			g.pos = p + side * (l.side + 0.2f * std::sin(r.clock * 0.31f + l.phase))
				+ Vec3(0.0f, l.height + 0.18f * std::sin(r.clock * 0.47f + l.phase * 1.7f), 0.0f);
			// 道の端（始まりと棺桶の手前）では小さくして、出入りを目立たせない。
			const float edge = Sat((std::min)(l.s, r.totalLength - l.s) / 1.5f);
			const float breathe = 0.6f + 0.4f * std::sin(r.clock * 1.1f + l.phase);
			PlaceGlow(world, g, edge * breathe);
		}

		// 立ちのぼる光と、吸い込まれる光の粒、歩いた跡の粒を進める。
		for (size_t i = 0; i < r.glows.size(); ++i)
		{
			Glow& g = r.glows[i];
			if (!g.busy || g.life > 1.0e8f) continue;
			g.age += step;
			if (g.age >= g.life)
			{
				g.busy = false;
				PlaceGlow(world, g, 0.0f);
				continue;
			}
			g.pos += g.vel * step;
			const float sway = g.swayAmp * std::sin(r.clock * 0.9f + g.swayPhase);
			g.pos.x += sway * step;
			g.pos.z += g.swayAmp * std::cos(r.clock * 0.7f + g.swayPhase) * step;
			const float t = g.age / g.life;
			const float grow = SmoothStep01(t / 0.18f) * (1.0f - SmoothStep01((t - 0.55f) / 0.45f));
			PlaceGlow(world, g, grow);
		}
	}

	// ---------------- カメラ ----------------
	struct CameraPose
	{
		Vec3 position{};
		float yaw = 0.0f;
		float pitch = 0.0f;
	};

	float TanHalfFovY() { return std::tan(R().cameraFov * (kPi / 180.0f) * 0.5f); }

	float Aspect(ECS::World& world)
	{
		const auto* cam = IsAlive(world, R().camera) ? world.Get<cmp_Camera>(R().camera) : nullptr;
		return (cam && cam->cachedAspectRatio > 0.1f) ? cam->cachedAspectRatio : 16.0f / 9.0f;
	}

	// 構図から、カメラの位置と向きを作る。ゴーストの胸が画面の (ndcX, ndcY) に来るように向ける。
	CameraPose PoseFrom(const Framing& f, float aspect)
	{
		const float th = TanHalfFovY();
		const float tw = th * aspect;
		CameraPose pose;
		pose.position = f.focus + Vec3(-std::sin(f.azimuth) * f.distance, f.height, -std::cos(f.azimuth) * f.distance);
		const Vec3 aim = f.focus + Vec3(0.0f, kAimHeight + f.aimLift, 0.0f);
		const Vec3 d = aim - pose.position;
		const float yawAim = std::atan2(d.x, d.z);
		const float pitchAim = std::atan2(-d.y, std::sqrt(d.x * d.x + d.z * d.z));
		pose.yaw = yawAim - std::atan(f.ndcX * tw);
		pose.pitch = pitchAim + std::atan(f.ndcY * th);
		return pose;
	}

	// 画面の横の位置（NDC）。カメラの後ろなら大きな値を返す。
	float ProjectX(const CameraPose& pose, const Vec3& p, float aspect)
	{
		const Vec3 d = p - pose.position;
		const float cp = std::cos(pose.pitch);
		const Vec3 forward(std::sin(pose.yaw) * cp, -std::sin(pose.pitch), std::cos(pose.yaw) * cp);
		const Vec3 right(std::cos(pose.yaw), 0.0f, -std::sin(pose.yaw));
		const float z = d.Dot(forward);
		if (z < 0.5f) return 1.0e3f;
		return d.Dot(right) / z / (TanHalfFovY() * aspect);
	}

	// 線分 a→b が背の高い物（縦の円柱とみなす）を横切るか。
	bool SightBlocked(const Vec3& a, const Vec3& b)
	{
		for (const auto& o : R().obstacles)
		{
			if (!o.tall) continue;
			const Vec3& center = o.center;
			const float radius = o.radius;
			const float dx = b.x - a.x, dz = b.z - a.z;
			const float len2 = dx * dx + dz * dz;
			if (len2 < 1.0e-6f) continue;
			const float t = std::clamp(((center.x - a.x) * dx + (center.z - a.z) * dz) / len2, 0.0f, 1.0f);
			if (t <= 0.02f || t >= 0.98f) continue;
			const float px = a.x + dx * t - center.x, pz = a.z + dz * t - center.z;
			if (px * px + pz * pz < radius * radius) return true;
		}
		return false;
	}

	// カメラが避ける物に近すぎるか（めり込んだり、画面いっぱいに石が映ったりしないように）。
	bool NearObstacle(const Vec3& p, float margin)
	{
		for (const auto& o : R().obstacles)
		{
			const Vec3& center = o.center;
			const float radius = o.radius;
			const float dx = p.x - center.x, dz = p.z - center.z;
			const float r = radius + margin;
			if (dx * dx + dz * dz < r * r) return true;
		}
		return false;
	}

	// 棺桶が画面の横の位置 goalNdcX に見える、回り込む向きを探す。今の向きの近くから選び、急に回らないようにする。
	// 柱や壁がゴーストの前をふさぐ向き（と、見つめる先の棺桶をふさぐ向き）、物に近すぎる向きは避ける。
	float SolveAzimuth(const Framing& f, const Vec3& goal, float goalNdcX, float aspect, float around, float range, float goalSightWeight)
	{
		float best = around;
		float bestScore = 1.0e9f;
		const int steps = 72;
		const Vec3 aim = f.focus + Vec3(0.0f, kAimHeight, 0.0f);
		for (int i = 0; i <= steps; ++i)
		{
			const float az = around - range + 2.0f * range * static_cast<float>(i) / static_cast<float>(steps);
			Framing test = f;
			test.azimuth = az;
			const CameraPose pose = PoseFrom(test, aspect);
			const float x = ProjectX(pose, goal, aspect);
			float score = std::fabs(x - goalNdcX) + 0.08f * std::fabs(WrapAngle(az - around));
			if (SightBlocked(pose.position, aim) || SightBlocked(pose.position, f.focus + Vec3(0.0f, 0.3f, 0.0f))) score += 3.0f;
			if (NearObstacle(pose.position, 3.0f)) score += 3.0f;
			if (goalSightWeight > 0.0f && SightBlocked(pose.position, goal)) score += goalSightWeight;
			if (score < bestScore)
			{
				bestScore = score;
				best = az;
			}
		}
		return best;
	}

	void UpdateCamera(ECS::World& world, float step)
	{
		Runtime& r = R();
		if (!IsAlive(world, r.camera)) return;
		const float aspect = Aspect(world);
		const Vec3 goal = WorldPos(world, r.goal) + Vec3(0.0f, 0.8f, 0.0f);
		const bool hasGoal = IsAlive(world, r.goal);

		// ---- 目標の構図 ----
		const bool gazeShot = r.phase == Phase::Gaze || r.phase == Phase::ToWalk;
		r.gaze = gazeShot ? 1.0f : 0.0f;
		Framing target = r.framing;
		float goalNdcX = kGoalNdcX;
		float goalSight = 0.0f;
		if (gazeShot)
		{
			// 見つめる場面: 肩ごしのアップ。止まっている間に、ほんの少しずつ寄る。
			const float push = r.phase == Phase::Gaze ? SmoothStep01(r.phaseTime / kGazeSeconds) : 1.0f;
			target.focus = r.ghostPos;
			target.distance = Lerp(kGazeCamDistanceFrom, kGazeCamDistanceTo, push);
			target.height = kGazeCamHeight;
			target.ndcX = kGazeGhostNdcX;
			target.ndcY = kGazeGhostNdcY;
			target.aimLift = kGazeAimLift;
			goalNdcX = kGazeGoalNdcX;
			goalSight = 1.2f;
		}
		else
		{
			// 歩く場面。追う位置は、歩く速さのぶん少し先を読む（遅れてついていくぶん、ゴーストが画面の中央へずれないように）。
			target.focus = r.phase == Phase::Walk ? PathAt(r.travel + r.speed / kFocusFollow) : r.ghostPos;
			float toGoal = 1.0e3f;
			if (hasGoal)
			{
				Vec3 d = goal - r.ghostPos;
				d.y = 0.0f;
				toGoal = d.Length();
			}
			const bool atEnd = r.phase == Phase::Arrive || r.phase == Phase::Vanish || r.phase == Phase::Linger || r.phase == Phase::ToGaze;
			const float nearT = atEnd ? 1.0f : SmoothStep01((kNearGoalStart - toGoal) / (kNearGoalStart - kNearGoalEnd));
			target.distance = Lerp(kCamDistance, kNearCamDistance, nearT);
			target.height = Lerp(kCamHeight, kNearCamHeight, nearT);
			target.ndcX = Lerp(kGhostNdcX, kNearGhostNdcX, nearT);
			target.ndcY = Lerp(kGhostNdcY, kNearGhostNdcY, nearT);
			goalNdcX = Lerp(kGoalNdcX, kNearGoalNdcX, nearT);
			// 消える時は、立ちのぼる光を少し見上げる。
			target.aimLift = r.phase == Phase::Vanish ? kLingerAimLift * SmoothStep01(r.phaseTime / kVanishSeconds)
				: (r.phase == Phase::Linger || r.phase == Phase::ToGaze ? kLingerAimLift : 0.0f);
		}

		if (r.cameraCut)
		{
			// 場面の切り替え（暗転中か、Play を始めた瞬間）: 構図を一気に合わせる。
			// 探しはじめる向きは、見つめる場面ならゴースト → 棺桶、歩く場面なら道の進む向き（どちらもゴーストの後ろから）。
			Vec3 ahead{};
			if (gazeShot) ahead = goal - r.ghostPos;
			else PathAt(r.travel, &ahead);
			float around = r.framing.azimuth;
			if (ahead.x * ahead.x + ahead.z * ahead.z > 1.0e-6f) around = std::atan2(ahead.x, ahead.z);
			target.azimuth = hasGoal ? SolveAzimuth(target, goal, goalNdcX, aspect, around, kPi, goalSight) : around;
			r.targetAzimuth = target.azimuth;
			r.framing = target;
			r.cameraCut = false;
		}
		else
		{
			// 回り込む向きを決め直す（見つめる場面はカメラを止める。暗転して戻す間も止める）。
			const bool walking = r.phase == Phase::Walk || r.phase == Phase::Appear ||
				r.phase == Phase::Arrive || r.phase == Phase::Vanish;
			if (hasGoal && walking)
			{
				Framing probe = r.framing;
				probe.distance = target.distance;
				probe.height = target.height;
				probe.ndcX = target.ndcX;
				probe.ndcY = target.ndcY;
				probe.focus = target.focus;
				r.targetAzimuth = SolveAzimuth(probe, goal, goalNdcX, aspect, r.framing.azimuth, 0.9f, 0.0f);
			}
			Framing& f = r.framing;
			const float ff = Follow(kFocusFollow, step);
			const float fr = Follow(kFramingFollow, step);
			f.focus += (target.focus - f.focus) * ff;
			// 今の向きで柱などがゴーストを隠している時は、早めに回り込む。
			const CameraPose now = PoseFrom(f, aspect);
			const bool hidden = SightBlocked(now.position, f.focus + Vec3(0.0f, kAimHeight, 0.0f));
			f.azimuth += WrapAngle(r.targetAzimuth - f.azimuth) * Follow(hidden ? kAzimuthFollowHidden : kAzimuthFollow, step);
			f.distance = Lerp(f.distance, target.distance, fr);
			f.height = Lerp(f.height, target.height, fr);
			f.ndcX = Lerp(f.ndcX, target.ndcX, fr);
			f.ndcY = Lerp(f.ndcY, target.ndcY, fr);
			f.aimLift = Lerp(f.aimLift, target.aimLift, fr);
		}

		// ---- 手持ちのような、ごくゆっくりした揺れ ----
		CameraPose pose = PoseFrom(r.framing, aspect);
		const float t = r.clock;
		const Vec3 right(std::cos(pose.yaw), 0.0f, -std::sin(pose.yaw));
		const float sway = 1.0f - 0.6f * r.gaze; // 寄っている時は揺れを小さく
		pose.position += right * (0.22f * sway * std::sin(t * kTwoPi / 17.0f)) + Vec3(0.0f, 0.12f * sway * std::sin(t * kTwoPi / 11.0f + 1.0f), 0.0f);
		pose.yaw += 0.006f * std::sin(t * kTwoPi / 13.0f + 0.4f);
		pose.pitch += 0.004f * std::sin(t * kTwoPi / 9.0f + 2.0f);
		const float roll = 0.004f * std::sin(t * kTwoPi / 15.0f);

		const auto* tr = world.Get<ECS::TransformComponent>(r.camera);
		const Vec3 scale = tr ? tr->transform.scale : Vec3(1.0f, 1.0f, 1.0f);
		SetWorldTRS(world, r.camera, pose.position, Vec3(pose.pitch, pose.yaw, roll), scale);
	}

	// 開いた時の暗転明けがまだ「真っ黒で待つ」段階か。
	// シーンの描画準備（Terrain・GPU リソース）が整い、少し落ち着くまでは景色を一切見せず、演出の時計も進めない。
	// 起動直後はウィンドウが出る前（スプラッシュの暗転中）からこの System が動くので、
	// 以前は見えない所で暗転明けが進み、ウィンドウが出た時には途中（草の照り返しだけ見える）になっていた。
	bool IsIntroHolding(ECS::World& world, float step)
	{
		Runtime& r = R();
		if (r.introDone || r.introFadeTime > 0.0f) return false;
		if (SceneManager::Instance().IsCurrentScenePresentationReady(&world)) r.introReadySeconds += step;
		// タイトルのメニューが起動時の先読みを待って画面を黒くしている間も待つ。
		// 以前はその黒の下で暗転明けも見つめる場面も進み切り、黒が晴れた時には途中から始まっていた。
		if (PresentationRuntime::TitleIntroBlack(&world) >= 0.999f) return true;
		return r.introReadySeconds < kIntroHoldSeconds;
	}

	// 開いた時の暗さ（1: 完全な黒 〜 0: なし）。暗い所を長めに保ち、明るい側でふわっと開く。
	float UpdateIntroDark(bool holding, float step)
	{
		Runtime& r = R();
		if (r.introDone) return 0.0f;
		if (holding) return 1.0f;
		r.introFadeTime += step;
		const float k = SmoothStep01(r.introFadeTime / kIntroFadeSeconds);
		if (k >= 1.0f)
		{
			r.introDone = true;
			return 0.0f;
		}
		return 1.0f - k; // 見た目の明るさで暗くする（fade）ので、そのまま滑らかに開けばよい
	}

	// 場面の切り替え（見つめる場面へ / から、一周の終わり）で、景色だけをゆっくり暗くする。
	void UpdateDip(float step, float introDark)
	{
		Runtime& r = R();
		const bool dark = r.phase == Phase::ToWalk || r.phase == Phase::ToGaze;
		const float target = dark ? 1.0f : 0.0f;
		r.dip += (target - r.dip) * Follow(kDipRate, step);
		if (!dark && r.dip < 0.002f) r.dip = 0.0f;
		ApplyGrade(r.dip, introDark);
	}

	void UpdateRocks(ECS::World& world)
	{
		Runtime& r = R();
		for (const Rock& rock : r.rocks)
		{
			const float t = r.clock;
			const Vec3 bob(0.0f, 0.7f * std::sin(t * rock.bobFreq * kTwoPi + rock.phase), 0.0f);
			const Vec3 spin(0.15f * std::sin(t * 0.05f + rock.phase), rock.spinSpeed * t, 0.0f);
			SetTRS(world, rock.entity, rock.base.position + bob, rock.base.rotation + spin, rock.base.scale);
		}
	}

	// ---------------- 始める / 戻す ----------------
	bool Begin(ECS::World& world)
	{
		Runtime& r = R();
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene) return false;

		r.player = {};
		r.camera = {};
		r.goal = {};
		r.saved.clear();
		r.rocks.clear();
		r.obstacles.clear();
		r.hasGazeSpot = false;
		ECS::Entity lane{};
		for (auto& object : scene->GetECSGameObjects())
		{
			if (!object.IsAlive()) continue;
			const std::string& name = object.GetName();
			if (name == kPlayerName) r.player = object.Handle();
			else if (name == kCameraName) r.camera = object.Handle();
			else if (name == kLaneName) lane = object.Handle();
			else if (name == kGazeSpotName && object.TryGet<ECS::TransformComponent>())
			{
				r.gazeSpot = object.TryGet<ECS::TransformComponent>()->world.Translation();
				r.hasGazeSpot = true;
			}
			if (const auto* tr = object.TryGet<ECS::TransformComponent>())
			{
				// カメラが避ける物。
				const float scale = (std::max)(tr->transform.scale.x, tr->transform.scale.z);
				for (const ObstacleKind& kind : kObstacleKinds)
				{
					if (name.rfind(kind.prefix, 0) == 0) r.obstacles.push_back({ tr->world.Translation(), kind.radius * scale, kind.tall });
				}
				if (name == kWallName)
				{
					Vec3 axis = tr->world.Right();
					axis.y = 0.0f;
					const float half = axis.Length() * kWallHalfLength;
					if (axis.LengthSquared() > 1.0e-6f) axis.Normalize();
					for (float d = -half; d <= half + 0.01f; d += 1.0f) r.obstacles.push_back({ tr->world.Translation() + axis * d, 0.9f, true });
				}
			}
			if (name.rfind(kRockPrefix, 0) == 0 && object.TryGet<ECS::TransformComponent>())
			{
				Rock rock;
				rock.entity = object.Handle();
				rock.base = object.TryGet<ECS::TransformComponent>()->transform;
				rock.phase = Rand(0.0f, kTwoPi);
				rock.bobFreq = Rand(0.05f, 0.09f);
				rock.spinSpeed = Rand(0.02f, 0.05f) * (Rand(0.0f, 1.0f) < 0.5f ? -1.0f : 1.0f);
				r.rocks.push_back(rock);
			}
		}
		world.View<cmp_Goal>([&](ECS::Entity e, cmp_Goal&) { if (!r.goal.IsValid()) r.goal = e; });
		if (!IsAlive(world, r.player) || !IsAlive(world, lane) || !BuildPath(world, lane)) return false;

		Remember(world, r.player);
		if (IsAlive(world, r.camera)) Remember(world, r.camera);
		for (const Rock& rock : r.rocks) Remember(world, rock.entity);
		if (const auto* aura = world.Get<ECS::cmp_ModelAura>(r.player)) r.auraIntensity = aura->look.intensity;
		if (const auto* cam = IsAlive(world, r.camera) ? world.Get<cmp_Camera>(r.camera) : nullptr) r.cameraFov = cam->fovDeg;

		Vec3 tangent{};
		r.ghostPos = PathAt(0.0f, &tangent);
		r.yaw = YawFacing(tangent);
		r.lean = 0.0f;
		r.travel = 0.0f;
		r.clock = 0.0f;
		r.orbTimer = 0.0f;
		r.streakTimer = 0.4f;
		r.trailTimer = 0.0f;
		// 最初の向きは、道の進む向きの斜め後ろから探しはじめる。
		r.framing = Framing{};
		r.framing.azimuth = std::atan2(tangent.x, tangent.z);
		r.cameraCut = true;
		// 真っ黒から始め、描画の準備ができてから暗転明けする（UpdateIntroDark）。
		r.dip = 0.0f;
		r.introReadySeconds = 0.0f;
		r.introFadeTime = 0.0f;
		r.introDone = false;
		if (r.hasGazeSpot)
		{
			// 見つめる場面から始める（静かな一枚目）。
			Vec3 look = WorldPos(world, r.goal) - r.gazeSpot;
			look.y = 0.0f;
			r.ghostPos = r.gazeSpot;
			if (look.LengthSquared() > 1.0e-6f) r.yaw = YawFacing(look);
			SetPhase(Phase::Gaze);
			SetGhostVisibility(world, 0.0f, false);
		}
		else
		{
			SetPhase(Phase::Appear);
			SetGhostVisibility(world, 1.0f, true);
		}
		r.active = true;
		return true;
	}

	void Restore(ECS::World& world)
	{
		Runtime& r = R();
		for (const Saved& s : r.saved)
		{
			auto* tr = IsAlive(world, s.entity) ? world.Get<ECS::TransformComponent>(s.entity) : nullptr;
			if (!tr) continue;
			tr->transform = s.transform;
			tr->transform.MarkDirty();
			tr->dirty = true;
		}
		if (auto* d = IsAlive(world, r.player) ? world.Get<ECS::cmp_ModelDissolve>(r.player) : nullptr) d->ClearRuntimeDrive();
		if (auto* aura = IsAlive(world, r.player) ? world.Get<ECS::cmp_ModelAura>(r.player) : nullptr) aura->look.intensity = r.auraIntensity;
		DestroyGlows(world);
		ClearGrade();
		r.saved.clear();
		r.rocks.clear();
		r.active = false;
	}
}

void ECS::sys_TitleDiorama::Update(ECS::World& world, float dt)
{
	(void)dt;
	if (world.IsInitializationPass() || !IsCurrentSceneWorld(world)) return;
	Runtime& r = R();
	const uint64_t serial = SceneManager::Instance().GetSceneChangeSerial();
	if (r.world != &world || r.serial != serial)
	{
		// 別のシーン: 古い World の Entity には触らずに覚え直す。3D の色だけは元に戻す。
		ClearGrade();
		r.glows.clear();
		r.laneLights.clear();
		r.beaconCore = -1;
		r.beaconHalo = -1;
		r.saved.clear();
		r.rocks.clear();
		r.active = false;
		r.world = &world;
		r.serial = serial;
	}
	if (!IsGameSimulationRunning() || !IsTitleWorld(world))
	{
		ClearGrade();
		return;
	}
	if (!r.active && !Begin(world)) return;

	const float realStep = RealDeltaSeconds();
	// 真っ黒で待っている間は演出の時計を止める（見えない所で見つめる場面の時間を使い切らないように）。
	// 置き場所・カメラは毎フレーム合わせるので、明けた瞬間から最初の構図で始まる。
	const bool introHolding = IsIntroHolding(world, realStep);
	const float step = introHolding ? 0.0f : realStep;
	// メニューの「始まりの黒」もここで 3D の暗転として掛ける（明るい所だけ先に浮かないように）。
	const float introDark = (std::max)(UpdateIntroDark(introHolding, realStep), PresentationRuntime::TitleIntroBlack(&world));
	r.clock += step;
	UpdateGhost(world, step);
	UpdateDip(step, introDark);
	UpdateCamera(world, step);
	UpdateGlows(world, step);
	UpdateRocks(world);
}

void ECS::sys_TitleDiorama::EditorPreview(ECS::World& world, float dt)
{
	(void)dt;
	if (IsGameSimulationRunning() || !IsCurrentSceneWorld(world)) return;
	// Play をやめた: 動かした物を置いた位置へ戻し、作った光を消す（Edit のシーンに残さない）。
	if (R().active && R().world == &world) Restore(world);
}

namespace HRGen_sys_TitleDiorama
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_TitleDiorama);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<sys_TitleDiorama>();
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

void Register_sys_TitleDiorama(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_TitleDiorama, 30530, &HRGen_sys_TitleDiorama::InstallFeature);
	}

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_TitleDiorama, &HRGen_sys_TitleDiorama::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_TitleDiorama::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_TitleDiorama::kTypeKey);
		host.Log(message.c_str());
	}
}
