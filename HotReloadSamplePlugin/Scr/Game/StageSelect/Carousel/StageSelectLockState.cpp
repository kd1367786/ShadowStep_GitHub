#include "Pch.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectLockState.h"
#include <imgui_internal.h>
#include <imgui_stdlib.h>
#include "Scr/Game/StageSelect/cmp_StageSelectCarousel.h"
#include "Scr/Game/StageSelect/cmp_StageSelectDomeTransition.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Scr/Game/Stage/StageProgressContext.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Scr/Common/Render/cmp_SpriteRenderer.h"
#include "Scr/Common/Render/cmp_StringRender.h"
#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"
#include "Framework/Shader/SpriteShader/SpriteShader.h"
#include "Scr/Game/Shader/StageCrystalShader/StageCrystalShader.h"
#include "Scr/Game/Ui/cmp_PersonaBackdrop.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectCommon.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectLockDraw.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectProgress.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectLayout.h"

using namespace StageSelectSignals;

namespace StageSelectRuntime
{
	LockRig BuildLockRig(ECS::World& world, const cmp_StageSelectCarousel& carousel)
	{
		LockRig rig{};
		if (!carousel.driveLockUi || carousel.lockUiEntityName.empty()) return rig;
		rig.root = ResolveNamedEntity(world, ECS::Entity{}, carousel.lockUiEntityName);
		if (!rig.root.IsValid() || !world.IsAlive(rig.root)) return rig;
		CollectSubtree(world, rig.root, rig.members);
		if (rig.members.empty()) return rig;

		if (!carousel.lockPadlockEntityName.empty())
		{
			rig.padlock = ResolveNamedEntity(world, ECS::Entity{}, carousel.lockPadlockEntityName);
			if (std::find(rig.members.begin(), rig.members.end(), rig.padlock) == rig.members.end()) rig.padlock = {};
		}

		for (const ECS::Entity entity : rig.members)
		{
			if (entity == rig.padlock || entity == rig.root) continue;
			if (!world.Get<ECS::cmp_SpriteRenderer>(entity)) continue;
			auto* tr = world.Get<ECS::TransformComponent>(entity);
			if (!tr || !tr->hasParent) continue;

			auto it = std::find_if(rig.chains.begin(), rig.chains.end(),
				[&](const LockChain& c) { return c.parent == tr->parent; });
			if (it == rig.chains.end())
			{
				rig.chains.emplace_back();
				it = std::prev(rig.chains.end());
				it->parent = tr->parent;
			}
			const float x = tr->transform.GetLocalMatrixSM()._41;
			it->links.push_back({ entity, x });
			it->maxAbsX = (std::max)(it->maxAbsX, std::fabs(x));
		}

		for (LockChain& chain : rig.chains)
		{
			if (const auto* parentTr = world.IsAlive(chain.parent) ? world.Get<ECS::TransformComponent>(chain.parent) : nullptr)
			{
				// 行ベクトル規約なので1行目がローカルXの向き。Yが正なら+X端が画面の上側。
				chain.entrySign = parentTr->world._12 >= 0.0f ? 1.0f : -1.0f;
			}
		}
		rig.valid = true;
		return rig;
	}
	void ApplyLockUiProgress(ECS::World& world, const cmp_StageSelectCarousel& carousel, bool customDraw)
	{
		const LockRig rig = BuildLockRig(world, carousel);
		if (!rig.valid) return;

		const bool shown = carousel.runtimeLockProgress > 0.001f;
		const float padlockAlpha = carousel.ResolvePadlockAlpha() * carousel.runtimeLockPresence;
		for (const ECS::Entity entity : rig.members)
		{
			// 文字（「LOCKED」など）は描き直さないので、Play中もシーンのまま錠前と一緒に出し入れする。
			if (auto* text = world.Get<ECS::cmp_StringRender>(entity))
			{
				text->enabled = shown && padlockAlpha > 0.001f;
				text->displayAlpha = padlockAlpha;
			}
			if (auto* sprite = world.Get<ECS::cmp_SpriteRenderer>(entity))
			{
				sprite->enabled = shown && !customDraw;
			}
		}
		if (!shown || customDraw) return;

		const DirectX::XMFLOAT4& pad = carousel.lockPadlockColor;
		if (auto* sprite = rig.padlock.IsValid() ? world.Get<ECS::cmp_SpriteRenderer>(rig.padlock) : nullptr)
		{
			const DirectX::XMFLOAT4 linear = ToLinear4(pad);
			sprite->color = { linear.x, linear.y, linear.z, pad.w * carousel.ResolvePadlockAlpha() };
		}
		const DirectX::XMFLOAT4& link = carousel.lockChainColor;
		for (size_t c = 0; c < rig.chains.size(); ++c)
		{
			const float alpha = carousel.ResolveChainLinkAlpha(static_cast<int>(c));
			for (const LockLink& l : rig.chains[c].links)
			{
				if (auto* sprite = world.Get<ECS::cmp_SpriteRenderer>(l.entity))
				{
					const DirectX::XMFLOAT4 linear = ToLinear4(link);
					sprite->color = { linear.x, linear.y, linear.z, link.w * alpha };
				}
			}
		}
	}
	float ResolveLockTarget(const cmp_StageSelectCarousel& carousel)
	{
		const int count = std::clamp(carousel.entryCount, 1, cmp_StageSelectCarousel::kMaxEntries);
		const int selected = std::clamp(carousel.runtimeSelectedIndex, 0, count - 1);
		return carousel.IsEntrySelectable(selected) ? 0.0f : 1.0f;
	}
	namespace
	{

	LockFxShared& LockShared()
	{
		static LockFxShared shared;
		return shared;
	}
	}

	LockFxShared& LockSharedFor(ECS::World& world)
	{
		LockFxShared& s = LockShared();
		const uint64_t serial = SceneManager::Instance().GetSceneChangeSerial();
		if (s.world != &world || s.sceneSerial != serial)
		{
			s.world = &world;
			s.sceneSerial = serial;
			s.sparks.clear();
		}
		return s;
	}
	namespace
	{

	float LockRandom01(LockFxShared& s)
	{
		s.seed ^= s.seed << 13;
		s.seed ^= s.seed >> 17;
		s.seed ^= s.seed << 5;
		return static_cast<float>(s.seed & 0xFFFFFFu) / static_cast<float>(0xFFFFFFu);
	}
	}

	void SpawnLockSparks(LockFxShared& s, float x, float y, int count, float speed, float size)
	{
		constexpr float kTau = 6.28318530718f;
		for (int i = 0; i < count; ++i)
		{
			LockSpark p{};
			const float a = LockRandom01(s) * kTau;
			const float v = speed * (0.45f + 0.75f * LockRandom01(s));
			p.x = x;
			p.y = y;
			p.vx = std::cos(a) * v;
			p.vy = std::sin(a) * v + speed * 0.25f;
			p.maxLife = 0.30f + 0.35f * LockRandom01(s);
			p.life = p.maxLife;
			p.size = size * (0.6f + 0.8f * LockRandom01(s));
			p.spin = (LockRandom01(s) - 0.5f) * 14.0f;
			s.sparks.push_back(p);
		}
		constexpr size_t kMaxSparks = 160;
		if (s.sparks.size() > kMaxSparks) s.sparks.erase(s.sparks.begin(), s.sparks.begin() + (s.sparks.size() - kMaxSparks));
	}
	namespace
	{

	void UpdateLockSparks(LockFxShared& s, float dt)
	{
		for (LockSpark& p : s.sparks)
		{
			p.life -= dt;
			p.vy -= 1500.0f * dt; // 画面の下へ落ちる（+Yが上）
			p.vx *= std::exp(-3.0f * dt);
			p.x += p.vx * dt;
			p.y += p.vy * dt;
		}
		s.sparks.erase(std::remove_if(s.sparks.begin(), s.sparks.end(),
			[](const LockSpark& p) { return p.life <= 0.0f; }), s.sparks.end());
	}
	}

	bool EntityCanvasPosition(ECS::World& world, ECS::Entity entity, float& outX, float& outY)
	{
		const auto* tr = entity.IsValid() && world.IsAlive(entity) ? world.Get<ECS::TransformComponent>(entity) : nullptr;
		if (!tr) return false;
		outX = tr->world._41;
		outY = tr->world._42;
		return std::isfinite(outX) && std::isfinite(outY);
	}
	namespace
	{

	constexpr float kUnlockUnwindSeconds = 0.35f; // 開放の演出で砕けた鎖がほどけて抜けていく速さ
	}

	void UpdateLockProgress(cmp_StageSelectCarousel& carousel, float dt)
	{
		const float target = ResolveLockTarget(carousel);

		if (!carousel.runtimeLockInitialized)
		{
			// 最初から開放済みなら何も出さない。施錠済みなら、画面に入った時点から施錠の演出を見せる。
			carousel.runtimeLockProgress = 0.0f;
			carousel.runtimeLockClosing = target > 0.5f;
			carousel.runtimeLockChainsLanded = false;
			carousel.runtimeLockPadlockLanded = false;
			carousel.runtimeLockInitialized = true;
		}

		const float diff = target - carousel.runtimeLockProgress;
		if (std::fabs(diff) > 1.0e-4f) carousel.runtimeLockClosing = diff > 0.0f;

		// 鎖ごと隠している間（ワールド切り替えの幕・決定演出）は施錠を進めない。
		// 幕が開いてから飛び込ませないと、演出が見えないまま終わってしまう。
		const bool hidden = carousel.runtimeLayoutSuspended || carousel.runtimeWorldSwitchTime >= 0.0f;
		if (carousel.runtimeLockClosing && hidden) return;

		// 水晶に巻き付ける時は、鎖が外から回り込む分だけ長い時間を使う。
		const bool wrapped = carousel.lockWrapCrystal && carousel.crystalEnabled;
		float seconds = carousel.runtimeLockClosing
			? (wrapped ? carousel.lockWrapInSeconds : carousel.lockInSeconds)
			: (wrapped ? carousel.lockWrapOutSeconds : carousel.lockOutSeconds);
		// 開放の演出で砕けた鎖は、ゆっくりほどかず一気に抜けていく。
		if (!carousel.runtimeLockClosing && carousel.runtimeUnlockTime >= 0.0f && carousel.runtimeUnlockBreakAt >= 0.0f)
			seconds = (std::min)(seconds, kUnlockUnwindSeconds);
		if (seconds <= 0.0001f)
		{
			carousel.runtimeLockProgress = target;
			return;
		}

		const float step = dt / seconds;
		if (std::fabs(diff) <= step)
		{
			carousel.runtimeLockProgress = target;
			return;
		}
		carousel.runtimeLockProgress += (diff > 0.0f) ? step : -step;
		carousel.runtimeLockProgress = std::clamp(carousel.runtimeLockProgress, 0.0f, 1.0f);
	}
	void UpdateLockFx(ECS::World& world, cmp_StageSelectCarousel& carousel, float dt, float previousProgress)
	{
		LockFxShared& shared = LockSharedFor(world);
		carousel.runtimeLockTime += dt;
		carousel.runtimeLockShake = (std::max)(0.0f, carousel.runtimeLockShake - dt * 3.2f);
		carousel.runtimeLockFlash = (std::max)(0.0f, carousel.runtimeLockFlash - dt * 2.6f);
		carousel.runtimeLockDenied = (std::max)(0.0f, carousel.runtimeLockDenied - dt);

		const bool hidden = carousel.runtimeLayoutSuspended || carousel.runtimeWorldSwitchTime >= 0.0f;
		const float presenceTarget = hidden ? 0.0f : 1.0f;
		const float presenceRate = hidden ? 14.0f : 10.0f;
		const float k = 1.0f - std::exp(-presenceRate * dt);
		carousel.runtimeLockPresence += (presenceTarget - carousel.runtimeLockPresence) * k;
		if (std::fabs(presenceTarget - carousel.runtimeLockPresence) < 0.002f) carousel.runtimeLockPresence = presenceTarget;

		const float p = carousel.runtimeLockProgress;
		if (p < cmp_StageSelectCarousel::kChainLandAt) carousel.runtimeLockChainsLanded = false;
		if (p < cmp_StageSelectCarousel::kPadlockLandAt) carousel.runtimeLockPadlockLanded = false;

		const LockRig rig = BuildLockRig(world, carousel);
		if (carousel.runtimeLockClosing && rig.valid)
		{
			if (!carousel.runtimeLockChainsLanded && previousProgress < cmp_StageSelectCarousel::kChainLandAt &&
				p >= cmp_StageSelectCarousel::kChainLandAt)
			{
				// 鎖が交差点で噛み合った。
				carousel.runtimeLockChainsLanded = true;
				carousel.runtimeLockShake = (std::max)(carousel.runtimeLockShake, 0.55f);
				carousel.runtimeLockFlash = (std::max)(carousel.runtimeLockFlash, 0.45f);
				float x = 0.0f, y = 0.0f;
				const CrystalCanvasAnchor anchor = ResolveSelectedCrystalAnchor(world, carousel);
				if (anchor.valid) { LockWrapCrossCanvas(carousel, anchor, x, y); SpawnLockSparks(shared, x, y, 12, 520.0f, 18.0f); }
				else if (EntityCanvasPosition(world, rig.root, x, y)) SpawnLockSparks(shared, x, y, 12, 520.0f, 18.0f);
			}
			if (!carousel.runtimeLockPadlockLanded && previousProgress < cmp_StageSelectCarousel::kPadlockLandAt &&
				p >= cmp_StageSelectCarousel::kPadlockLandAt)
			{
				// 錠前が落ちて「ガチャン」。いちばん強く揺らす。
				carousel.runtimeLockPadlockLanded = true;
				carousel.runtimeLockShake = 1.0f;
				carousel.runtimeLockFlash = 1.0f;
				float x = 0.0f, y = 0.0f;
				const CrystalCanvasAnchor anchor = ResolveSelectedCrystalAnchor(world, carousel);
				if (anchor.valid) LockWrapCrossCanvas(carousel, anchor, x, y);
				else if (!EntityCanvasPosition(world, rig.padlock, x, y)) EntityCanvasPosition(world, rig.root, x, y);
				SpawnLockSparks(shared, x, y, 24, 760.0f, 22.0f);
			}
		}
		UpdateLockSparks(shared, dt);
	}
}
