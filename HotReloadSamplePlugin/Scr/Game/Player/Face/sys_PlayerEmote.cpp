#include "Pch.h"
#include "Scr/Game/Player/Face/sys_PlayerEmote.h"

#include <array>
#include <unordered_map>

#include "Framework/Core/ExceptionDiagnostics.h"
#include "Framework/Graphics/Device/DescriptorAllocator.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Game/Player/Face/PlayerFaceAtlas.h"
#include "Scr/Game/Player/Face/cmp_PlayerFace.h"
#include "Scr/Game/Player/PlayerPresentationRuntime.h"
#include "Scr/Game/Player/cmp_Player.h"
#include "Scr/Game/Shader/PersonaGhostFxShader/PersonaGhostFxShader.h"
#include "Scr/Game/Shared/GameUpdateLimits.h"

namespace
{
	using Fx = HRShader::PersonaGhostFxShader;
	constexpr float kPi = 3.14159265f;

	bool ShouldRunGameSimulationSafe()
	{
		try { return EditorRuntimeState::ShouldRunGameSimulation(); }
		catch (...) { return false; }
	}

	bool IsStopPausedSafe()
	{
		try { return GamePauseState::IsStopPaused(); }
		catch (...) { return true; }
	}

	float RealDeltaSeconds()
	{
		float dt = 1.0f / 60.0f;
		try { dt = static_cast<float>(FpsCounter::Instance().GetDeltaSeconds()); }
		catch (...)
		{
			static std::atomic_flag s_exceptionReported = ATOMIC_FLAG_INIT;
			Debug::LogCaughtExceptionOnceNoThrow(s_exceptionReported, "sys_PlayerEmote", "フレーム計測値の取得（既定値を使用）");
		}
		if (!std::isfinite(dt) || dt < 0.0f) dt = 0.0f;
		return std::min(dt, GameUpdateLimits::kMaxDeltaSeconds);
	}

	uint64_t KeyOf(ECS::Entity e)
	{
		return (static_cast<uint64_t>(e.index) << 32) | static_cast<uint64_t>(e.generation);
	}

	// モデルの1頂点を、今のポーズ（スキン込み）のワールド座標にする。
	bool PosedVertexWorld(const ModelWork& work, int part, int vertex, DirectX::XMVECTOR& out)
	{
		using namespace DirectX;
		const auto& parts = work.GetMeshParts();
		const auto& worlds = work.GetMeshWorlds();
		if (part < 0 || part >= static_cast<int>(parts.size()) || part >= static_cast<int>(worlds.size())) return false;
		const auto& mp = parts[static_cast<size_t>(part)];
		const auto& verts = mp.mesh.GetCpuVertices();
		if (vertex < 0 || vertex >= static_cast<int>(verts.size())) return false;
		const SimpleVertex& sv = verts[static_cast<size_t>(vertex)];
		XMVECTOR p = XMVectorSet(sv.position.x, sv.position.y, sv.position.z, 1.0f);
		const auto& bones = work.GetSkinMatrices();
		if (mp.skinned && !bones.empty())
		{
			const uint32_t idx[4]{ sv.boneIndex.x, sv.boneIndex.y, sv.boneIndex.z, sv.boneIndex.w };
			const float w[4]{ sv.boneWeight.x, sv.boneWeight.y, sv.boneWeight.z, sv.boneWeight.w };
			XMVECTOR acc = XMVectorZero();
			for (int k = 0; k < 4; ++k)
			{
				if (w[k] <= 0.0f || idx[k] >= bones.size()) continue;
				acc = XMVectorAdd(acc, XMVectorScale(XMVector4Transform(p, XMLoadFloat4x4(&bones[idx[k]])), w[k]));
			}
			p = XMVectorSetW(acc, 1.0f);
		}
		out = XMVector4Transform(p, XMLoadFloat4x4(&worlds[static_cast<size_t>(part)]));
		return true;
	}

	// ワールド座標 → PersonaGhostFx の画面座標（画面中心が原点、縦を1、+Yが下、横は縦横比倍）。
	bool ToFxScreen(DirectX::FXMVECTOR world, DirectX::CXMMATRIX viewProj, float aspect, DirectX::XMFLOAT2& out)
	{
		using namespace DirectX;
		XMFLOAT3 ndc{};
		XMStoreFloat3(&ndc, XMVector3TransformCoord(world, viewProj));
		if (!std::isfinite(ndc.x) || !std::isfinite(ndc.y) || !std::isfinite(ndc.z)) return false;
		if (ndc.z < 0.0f || ndc.z > 1.0f) return false;   // カメラの後ろ
		out = { ndc.x * 0.5f * aspect, -ndc.y * 0.5f };
		return true;
	}

	struct EmoteParticle
	{
		bool alive = false;
		Fx::ParticleType type = Fx::ParticleType::Sweat;
		DirectX::XMFLOAT2 position{ 0.0f, 0.0f };   // 鼻からの相対（頭の高さを1、+Yが下）
		DirectX::XMFLOAT2 velocity{ 0.0f, 0.0f };
		float age = 0.0f;
		float life = 1.0f;
		float size = 0.05f;
		float phase = 0.0f;
	};

	struct EmoteState
	{
		static constexpr int kMax = 14;
		std::array<EmoteParticle, kMax> particles{};
		float timer = 0.0f;
		bool alternate = false;
		PlayerFaceExpression prevFace = PlayerFaceExpression::Normal;
		bool prevInitialized = false;
		HRShader::GhostNoseBubble bubble;
		uint32_t random = 0x2545F491u;
		// 顔パーツの付け所の頂点（モデルが変わったら探し直す）
		const ModelData* model = nullptr;
		int part = -1;
		int noseVertex = -1;
		int templeVertex = -1;

		float Random01()
		{
			uint32_t x = random ? random : 0x9E3779B9u;
			x ^= x << 13; x ^= x >> 17; x ^= x << 5;
			random = x;
			return static_cast<float>(x & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
		}
		float RandomRange(float lo, float hi) { return lo + (hi - lo) * Random01(); }

		void Spawn(Fx::ParticleType type, DirectX::XMFLOAT2 pos, DirectX::XMFLOAT2 vel, float size, float life)
		{
			EmoteParticle* slot = nullptr;
			float oldest = -1.0f;
			for (auto& p : particles)
			{
				if (!p.alive) { slot = &p; break; }
				const float progress = p.age / std::max(p.life, 0.01f);
				if (progress > oldest) { oldest = progress; slot = &p; }
			}
			if (!slot) return;
			*slot = EmoteParticle{};
			slot->alive = true;
			slot->type = type;
			slot->position = pos;
			slot->velocity = vel;
			slot->life = std::max(life, 0.05f);
			slot->size = size;
			slot->phase = RandomRange(0.0f, 2.0f * kPi);
		}

		void Burst(int count, const DirectX::XMFLOAT2& temple, float side)
		{
			// 頭のまわり（鼻を中心に、上と横）でキラキラがはじける
			for (int i = 0; i < count; ++i)
			{
				const float a = -kPi * 0.5f + RandomRange(-1.25f, 1.25f);
				const float r = RandomRange(0.18f, 0.32f);
				const DirectX::XMFLOAT2 pos{ std::cos(a) * r + temple.x * 0.15f * side, std::sin(a) * r - 0.08f };
				Spawn(Fx::ParticleType::Sparkle, pos, { std::cos(a) * 0.25f, std::sin(a) * 0.25f }, RandomRange(0.04f, 0.07f), RandomRange(0.45f, 0.65f));
			}
		}
	};

	// 表情に合わせて粒を出す。temple は鼻からこめかみへの相対。side は顔の右が画面の右なら +1。
	void UpdateEmotes(EmoteState& st, PlayerFaceExpression face, bool reacting, const DirectX::XMFLOAT2& temple, float side, float dt)
	{
		// まばたきは通常顔の一部
		if (face == PlayerFaceExpression::Blink) face = PlayerFaceExpression::Normal;

		// 表情が切り替わった瞬間
		if (!st.prevInitialized)
		{
			st.prevInitialized = true;
			st.prevFace = face;
		}
		if (face != st.prevFace)
		{
			if (face == PlayerFaceExpression::Happy) st.Burst(7, temple, side);
			else if (face == PlayerFaceExpression::Excited && reacting) st.Burst(5, temple, side);
			st.timer = 0.15f;   // 新しい表情の粒は少し間を置いてから
			st.prevFace = face;
		}

		const DirectX::XMFLOAT2 out{ temple.x + 0.04f * side, temple.y - 0.03f };   // こめかみの少し外・上
		st.timer -= dt;
		if (st.timer <= 0.0f)
		{
			switch (face)
			{
			case PlayerFaceExpression::Worried:
				st.Spawn(Fx::ParticleType::Sweat, out, { 0.02f * side, 0.11f }, 0.045f, 0.9f);
				st.timer = 1.1f;
				break;
			case PlayerFaceExpression::Pain:
			{
				// 左右交互に、速く
				const float s = st.alternate ? -1.0f : 1.0f;
				st.alternate = !st.alternate;
				const DirectX::XMFLOAT2 pos{ (s > 0.0f) ? out.x : -out.x, out.y + 0.02f };
				st.Spawn(Fx::ParticleType::Sweat, pos, { 0.03f * side * s, 0.13f }, 0.05f, 0.75f);
				st.timer = 0.55f;
				break;
			}
			case PlayerFaceExpression::Angry:
				st.Spawn(Fx::ParticleType::Anger, { out.x + 0.02f * side, out.y - 0.04f }, { 0.0f, 0.0f }, 0.06f, 0.8f);
				st.timer = 0.9f;
				break;
			case PlayerFaceExpression::Sleep:
				st.Spawn(Fx::ParticleType::Sleep, { out.x + 0.03f * side, out.y - 0.04f }, { 0.08f * side, -0.07f }, 0.04f, 1.8f);
				st.timer = 1.2f;
				break;
			default:
				st.timer = 0.2f;
				break;
			}
		}

		st.bubble.Update(dt, face == PlayerFaceExpression::Sleep);

		for (auto& p : st.particles)
		{
			if (!p.alive) continue;
			p.age += dt;
			if (p.age >= p.life) { p.alive = false; continue; }
			p.position.x += p.velocity.x * dt;
			p.position.y += p.velocity.y * dt;
			switch (p.type)
			{
			case Fx::ParticleType::Sleep:
				// ふわふわ左右に揺れながら昇る
				p.position.x += std::sin(p.age * 3.0f + p.phase) * 0.03f * dt;
				break;
			case Fx::ParticleType::Sweat:
				p.velocity.y += 0.12f * dt;   // 少しずつ速く落ちる
				break;
			case Fx::ParticleType::Sparkle:
				p.velocity.x *= std::exp(-3.0f * dt);
				p.velocity.y *= std::exp(-3.0f * dt);
				break;
			default:
				break;
			}
		}
	}

	// 粒を描く形へ（PersonaGhostBrain と同じ出し方・消え方）
	void BuildParams(const EmoteState& st, Fx::Params& pp)
	{
		pp.count = 0;
		for (const auto& p : st.particles)
		{
			if (!p.alive || pp.count >= Fx::kMaxParticles) continue;
			const float t = p.age / p.life;
			float alpha = std::min(1.0f, p.age / 0.08f);
			alpha *= (t > 0.65f) ? (1.0f - (t - 0.65f) / 0.35f) : 1.0f;
			float scale = 1.0f;
			switch (p.type)
			{
			case Fx::ParticleType::Sparkle: scale = std::sin(kPi * std::min(t * 1.1f, 1.0f)) * 1.2f; break;
			case Fx::ParticleType::Anger: scale = 0.8f + 0.25f * std::fabs(std::sin(p.age * 10.0f)); break;
			case Fx::ParticleType::Sleep: scale = 0.6f + 0.6f * t; break;
			default: scale = std::min(1.0f, 0.4f + p.age / 0.15f); break;
			}
			auto& o = pp.particles[static_cast<size_t>(pp.count++)];
			o.position = p.position;
			o.size = p.size * std::max(scale, 0.0f);
			o.type = p.type;
			o.alpha = std::clamp(alpha, 0.0f, 1.0f);
			o.seed = p.phase / (2.0f * kPi);
		}
	}
}

class ECS::sys_PlayerEmote::Impl
{
public:
	std::unordered_map<uint64_t, EmoteState> states;
	HRShader::PersonaGhostFxShader shader;
	const void* world = nullptr;
	uint64_t sceneSerial = 0;
	float time = 0.0f;
};

ECS::sys_PlayerEmote::sys_PlayerEmote()
	: m_impl(std::make_unique<Impl>())
{
}

ECS::sys_PlayerEmote::~sys_PlayerEmote() = default;

void ECS::sys_PlayerEmote::DrawSprite2D(ECS::World& world)
{
	using namespace DirectX;
	Impl& m = *m_impl;
	if (!ShouldRunGameSimulationSafe())
	{
		m.states.clear();
		return;
	}
	const uint64_t serial = SceneManager::Instance().GetSceneChangeSerial();
	if (m.world != &world || m.sceneSerial != serial)
	{
		m.states.clear();
		m.world = &world;
		m.sceneSerial = serial;
	}
	// ポーズメニュー・設定画面の上には出さない（時間も止める）
	if (IsStopPausedSafe()) return;
	const float dt = GamePauseState::IsEditorPlayPaused() ? 0.0f : RealDeltaSeconds();
	m.time += dt;

	const Camera* camera = Camera::GetActiveCamera();
	if (!camera) return;
	// SimpleMath::Matrix のまま掛けると XMMATRIX との掛け算が曖昧になるので、先に XMMATRIX へ読み込む。
	const XMFLOAT4X4 viewF = camera->GetCameraViewMatrix();
	const XMFLOAT4X4 projF = camera->GetProjMatrix();
	const XMMATRIX view = XMLoadFloat4x4(&viewF);
	const XMMATRIX viewProj = XMMatrixMultiply(view, XMLoadFloat4x4(&projF));
	XMVECTOR det{};
	const XMMATRIX invView = XMMatrixInverse(&det, view);
	const XMVECTOR camRight = XMVector3Normalize(invView.r[0]);
	const float aspect = static_cast<float>(std::max(Dx12Device::Instance().GetWidth(), 1u)) /
		static_cast<float>(std::max(Dx12Device::Instance().GetHeight(), 1u));

	const PlayerPresentationRuntime::IntroState intro = PlayerPresentationRuntime::ReadIntro(&world, serial);
	int drawn = 0;

	world.ViewAll<cmp_Player>([&](ECS::Entity e, cmp_Player& player)
		{
			auto* face = world.Get<ECS::cmp_PlayerFace>(e);
			auto* renderer = world.Get<ECS::cmp_ModelRenderer>(e);
			if (!face || !renderer || !face->enabled) return;
			auto work = renderer->GetModelWorkShared();
			if (!work || !work->GetData()) return;
			const ModelData& data = *work->GetData();

			EmoteState& st = m.states[KeyOf(e)];
			if (st.model != &data)
			{
				st.model = &data;
				st.part = PlayerFaceAtlas::ResolveFacePart(data, face->facePartIndex);
				st.noseVertex = PlayerFaceAtlas::FindFaceVertex(data, st.part, PlayerFaceAtlas::kNoseUv);
				st.templeVertex = PlayerFaceAtlas::FindFaceVertex(data, st.part, PlayerFaceAtlas::kTempleUv);
			}
			if (st.part < 0 || st.noseVertex < 0 || st.templeVertex < 0) return;

			// 鼻・こめかみを今のポーズで画面へ写す
			XMVECTOR noseW{}, templeW{};
			if (!PosedVertexWorld(*work, st.part, st.noseVertex, noseW) || !PosedVertexWorld(*work, st.part, st.templeVertex, templeW)) return;
			// 頭の大きさ: モデルの拡大率（ルートの行列の横の長さ）× 頭のおよその高さを、カメラの横方向に置いて写した長さ
			const XMFLOAT4X4& root = work->GetRootTransform();
			const float modelScale = std::sqrt(root._11 * root._11 + root._12 * root._12 + root._13 * root._13);
			const float headWorld = 0.95f * (std::isfinite(modelScale) && modelScale > 1.0e-4f ? modelScale : 1.0f);
			XMFLOAT2 noseS{}, templeS{}, sideS{};
			const bool visible = ToFxScreen(noseW, viewProj, aspect, noseS) && ToFxScreen(templeW, viewProj, aspect, templeS) &&
				ToFxScreen(XMVectorAdd(noseW, XMVectorScale(camRight, headWorld)), viewProj, aspect, sideS);
			const float height = visible ? std::hypot(sideS.x - noseS.x, sideS.y - noseS.y) : 0.0f;

			XMFLOAT2 temple{ 0.18f, -0.15f };
			float side = 1.0f;
			if (visible && height > 1.0e-4f)
			{
				temple = { (templeS.x - noseS.x) / height, (templeS.y - noseS.y) / height };
				side = (temple.x >= 0.0f) ? 1.0f : -1.0f;
			}

			const bool hidden = player.m_gameOver || intro.hidePlayer;
			UpdateEmotes(st, hidden ? PlayerFaceExpression::Normal : face->m_current, face->m_reactionRemaining > 0.0f, temple, side, dt);
			if (hidden || !visible || height < 0.01f || drawn >= 2) return;

			Fx::Params pp{};
			pp.time = m.time;
			pp.opacity = 1.0f;
			pp.center = noseS;
			pp.height = std::clamp(height, 0.01f, 4.0f);
			BuildParams(st, pp);
			HRShader::GhostNoseBubble::Append(pp, st.bubble.scale, st.bubble.pop, { 0.0f, 0.0f }, side);
			if (pp.count <= 0) return;

			// 粒のシェーダーはテクスチャを読まないが、全画面2Dの土台がテクスチャ付きの描画でだけ大きい定数を渡せるため、
			// 顔のテクスチャを形だけ渡す。
			const auto& parts = data.GetMeshParts();
			const Texture* tex = parts[static_cast<size_t>(st.part)].material.GetBaseColorTexture();
			if (!tex || tex->GetSrvGpuHandle().ptr == 0) return;
			m.shader.Draw(pp, gSrvAllocator.GetHeap(), tex->GetSrvGpuHandle());
			++drawn;
		});
}

namespace HRGen_sys_PlayerEmote
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_PlayerEmote);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<sys_PlayerEmote>();
	}

	static void Cmd_Rebuild(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		if (host.RebuildScenePipelines) host.RebuildScenePipelines(scene);
	}
}

void Register_sys_PlayerEmote(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		// 2D UI（sys_RenderSprite2D = 510）より先に描き、UI がエフェクトの上に来るようにする。
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_PlayerEmote, 506, &HRGen_sys_PlayerEmote::InstallFeature);
	}
	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_PlayerEmote, &HRGen_sys_PlayerEmote::Cmd_Rebuild);
	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_PlayerEmote::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_PlayerEmote::kTypeKey);
		host.Log(message.c_str());
	}
}
