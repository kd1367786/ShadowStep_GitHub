#include "Pch.h"
#include "sys_SolarCell.h"
#include "Scr/Common/Node/cmp_NodeGraph.h"
#include "Framework/Core/Easing.h"

#include <imgui_stdlib.h>

#include "Framework/Debug/CpuScopeProfiler.h"
#include "Framework/Runtime/RuntimeShadowQuery.h"
#include "Scr/Game/Gimmick/cmp_ChainLock.h"
#include "Scr/Game/Gimmick/cmp_SolarCell.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Game/LightZone/ShadowJudgeUtility.h"
#include "Scr/Common/Physics/sys_PhysicsCollider.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Scr/Game/Presentation/GameSe.h"

NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(
	SolarCellOn,
	cmp_SolarCell,
	"SolarCell.On",
	"日が当たってONになった",
	"Solar Cell",
	"スイッチがONへ切り替わった瞬間に発火します。扉を開ける処理をここへつなぎます。")

NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(
	SolarCellOff,
	cmp_SolarCell,
	"SolarCell.Off",
	"日が陰ってOFFになった",
	"Solar Cell",
	"スイッチがOFFへ切り替わった瞬間に発火します。扉を閉じる処理をここへつなぎます。")

NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(
	SolarCellChanged,
	cmp_SolarCell,
	"SolarCell.Changed",
	"ON/OFFが切り替わった",
	"Solar Cell",
	"ON・OFFのどちらへ変わった時も発火します。SEなど共通の反応をここへつなぎます。")

namespace
{
	float Clamp01(float v)
	{
		return EngineMath::Clamp01Finite(v);
	}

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

	BaseScene* CurrentSceneForWorld(ECS::World& world)
	{
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene || &scene->GetECS() != &world) return nullptr;
		return scene;
	}

	ECS::Entity ResolveNamedEntity(ECS::World& world, ECS::Entity self, const std::string& name)
	{
		if (name.empty() || name == "self" || name == "Self" || name == "this" || name == "This")
		{
			return self;
		}
		if (BaseScene* scene = CurrentSceneForWorld(world))
		{
			for (auto& obj : scene->GetECSGameObjects())
			{
				if (!obj.IsValid()) continue;
				const ECS::Entity entity = obj.Handle();
				if (!world.IsAlive(entity)) continue;
				if (obj.GetName() == name) return entity;
			}
		}
		return {};
	}

	// 太陽が地平線より下か。RuntimeShadowQueryのsunVisibilityは遮蔽だけを見ていて
	// 夜かどうかは含まないため、cmp_Playerと同じくライトの時刻パラメータで判断する。
	bool IsNight(const cmp_SolarCell& sw)
	{
		if (!sw.treatNightAsShadow) return false;
		try
		{
			const auto& lightData = ShaderManager::Instance().Standard().GetLightData();
			return lightData.timeOfDayParams.y <= sw.sunHeightThreshold;
		}
		catch (...)
		{
			return false;
		}
	}

	// ---- シャドウマップに情報があるか ----
	//
	// 以前はここで、描画カメラの view-projection へ判定点を投影し、
	// 「画面の中か」でシャドウマップの有無を推測していた。これには2つ問題があった。
	//
	//   1. 画面内かどうかは、シャドウマップが情報を持っているかと一致しない。
	//      カスケードはカメラの視錐台を包む球なので、画面のすぐ外や後ろも含んでいる。
	//   2. GPUの結果は数フレーム遅れて届くのに、視錐台は「今」のカメラで判定していた。
	//      カメラを振った瞬間、過去のフレームの結果を今の視錐台で採否していた。
	//
	// 今は判定シェーダー自身が「どのカスケードにも入らなかった」を結果へ載せて返す
	// （RuntimeShadowQuery::Result::HasSunShadowData）。
	// 遅れて届いた結果と、その可否が必ず同じフレームのものになる。

	// ---- 物理レイ ----
	constexpr float kMinDirectionLengthSq = 1.0e-8f;
	constexpr float kMinRayLength = 0.1f;

	// sys_Player と同じ太陽の向き。lights[0] は実際にシャドウマップを作っている平行光。
	Math::Vector3 ResolveSceneToSunDirection(const LightConstantBuffer& lightData)
	{
		Math::Vector3 sceneToSun{};
		if (lightData.lightCount > 0)
		{
			sceneToSun = Math::Vector3(
				-lightData.lights[0].position.x,
				-lightData.lights[0].position.y,
				-lightData.lights[0].position.z);
		}
		if (sceneToSun.LengthSquared() < kMinDirectionLengthSq)
		{
			sceneToSun = Math::Vector3(
				lightData.skySunDirection.x,
				lightData.skySunDirection.y,
				lightData.skySunDirection.z);
		}
		if (sceneToSun.LengthSquared() < kMinDirectionLengthSq)
		{
			sceneToSun = Math::Vector3(0.35f, 0.72f, -0.45f);
		}
		sceneToSun.Normalize();
		return sceneToSun;
	}

	// 太陽（Accept Other Lights なら影を落とす他のライトも）へ物理レイを飛ばす。
	// 遮蔽物になるのは Collider を持つ物だけ。Trigger は判定用の見えない箱なので含めない。
	void RaycastVisibility(const cmp_SolarCell& sw, const LightConstantBuffer& lightData,
		const Math::Vector3& point, void* ignoredUser, float& outSunVisibility, float& outOtherVisibility)
	{
		outSunVisibility = 0.0f;
		outOtherVisibility = 0.0f;

		const Math::Vector3 sceneToSun = ResolveSceneToSunDirection(lightData);
		MyGame::ShadowJudge::LightRayBuffer rays{};
		const int rayCount = MyGame::ShadowJudge::CollectShadowCastingLights(
			lightData, point, sceneToSun, sw.rayDistance, sw.acceptOtherLights, rays);

		const Physics::CollisionGroup mask = Physics::CollisionGroup::Default | Physics::CollisionGroup::Static;
		const uint32_t typeMask = static_cast<uint32_t>(Physics::CollisionType::All);

		for (int i = 0; i < rayCount; ++i)
		{
			const auto& ray = rays[static_cast<size_t>(i)];
			const float length = (std::max)(kMinRayLength, ray.maxDistance - sw.rayStartOffset);
			const Math::Vector3 start = point + ray.towardLight * sw.rayStartOffset;
			const Math::Vector3 end = start + ray.towardLight * length;

			Physics::RaycastHit hit{};
			const bool blocked = Physics::PhysicsWorld::Instance().RaycastIgnoringUserByGroupOnly(
				DirectX::XMFLOAT3(start.x, start.y, start.z),
				DirectX::XMFLOAT3(end.x, end.y, end.z),
				hit, ignoredUser, mask, typeMask);
			const float visibility = blocked ? 0.0f : 1.0f;

			if (ray.isPrimarySun)
			{
				// GPU判定と同じく、太陽が沈んでいる間は届かない扱いにする。
				outSunVisibility = visibility * Clamp01(RuntimeShadowQuery::GetSunAboveHorizon());
			}
			else
			{
				outOtherVisibility = (std::max)(outOtherVisibility, visibility);
			}
		}
	}

	uint32_t PushSolarShadowQueryPoint(const Math::Vector3& p)
	{
		RuntimeShadowQuery::Point point{};
		point.worldPos = { p.x, p.y, p.z };
		// シャドウの Normal Offset にしか使わないので真上でよい。
		point.normal = { 0.0f, 1.0f, 0.0f };
		return RuntimeShadowQuery::Push(point);
	}

	// 今フレームの添字を記録し、届いている結果が作られたフレームの添字を引く。
	// 今の添字でそのまま読むと、Player が点を積まなかったフレーム（夜・時間停止・開始演出など）を
	// またいだ時に番号がずれ、Player の足元など別の点の「日向」を読んでしまう。
	void ResolveSolarResultIndices(cmp_SolarCell& sw, const uint32_t* indices, int total, uint32_t* outResultIndices)
	{
		const uint64_t currentFrame = RuntimeShadowQuery::GetFrameIndex();
		auto& entry = sw.runtimeQueryHistory[static_cast<size_t>(sw.runtimeQueryHistoryCursor)];
		entry.frameIndex = currentFrame;
		entry.count = total;
		entry.valid = true;
		entry.indices.fill(UINT32_MAX);
		for (int i = 0; i < total; ++i) entry.indices[static_cast<size_t>(i)] = indices[i];
		sw.runtimeQueryHistoryCursor = (sw.runtimeQueryHistoryCursor + 1) % cmp_SolarCell::kQueryHistoryFrames;

		for (int i = 0; i < cmp_SolarCell::kMaxSamples; ++i) outResultIndices[i] = UINT32_MAX;
		if (!RuntimeShadowQuery::HasResults()) return;
		const uint64_t latency = RuntimeShadowQuery::GetResultLatencyFrames();
		const uint64_t resultFrame = (currentFrame >= latency) ? currentFrame - latency : 0;
		for (const auto& past : sw.runtimeQueryHistory)
		{
			if (!past.valid || past.frameIndex != resultFrame) continue;
			for (int i = 0; i < total && i < past.count; ++i) outResultIndices[i] = past.indices[static_cast<size_t>(i)];
			return;
		}
		// 記録より古い結果（履歴の外 / Play直後）は読まない。GPU結果が無い扱いにして別の判定へ回す。
		++sw.runtimeQueryMisalignedFrames;
	}

	// 物理レイでの日当たり判定に要るもの。レイが要る時だけライト情報と自分のColliderを引く。
	// LightConstantBuffer は大きいので毎点コピーしない。
	struct SolarRaycastContext
	{
		ECS::World& world;
		ECS::Entity entity;
		bool allowRaycast = false;
		bool prepared = false;
		LightConstantBuffer lightData{};
		void* ignoredUser = nullptr;

		bool Prepare()
		{
			if (!allowRaycast) return false;
			if (prepared) return true;
			try
			{
				lightData = ShaderManager::Instance().Standard().GetLightData();
				prepared = true;
			}
			catch (...)
			{
				return false;
			}
			// 装置自身のモデルに太陽へのレイが当たって、常に日陰になるのを防ぐ。
			if (auto* physics = world.GetSystem<ECS::sys_PhysicsCollider>()) ignoredUser = physics->GetColliderUserPointer(entity);
			return true;
		}
	};

	// 1点の太陽 / その他ライトの見え方。判定できなければ false。
	// 画面外 (シャドウマップの範囲外) の点は物理レイで決める。gpuResult は届いている GPU 結果 (無ければ null)。
	bool EvaluateSolarSample(const cmp_SolarCell& sw, SolarRaycastContext& ray, const Math::Vector3& position,
		const RuntimeShadowQuery::Result* gpuResult, bool offscreen, float& outSun, float& outOther)
	{
		outSun = 0.0f;
		outOther = 0.0f;
		if (offscreen)
		{
			if (!ray.Prepare()) return false;
			RaycastVisibility(sw, ray.lightData, position, ray.ignoredUser, outSun, outOther);
			// 太陽以外のライトの影は、カメラに依らない専用のシャドウマップで引いている。
			// 範囲外になるのはカスケード（太陽）だけなので、そちらの結果は捨てない。
			if (gpuResult) outOther = (std::max)(outOther, gpuResult->otherLightVisibility);
			return true;
		}
		if (!gpuResult) return false;

		outSun = gpuResult->sunVisibility;
		outOther = gpuResult->otherLightVisibility;
		// 画面内でも物理レイを併用。どちらかが遮られていれば暗い方を採る。
		if (sw.raycastAlsoOnScreen && ray.Prepare())
		{
			float raySun = 0.0f;
			float rayOther = 0.0f;
			RaycastVisibility(sw, ray.lightData, position, ray.ignoredUser, raySun, rayOther);
			outSun = (std::min)(outSun, raySun);
			outOther = (std::min)(outOther, rayOther);
		}
		return true;
	}

	// 判定点をRuntimeShadowQueryへ積み、日向だった点の割合を出す。
	//
	// 添字はフレームをまたいで安定している必要があるので、
	// 結果を見ない状態でも毎フレーム同じ順で同じ数だけ積む。
	// 途中で積むのをやめると、他のスイッチやPlayerの添字までずれる。
	//
	// allowRaycast が false の時（無効化中）は物理レイを飛ばさない。点を積むのは続ける。
	bool SampleSunlight(ECS::World& world, ECS::Entity entity, cmp_SolarCell& sw,
		const Math::Vector3& worldPosition, bool allowRaycast, float& outLitRatio)
	{
		const int ringCount = sw.RingSampleCountSafe();
		// ヒステリシスは「今の日当たりを保つ側」へ掛ける。日向中は少し暗くなっただけでは日陰にしない。
		// 以前は runtimeOn の時にしきい値を上げていたため、逆に日向から外れやすくなっていた。
		// 判定モードが日陰でONの時は ON=日陰 なので、ONかどうかではなく日向かどうかで見る。
		const float threshold = (sw.runtimeInitialized && sw.IsCurrentlySunlit())
			? std::clamp(sw.litThreshold - sw.hysteresis, 0.01f, 0.99f)
			: sw.litThreshold;

		// 中心 + 周囲 ringCount 点。
		const Math::Vector3 basePosition(worldPosition.x, worldPosition.y + sw.heightOffset, worldPosition.z);
		uint32_t indices[cmp_SolarCell::kMaxSamples]{};
		Math::Vector3 positions[cmp_SolarCell::kMaxSamples]{};
		positions[0] = basePosition;
		indices[0] = PushSolarShadowQueryPoint(basePosition);
		for (int i = 0; i < ringCount; ++i)
		{
			const float angle = DirectX::XM_2PI * (static_cast<float>(i) / static_cast<float>(ringCount));
			positions[i + 1] = basePosition + Math::Vector3(std::cos(angle) * sw.sampleRadius, 0.0f, std::sin(angle) * sw.sampleRadius);
			indices[i + 1] = PushSolarShadowQueryPoint(positions[i + 1]);
		}
		const int total = ringCount + 1;
		sw.runtimeSampleCount = total;

		uint32_t resultIndices[cmp_SolarCell::kMaxSamples]{};
		ResolveSolarResultIndices(sw, indices, total, resultIndices);

		int litCount = 0;
		int validCount = 0;
		int offscreenCount = 0;
		float sunVisibility = 0.0f;
		float otherVisibility = 0.0f;
		const cmp_SolarCell::OffscreenMode offscreenMode = sw.GetOffscreenMode();
		SolarRaycastContext ray{ world, entity, allowRaycast };
		for (int i = 0; i < total; ++i)
		{
			const size_t sampleIndex = static_cast<size_t>(i);
			const bool previousLit = sw.runtimeSampleLit[sampleIndex];
			const bool previousKnown = sw.runtimeSampleKnown[sampleIndex];
			sw.runtimeSamplePositions[sampleIndex] = DirectX::XMFLOAT3(positions[i].x, positions[i].y, positions[i].z);
			sw.runtimeSampleLit[sampleIndex] = false;

			RuntimeShadowQuery::Result gpuResult{};
			const bool hasGpuResult = resultIndices[i] != UINT32_MAX && RuntimeShadowQuery::TryGetResult(resultIndices[i], gpuResult);
			// シャドウマップがこの点の情報を持っていたか。結果自身が持ってくる。
			// 持っていない時の sunVisibility は 1 だが、それは「日向」ではなく「不明」。
			const bool offscreen = offscreenMode != cmp_SolarCell::OffscreenMode::ShadowMap && !(hasGpuResult && gpuResult.HasSunShadowData());
			sw.runtimeSampleOffscreen[sampleIndex] = offscreen;
			if (offscreen) ++offscreenCount;
			// 画面外で「最後の結果を保持」なら、一度でも判定した点はその結果を使う。まだの点だけ物理レイで決める。
			if (offscreen && offscreenMode == cmp_SolarCell::OffscreenMode::HoldLast && previousKnown)
			{
				++validCount;
				sw.runtimeSampleLit[sampleIndex] = previousLit;
				if (previousLit) ++litCount;
				if (i == 0)
				{
					sunVisibility = previousLit ? 1.0f : 0.0f;
					otherVisibility = 0.0f;
				}
				continue;
			}

			float pointSun = 0.0f;
			float pointOther = 0.0f;
			const bool hasPointResult = EvaluateSolarSample(sw, ray, positions[i], hasGpuResult ? &gpuResult : nullptr, offscreen, pointSun, pointOther);
			if (!hasPointResult) continue;

			++validCount;
			if (i == 0)
			{
				sunVisibility = pointSun;
				otherVisibility = pointOther;
			}
			const float visibility = sw.acceptOtherLights ? (std::max)(pointSun, pointOther) : pointSun;
			const bool lit = visibility > threshold;
			sw.runtimeSampleLit[sampleIndex] = lit;
			sw.runtimeSampleKnown[sampleIndex] = true;
			if (lit) ++litCount;
		}

		sw.runtimeOffscreenSampleCount = offscreenCount;
		sw.runtimeSunVisibility = sunVisibility;
		sw.runtimeOtherVisibility = otherVisibility;
		if (validCount <= 0)
		{
			outLitRatio = 0.0f;
			return false;
		}
		outLitRatio = static_cast<float>(litCount) / static_cast<float>(validCount);
		return true;
	}

	// 同じEntityのモデル色を日向/日陰で塗り替える。
	// ON/OFFで塗ると、判定モードを「日陰でON」にした時に日向で日陰の色が出てしまう。
	void DriveRendererColor(ECS::World& world, ECS::Entity entity, cmp_SolarCell& sw, float dt)
	{
		if (!sw.driveRendererColor) return;

		auto* renderer = world.Get<ECS::cmp_ModelRenderer>(entity);
		if (!renderer) return;

		const float target = sw.IsCurrentlySunlit() ? 1.0f : 0.0f;
		if (sw.colorBlendSeconds <= 0.0001f)
		{
			sw.runtimeColorBlend = target;
		}
		else
		{
			const float step = dt / sw.colorBlendSeconds;
			sw.runtimeColorBlend = (target > sw.runtimeColorBlend)
				? (std::min)(sw.runtimeColorBlend + step, target)
				: (std::max)(sw.runtimeColorBlend - step, target);
		}

		const float t = Clamp01(sw.runtimeColorBlend);
		renderer->color = DirectX::XMFLOAT4(
			sw.offColor.x + (sw.onColor.x - sw.offColor.x) * t,
			sw.offColor.y + (sw.onColor.y - sw.offColor.y) * t,
			sw.offColor.z + (sw.onColor.z - sw.offColor.z) * t,
			sw.offColor.w + (sw.onColor.w - sw.offColor.w) * t);
	}

	// ---- Edit中のギズモ ----
	struct GizmoRect
	{
		ImVec2 min{};
		float width = 0.0f;
		float height = 0.0f;
		ImDrawList* drawList = nullptr;
		bool valid = false;
	};

	GizmoRect ResolveGizmoRect()
	{
		GizmoRect out{};
		if (!ImGui::GetCurrentContext()) return out;

		const EditorRuntimeState::GameViewport game = EditorRuntimeState::GetGameViewport();
		if (EditorRuntimeState::HasCurrentFrameDrawTarget(game))
		{
			const auto& vp = game;
			out.min = ImVec2(vp.x, vp.y);
			out.width = vp.width;
			out.height = vp.height;
			out.drawList = vp.drawList;
			out.valid = vp.valid && vp.width > 1.0f && vp.height > 1.0f && out.drawList != nullptr;
		}
		return out;
	}

	bool ProjectToScreen(const GizmoRect& rect, const DirectX::XMFLOAT3& worldPosition, ImVec2& outScreen)
	{
		const Camera* camera = Camera::GetActiveCamera();
		if (!camera) return false;

		using namespace DirectX;
		const XMMATRIX viewProj = camera->GetCameraViewMatrix() * camera->GetProjMatrix();
		XMFLOAT3 ndc{};
		XMStoreFloat3(&ndc, XMVector3TransformCoord(XMLoadFloat3(&worldPosition), viewProj));

		if (!std::isfinite(ndc.x) || !std::isfinite(ndc.y) || !std::isfinite(ndc.z)) return false;
		// カメラの後ろに回った点は投影が反転するので捨てる。
		if (ndc.z < 0.0f || ndc.z > 1.0f) return false;

		outScreen = ImVec2(
			rect.min.x + (ndc.x * 0.5f + 0.5f) * rect.width,
			rect.min.y + (1.0f - (ndc.y * 0.5f + 0.5f)) * rect.height);
		return true;
	}

	void DrawSampleGizmo(const cmp_SolarCell& sw, const ECS::TransformComponent& transform)
	{
		if (!sw.enabled || !sw.showDebugGizmo) return;

		const GizmoRect rect = ResolveGizmoRect();
		if (!rect.valid) return;

		// Play前は判定結果が無いので、設定値から点の位置だけを組み立てて見せる。
		const int ringCount = sw.RingSampleCountSafe();
		const Math::Vector3 world = transform.world.Translation();
		const DirectX::XMFLOAT3 basePosition(world.x, world.y + sw.heightOffset, world.z);

		auto drawPoint = [&](const DirectX::XMFLOAT3& p, bool lit)
		{
			ImVec2 screen{};
			if (!ProjectToScreen(rect, p, screen)) return;
			const ImU32 color = lit ? IM_COL32(255, 226, 120, 230) : IM_COL32(110, 160, 220, 200);
			rect.drawList->AddCircleFilled(screen, 4.0f, color);
			rect.drawList->AddCircle(screen, 5.5f, IM_COL32(20, 24, 32, 200), 0, 1.5f);
		};

		const bool hasRuntime = sw.runtimeSampleCount > 0;
		drawPoint(hasRuntime ? sw.runtimeSamplePositions[0] : basePosition,
			hasRuntime ? sw.runtimeSampleLit[0] : false);

		for (int i = 0; i < ringCount; ++i)
		{
			const size_t index = static_cast<size_t>(i + 1);
			if (hasRuntime && index < static_cast<size_t>(sw.runtimeSampleCount))
			{
				drawPoint(sw.runtimeSamplePositions[index], sw.runtimeSampleLit[index]);
				continue;
			}

			const float angle = DirectX::XM_2PI * (static_cast<float>(i) / static_cast<float>(ringCount));
			const DirectX::XMFLOAT3 p(
				basePosition.x + std::cos(angle) * sw.sampleRadius,
				basePosition.y,
				basePosition.z + std::sin(angle) * sw.sampleRadius);
			drawPoint(p, false);
		}
	}

	void EmitSolarStateSignals(ECS::World& world, ECS::Entity entity, bool on)
	{
		if (on) NODEGRAPH_SIGNAL(world, entity, SolarCellOn);
		else    NODEGRAPH_SIGNAL(world, entity, SolarCellOff);
		NODEGRAPH_SIGNAL(world, entity, SolarCellChanged);
	}

	// 開始状態を決める。遅延は待たない。
	void InitializeSolarState(ECS::World& world, ECS::Entity entity, cmp_SolarCell& sw, bool rawOn, float dt)
	{
		sw.runtimeInitialized = true;
		sw.runtimeRawOn = rawOn;
		sw.runtimeOn = sw.latchOnce ? (rawOn || sw.runtimeLatched) : rawOn;
		if (sw.latchOnce && sw.runtimeOn) sw.runtimeLatched = true;
		sw.runtimePendingSeconds = 0.0f;
		sw.runtimeColorBlend = sw.IsCurrentlySunlit() ? 1.0f : 0.0f;
		if (sw.emitOnSceneStart) EmitSolarStateSignals(world, entity, sw.runtimeOn);
		DriveRendererColor(world, entity, sw, dt);
	}

	// 今回の判定結果から「本来の ON/OFF」を出す。
	// 初期状態の保持中は、最初に見た日当たりを覚え、そこから変わった時に解除する。
	// 指定した初期状態と実際の日当たりが食い違っていても、プレイヤーが影を作る / 退けるまでは初期状態のままにできる。
	bool ResolveSolarRawOn(cmp_SolarCell& sw, float litRatio)
	{
		const bool lit = !IsNight(sw) && (litRatio >= sw.requiredLitRatio);
		if (sw.runtimeHoldActive)
		{
			if (!sw.runtimeHoldBaselineValid)
			{
				sw.runtimeHoldBaselineLit = lit;
				sw.runtimeHoldBaselineValid = true;
			}
			else if (lit != sw.runtimeHoldBaselineLit)
			{
				sw.runtimeHoldActive = false;
			}
		}
		return sw.runtimeHoldActive ? sw.runtimeOn : (sw.invert ? !lit : lit);
	}

	// 生の判定が今の状態と違う間だけ時間を数え、遅延を超えたら切り替える。ラッチ中は OFF へ戻さない。
	// 切り替わったら true。
	bool AdvanceSolarSwitch(cmp_SolarCell& sw, bool rawOn, float dt)
	{
		sw.runtimePendingSeconds = (rawOn != sw.runtimeOn) ? sw.runtimePendingSeconds + dt : 0.0f;
		sw.runtimeRawOn = rawOn;

		const float delay = rawOn ? sw.turnOnDelaySeconds : sw.turnOffDelaySeconds;
		bool nextOn = sw.runtimeOn;
		if (rawOn != sw.runtimeOn && sw.runtimePendingSeconds >= delay)
		{
			nextOn = rawOn;
			sw.runtimePendingSeconds = 0.0f;
		}
		if (sw.latchOnce)
		{
			if (nextOn) sw.runtimeLatched = true;
			if (sw.runtimeLatched) nextOn = true;
		}
		const bool changed = (nextOn != sw.runtimeOn);
		sw.runtimeOn = nextOn;
		return changed;
	}

	// 自動計測（PROJECT1_BENCH / PROJECT1_BENCH_PROBE=SolarCell/）の時だけ、状態を内訳へ残す。Play せずに ON/OFF の流れを追うため。
	void RecordSolarProfile(ECS::Entity entity, const cmp_SolarCell& sw, bool changed, float litRatio, bool hasResult, float worldY)
	{
		const std::string tag = "entity " + std::to_string(entity.index);
		const bool on = sw.runtimeOn;
		Debug::CpuScopeProfiler::Record(on ? "SolarCell/on (lit x100)" : "SolarCell/off (lit x100)", static_cast<double>(litRatio) * 100.0 + 1.0, tag.c_str());
		if (changed) Debug::CpuScopeProfiler::Record(on ? "Event/Solar on" : "Event/Solar off", 1.0, tag.c_str());
		Debug::CpuScopeProfiler::Record("SolarCell/on", on ? 1.0 : 0.0, tag.c_str());
		Debug::CpuScopeProfiler::Record("SolarCell/lit ratio (x100)", static_cast<double>(litRatio) * 100.0, tag.c_str());
		Debug::CpuScopeProfiler::Record("SolarCell/result valid", hasResult ? 1.0 : 0.0, tag.c_str());
		Debug::CpuScopeProfiler::Record("SolarCell/world y (x100)", static_cast<double>(worldY) * 100.0, tag.c_str());
	}
}

void ECS::sys_SolarCell::Update(ECS::World& world, float dt)
{
	if (world.IsInitializationPass()) return;
	if (!ShouldRunGameSimulationSafe()) return;
	if (!std::isfinite(dt)) dt = 0.0f;
	dt = std::clamp(dt, 0.0f, 0.25f);

	world.View<cmp_SolarCell, ECS::TransformComponent>([&](ECS::Entity entity, cmp_SolarCell& sw, ECS::TransformComponent& transform)
	{
		sw.Sanitize();
		const Math::Vector3 worldPosition = transform.world.Translation();

		// enabled が false でも判定点は積み続ける。
		// RuntimeShadowQueryの添字は「そのフレームで何番目にPushしたか」なので、
		// 途中で積むのをやめると後ろのスイッチやPlayerの添字までずれて、
		// 別の点の結果を読んでしまう。積む数はフレーム間で変えない。
		float litRatio = 0.0f;
		const bool hasResult = SampleSunlight(world, entity, sw, worldPosition, sw.enabled, litRatio);
		sw.runtimeResultValid = hasResult;
		sw.runtimeLitRatio = litRatio;
		if (!sw.enabled) return;

		// 鎖で施錠中は OFF のまま止める。日が当たっていても起動しない。
		// 判定点は上で積み続けているので、添字はずれない。
		// 解除されたら次のフレームから普段どおり判定し、遅延のあとで切り替わる。
		if (cmp_ChainLock::IsGimmickFrozen(world, entity))
		{
			if (!sw.runtimeInitialized) InitializeSolarState(world, entity, sw, false, dt);
			sw.runtimePendingSeconds = 0.0f;
			sw.runtimeHoldActive = false;
			DriveRendererColor(world, entity, sw, dt);
			if (Debug::CpuScopeProfiler::IsEnabled())
			{
				const std::string entityTag = "entity " + std::to_string(entity.index);
				Debug::CpuScopeProfiler::Record("SolarCell/frozen by chain", 1.0, entityTag.c_str());
			}
			return;
		}

		// 初期状態を指定した時は、判定結果を待たずにその状態から始める。
		// cmp_DeviceLink もこの時点で状態を読むので、つなぎ先が開始フレームから揃う。
		if (!sw.runtimeInitialized && sw.GetInitialState() != cmp_SolarCell::InitialState::FromDetection)
		{
			const bool startSunlit = sw.GetInitialState() == cmp_SolarCell::InitialState::Sunlit;
			sw.runtimeHoldActive = sw.holdInitialUntilChange;
			sw.runtimeHoldBaselineValid = false;
			InitializeSolarState(world, entity, sw, sw.invert ? !startSunlit : startSunlit, dt);
			return;
		}

		// 最初の結果が返るまでは何もしない。ここで日陰へ倒すと、
		// Play開始のたびに扉が一度閉じてしまう。
		if (!hasResult && !sw.runtimeInitialized) return;

		const bool rawOn = hasResult ? ResolveSolarRawOn(sw, litRatio) : sw.runtimeRawOn;
		if (!sw.runtimeInitialized)
		{
			InitializeSolarState(world, entity, sw, rawOn, dt);
			return;
		}

		const bool changed = AdvanceSolarSwitch(sw, rawOn, dt);
		if (changed)
		{
			// 日が当たって起動した / 陰って止まった。開始時の状態決めでは鳴らさない。
			EmitSolarStateSignals(world, entity, sw.runtimeOn);
			// 音・演出は ON / OFF のイベントの受信ノードが出す。
		}
		DriveRendererColor(world, entity, sw, dt);
		if (Debug::CpuScopeProfiler::IsEnabled()) RecordSolarProfile(entity, sw, changed, litRatio, hasResult, worldPosition.y);
	});
}

void ECS::sys_SolarCell::ExportToEditor(ECS::World& world)
{
	if (!ImGui::GetCurrentContext()) return;
	// 判定点は配置合わせ用。Play中の画面には出さない。
	if (ShouldRunGameSimulationSafe()) return;

	world.View<cmp_SolarCell, ECS::TransformComponent>(
		[&](ECS::Entity, cmp_SolarCell& sw, ECS::TransformComponent& transform)
		{
			DrawSampleGizmo(sw, transform);
		});
}

namespace HRGen_sys_SolarCell
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_SolarCell);

	static void ConfigureSwitchTargetNode(Debug::NodeGraph::NodeGraphNode& node, const char* title)
	{
		node.title = title;
		node.SetParam("targetName", std::string());
		node.cooldownSeconds = 0.0f;
	}

	static void DrawSwitchTargetInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		std::string targetName = context.node->GetParam<std::string>("targetName", std::string());
		ImGui::TextWrapped("cmp_SolarCellを持つ対象Entityを指定します。空欄ならこのノードのEntityです。");

		ImGui::PushID("SolarCell Entity");
		const std::string preview = targetName.empty() ? std::string("self / this") : targetName;
		if (ImGui::BeginCombo("ソーラーセルのEntity###Solar Cell Entity", preview.c_str()))
		{
			const bool selfSelected = targetName.empty() || targetName == "self" || targetName == "this";
			if (ImGui::Selectable("自分自身###self / this", selfSelected)) targetName.clear();
			if (context.world)
			{
				if (BaseScene* scene = CurrentSceneForWorld(*context.world))
				{
					for (auto& obj : scene->GetECSGameObjects())
					{
						if (!obj.IsValid()) continue;
						const std::string& objectName = obj.GetName();
						if (objectName.empty()) continue;
						const bool selected = targetName == objectName;
						if (ImGui::Selectable(objectName.c_str(), selected)) targetName = objectName;
					}
				}
			}
			ImGui::EndCombo();
		}
		ImGui::PopID();

		context.node->SetParam("targetName", targetName);
	}

	static cmp_SolarCell* ResolveSwitch(Debug::NodeGraph::FunctionContext& context, ECS::Entity& outEntity)
	{
		outEntity = {};
		if (!context.world || !context.node) return nullptr;
		const std::string targetName = context.node->GetParam<std::string>("targetName", std::string());
		outEntity = ResolveNamedEntity(*context.world, context.entity, targetName);
		if (!outEntity.IsValid() || !context.world->IsAlive(outEntity)) return nullptr;
		return context.world->Get<cmp_SolarCell>(outEntity);
	}

	static void ConfigureEnable(Debug::NodeGraph::NodeGraphNode& node) { ConfigureSwitchTargetNode(node, "Enable Solar Cell"); }
	static void ConfigureDisable(Debug::NodeGraph::NodeGraphNode& node) { ConfigureSwitchTargetNode(node, "Disable Solar Cell"); }
	static void ConfigureResetLatch(Debug::NodeGraph::NodeGraphNode& node) { ConfigureSwitchTargetNode(node, "Reset Solar Cell Latch"); }
	static void ConfigureRequireOn(Debug::NodeGraph::NodeGraphNode& node) { ConfigureSwitchTargetNode(node, "If Solar Cell On"); node.conditionInvert = false; }
	static void ConfigureRequireOff(Debug::NodeGraph::NodeGraphNode& node) { ConfigureSwitchTargetNode(node, "If Solar Cell Off"); node.conditionInvert = false; }

	static void ExecuteEnable(Debug::NodeGraph::FunctionContext& context)
	{
		ECS::Entity entity{};
		if (auto* sw = ResolveSwitch(context, entity)) sw->enabled = true;
	}

	static void ExecuteDisable(Debug::NodeGraph::FunctionContext& context)
	{
		ECS::Entity entity{};
		if (auto* sw = ResolveSwitch(context, entity)) sw->enabled = false;
	}

	static void ExecuteResetLatch(Debug::NodeGraph::FunctionContext& context)
	{
		ECS::Entity entity{};
		if (auto* sw = ResolveSwitch(context, entity))
		{
			sw->runtimeLatched = false;
			sw->runtimePendingSeconds = 0.0f;
		}
	}

	static void ExecuteRequire(Debug::NodeGraph::FunctionContext& context, bool requireOn)
	{
		ECS::Entity entity{};
		const auto* sw = ResolveSwitch(context, entity);
		bool pass = sw && sw->runtimeOn == requireOn;
		if (context.node && context.node->conditionInvert) pass = !pass;
		if (!pass)
		{
			context.continueExecution = false;
			context.nextOverrideId = -1;
		}
	}

	static void ExecuteRequireOn(Debug::NodeGraph::FunctionContext& context) { ExecuteRequire(context, true); }
	static void ExecuteRequireOff(Debug::NodeGraph::FunctionContext& context) { ExecuteRequire(context, false); }

	static void ConfigureDetectSunlight(Debug::NodeGraph::NodeGraphNode& node) { ConfigureSwitchTargetNode(node, "Set Solar Cell Detect Sunlight"); }
	static void ConfigureDetectShade(Debug::NodeGraph::NodeGraphNode& node) { ConfigureSwitchTargetNode(node, "Set Solar Cell Detect Shade"); }
	static void ConfigureToggleDetect(Debug::NodeGraph::NodeGraphNode& node) { ConfigureSwitchTargetNode(node, "Toggle Solar Cell Detect Mode"); }

	// 判定モードの切り替え。日当たりはそのままなので、ONの意味が反転し、遅延のあと状態が切り替わる。
	// 初期状態の保持中なら解除して、新しいモードの判定へすぐ従わせる。
	static void SetDetectShade(Debug::NodeGraph::FunctionContext& context, bool shade)
	{
		ECS::Entity entity{};
		if (auto* sw = ResolveSwitch(context, entity))
		{
			if (sw->invert == shade) return;
			sw->invert = shade;
			sw->runtimeHoldActive = false;
			sw->runtimePendingSeconds = 0.0f;
		}
	}

	static void ExecuteDetectSunlight(Debug::NodeGraph::FunctionContext& context) { SetDetectShade(context, false); }
	static void ExecuteDetectShade(Debug::NodeGraph::FunctionContext& context) { SetDetectShade(context, true); }
	static void ExecuteToggleDetect(Debug::NodeGraph::FunctionContext& context)
	{
		ECS::Entity entity{};
		if (auto* sw = ResolveSwitch(context, entity)) SetDetectShade(context, !sw->invert);
	}

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<sys_SolarCell>();
	}

	static void RegisterNodeFunctions(uint64_t ownerId)
	{
		auto& registry = Debug::NodeGraph::NodeGraphFunctionRegistry::Instance();
		registry.RegisterRaw("SolarCell.Enable", "Enable Solar Cell", "Solar Cell", "日向スイッチの判定を再開します。", 420, ownerId, &ConfigureEnable, &DrawSwitchTargetInspector, &ExecuteEnable, nullptr, std::string_view{});
		registry.RegisterRaw("SolarCell.Disable", "Disable Solar Cell", "Solar Cell", "日向スイッチの判定を止めます。状態はその場で保たれます。", 421, ownerId, &ConfigureDisable, &DrawSwitchTargetInspector, &ExecuteDisable, nullptr, std::string_view{});
		registry.RegisterRaw("SolarCell.ResetLatch", "Reset Solar Cell Latch", "Solar Cell", "Latch Onceで固定されたONを解除し、また日陰でOFFへ戻せるようにします。", 422, ownerId, &ConfigureResetLatch, &DrawSwitchTargetInspector, &ExecuteResetLatch, nullptr, std::string_view{});
		registry.RegisterRaw("SolarCell.RequireOn", "If Solar Cell On", "Solar Cell", "スイッチがONの時だけOUTへ通します。", 423, ownerId, &ConfigureRequireOn, &DrawSwitchTargetInspector, &ExecuteRequireOn, nullptr, std::string_view{});
		registry.RegisterRaw("SolarCell.RequireOff", "If Solar Cell Off", "Solar Cell", "スイッチがOFFの時だけOUTへ通します。", 424, ownerId, &ConfigureRequireOff, &DrawSwitchTargetInspector, &ExecuteRequireOff, nullptr, std::string_view{});
		registry.RegisterRaw("SolarCell.DetectSunlight", "Set Solar Cell Detect Sunlight", "Solar Cell", "判定モードを「日向でON」にします。", 425, ownerId, &ConfigureDetectSunlight, &DrawSwitchTargetInspector, &ExecuteDetectSunlight, nullptr, std::string_view{});
		registry.RegisterRaw("SolarCell.DetectShade", "Set Solar Cell Detect Shade", "Solar Cell", "判定モードを「日陰でON」にします。", 426, ownerId, &ConfigureDetectShade, &DrawSwitchTargetInspector, &ExecuteDetectShade, nullptr, std::string_view{});
		registry.RegisterRaw("SolarCell.ToggleDetectMode", "Toggle Solar Cell Detect Mode", "Solar Cell", "判定モードの日向 / 日陰を入れ替えます。", 427, ownerId, &ConfigureToggleDetect, &DrawSwitchTargetInspector, &ExecuteToggleDetect, nullptr, std::string_view{});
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

void Register_sys_SolarCell(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_SolarCell, 1006, &HRGen_sys_SolarCell::InstallFeature);
	}
	HRGen_sys_SolarCell::RegisterNodeFunctions(ownerId);
	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_SolarCell, &HRGen_sys_SolarCell::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_SolarCell::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_SolarCell::kTypeKey);
		host.Log(message.c_str());
	}
}
