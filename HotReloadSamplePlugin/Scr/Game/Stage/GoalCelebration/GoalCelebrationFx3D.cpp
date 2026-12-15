#include "Pch.h"
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationFx3D.h"
#include <imgui_internal.h>
#include "Framework/Runtime/RuntimeFontManager.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Scr/Common/Camera/cmp_Camera.h"
#include "Scr/Game/Stage/cmp_Goal.h"
#include "Scr/Game/Player/cmp_Player.h"
#include "Scr/Common/Render/Light/cmp_Light.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Render/cmp_StringRender.h"
#include "Scr/Common/Physics/cmp_Collider.h"
#include "Scr/Common/Render/cmp_ModelBatchRenderer.h"
#include "Scr/Game/Gimmick/cmp_MovingWall.h"
#include "Scr/Game/Gimmick/cmp_OffsetMover.h"
#include "Scr/Game/Gimmick/cmp_TimePhasePlatform.h"
#include "Scr/Game/Gimmick/cmp_TreeGrowth.h"
#include "Scr/Game/Stage/StageProgressContext.h"
#include "Scr/Game/Presentation/GameFeelRuntime.h"
#include "Scr/Common/Camera/sys_Camera.h"
#include "Scr/Common/Camera/CameraCollisionUtility.h"
#include "Scr/Common/Render/sys_RenderString2D.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Framework/Core/Logger.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"
#include "Scr/Game/Presentation/GameSe.h"
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationCommon.h"
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationCamera.h"
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationBanner.h"
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationCoffin.h"

using namespace GoalCelebrationRuntime;

namespace Fx3D
{
	namespace
	{

	const DirectX::XMFLOAT3 kLightColor[kTintCount] = {
		{ 1.00f, 0.72f, 0.38f },
		{ 0.68f, 0.46f, 1.00f },
		{ 1.00f, 0.95f, 0.88f },
	};

	const std::string& ModelPath(int shape, int tint)
	{
		static const char* kShapeName[kShapeCount] = { "Shard", "Orb", "Ring", "Streak" };
		static const char* kTintName[kTintCount] = { "Gold", "Violet", "White" };
		static std::string paths[kShapeCount][kTintCount];
		std::string& path = paths[shape][tint];
		if (path.empty())
		{
			path = std::string("Asset/Model/MyGame/エフェクト/GoalFx/Fx_") + kShapeName[shape] + "_" + kTintName[tint] + ".gltf";
		}
		return path;
	}

	struct FlashLight
	{
		ECS::Entity entity{};
		bool busy = false;
		Vec3 pos{};
		DirectX::XMFLOAT3 color{};
		float peak = 0.0f;
		float range = 6.0f;
		float age = 0.0f;
		float delay = 0.0f;
		float attack = 0.04f;
		float hold = 0.0f;
		float decay = 0.4f;
	};

	constexpr size_t kMaxPieces = 420; // 花火を多層にしたぶん増やす（重なる時で約 300 粒）
	constexpr int kFlashLightPriority = 853;
	constexpr size_t kMaxLights = 6;

	struct Pool
	{
		ECS::World* world = nullptr;
		uint64_t serial = 0;
		std::vector<Piece> pieces;
		std::vector<FlashLight> lights;
		std::mt19937 rng{ 20261013u };
		bool warmed = false;
	};

	Pool& P()
	{
		static Pool pool;
		return pool;
	}

	// この World に残っている演出の粒（GoalFx のモデル）をすべて消す。
	// リトライ（同じステージの読み込み直し）で Play 中に作った Entity が持ち越されると、番号だけでは見失い、
	// 読み込むたびに粒が増え続ける。モデルのパスで見つけて消す。
	void DestroyStrayPieces(ECS::World& world)
	{
		static const std::string kFxDir = "Asset/Model/MyGame/エフェクト/GoalFx/";
		std::vector<ECS::Entity> doomed;
		world.ViewAll<ECS::cmp_ModelRenderer>([&](ECS::Entity e, ECS::cmp_ModelRenderer& mr)
			{
				if (mr.path.rfind(kFxDir, 0) == 0) doomed.push_back(e);
			});
		// 閃光用のライト（モデルを持たず、この優先度のもの）も同じく持ち越されるので消す。
		world.ViewAll<ECS::cmp_Light>([&](ECS::Entity e, ECS::cmp_Light& light)
			{
				if (light.priority == kFlashLightPriority && !world.Has<ECS::cmp_ModelRenderer>(e)) doomed.push_back(e);
			});
		for (ECS::Entity e : doomed)
		{
			if (world.IsAlive(e)) world.Destroy(e);
		}
		if (!doomed.empty()) Debug::Logger::Instance().Info("GoalCelebration", "Removed %d left-over fx pieces.", static_cast<int>(doomed.size()));
	}

	// シーンが変わったら、前のシーンから持ち越された粒を片付けてから覚え直す。
	void Bind(ECS::World& world)
	{
		Pool& p = P();
		const uint64_t serial = SceneManager::Instance().GetSceneChangeSerial();
		if (p.world == &world && p.serial == serial) return;
		DestroyStrayPieces(world);
		p.pieces.clear();
		p.lights.clear();
		p.pieces.reserve(kMaxPieces); // 返したポインタ・番号が動かないように
		p.lights.reserve(kMaxLights);
		p.world = &world;
		p.serial = serial;
		p.warmed = false;
	}
	}

	float Rand(float lo, float hi)
	{
		std::uniform_real_distribution<float> d(lo, hi);
		return d(P().rng);
	}
	namespace
	{

	Vec3 RandomDir(float upBias)
	{
		const float a = Rand(0.0f, 2.0f * kPi);
		const float y = Rand(-1.0f + 2.0f * Sat(upBias), 1.0f);
		const float r = std::sqrt((std::max)(0.0f, 1.0f - y * y));
		return Vec3(std::cos(a) * r, y, std::sin(a) * r);
	}

	void SetVisible(ECS::World& world, ECS::Entity e, bool visible)
	{
		if (!IsAlive(world, e)) return;
		if (auto* mr = world.Get<ECS::cmp_ModelRenderer>(e)) mr->enabled = visible;
	}
	}

	Piece* Spawn(ECS::World& world, int shape, int tint)
	{
		Bind(world);
		Pool& p = P();
		for (Piece& piece : p.pieces)
		{
			if (piece.busy || piece.shape != shape || piece.tint != tint || !IsAlive(world, piece.entity)) continue;
			Piece fresh;
			fresh.entity = piece.entity;
			fresh.shape = shape;
			fresh.tint = tint;
			fresh.busy = true;
			fresh.rot = Vec3(Rand(0.0f, 6.28f), Rand(0.0f, 6.28f), Rand(0.0f, 6.28f));
			piece = fresh;
			return &piece;
		}
		if (p.pieces.size() >= kMaxPieces) return nullptr;

		const ECS::Entity e = world.Create();
		auto* tr = world.Emplace<ECS::TransformComponent>(e);
		auto* mr = world.Emplace<ECS::cmp_ModelRenderer>(e);
		if (!tr || !mr)
		{
			world.Destroy(e);
			return nullptr;
		}
		mr->drawPhase = DrawPhase3D::Lit; // 影は落とさない
		mr->receiveShadow = false;
		mr->path = ModelPath(shape, tint);
		if (!mr->LoadModelFromPath(mr->path))
		{
			world.Destroy(e);
			return nullptr;
		}
		mr->enabled = false;
		Piece piece;
		piece.entity = e;
		piece.shape = shape;
		piece.tint = tint;
		piece.busy = true;
		piece.rot = Vec3(Rand(0.0f, 6.28f), Rand(0.0f, 6.28f), Rand(0.0f, 6.28f));
		p.pieces.push_back(piece);
		return &p.pieces.back();
	}
	void Flash(ECS::World& world, const Vec3& at, int tint, float peak, float range, float attack, float hold, float decay, float delay)
	{
		Bind(world);
		Pool& p = P();
		FlashLight* slot = nullptr;
		for (FlashLight& l : p.lights)
		{
			if (!l.busy && IsAlive(world, l.entity)) { slot = &l; break; }
		}
		if (!slot)
		{
			if (p.lights.size() >= kMaxLights) return;
			const ECS::Entity e = world.Create();
			auto* tr = world.Emplace<ECS::TransformComponent>(e);
			auto* light = world.Emplace<ECS::cmp_Light>(e);
			if (!tr || !light)
			{
				world.Destroy(e);
				return;
			}
			light->type = static_cast<int>(ECS::LightType::Point);
			light->followTransform = true;
			light->castVisualShadow = false;
			light->priority = kFlashLightPriority; // 持ち越された時に見つけて消すための目印も兼ねる
			light->enabled = false;
			p.lights.push_back(FlashLight{});
			slot = &p.lights.back();
			slot->entity = e;
		}
		FlashLight& l = *slot;
		const ECS::Entity e = l.entity;
		l = FlashLight{};
		l.entity = e;
		l.busy = true;
		l.pos = at;
		l.color = kLightColor[tint];
		l.peak = peak;
		l.range = range;
		l.attack = (std::max)(attack, 0.01f);
		l.hold = hold;
		l.decay = (std::max)(decay, 0.05f);
		l.delay = delay;
	}
	void Warmup(ECS::World& world)
	{
		Bind(world);
		if (P().warmed) return;
		P().warmed = true;
		for (int shape = 0; shape < kShapeCount; ++shape)
		{
			for (int tint = 0; tint < kTintCount; ++tint)
			{
				if (Piece* piece = Spawn(world, shape, tint)) piece->busy = false; // 使わずにプールへ戻す
			}
		}
	}
	namespace
	{

	// ---------------- 部品 ----------------
	// 四方へ飛び散る光の粒（結晶なら回りながら面がきらめく）。
	void Burst(ECS::World& world, const Vec3& at, int count, int shape, int tint, float speedMin, float speedMax,
		float upBias, float gravity, float life, float size)
	{
		for (int i = 0; i < count; ++i)
		{
			Piece* piece = Spawn(world, shape, tint);
			if (!piece) return;
			const Vec3 dir = RandomDir(upBias);
			piece->pos = at + dir * 0.1f;
			piece->vel = dir * Rand(speedMin, speedMax);
			piece->gravity = gravity;
			piece->drag = 1.8f;
			piece->life = life * Rand(0.75f, 1.2f);
			const float s = size * Rand(0.7f, 1.25f);
			piece->size0 = Vec3(s, s, s);
			piece->size1 = Vec3(0.0f, 0.0f, 0.0f);
			piece->spin = Vec3(Rand(-9.0f, 9.0f), Rand(-9.0f, 9.0f), Rand(-9.0f, 9.0f));
		}
	}

	// 地面を広がる光の輪。
	void Ring(ECS::World& world, const Vec3& ground, float r0, float r1, float life, int tint, float delay = 0.0f)
	{
		Piece* piece = Spawn(world, kRing, tint);
		if (!piece) return;
		piece->pos = ground + Vec3(0.0f, 0.03f, 0.0f);
		piece->life = life;
		piece->delay = delay;
		piece->size0 = Vec3(r0, 1.0f, r0);
		piece->size1 = Vec3(r1, 1.0f, r1);
		piece->expand = true;
		piece->growIn = 0.0f;
		piece->rot = Vec3(0.0f, Rand(0.0f, 6.28f), 0.0f);
	}
	}

	void Pearl(ECS::World& world, const Vec3& at, int tint, float size, float life)
	{
		Piece* piece = Spawn(world, kOrb, tint);
		if (!piece) return;
		piece->pos = at;
		piece->vel = Vec3(0.0f, 0.15f, 0.0f);
		piece->life = life;
		piece->size0 = Vec3(size, size, size);
		piece->holdFrac = 0.0f;
		piece->growIn = 0.03f;
	}
	void Streak(ECS::World& world, const Vec3& at, int tint, float length, float width, float speed, float life)
	{
		Piece* piece = Spawn(world, kStreak, tint);
		if (!piece) return;
		piece->pos = at;
		piece->vel = Vec3(0.0f, speed, 0.0f);
		piece->drag = 0.6f;
		piece->life = life;
		piece->size0 = Vec3(width, length, width);
		piece->size1 = Vec3(0.0f, length * 0.4f, 0.0f);
		piece->holdFrac = 0.2f;
		piece->rot = Vec3(0.0f, Rand(0.0f, 6.28f), 0.0f);
		piece->growIn = 0.06f;
	}
	Piece* Orbiter(ECS::World& world, int shape, int tint, ECS::Entity follow, const Vec3& center, float radius, float angle,
		float angSpeed, float height, float bobAmp, float size, float life)
	{
		Piece* piece = Spawn(world, shape, tint);
		if (!piece) return nullptr;
		piece->orbit = true;
		piece->follow = follow;
		piece->center = center;
		piece->radius = radius;
		piece->angle = angle;
		piece->angSpeed = angSpeed;
		piece->height = height;
		piece->bobAmp = bobAmp;
		piece->bobFreq = Rand(0.35f, 0.6f);
		piece->bobPhase = Rand(0.0f, 6.28f);
		piece->life = life;
		piece->size0 = Vec3(size, size, size);
		piece->holdFrac = life > 100.0f ? 1.0f : 0.75f;
		piece->growIn = 0.35f;
		piece->spin = Vec3(0.0f, Rand(1.0f, 2.0f), 0.0f);
		piece->rot = Vec3(0.0f, 0.0f, 0.0f);
		return piece;
	}
	void Update(ECS::World& world, float dt)
	{
		Bind(world);
		Pool& p = P();
		for (Piece& piece : p.pieces)
		{
			if (!piece.busy) continue;
			if (!IsAlive(world, piece.entity)) { piece.busy = false; continue; }
			if (piece.delay > 0.0f)
			{
				piece.delay -= dt;
				SetVisible(world, piece.entity, false);
				continue;
			}
			piece.age += dt;
			if (piece.age >= piece.life)
			{
				piece.busy = false;
				SetVisible(world, piece.entity, false);
				continue;
			}

			Vec3 pos;
			if (piece.orbit)
			{
				if (IsAlive(world, piece.follow))
				{
					if (const auto* ftr = world.Get<ECS::TransformComponent>(piece.follow)) piece.center = ftr->world.Translation();
				}
				piece.angle += piece.angSpeed * dt;
				const float bob = piece.bobAmp * std::sin(piece.age * piece.bobFreq * 2.0f * kPi + piece.bobPhase);
				pos = piece.center + Vec3(std::cos(piece.angle) * piece.radius, piece.height + bob, std::sin(piece.angle) * piece.radius);
			}
			else
			{
				const float damp = std::exp(-piece.drag * dt);
				piece.vel = piece.vel * damp;
				piece.vel.y -= piece.gravity * dt;
				piece.pos += piece.vel * dt;
				pos = piece.pos;
			}
			piece.rot += piece.spin * dt;

			const float t = piece.age / (std::max)(piece.life, 1.0e-3f);
			Vec3 size;
			if (piece.expand)
			{
				size = Vec3::Lerp(piece.size0, piece.size1, EaseOutCubic(t));
				pos.y -= 0.12f * SmoothStep((t - 0.7f) / 0.3f); // 最後は地面へ沈んで消える
			}
			else
			{
				const float shrink = SmoothStep((t - piece.holdFrac) / (std::max)(1.0f - piece.holdFrac, 1.0e-3f));
				size = Vec3::Lerp(piece.size0, piece.size1, shrink);
			}
			if (piece.growIn > 0.0f) size *= EaseOutCubic(piece.age / piece.growIn);

			auto* tr = world.Get<ECS::TransformComponent>(piece.entity);
			if (!tr) continue;
			const bool tiny = size.x < 1.0e-3f && size.y < 1.0e-3f && size.z < 1.0e-3f;
			const Math::Matrix m = Math::Matrix::CreateScale((std::max)(size.x, 1.0e-4f), (std::max)(size.y, 1.0e-4f), (std::max)(size.z, 1.0e-4f))
				* Math::Matrix::CreateFromYawPitchRoll(piece.rot.y, piece.rot.x, piece.rot.z)
				* Math::Matrix::CreateTranslation(pos);
			tr->transform.SetLocalMatrix(m);
			tr->world = m;
			tr->dirty = true;
			SetVisible(world, piece.entity, !piece.hidden && !tiny);
		}

		for (FlashLight& l : p.lights)
		{
			if (!l.busy) continue;
			auto* light = IsAlive(world, l.entity) ? world.Get<ECS::cmp_Light>(l.entity) : nullptr;
			auto* tr = IsAlive(world, l.entity) ? world.Get<ECS::TransformComponent>(l.entity) : nullptr;
			if (!light || !tr) { l.busy = false; continue; }
			if (l.delay > 0.0f)
			{
				l.delay -= dt;
				light->enabled = false;
				continue;
			}
			l.age += dt;
			float env = 0.0f;
			if (l.age < l.attack) env = l.age / l.attack;
			else if (l.age < l.attack + l.hold) env = 1.0f;
			else env = 1.0f - SmoothStep((l.age - l.attack - l.hold) / l.decay);
			if (l.age >= l.attack + l.hold + l.decay)
			{
				l.busy = false;
				light->enabled = false;
				continue;
			}
			const Math::Matrix m = Math::Matrix::CreateTranslation(l.pos);
			tr->transform.SetLocalMatrix(m);
			tr->world = m;
			tr->dirty = true;
			light->enabled = true;
			light->color = l.color;
			light->range = l.range;
			light->intensity = l.peak * env;
		}
	}
	Piece* At(int index)
	{
		Pool& p = P();
		return (index >= 0 && index < static_cast<int>(p.pieces.size())) ? &p.pieces[static_cast<size_t>(index)] : nullptr;
	}
	int IndexOf(const Piece* piece)
	{
		Pool& p = P();
		if (!piece || p.pieces.empty()) return -1;
		return static_cast<int>(piece - p.pieces.data());
	}
	void DestroyAll(ECS::World& world)
	{
		Pool& p = P();
		if (p.world == &world && p.serial == SceneManager::Instance().GetSceneChangeSerial())
		{
			for (Piece& piece : p.pieces) if (IsAlive(world, piece.entity)) world.Destroy(piece.entity);
			for (FlashLight& l : p.lights) if (IsAlive(world, l.entity)) world.Destroy(l.entity);
		}
		p.pieces.clear();
		p.lights.clear();
		p.world = nullptr;
	}
	void Impact(ECS::World& world, const Vec3& chest, float H)
	{
		Flash(world, chest, kGold, 4.0f, 4.5f * H, 0.03f, 0.05f, 0.45f);
		Burst(world, chest, 10, kShard, kGold, 2.5f * H, 4.0f * H, 0.25f, 5.0f, 0.7f, 0.10f * H);
		Burst(world, chest, 6, kShard, kWhite, 2.0f * H, 3.2f * H, 0.35f, 5.0f, 0.6f, 0.08f * H);
	}
	void Landing(ECS::World& world, const Vec3& feet, float H)
	{
		Ring(world, feet, 0.15f * H, 1.3f * H, 0.45f, kGold);
		Ring(world, feet, 0.10f * H, 0.8f * H, 0.40f, kWhite, 0.06f);
		Burst(world, feet + Vec3(0.0f, 0.15f * H, 0.0f), 12, kShard, kGold, 1.8f * H, 3.0f * H, 0.75f, 6.0f, 0.9f, 0.09f * H);
		Flash(world, feet + Vec3(0.0f, 0.5f * H, 0.0f), kGold, 3.5f, 4.0f * H, 0.03f, 0.1f, 0.6f);
	}
	void JoyBounce(ECS::World& world, const Vec3& feet, float H)
	{
		Ring(world, feet, 0.1f * H, 1.0f * H, 0.4f, kGold);
		Burst(world, feet + Vec3(0.0f, 0.1f * H, 0.0f), 5, kShard, kWhite, 1.4f * H, 2.2f * H, 0.8f, 6.0f, 0.6f, 0.07f * H);
		Flash(world, feet + Vec3(0.0f, 0.4f * H, 0.0f), kGold, 3.0f, 3.0f * H, 0.03f, 0.0f, 0.35f);
	}
	void Firework(ECS::World& world, const Vec3& at, int tint, float H)
	{
		// 打ち上げ: 下から光の筋が昇り、頂点で開く。開く粒は筋が届くまで delay で待たせる。
		constexpr float kRiseSeconds = 0.38f;
		const float riseHeight = 2.4f * H;
		if (Piece* rocket = Spawn(world, kStreak, kWhite))
		{
			rocket->pos = at - Vec3(0.0f, riseHeight, 0.0f);
			rocket->vel = Vec3(0.0f, riseHeight / kRiseSeconds * 1.25f, 0.0f);
			rocket->drag = 0.6f;
			rocket->life = kRiseSeconds;
			rocket->size0 = Vec3(0.035f * H, 0.55f * H, 0.035f * H);
			rocket->size1 = Vec3(0.0f, 0.2f * H, 0.0f);
			rocket->holdFrac = 0.6f;
			rocket->growIn = 0.05f;
		}

		// 外側の大きな殻（色）。球面に均等に並べ、少しだけばらつかせると「ちゃんとした」花火の形になる。
		const int stars = 30;
		const float speed = 2.7f * H;
		const float golden = 2.39996323f; // 黄金角
		for (int i = 0; i < stars; ++i)
		{
			Piece* piece = Spawn(world, kOrb, (i % 5 == 0) ? kWhite : tint);
			if (!piece) break;
			const float y = 1.0f - 2.0f * (static_cast<float>(i) + 0.5f) / static_cast<float>(stars);
			const float r = std::sqrt((std::max)(0.0f, 1.0f - y * y));
			const float a = golden * static_cast<float>(i) + Rand(-0.15f, 0.15f);
			const Vec3 dir(std::cos(a) * r, y, std::sin(a) * r);
			piece->pos = at;
			piece->delay = kRiseSeconds;
			piece->vel = dir * speed * Rand(0.92f, 1.05f);
			piece->gravity = 1.1f * H;
			piece->drag = 1.5f;
			piece->life = Rand(1.0f, 1.35f);
			const float s = 0.075f * H;
			piece->size0 = Vec3(s, s, s);
			piece->holdFrac = 0.4f;
			piece->growIn = 0.05f;
		}

		// 内側の小さな白い殻。少し遅れて開き、二重の花に見せる。
		for (int i = 0; i < 14; ++i)
		{
			Piece* piece = Spawn(world, kOrb, kWhite);
			if (!piece) break;
			const Vec3 dir = RandomDir(0.0f);
			piece->pos = at;
			piece->delay = kRiseSeconds + 0.10f;
			piece->vel = dir * speed * 0.45f * Rand(0.85f, 1.1f);
			piece->gravity = 0.9f * H;
			piece->drag = 1.8f;
			piece->life = Rand(0.7f, 0.9f);
			const float s = 0.055f * H;
			piece->size0 = Vec3(s, s, s);
			piece->holdFrac = 0.3f;
			piece->growIn = 0.04f;
		}

		// 開いた後にゆっくり垂れて瞬く金の結晶（しだれ）。
		for (int i = 0; i < 10; ++i)
		{
			Piece* piece = Spawn(world, kShard, kGold);
			if (!piece) break;
			const Vec3 dir = RandomDir(0.2f);
			piece->pos = at + dir * (0.9f * H);
			piece->delay = kRiseSeconds + Rand(0.35f, 0.6f);
			piece->vel = dir * 0.3f * H;
			piece->gravity = 0.6f * H;
			piece->drag = 2.5f;
			piece->life = Rand(0.6f, 0.9f);
			const float s = 0.05f * H;
			piece->size0 = Vec3(s, s, s);
			piece->holdFrac = 0.15f;
			piece->growIn = 0.06f;
			piece->spin = Vec3(Rand(-12.0f, 12.0f), Rand(-12.0f, 12.0f), Rand(-12.0f, 12.0f));
		}
		Flash(world, at, tint, 3.8f, 7.0f * H, 0.04f, 0.08f, 0.75f, kRiseSeconds);
	}
	void Pillar(ECS::World& world, const Vec3& base, float H, float life)
	{
		const float pillarLife = std::clamp(life, 0.8f, 6.0f);
		// 金の柱と、その中の白い芯。ゆっくり出てきて、終わりに細くなって消える。
		const struct { int tint; float width; float height; } beams[] = {
			{ kGold, 0.55f, 7.0f },
			{ kWhite, 0.20f, 8.0f },
		};
		for (const auto& b : beams)
		{
			Piece* piece = Spawn(world, kStreak, b.tint);
			if (!piece) break;
			piece->pos = base;
			piece->life = pillarLife;
			piece->size0 = Vec3(b.width * H, b.height * H, b.width * H);
			piece->size1 = Vec3(0.0f, b.height * H * 1.2f, 0.0f);
			piece->holdFrac = 0.82f;
			piece->growIn = 0.35f;
			piece->rot = Vec3(0.0f, Rand(0.0f, 6.28f), 0.0f);
			piece->spin = Vec3(0.0f, 1.2f, 0.0f);
		}
		Ring(world, base, 0.2f * H, 1.8f * H, 0.6f, kGold);
		Ring(world, base, 0.2f * H, 2.6f * H, 0.8f, kWhite, 0.10f);

		// 柱のまわりを螺旋を描いて昇る光の玉。少しずつ遅らせて出し、帯のように見せる。
		const int count = 18;
		for (int i = 0; i < count; ++i)
		{
			Piece* piece = Spawn(world, kOrb, (i % 3 == 0) ? kWhite : kGold);
			if (!piece) break;
			const float a = 0.9f * static_cast<float>(i);
			const float r = 0.45f * H;
			piece->pos = base + Vec3(std::cos(a) * r, 0.1f * H, std::sin(a) * r);
			piece->delay = 0.06f * static_cast<float>(i);
			// 接線方向へ少し流して、昇りながら回り込む。
			piece->vel = Vec3(-std::sin(a) * 0.8f * H, Rand(2.6f, 3.4f) * H, std::cos(a) * 0.8f * H);
			piece->drag = 0.9f;
			piece->life = Rand(1.0f, 1.4f);
			const float s = Rand(0.05f, 0.07f) * H;
			piece->size0 = Vec3(s, s, s);
			piece->holdFrac = 0.45f;
			piece->growIn = 0.12f;
		}
		Flash(world, base + Vec3(0.0f, 1.0f * H, 0.0f), kGold, 4.5f, 5.0f * H, 0.25f, (std::max)(pillarLife - 0.8f, 0.0f), 0.5f);
	}
	void Twinkle(ECS::World& world, const Vec3& chest, float H, float dt, float& timer)
	{
		timer -= dt;
		while (timer <= 0.0f)
		{
			timer += Rand(0.07f, 0.12f);
			Piece* piece = Spawn(world, kShard, Rand(0.0f, 1.0f) < 0.6f ? kWhite : kGold);
			if (!piece) return;
			// 体には重ねない。体の外側の輪の中に出す。
			const float a = Rand(0.0f, 2.0f * kPi);
			const float r = Rand(0.85f, 1.5f) * H;
			piece->pos = chest + Vec3(std::cos(a) * r, Rand(-0.6f, 0.9f) * H, std::sin(a) * r);
			piece->vel = Vec3(0.0f, 0.12f * H, 0.0f);
			piece->life = Rand(0.4f, 0.6f);
			const float s = Rand(0.045f, 0.07f) * H;
			piece->size0 = Vec3(s, s, s);
			piece->holdFrac = 0.15f;
			piece->growIn = 0.08f;
			piece->spin = Vec3(Rand(-6.0f, 6.0f), Rand(8.0f, 14.0f), Rand(-6.0f, 6.0f));
		}
	}
	void Finale(ECS::World& world, const Vec3& feet, float H)
	{
		Ring(world, feet, 0.2f * H, 1.6f * H, 0.5f, kGold);
		Ring(world, feet, 0.1f * H, 1.1f * H, 0.45f, kWhite, 0.08f);
		// 足元から冠の形に噴き上がる光の玉。
		const int count = 16;
		for (int i = 0; i < count; ++i)
		{
			Piece* piece = Spawn(world, kOrb, (i % 2 == 0) ? kGold : kWhite);
			if (!piece) break;
			const float a = 2.0f * kPi * static_cast<float>(i) / static_cast<float>(count);
			const Vec3 out(std::cos(a), 0.0f, std::sin(a));
			piece->pos = feet + out * (0.5f * H) + Vec3(0.0f, 0.1f * H, 0.0f);
			piece->vel = out * (1.1f * H) + Vec3(0.0f, Rand(2.8f, 3.3f) * H, 0.0f);
			piece->gravity = 4.5f * H;
			piece->drag = 0.8f;
			piece->life = Rand(0.8f, 1.0f);
			const float s = 0.06f * H;
			piece->size0 = Vec3(s, s, s);
			piece->holdFrac = 0.5f;
			piece->growIn = 0.05f;
		}
		Burst(world, feet + Vec3(0.0f, 0.8f * H, 0.0f), 8, kShard, kWhite, 1.2f * H, 2.0f * H, 0.6f, 4.0f, 0.7f, 0.06f * H);
		Flash(world, feet + Vec3(0.0f, 0.6f * H, 0.0f), kGold, 3.5f, 4.0f * H, 0.04f, 0.1f, 0.5f);
	}
	void Halo(ECS::World& world, ECS::Entity player, float H, float feetOffset, float life)
	{
		for (int i = 0; i < 5; ++i)
		{
			const float a = 2.0f * kPi * static_cast<float>(i) / 5.0f;
			Orbiter(world, kOrb, i % 2 == 0 ? kGold : kWhite, player, Vec3(), 0.7f * H, a, 1.6f,
				feetOffset + (0.45f + 0.12f * static_cast<float>(i % 3)) * H, 0.08f * H, 0.055f * H, life);
		}
	}
	void CoffinOpen(ECS::World& world, const Vec3& top, float radius, float H, float glowSeconds)
	{
		Flash(world, top + Vec3(0.0f, 0.1f, 0.0f), kViolet, 9.0f, 3.5f + 2.0f * radius, 0.08f, glowSeconds, 0.3f);
		Burst(world, top + Vec3(0.0f, 0.1f, 0.0f), 10, kShard, kViolet, 1.5f * H, 2.6f * H, 0.85f, 5.0f, 0.9f, 0.08f * H);
		Ring(world, top, 0.2f * radius, 1.6f * radius, 0.45f, kViolet);
	}
	void CoffinRise(ECS::World& world, const Vec3& top, float radius, float H, float dt, float& streakTimer, float& soulTimer)
	{
		streakTimer -= dt;
		while (streakTimer <= 0.0f)
		{
			streakTimer += 0.06f;
			const float a = Rand(0.0f, 2.0f * kPi);
			const float r = std::sqrt(Rand(0.0f, 1.0f)) * radius * 0.45f;
			Streak(world, top + Vec3(std::cos(a) * r, -0.1f, std::sin(a) * r), Rand(0.0f, 1.0f) < 0.6f ? kGold : kWhite,
				Rand(0.5f, 0.9f) * H, 0.035f * H, Rand(2.5f, 4.0f) * H, Rand(0.45f, 0.7f));
		}
		soulTimer -= dt;
		while (soulTimer <= 0.0f)
		{
			soulTimer += 0.16f;
			Piece* piece = Spawn(world, kOrb, kViolet);
			if (!piece) break;
			const float a = Rand(0.0f, 2.0f * kPi);
			const float r = std::sqrt(Rand(0.0f, 1.0f)) * radius * 0.5f;
			piece->pos = top + Vec3(std::cos(a) * r, 0.0f, std::sin(a) * r);
			piece->vel = Vec3(Rand(-0.2f, 0.2f), Rand(0.7f, 1.1f) * H, Rand(-0.2f, 0.2f));
			piece->drag = 0.5f;
			piece->life = Rand(0.9f, 1.3f);
			const float s = Rand(0.05f, 0.08f) * H;
			piece->size0 = Vec3(s, s, s);
			piece->holdFrac = 0.4f;
			piece->growIn = 0.2f;
		}
	}
	void CoffinClose(ECS::World& world, const Vec3& top, const Vec3& ground, float radius, float H)
	{
		Ring(world, ground, 0.6f * radius, 2.8f * radius, 0.55f, kGold);
		Ring(world, ground, 0.6f * radius, 3.8f * radius, 0.75f, kViolet, 0.06f);
		Burst(world, top, 12, kShard, kGold, 2.0f * H, 3.4f * H, 0.3f, 6.0f, 0.8f, 0.09f * H);
		Flash(world, top + Vec3(0.0f, 0.4f * H, 0.0f), kGold, 5.0f, 4.0f + 2.0f * radius, 0.03f, 0.08f, 0.55f);
		Firework(world, top + Vec3(0.0f, 1.2f * radius + 1.6f * H, 0.0f), kGold, H);
	}
}
