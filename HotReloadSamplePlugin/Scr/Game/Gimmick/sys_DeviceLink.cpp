#include "Pch.h"
#include "Scr/Game/Gimmick/sys_DeviceLink.h"
#include "Scr/Game/Shared/GameUpdateLimits.h"

#include "Framework/Debug/CpuScopeProfiler.h"
#include "Framework/Core/Logger.h"
#include "Framework/Platform/Win32PathUtils.h"

#include "Scr/Game/Gimmick/cmp_ChainLock.h"
#include "Scr/Game/Gimmick/cmp_DeviceLink.h"
#include "Scr/Game/Gimmick/cmp_OffsetMover.h"
#include "Scr/Game/Gimmick/cmp_SolarCell.h"
#include "Scr/Common/Render/cmp_ModelAura.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"

namespace
{
	// Edit中につなぎ先を探し直す間隔。親子付けや名前の変更に追従させる。
	constexpr float kEditorResolveIntervalSeconds = 0.5f;
	// 線の両端をすぼめる長さ（線全体に対する割合）。
	constexpr float kTaperRatio = 0.08f;
	// 光の粒の幅（粒の間隔に対する割合）。
	constexpr float kPulseWidth = 0.45f;
	// ONになった瞬間の閃きが消えるまでの秒数の逆数。
	constexpr float kFlashDecayPerSecond = 1.6f;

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

	float ClampDelta(float dt)
	{
		if (!std::isfinite(dt)) return 0.0f;
		return std::clamp(dt, 0.0f, GameUpdateLimits::kMaxDeltaSeconds);
	}

	float Lerp(float a, float b, float t) { return a + (b - a) * t; }

	DirectX::XMFLOAT4 Lerp4(const DirectX::XMFLOAT4& a, const DirectX::XMFLOAT4& b, float t)
	{
		return { Lerp(a.x, b.x, t), Lerp(a.y, b.y, t), Lerp(a.z, b.z, t), Lerp(a.w, b.w, t) };
	}

	float SmoothStep01(float x)
	{
		x = std::clamp(x, 0.0f, 1.0f);
		return x * x * (3.0f - 2.0f * x);
	}

	bool IsFinite3(const DirectX::XMFLOAT3& v)
	{
		return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
	}

	BaseScene* CurrentSceneForWorld(ECS::World& world)
	{
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene || &scene->GetECS() != &world) return nullptr;
		return scene;
	}

	void DeferRelease(std::shared_ptr<void> resource)
	{
		if (!resource) return;
		try
		{
			auto& device = Dx12Device::Instance();
			if (device.GetDevice()) device.DeferSharedRelease(std::move(resource), Dx12Device::GetFrameCount());
		}
		catch (...)
		{
			// 意図的に回復: GPU資源解放中はLoggerやデバイス再取得を行わず安全に解放を諦める。
		}
	}

	// 見た目か動きを持つ Entity だけをつなぐ。空の親（まとめ用）は線の先にしない。
	bool IsLinkable(ECS::World& world, ECS::Entity entity)
	{
		return world.Has<ECS::cmp_ModelRenderer>(entity) || world.Has<cmp_OffsetMover>(entity);
	}

	void AddUnique(std::vector<ECS::Entity>& list, ECS::Entity entity)
	{
		for (const ECS::Entity e : list)
		{
			if (e == entity) return;
		}
		list.push_back(entity);
	}

	// 子孫を集める。View の中で View を回さないよう、子を一度集めてから潜る。
	void CollectDescendants(ECS::World& world, ECS::Entity root, std::vector<ECS::Entity>& out, int depth)
	{
		if (depth > 8) return;
		std::vector<ECS::Entity> children;
		world.View<ECS::TransformComponent>(
			[&](ECS::Entity entity, ECS::TransformComponent& transform)
			{
				if (entity == root || !transform.hasParent || transform.parent != root) return;
				children.push_back(entity);
			});
		for (const ECS::Entity child : children)
		{
			if (out.size() >= static_cast<size_t>(cmp_DeviceLink::kMaxTargets)) return;
			if (IsLinkable(world, child)) AddUnique(out, child);
			CollectDescendants(world, child, out, depth + 1);
		}
	}

	// つなぎ先の Entity を名前から探す。
	// 名前の並び・子を含めるか・消えた Entity があるかで探し直す。Edit中は親子付けの
	// 変更にも追従するよう、一定間隔でも探し直す。
	void ResolveTargets(ECS::World& world, ECS::Entity self, cmp_DeviceLink& link, float dt, bool simulating)
	{
		std::string key = link.m_includeChildren ? "1|" : "0|";
		for (const std::string& name : link.m_targetNames)
		{
			key += name;
			key += '\n';
		}

		bool anyDead = false;
		for (const auto& target : link.m_runtimeTargets)
		{
			if (!world.IsAlive(target.entity))
			{
				anyDead = true;
				break;
			}
		}

		link.m_runtimeResolveTimer += dt;
		const bool periodic = !simulating && link.m_runtimeResolveTimer >= kEditorResolveIntervalSeconds;
		if (!anyDead && !periodic && key == link.m_runtimeResolvedKey) return;
		link.m_runtimeResolveTimer = 0.0f;
		link.m_runtimeResolvedKey = key;

		std::vector<ECS::Entity> found;
		std::vector<std::string> missing;
		if (BaseScene* scene = CurrentSceneForWorld(world))
		{
			for (const std::string& name : link.m_targetNames)
			{
				if (name.empty()) continue;
				bool matched = false;
				for (auto& obj : scene->GetECSGameObjects())
				{
					if (!obj.IsValid() || obj.GetName() != name) continue;
					const ECS::Entity entity = obj.Handle();
					if (!world.IsAlive(entity) || entity == self) continue;
					matched = true;
					if (IsLinkable(world, entity)) AddUnique(found, entity);
					if (link.m_includeChildren) CollectDescendants(world, entity, found, 0);
					break;
				}
				if (!matched) missing.push_back(name);
			}
			if (!missing.empty() && missing != link.m_runtimeMissingNames)
			{
				for (const std::string& name : missing)
				{
					Debug::Logger::Instance().Warn("DeviceLink", "つなぎ先「%s」がシーンに見つかりません。名前が変わっていないか確認してください。", name.c_str());
				}
			}
			link.m_runtimeMissingNames = std::move(missing);
		}
		if (found.size() > static_cast<size_t>(cmp_DeviceLink::kMaxTargets))
		{
			found.resize(cmp_DeviceLink::kMaxTargets);
		}

		// 同じ Entity は粒の位相を引き継ぐ。探し直すたびに粒が飛ばないようにする。
		std::vector<cmp_DeviceLink::RuntimeTarget> next;
		next.reserve(found.size());
		for (const ECS::Entity entity : found)
		{
			cmp_DeviceLink::RuntimeTarget target{};
			target.entity = entity;
			for (const auto& old : link.m_runtimeTargets)
			{
				if (old.entity == entity)
				{
					target = old;
					break;
				}
			}
			target.meshValid = false;
			next.push_back(target);
		}

		// つなぎ先から外れた Entity は、オーラへ掛けていた倍率を戻す。
		for (const auto& old : link.m_runtimeTargets)
		{
			bool kept = false;
			for (const auto& target : next)
			{
				if (target.entity == old.entity)
				{
					kept = true;
					break;
				}
			}
			if (kept || !world.IsAlive(old.entity)) continue;
			if (auto* aura = world.Get<ECS::cmp_ModelAura>(old.entity)) aura->ClearRuntimeDrive();
		}

		link.m_runtimeTargets = std::move(next);
	}

	void DriveTargets(ECS::World& world, cmp_DeviceLink& link, bool on)
	{
		if (!link.m_driveOffsetMover) return;
		for (const auto& target : link.m_runtimeTargets)
		{
			if (!world.IsAlive(target.entity)) continue;
			auto* mover = world.Get<cmp_OffsetMover>(target.entity);
			if (!mover) continue;
			if (on) mover->MoveToEnd();
			else    mover->MoveToStart();
		}
	}

	// 色の切り替わり・閃き・粒の流れ・つなぎ先のオーラを1フレーム分進める。
	void TickVisual(ECS::World& world, ECS::Entity entity, cmp_DeviceLink& link, float dt, bool simulating)
	{
		link.Sanitize();
		ResolveTargets(world, entity, link, dt, simulating);

		// Edit中は日向の判定が止まっているので、常にOFFの見た目で置く。
		const auto* solar = world.Get<cmp_SolarCell>(entity);
		const bool on = simulating && link.m_enabled &&
			(solar ? (solar->enabled && solar->runtimeOn) : true);

		if (on && !link.m_runtimeVisualOn) link.m_runtimeFlash = 1.0f;
		link.m_runtimeVisualOn = on;
		link.m_runtimeFlash = (std::max)(0.0f, link.m_runtimeFlash - dt * kFlashDecayPerSecond);

		const float goal = on ? 1.0f : 0.0f;
		if (link.m_switchSeconds <= 1.0e-4f)
		{
			link.m_runtimeOnBlend = goal;
		}
		else
		{
			const float step = dt / link.m_switchSeconds;
			link.m_runtimeOnBlend = (goal > link.m_runtimeOnBlend)
				? (std::min)(link.m_runtimeOnBlend + step, goal)
				: (std::max)(link.m_runtimeOnBlend - step, goal);
		}
		const float blend = link.m_runtimeOnBlend;

		for (auto& target : link.m_runtimeTargets)
		{
			const bool alive = world.IsAlive(target.entity);
			const auto* mover = alive ? world.Get<cmp_OffsetMover>(target.entity) : nullptr;
			// 鎖で止められている間は、指示が出ていても動いていない扱いにする。
			target.moving = simulating && mover && mover->IsMoving() &&
				!cmp_ChainLock::IsGimmickFrozen(world, target.entity);

			float speed = link.m_flowSpeed * Lerp(link.m_offFlowScale, 1.0f, blend);
			if (target.moving) speed *= link.m_movingFlowScale;
			target.flowPhase += dt * speed;
			// 位相は小数部しか使わないので、桁が伸びる前に畳む。
			if (target.flowPhase > 1024.0f) target.flowPhase = std::fmod(target.flowPhase, 1.0f);

			if (!alive) continue;
			auto* aura = world.Get<ECS::cmp_ModelAura>(target.entity);
			if (!aura) continue;
			if (!link.m_enabled || !link.m_driveTargetAura)
			{
				aura->ClearRuntimeDrive();
				continue;
			}
			float scale = Lerp(link.m_auraOffScale, link.m_auraOnScale, blend);
			if (target.moving) scale *= 1.0f + link.m_auraMovingBoost;
			scale *= 1.0f + link.m_runtimeFlash * 0.8f;
			aura->SetRuntimeDrive(
				scale,
				DirectX::XMFLOAT3(link.m_onColor.x, link.m_onColor.y, link.m_onColor.z),
				link.m_auraTintToOnColor ? blend : 0.0f);
		}
	}

	bool EnsureBeamTexture(cmp_DeviceLink& link)
	{
		if (link.m_runtimeTexturePath == link.m_texturePath)
		{
			if (link.m_runtimeTexture) return true;
			if (link.m_runtimeTextureFailed) return false;
		}

		link.m_runtimeTexturePath = link.m_texturePath;
		try
		{
			auto texture = AssetsDX12::Instance().LoadTexture(Win32PathUtils::Utf8ToFsPath(link.m_texturePath));
			if (!texture)
			{
				link.m_runtimeTextureFailed = true;
				link.m_runtimeStatus = "線の画像を読めません: " + link.m_texturePath;
				return false;
			}
			// 差し替え前の画像は、このフレームの描画が参照しているかもしれない。
			DeferRelease(std::shared_ptr<void>(link.m_runtimeTexture));
			link.m_runtimeTexture = texture;
			link.m_runtimeTextureFailed = false;
			return true;
		}
		catch (...)
		{
			link.m_runtimeTextureFailed = true;
			link.m_runtimeStatus = "線の画像を読めません: " + link.m_texturePath;
			return false;
		}
	}

	std::shared_ptr<Polygon3D> EnsureBeamPolygon(cmp_DeviceLink& link, size_t index)
	{
		if (link.m_runtimeBeams.size() <= index) link.m_runtimeBeams.resize(index + 1);
		auto& polygon = link.m_runtimeBeams[index];
		if (!polygon) polygon = std::make_shared<Polygon3D>();
		if (!polygon->HasDynamicCustomMesh())
		{
			// 芯と光の2本の帯。1点につき左右2頂点ずつ。
			constexpr size_t kMaxPoints = static_cast<size_t>(cmp_DeviceLink::kMaxSegments) + 1u;
			constexpr size_t kMaxVertices = kMaxPoints * 4u;
			constexpr size_t kMaxIndices = static_cast<size_t>(cmp_DeviceLink::kMaxSegments) * 12u;
			if (!polygon->CreateDynamicCustomMesh(kMaxVertices, kMaxIndices)) return nullptr;
		}
		return polygon;
	}

	// つなぎ先の線の先端。モデルの境界の中心をワールドへ置いた点。
	// つなぎ先が沈めば先端も一緒に沈むので、「引っぱっている」ように見える。
	bool ResolveTargetAnchor(ECS::World& world, ECS::Entity entity, const cmp_DeviceLink& link, DirectX::XMFLOAT3& out)
	{
		if (!world.IsAlive(entity)) return false;
		const auto* transform = world.Get<ECS::TransformComponent>(entity);
		if (!transform) return false;

		DirectX::XMFLOAT3 localCenter{ 0.0f, 0.0f, 0.0f };
		if (const auto* renderer = world.Get<ECS::cmp_ModelRenderer>(entity))
		{
			if (auto data = renderer->GetModelDataShared(); data && data->HasBounds())
			{
				localCenter = data->GetBoundsCenter();
			}
		}

		DirectX::XMStoreFloat3(&out, DirectX::XMVector3TransformCoord(
			DirectX::XMLoadFloat3(&localCenter), static_cast<DirectX::XMMATRIX>(transform->world)));
		out.y += link.m_endHeightOffset;
		return IsFinite3(out);
	}

	bool ResolveCameraPosition(StandardShader& shader, DirectX::XMFLOAT3& out)
	{
		if (shader.TryGetSceneCameraPosition(out) && IsFinite3(out)) return true;
		if (const Camera* camera = Camera::GetActiveCamera())
		{
			const auto eye = camera->GetCameraMatrix().Translation();
			out = DirectX::XMFLOAT3(eye.x, eye.y, eye.z);
			return IsFinite3(out);
		}
		return false;
	}

	// 装置からつなぎ先までのアーチ状の帯を作る。
	//
	// 2次ベジエで弧を描き、各点でカメラの方を向く横ベクトルを取って板を張る。
	// 帯は2本重ねる。太く薄い「光」と、細く濃い「芯」。断面の濃淡は画像のV方向で付け、
	// 光の粒・両端のすぼまりは頂点カラーのアルファで付ける。
	bool BuildBeamMesh(Polygon3D& polygon, const cmp_DeviceLink& link, const cmp_DeviceLink::RuntimeTarget& target,
		const DirectX::XMFLOAT3& start, const DirectX::XMFLOAT3& end, const DirectX::XMFLOAT3& cameraPosition)
	{
		using namespace DirectX;

		const XMVECTOR s = XMLoadFloat3(&start);
		const XMVECTOR e = XMLoadFloat3(&end);
		const float chord = XMVectorGetX(XMVector3Length(XMVectorSubtract(e, s)));
		if (!std::isfinite(chord) || chord < 0.05f) return false;

		// 制御点を弦の中点から arcHeight の2倍持ち上げると、弧の頂点がちょうど arcHeight 上に来る。
		const XMVECTOR up = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
		const XMVECTOR control = XMVectorAdd(
			XMVectorScale(XMVectorAdd(s, e), 0.5f),
			XMVectorScale(up, link.m_arcHeight * 2.0f));

		const int segments = std::clamp(link.m_segments, cmp_DeviceLink::kMinSegments, cmp_DeviceLink::kMaxSegments);
		const int pointCount = segments + 1;

		XMFLOAT3 points[cmp_DeviceLink::kMaxSegments + 1]{};
		XMFLOAT3 tangents[cmp_DeviceLink::kMaxSegments + 1]{};
		float distances[cmp_DeviceLink::kMaxSegments + 1]{};

		float accumulated = 0.0f;
		for (int i = 0; i < pointCount; ++i)
		{
			const float t = static_cast<float>(i) / static_cast<float>(segments);
			const float u = 1.0f - t;
			// P(t) = u^2 S + 2ut C + t^2 E
			const XMVECTOR p = XMVectorAdd(
				XMVectorAdd(XMVectorScale(s, u * u), XMVectorScale(control, 2.0f * u * t)),
				XMVectorScale(e, t * t));
			// P'(t) = 2u (C - S) + 2t (E - C)
			const XMVECTOR d = XMVectorAdd(
				XMVectorScale(XMVectorSubtract(control, s), 2.0f * u),
				XMVectorScale(XMVectorSubtract(e, control), 2.0f * t));
			XMStoreFloat3(&points[i], p);
			XMStoreFloat3(&tangents[i], d);
			if (i > 0)
			{
				accumulated += XMVectorGetX(XMVector3Length(
					XMVectorSubtract(p, XMLoadFloat3(&points[i - 1]))));
			}
			distances[i] = accumulated;
		}

		const float blend = std::clamp(link.m_runtimeOnBlend, 0.0f, 1.0f);
		const float flash = std::clamp(link.m_runtimeFlash, 0.0f, 1.0f);
		const XMFLOAT4 baseColor = Lerp4(link.m_offColor, link.m_onColor, blend);
		float brightness = Lerp(1.0f, link.m_onBrightness, blend) * (1.0f + flash * 1.5f);
		if (target.moving) brightness *= 1.25f;
		const XMFLOAT3 rgb(baseColor.x * brightness, baseColor.y * brightness, baseColor.z * brightness);
		const float widthBoost = 1.0f + flash * 0.8f;
		const float spacing = (std::max)(link.m_pulseSpacing, 0.1f);

		static std::vector<SimpleVertex> vertices;
		static std::vector<uint32_t> indices;
		vertices.assign(static_cast<size_t>(pointCount) * 4u, SimpleVertex{});
		indices.clear();
		indices.reserve(static_cast<size_t>(segments) * 12u);

		const size_t coreBase = static_cast<size_t>(pointCount) * 2u;
		const auto setVertex = [&](size_t index, const XMVECTOR& position, float along, float across, float alpha)
		{
			XMFLOAT3 p{};
			XMStoreFloat3(&p, position);
			SimpleVertex& v = vertices[index];
			v.position = { p.x, p.y, p.z };
			v.normal = { 0.0f, 1.0f, 0.0f };
			v.color = { rgb.x, rgb.y, rgb.z, std::clamp(alpha, 0.0f, 1.0f) };
			v.texcoord = { along, across };
		};

		const XMVECTOR eye = XMLoadFloat3(&cameraPosition);
		const XMVECTOR chordDir = XMVector3Normalize(XMVectorSubtract(e, s));
		for (int i = 0; i < pointCount; ++i)
		{
			const float t = static_cast<float>(i) / static_cast<float>(segments);
			const float taper = SmoothStep01(t / kTaperRatio) * SmoothStep01((1.0f - t) / kTaperRatio);

			// 粒。flowPhase が増えるほど粒の中心が先端側へ進む。
			float wave = distances[i] / spacing - target.flowPhase;
			wave -= std::floor(wave);
			const float fromCenter = (std::min)(wave, 1.0f - wave) * 2.0f;
			float pulse = std::clamp(1.0f - fromCenter / kPulseWidth, 0.0f, 1.0f);
			pulse *= pulse;

			const XMVECTOR p = XMLoadFloat3(&points[i]);
			XMVECTOR tangent = XMLoadFloat3(&tangents[i]);
			if (XMVectorGetX(XMVector3LengthSq(tangent)) < 1.0e-10f) tangent = chordDir;
			tangent = XMVector3Normalize(tangent);

			XMVECTOR side = XMVector3Cross(tangent, XMVectorSubtract(eye, p));
			if (XMVectorGetX(XMVector3LengthSq(side)) < 1.0e-10f)
			{
				// 視線と線がほぼ平行。適当な直交軸で逃がす。
				side = XMVector3Cross(tangent, up);
				if (XMVectorGetX(XMVector3LengthSq(side)) < 1.0e-10f) side = XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f);
			}
			side = XMVector3Normalize(side);

			const float glowHalf = link.m_glowWidth * 0.5f * (0.3f + 0.7f * taper) * (1.0f + 0.35f * pulse) * widthBoost;
			const float coreHalf = link.m_coreWidth * 0.5f * (0.4f + 0.6f * taper) * (1.0f + 0.6f * pulse) * widthBoost;
			const float glowAlpha = baseColor.w * taper * (0.16f + 0.34f * pulse + 0.30f * flash);
			const float coreAlpha = baseColor.w * taper * (0.50f + 0.50f * pulse);

			const size_t glowIndex = static_cast<size_t>(i) * 2u;
			const size_t coreIndex = coreBase + static_cast<size_t>(i) * 2u;
			setVertex(glowIndex + 0u, XMVectorSubtract(p, XMVectorScale(side, glowHalf)), t, 0.0f, glowAlpha);
			setVertex(glowIndex + 1u, XMVectorAdd(p, XMVectorScale(side, glowHalf)), t, 1.0f, glowAlpha);
			setVertex(coreIndex + 0u, XMVectorSubtract(p, XMVectorScale(side, coreHalf)), t, 0.0f, coreAlpha);
			setVertex(coreIndex + 1u, XMVectorAdd(p, XMVectorScale(side, coreHalf)), t, 1.0f, coreAlpha);
		}

		// 光を先に、芯を後に積む。深度を書かないアルファブレンドなので、芯が光の上に乗る。
		const auto pushStrip = [&](uint32_t base)
		{
			for (int i = 0; i < segments; ++i)
			{
				const uint32_t a = base + static_cast<uint32_t>(i) * 2u;
				const uint32_t b = a + 1u;
				const uint32_t c = a + 3u;
				const uint32_t d = a + 2u;
				indices.insert(indices.end(), { a, b, c, a, c, d });
			}
		};
		pushStrip(0u);
		pushStrip(static_cast<uint32_t>(coreBase));

		return polygon.UpdateDynamicCustomMesh(vertices, indices);
	}
}

void ECS::sys_DeviceLink::Update(World& world, float dt)
{
	// 読み込み中（遷移の幕の裏）に線の画像を読んでおく。最初の描画で読むと、ステージが見えた瞬間に止まる。
	if (world.IsInitializationPass())
	{
		world.View<cmp_DeviceLink>(
			[&](Entity, cmp_DeviceLink& link)
			{
				if (link.m_enabled && link.m_showBeam) EnsureBeamTexture(link);
			});
	}

	if (!ShouldRunGameSimulationSafe()) return;
	const float step = ClampDelta(dt);

	world.View<cmp_DeviceLink>(
		[&](Entity entity, cmp_DeviceLink& link)
		{
			link.Sanitize();
			ResolveTargets(world, entity, link, step, true);
			if (!link.m_enabled)
			{
				link.m_runtimeStatus = "無効";
				return;
			}

			// 日向の判定がまだ返っていない間は何もしない。ここでOFF扱いにすると、
			// Play開始のたびに余計な Move To Start が走る。
			const auto* solar = world.Get<cmp_SolarCell>(entity);
			if (solar && (!solar->enabled || !solar->runtimeInitialized))
			{
				link.m_runtimeStatus = solar->enabled ? "日向の判定待ち" : "cmp_SolarCell が無効";
				return;
			}
			const bool on = solar ? solar->runtimeOn : true;

			if (Debug::CpuScopeProfiler::IsEnabled())
			{
				const std::string entityTag = "entity " + std::to_string(entity.index) +
					" targets " + std::to_string(link.m_runtimeTargets.size());
				Debug::CpuScopeProfiler::Record("DeviceLink/on", on ? 1.0 : 0.0, entityTag.c_str());
			}

			if (!link.m_runtimeInitialized)
			{
				link.m_runtimeInitialized = true;
				link.m_runtimeLastOn = on;
				if (on && link.m_applyStateOnStart) DriveTargets(world, link, true);
				link.m_runtimeStatus = on ? "開始時からON" : "開始時はOFF";
				return;
			}

			if (on == link.m_runtimeLastOn) return;
			link.m_runtimeLastOn = on;
			DriveTargets(world, link, on);
			link.m_runtimeStatus = on ? "ON: つなぎ先を移動先へ" : "OFF: つなぎ先を開始位置へ";
		});
}

void ECS::sys_DeviceLink::EditorPreview(World& world, float /*dt*/)
{
	if (ShouldRunGameSimulationSafe()) return;

	// Play を止めたら、次の Play で「開始時の状態」から判断し直す。
	// つなぎ先の位置は sys_OffsetMover が開始位置へ戻す。
	world.View<cmp_DeviceLink>(
		[&](Entity, cmp_DeviceLink& link)
		{
			link.m_runtimeInitialized = false;
			link.m_runtimeLastOn = false;
			link.m_runtimeStatus = "Edit中（Playで日向を見て動きます）";
		});
}

DrawPhase3D ECS::sys_DeviceLink::CollectActiveDrawPhases(World& world)
{
	// つなぎ先の探索とオーラの倍率も Draw で進めるので、つなぎ先が見つかる前でも Unlit を立てる。
	DrawPhase3D phases = DrawPhase3D::None;
	world.View<cmp_DeviceLink>(
		[&](Entity, cmp_DeviceLink&)
		{
			phases |= DrawPhase3D::Unlit;
		});
	return phases;
}

void ECS::sys_DeviceLink::Draw(World& world)
{
	const DrawPhase3D pass = world.GetCurrentDrawPass();
	if ((pass & DrawPhase3D::Unlit) == DrawPhase3D::None) return;

	auto& shader = ShaderManager::Instance().Standard();
	if (shader.IsShadowPass() || shader.IsVelocityPass()) return;

	const bool simulating = ShouldRunGameSimulationSafe();

	// 1フレームに1回だけ見た目を進める。時間操作で世界が止まっても流れ続けるよう実時間で進める。
	const int frame = ImGui::GetCurrentContext() ? ImGui::GetFrameCount() : -1;
	const bool newFrame = (frame < 0) || (frame != m_lastVisualFrame);
	if (newFrame)
	{
		m_lastVisualFrame = frame;
		const float dt = ClampDelta(static_cast<float>(FpsCounter::Instance().GetDeltaSeconds()));
		world.View<cmp_DeviceLink>(
			[&](Entity entity, cmp_DeviceLink& link)
			{
				TickVisual(world, entity, link, dt, simulating);
			});
	}

	DirectX::XMFLOAT3 cameraPosition{};
	if (!ResolveCameraPosition(shader, cameraPosition)) return;

	world.View<cmp_DeviceLink, TransformComponent>(
		[&](Entity, cmp_DeviceLink& link, TransformComponent& transform)
		{
			if (!link.m_enabled || !link.m_showBeam) return;
			if (!simulating && !link.m_showBeamInEditor) return;
			if (link.m_runtimeTargets.empty()) return;
			if (!EnsureBeamTexture(link)) return;

			const Math::Vector3 base = transform.world.Translation();
			const DirectX::XMFLOAT3 start(base.x, base.y + link.m_startHeight, base.z);
			if (!IsFinite3(start)) return;

			for (size_t i = 0; i < link.m_runtimeTargets.size(); ++i)
			{
				auto& target = link.m_runtimeTargets[i];
				auto polygon = EnsureBeamPolygon(link, i);
				if (!polygon) continue;

				// 同じフレームの2回目以降の Unlit パスでは、作ったメッシュをそのまま使う。
				if (newFrame || !target.meshValid)
				{
					DirectX::XMFLOAT3 end{};
					target.meshValid = ResolveTargetAnchor(world, target.entity, link, end) &&
						BuildBeamMesh(*polygon, link, target, start, end, cameraPosition);
				}
				if (!target.meshValid) continue;

				polygon->SetExternalTexture(link.m_runtimeTexture.get());
				// UnlitTrail（アルファブレンド・深度書き込みなし）へ流す。
				// 頂点はワールド座標で作ってあるので world は単位行列。
				shader.DrawVfxFlipbook(
					*polygon,
					DirectX::XMMatrixIdentity(),
					DirectX::XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f),
					DirectX::XMFLOAT2(1.0f, 1.0f),
					DirectX::XMFLOAT2(0.0f, 0.0f),
					false,
					0,
					0.0f);
			}
		});
}

namespace HRGen_sys_DeviceLink
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_DeviceLink);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_DeviceLink>();
	}

	static void Cmd_Rebuild(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		if (host.RebuildScenePipelines) host.RebuildScenePipelines(scene);
	}
}

void Register_sys_DeviceLink(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	bool registered = false;
	if (host.RegisterEcsInstaller)
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_DeviceLink, 1008, &HRGen_sys_DeviceLink::InstallFeature);

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_DeviceLink, &HRGen_sys_DeviceLink::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_DeviceLink::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_DeviceLink::kTypeKey);
		host.Log(message.c_str());
	}
	(void)scene;
}
