#include "Pch.h"
#include "sys_GoalShine.h"
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationCommon.h"
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationCamera.h"
#include "Scr/Game/Stage/GoalCelebration/GoalCelebrationFx3D.h"

using namespace GoalCelebrationRuntime;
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
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/Core/Logger.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"
#include "Scr/Game/Presentation/GameSe.h"

// =====================================================================
// sys_GoalShine（置いてあるゴールの光沢と発光）
// =====================================================================
namespace
{
	// 本体は黒に近い紫の漆塗り。以前は明るい紫の金属にしていたが、宇宙の空と照明を映して
	// 平たいラベンダー色の箱に見えていた。暗い地に金の縁飾りと光る継ぎ目を載せ、形を飾りで読ませる。
	const DirectX::XMFLOAT4 kShineBodyColor{ 0.035f, 0.020f, 0.060f, 1.0f };
	const DirectX::XMFLOAT3 kShineBodyGlow{ 0.42f, 0.22f, 0.85f };
	// 紋章（もとは赤い部分）と縁飾りは金。
	const DirectX::XMFLOAT4 kShineEmblemColor{ 1.0f, 0.78f, 0.36f, 1.0f };
	const DirectX::XMFLOAT3 kShineEmblemGlow{ 1.0f, 0.64f, 0.24f };
	const DirectX::XMFLOAT4 kShineTrimColor{ 1.0f, 0.77f, 0.38f, 1.0f };
	const DirectX::XMFLOAT3 kShineTrimGlow{ 1.0f, 0.62f, 0.26f };
	// プレイヤーがこの距離（棺桶の表面から, m）より近いと、近いほど強く光る。
	constexpr float kShineNearDistance = 6.0f;

	// 棺桶の部位。材質の元の色で見分ける（Docs/tools/make_coffin_trim.py の材質と合わせる）。
	enum class ShineKind { Body, Emblem, Trim, Glow };

	struct ShinePart
	{
		DirectX::XMFLOAT4 baseColor{};
		float metallic = 0.0f;
		float roughness = 1.0f;
		float clearcoat = 0.0f;
		float specular = 1.0f;
		DirectX::XMFLOAT3 emissive{};
		ShineKind kind = ShineKind::Body;
	};

	ShineKind ClassifyShinePart(const DirectX::XMFLOAT4& c, const DirectX::XMFLOAT3& e)
	{
		if (e.x + e.y + e.z > 0.3f) return ShineKind::Glow;                                 // 継ぎ目の光・宝石
		if (c.x > 0.5f && c.y < 0.35f && c.z < 0.35f) return ShineKind::Emblem;              // 赤く塗られた十字
		if (c.x > 0.85f && c.y > 0.55f && c.y < 0.9f && c.z < 0.5f) return ShineKind::Trim;  // 金の縁飾り
		return ShineKind::Body;
	}

	struct ShineEntry
	{
		ECS::Entity entity{};
		std::vector<ShinePart> original; // 触る前の値（Edit へ戻る時に戻す）
		std::weak_ptr<ModelData> data;
		bool hasLight = false;
		float baseLight = 0.0f;
		float near01 = 0.0f;
		// まわりに浮かぶ光の結晶と、足元の光の輪、立ちのぼる光の柱（Fx3D の常駐の粒の番号）。
		std::vector<int> ambient;
		int ambientRing = -1;
		float moteTimer = 0.0f;
		float beaconTimer = 0.0f;
	};

	struct ShineRuntime
	{
		ECS::World* world = nullptr;
		uint64_t sceneSerial = 0;
		float time = 0.0f;
		std::unordered_map<uint64_t, ShineEntry> entries;
	};

	ShineRuntime& Shine()
	{
		static ShineRuntime runtime;
		return runtime;
	}

	uint64_t ShineKey(ECS::Entity e) { return (static_cast<uint64_t>(e.index) << 32) | e.generation; }

	DirectX::XMFLOAT3 Mul(const DirectX::XMFLOAT3& c, float s) { return { c.x * s, c.y * s, c.z * s }; }

	// pulse は 0..1 の脈動、shimmer は縁飾りを走る光（0..1）、near01 はプレイヤーの近さ。
	void ApplyShinePart(ModelData::MeshPart& part, const ShinePart& original, float pulse, float shimmer, float near01)
	{
		Material& m = part.material;
		switch (original.kind)
		{
		case ShineKind::Emblem:
			m.SetBaseColorFactor(kShineEmblemColor);
			m.SetMetallic(1.0f);
			m.SetRoughness(0.20f);
			m.SetClearcoat(0.6f);
			m.SetSpecularStrength(1.4f);
			m.SetEmissive(Mul(kShineEmblemGlow, 1.2f + 1.0f * pulse + 2.0f * near01));
			return;
		case ShineKind::Trim:
			// 磨いた金。暗い宇宙でも縁が読めるよう、わずかに自分で光らせる。近づくと光が縁を走る。
			m.SetBaseColorFactor(kShineTrimColor);
			m.SetMetallic(1.0f);
			m.SetRoughness(0.22f);
			m.SetClearcoat(0.4f);
			m.SetSpecularStrength(1.4f);
			m.SetEmissive(Mul(kShineTrimGlow, 0.10f + 0.08f * pulse + (0.25f + 0.55f * shimmer) * near01));
			return;
		case ShineKind::Glow:
			// 継ぎ目からもれる光と宝石。ゆっくり脈打ち、近づくと強くなる。
			m.SetEmissive(Mul(original.emissive, 1.4f + 1.3f * pulse + 2.4f * near01));
			return;
		default:
			break;
		}
		m.SetBaseColorFactor(kShineBodyColor);
		m.SetMetallic(0.15f);
		m.SetRoughness(Lerp(0.40f, 0.34f, near01));
		m.SetClearcoat(0.45f); // 漆の艶。強くすると宇宙の空を映して明るい紫の板に見える
		m.SetSpecularStrength(0.9f);
		// 暗い場所でも形が読める程度の、ごく薄い紫の発光。
		m.SetEmissive(Mul(kShineBodyGlow, 0.015f + 0.015f * pulse + 0.05f * near01));
	}

	void RestoreShinePart(ModelData::MeshPart& part, const ShinePart& original)
	{
		Material& m = part.material;
		m.SetBaseColorFactor(original.baseColor);
		m.SetMetallic(original.metallic);
		m.SetRoughness(original.roughness);
		m.SetClearcoat(original.clearcoat);
		m.SetSpecularStrength(original.specular);
		m.SetEmissive(original.emissive);
	}

	// Play をやめた時: 触った見た目とライトの明るさを元へ戻す。
	void RestoreShine(ECS::World& world)
	{
		ShineRuntime& r = Shine();
		Fx3D::DestroyAll(world);
		if (r.entries.empty()) return;
		if (r.world == &world && r.sceneSerial == SceneManager::Instance().GetSceneChangeSerial())
		{
			for (auto& [key, entry] : r.entries)
			{
				(void)key;
				if (!IsAlive(world, entry.entity)) continue;
				if (auto* renderer = world.Get<ECS::cmp_ModelRenderer>(entry.entity))
				{
					const std::shared_ptr<ModelData> data = renderer->GetModelDataShared();
					if (data && data == entry.data.lock())
					{
						auto& parts = data->GetMeshPartsMutable();
						for (size_t i = 0; i < parts.size() && i < entry.original.size(); ++i) RestoreShinePart(parts[i], entry.original[i]);
					}
				}
				if (entry.hasLight)
				{
					if (auto* light = world.Get<ECS::cmp_Light>(entry.entity)) light->intensity = entry.baseLight;
				}
			}
		}
		r.entries.clear();
		r.world = nullptr;
	}

	// 置いてあるゴールのまわり: ゆっくり回りながら浮き沈みする光の結晶と、足元を囲む細い光の輪。
	// ときどき紫の光の玉が静かに昇る。ゴールが動いても付いていき、隠れている間は消す。
	void UpdateGoalAmbient(ECS::World& world, ECS::Entity goal, ShineEntry& entry, bool visible, bool celebrating, float step)
	{
		GoalObb obb{};
		if (!ResolveModelObb(world, goal, obb)) return;
		// 回転を含んだ実寸で決める。どのステージでも、どの向きに置いても同じ見た目になる。
		const Vec3 base = obb.baseCenter;
		const float half = (std::max)(obb.halfWorld.x, obb.halfWorld.z);
		const float height = (std::max)(2.0f * obb.halfWorld.y, 0.2f);
		Vec3 bmax = obb.baseCenter + Vec3(0.0f, height, 0.0f);

		if (entry.ambient.empty())
		{
			constexpr int kCrystals = 4;
			for (int i = 0; i < kCrystals; ++i)
			{
				Fx3D::Piece* piece = Fx3D::Orbiter(world, Fx3D::kShard, i % 2 == 0 ? Fx3D::kGold : Fx3D::kViolet, ECS::Entity{}, base,
					half * 1.05f, 2.0f * kPi * static_cast<float>(i) / kCrystals, 0.32f, height * 1.35f, 0.12f, 0.17f, 1.0e9f);
				if (piece) entry.ambient.push_back(Fx3D::IndexOf(piece));
			}
			if (Fx3D::Piece* ring = Fx3D::Spawn(world, Fx3D::kRing, Fx3D::kGold))
			{
				ring->life = 1.0e9f;
				ring->holdFrac = 1.0f;
				ring->growIn = 0.6f;
				// 長い辺に合わせた正円だと、細い通路に置いた棺では横の壁を突き抜け、
				// 壁の目地（視差の深度）から金色のギザギザが透けて見えていた。棺の形・向きに沿った楕円にする。
				constexpr float kRingMargin = 0.3f;
				ring->rot = Vec3(0.0f, obb.yaw, 0.0f);
				ring->size0 = Vec3(obb.halfWorld.x * 1.12f + kRingMargin, 1.0f, obb.halfWorld.z * 1.12f + kRingMargin);
				entry.ambientRing = Fx3D::IndexOf(ring);
			}
		}

		for (int index : entry.ambient)
		{
			if (Fx3D::Piece* piece = Fx3D::At(index))
			{
				piece->center = base;
				piece->hidden = !visible;
				piece->spin = Vec3(0.0f, 1.4f, 0.0f);
			}
		}
		if (Fx3D::Piece* ring = Fx3D::At(entry.ambientRing))
		{
			ring->pos = base + Vec3(0.0f, 0.03f, 0.0f);
			ring->rot = Vec3(0.0f, obb.yaw, 0.0f);
			ring->hidden = !visible;
		}
		// 遠くからでもゴールの場所が分かるよう、ふたの上から光の筋が絶えず空へ立ちのぼる。
		// クリア演出の間は、カメラの前を遮らないよう止める。
		entry.beaconTimer -= step;
		while (visible && !celebrating && entry.beaconTimer <= 0.0f)
		{
			entry.beaconTimer += 0.11f;
			const float a = Fx3D::Rand(0.0f, 2.0f * kPi);
			const float rr = std::sqrt(Fx3D::Rand(0.0f, 1.0f)) * half * 0.22f;
			const float pick = Fx3D::Rand(0.0f, 1.0f);
			const int tint = pick < 0.55f ? Fx3D::kViolet : (pick < 0.85f ? Fx3D::kWhite : Fx3D::kGold);
			Fx3D::Streak(world, Vec3(base.x + std::cos(a) * rr, bmax.y + 0.05f, base.z + std::sin(a) * rr), tint,
				Fx3D::Rand(0.45f, 0.85f), Fx3D::Rand(0.022f, 0.034f), Fx3D::Rand(2.4f, 3.4f), Fx3D::Rand(1.2f, 1.7f));
		}
		if (!visible || celebrating) entry.beaconTimer = 0.0f;

		entry.moteTimer -= step;
		if (visible && entry.moteTimer <= 0.0f)
		{
			entry.moteTimer = 0.55f;
			if (Fx3D::Piece* mote = Fx3D::Spawn(world, Fx3D::kOrb, Fx3D::kViolet))
			{
				const float a = Fx3D::Rand(0.0f, 2.0f * kPi);
				const float rr = Fx3D::Rand(0.3f, 1.0f) * half;
				mote->pos = base + Vec3(std::cos(a) * rr, Fx3D::Rand(0.1f, 0.5f) * height, std::sin(a) * rr);
				mote->vel = Vec3(0.0f, Fx3D::Rand(0.35f, 0.55f), 0.0f);
				mote->life = Fx3D::Rand(1.8f, 2.6f);
				const float sz = Fx3D::Rand(0.04f, 0.06f);
				mote->size0 = Vec3(sz, sz, sz);
				mote->holdFrac = 0.5f;
				mote->growIn = 0.5f;
			}
		}
	}

	bool IsGameSimulationRunning()
	{
		try { return EditorRuntimeState::ShouldRunGameSimulation(); }
		catch (...) { return false; }
	}
}

void ECS::sys_GoalShine::Update(ECS::World& world, float dt)
{
	(void)dt;
	if (world.IsInitializationPass() || !IsCurrentSceneWorld(world)) return;
	ShineRuntime& r = Shine();
	const uint64_t serial = SceneManager::Instance().GetSceneChangeSerial();
	if (r.world != &world || r.sceneSerial != serial)
	{
		// 別のシーン: 古い World には触らずに覚え直す。
		r.entries.clear();
		r.world = &world;
		r.sceneSerial = serial;
		r.time = 0.0f;
	}
	const float step = ElapsedSeconds();
	r.time += step;
	const float pulse = 0.5f + 0.5f * std::sin(r.time * 2.4f);
	const bool celebrating = GoalCelebration::IsActive();
	Fx3D::Warmup(world);

	Vec3 playerPos{};
	bool hasPlayer = false;
	world.ViewAll<cmp_Player>([&](ECS::Entity e, cmp_Player&)
		{
			if (hasPlayer) return;
			if (const auto* tr = world.Get<ECS::TransformComponent>(e))
			{
				playerPos = tr->world.Translation();
				hasPlayer = true;
			}
		});

	world.ViewAll<cmp_Goal>([&](ECS::Entity e, cmp_Goal& goal)
		{
			auto* renderer = world.Get<ECS::cmp_ModelRenderer>(e);
			if (!renderer || !renderer->HasModel()) return;
			if (!renderer->enabled || !goal.m_enabled)
			{
				auto found = r.entries.find(ShineKey(e));
				if (found != r.entries.end()) UpdateGoalAmbient(world, e, found->second, false, celebrating, step);
				return;
			}
			const std::shared_ptr<ModelData> data = renderer->EnsureEditableModelData();
			if (!data) return;
			auto& parts = data->GetMeshPartsMutable();

			ShineEntry& entry = r.entries[ShineKey(e)];
			entry.entity = e;
			if (entry.original.size() != parts.size())
			{
				entry.original.resize(parts.size());
				for (size_t i = 0; i < parts.size(); ++i)
				{
					const Material& m = parts[i].material;
					ShinePart& o = entry.original[i];
					o.baseColor = m.GetBaseColorFactor();
					o.metallic = m.GetMetallic();
					o.roughness = m.GetRoughness();
					o.clearcoat = m.GetClearcoat();
					o.specular = m.GetSpecularStrength();
					o.emissive = m.GetEmissive();
					o.kind = ClassifyShinePart(o.baseColor, o.emissive);
				}
			}
			entry.data = data;

			// 近さ: 棺桶の箱（水平）からプレイヤーまでの距離。ゴール演出中は最大。
			float nearTarget = celebrating ? 1.0f : 0.0f;
			GoalObb obb{};
			if (!celebrating && hasPlayer && ResolveModelObb(world, e, obb))
			{
				// 棺の箱（回転を含む）の表面からの水平距離。
				const Vec3 l = Vec3::Transform(playerPos, obb.inv);
				const Vec3 clamped(std::clamp(l.x, obb.lmin.x, obb.lmax.x), l.y, std::clamp(l.z, obb.lmin.z, obb.lmax.z));
				Vec3 d = playerPos - Vec3::Transform(clamped, obb.world);
				d.y = 0.0f;
				nearTarget = Sat(1.0f - d.Length() / kShineNearDistance);
			}
			entry.near01 += (nearTarget - entry.near01) * (1.0f - std::exp(-step * 4.0f));

			// 縁飾りを一筋の光がゆっくり通り過ぎる（2.6 秒ごと）。
			const float sweep = std::fmod(r.time, 2.6f) / 2.6f;
			const float shimmer = std::exp(-std::pow((sweep - 0.5f) * 6.0f, 2.0f));
			for (size_t i = 0; i < parts.size(); ++i) ApplyShinePart(parts[i], entry.original[i], pulse, shimmer, entry.near01);
			UpdateGoalAmbient(world, e, entry, true, celebrating, step);

			if (auto* light = world.Get<ECS::cmp_Light>(e))
			{
				if (!entry.hasLight)
				{
					entry.hasLight = true;
					entry.baseLight = light->intensity;
				}
				light->intensity = entry.baseLight * (0.85f + 0.30f * pulse + 0.75f * entry.near01);
			}
		});

	// ゴール演出と、ゴールのまわりの光の粒を進める（演出が出した粒もここで動かす）。
	Fx3D::Update(world, step);
}

void ECS::sys_GoalShine::EditorPreview(ECS::World& world, float dt)
{
	(void)dt;
	if (IsGameSimulationRunning() || !IsCurrentSceneWorld(world)) return;
	RestoreShine(world);
}


namespace HRGen_sys_GoalShine
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_GoalShine);

	static void InstallFeature(ECS::World& world) { world.AddSystem<sys_GoalShine>(); }
}

void Register_sys_GoalShine(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	// ゴールの光沢と発光。描画より前の Update で毎フレーム付ける。
	if (host.RegisterEcsInstaller)
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_GoalShine, 30510, &HRGen_sys_GoalShine::InstallFeature);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_GoalShine::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_GoalShine::kTypeKey);
		host.Log(message.c_str());
	}
}
