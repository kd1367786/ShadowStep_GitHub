#include "Pch.h"
#include "sys_StageSelectDomeTransition.h"

#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include "Scr/Game/StageSelect/cmp_StageSelectCarousel.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Render/cmp_SpriteRenderer.h"
#include "Scr/Common/Render/cmp_StringRender.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Scene/SceneTransitionRuntimeState.h"
#include "Scr/Game/Stage/StageProgressContext.h"
#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"
#include "Framework/Platform/Win32PathUtils.h"

NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(
	StageSelectDomeExpandBegin,
	cmp_StageSelectDomeTransition,
	"StageSelectDome.ExpandBegin",
	"ドームの拡大が始まった",
	"Stage Select Dome",
	"Enterで決定してドームが広がり始めた瞬間に発火します。SEやカメラの寄りを接続できます。")

NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(
	StageSelectDomeCovered,
	cmp_StageSelectDomeTransition,
	"StageSelectDome.Covered",
	"ドームが画面を覆い切った",
	"Stage Select Dome",
	"ドームが画面いっぱいまで広がり、ロードへ進む直前に発火します。")

namespace
{
	// Select側からStageView側へ渡す、決定したステージの情報。
	// ステージセレクトのWorldはScene切り替えで破棄されるため、
	// ロード画面Worldからは参照できない。プロセス内の受け渡しだけに使う。
	struct PendingStageView
	{
		bool active = false;
		std::string title;
		std::string subtitle;
		std::string imagePath;
		// 絵を張り始めた時刻。ステージセレクトとロード画面で同じ時計から寄り具合を出し、切り替わりで絵が跳ねないようにする。
		bool takeoverStarted = false;
		std::chrono::steady_clock::time_point takeoverStart{};
		float zoomPerSecond = 0.035f;
		// ロード画面の差し色（ステージの宇宙の色。Data/StageSelect/StageSpaceThemes.json の accent）
		bool hasAccent = false;
		DirectX::XMFLOAT3 accent{ 0.45f, 0.78f, 1.0f };
	};

	PendingStageView g_pendingStageView;

	void DriveLoadingTexts(ECS::World& world, const cmp_StageSelectDomeTransition& dome, float alpha,
		const std::string& title, const std::string& subtitle, bool showLoadingLine, bool prewarm);
	bool LookupStageTheme(int worldIndex, int stageIndex, std::string& outName, DirectX::XMFLOAT3& outAccent);

	// 張った絵の動き（寄りと、はみ出した範囲の中でのゆっくりした横・縦移動）。
	struct TakeoverMotion
	{
		float zoom = 1.0f; // 1 = 画面にぴったり
		float panX = 0.0f; // はみ出し幅（片側）に対する割合（-1..1）
		float panY = 0.0f;
	};

	// 寄って→引いてを繰り返す（ロードが長くても最後で止まらない）。
	// 以前は 12 秒で寄り切ってそこで止まっていた。端で急に向きが変わらないよう、角を丸めた三角波にする。
	constexpr float kTakeoverZoomHalfCycleSeconds = 12.0f;

	TakeoverMotion GetTakeoverMotion()
	{
		TakeoverMotion m;
		if (!g_pendingStageView.takeoverStarted) return m;
		float seconds = std::chrono::duration<float>(std::chrono::steady_clock::now() - g_pendingStageView.takeoverStart).count();
		if (!std::isfinite(seconds)) seconds = 0.0f;
		seconds = (std::max)(seconds, 0.0f);

		// 0 → 1 → 0 → ...（t=0 で 0、半周期で 1）。δ が小さいほど角が鋭い。
		constexpr float kCorner = 0.10f;
		const float a = std::asin(1.0f - kCorner);
		const float c = std::cos(DirectX::XM_PI * seconds / kTakeoverZoomHalfCycleSeconds);
		const float u = std::clamp(0.5f - std::asin((1.0f - kCorner) * c) / (2.0f * a), 0.0f, 1.0f);
		m.zoom = 1.0f + g_pendingStageView.zoomPerSecond * kTakeoverZoomHalfCycleSeconds * u;
		// 位置は動かさない（中心のまま寄って戻るだけ）。
		return m;
	}

	// 寄った絵を、はみ出した範囲の中で動かす量（キャンバス座標）。baseWidth/baseHeight は寄る前の大きさ。
	DirectX::XMFLOAT2 TakeoverPanOffset(const TakeoverMotion& m, float baseWidth, float baseHeight)
	{
		const float overflowX = (std::max)(0.0f, m.zoom - 1.0f) * baseWidth * 0.5f;
		const float overflowY = (std::max)(0.0f, m.zoom - 1.0f) * baseHeight * 0.5f;
		return DirectX::XMFLOAT2(overflowX * m.panX, overflowY * m.panY);
	}

	std::shared_ptr<Texture> LoadTakeoverTexture(const std::string& path)
	{
		if (path.empty()) return nullptr;
		try { return AssetsDX12::Instance().LoadTexture(Win32PathUtils::Utf8ToFsPath(path)); }
		catch (...) { return nullptr; }
	}

	// ステージの宇宙の表（sys_StageSelectSpace と同じ JSON）から、名前と差し色を取る。ロード画面の副題と差し色に使う。
	bool LookupStageTheme(int worldIndex, int stageIndex, std::string& outName, DirectX::XMFLOAT3& outAccent)
	{
		try
		{
			std::ifstream in(Win32PathUtils::Utf8ToFsPath("Data/StageSelect/StageSpaceThemes.json"), std::ios::binary);
			if (!in) return false;
			const Json root = Json::parse(in, nullptr, false);
			if (!root.is_object() || !root.contains("worlds") || !root["worlds"].is_array()) return false;
			const auto& worlds = root["worlds"];
			if (worldIndex < 1 || worldIndex > static_cast<int>(worlds.size())) return false;
			const auto& stages = worlds[static_cast<size_t>(worldIndex - 1)].value("stages", Json::array());
			if (stageIndex < 0 || stageIndex >= static_cast<int>(stages.size())) return false;
			const auto& t = stages[static_cast<size_t>(stageIndex)];
			outName = t.value("name", std::string());
			if (t.contains("accent") && t["accent"].is_array() && t["accent"].size() >= 3)
			{
				outAccent = { t["accent"][0].get<float>(), t["accent"][1].get<float>(), t["accent"][2].get<float>() };
			}
			return true;
		}
		catch (...)
		{
			return false;
		}
	}

	float Clamp01(float v)
	{
		if (!std::isfinite(v)) return 0.0f;
		return std::clamp(v, 0.0f, 1.0f);
	}

	float SmoothStep01(float t)
	{
		t = Clamp01(t);
		return t * t * (3.0f - 2.0f * t);
	}

	float ApplyEase(float t, int mode)
	{
		t = Clamp01(t);
		switch (std::clamp(mode, 0, 3))
		{
		case static_cast<int>(cmp_StageSelectDomeTransition::Ease::SmoothStep):
			return SmoothStep01(t);
		case static_cast<int>(cmp_StageSelectDomeTransition::Ease::Sine):
			return 0.5f - 0.5f * std::cos(t * 3.14159265358979323846f);
		case static_cast<int>(cmp_StageSelectDomeTransition::Ease::ExpoIn):
			// 最初はゆっくり、最後に一気に迫る。
			return (t <= 0.0f) ? 0.0f : std::pow(2.0f, 10.0f * (t - 1.0f)) * t;
		case static_cast<int>(cmp_StageSelectDomeTransition::Ease::Linear):
		default:
			return t;
		}
	}

	ImU32 ToImColor(const DirectX::XMFLOAT4& color, float alphaMul)
	{
		const int r = static_cast<int>(Clamp01(color.x) * 255.0f + 0.5f);
		const int g = static_cast<int>(Clamp01(color.y) * 255.0f + 0.5f);
		const int b = static_cast<int>(Clamp01(color.z) * 255.0f + 0.5f);
		const int a = static_cast<int>(Clamp01(color.w * alphaMul) * 255.0f + 0.5f);
		return IM_COL32(r, g, b, a);
	}

	struct OverlayRect
	{
		ImVec2 min{};
		ImVec2 max{};
		float width = 0.0f;
		float height = 0.0f;
		bool valid = false;
		ImDrawList* drawList = nullptr;
	};

	// cmp_IrisDirectionと同じ描き先。Game画面があればその矩形へ、無ければメインビューポートへ重ねる。
	OverlayRect ResolveOverlayRect()
	{
		OverlayRect out{};
		if (!ImGui::GetCurrentContext()) return out;

		const EditorRuntimeState::GameViewport game = EditorRuntimeState::GetGameViewport();
		if (EditorRuntimeState::HasCurrentFrameDrawTarget(game))
		{
			const auto& vp = game;
			out.min = ImVec2(vp.x, vp.y);
			out.max = ImVec2(vp.x + vp.width, vp.y + vp.height);
			out.width = vp.width;
			out.height = vp.height;
			out.valid = vp.valid && vp.width > 1.0f && vp.height > 1.0f;
			out.drawList = vp.drawList;
			if (out.valid && out.drawList) return out;
		}

		ImGuiViewport* viewport = ImGui::GetMainViewport();
		if (!viewport) return out;
		out.min = viewport->Pos;
		out.max = ImVec2(viewport->Pos.x + viewport->Size.x, viewport->Pos.y + viewport->Size.y);
		out.width = viewport->Size.x;
		out.height = viewport->Size.y;
		out.valid = out.width > 1.0f && out.height > 1.0f;
		out.drawList = ImGui::GetForegroundDrawList(viewport);
		return out;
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

	ECS::Entity FindEntityByName(ECS::World& world, const std::string& name)
	{
		if (name.empty()) return {};
		BaseScene* scene = CurrentSceneForWorld(world);
		if (!scene) return {};
		for (auto& obj : scene->GetECSGameObjects())
		{
			if (!obj.IsValid()) continue;
			const ECS::Entity entity = obj.Handle();
			if (!world.IsAlive(entity)) continue;
			if (obj.GetName() == name) return entity;
		}
		return {};
	}

	void MarkTransformDirty(ECS::TransformComponent& tr)
	{
		tr.transform.matrixMode = false;
		tr.transform.MarkDirty();
		tr.dirty = true;
	}

	void CollectSubtree(ECS::World& world, ECS::Entity root, std::vector<ECS::Entity>& members)
	{
		members.clear();
		if (!root.IsValid() || !world.IsAlive(root)) return;
		members.push_back(root);

		bool added = true;
		while (added)
		{
			added = false;
			world.View<ECS::TransformComponent>([&](ECS::Entity entity, ECS::TransformComponent& tr)
			{
				if (!tr.hasParent) return;
				if (std::find(members.begin(), members.end(), entity) != members.end()) return;
				if (std::find(members.begin(), members.end(), tr.parent) == members.end()) return;
				members.push_back(entity);
				added = true;
			});
		}
	}

	void HideRenderersInSubtree(ECS::World& world, ECS::Entity root)
	{
		std::vector<ECS::Entity> members;
		CollectSubtree(world, root, members);
		for (const ECS::Entity entity : members)
		{
			if (auto* sprite = world.Get<ECS::cmp_SpriteRenderer>(entity)) sprite->enabled = false;
			if (auto* text = world.Get<ECS::cmp_StringRender>(entity)) text->enabled = false;
		}
	}

	// 決定した瞬間に、ステージ名バーと錠前まわりを消す。
	// cmp_StringRenderはExportToEditorで最前面へ描かれるため、
	// 覆いを出しても文字だけが上に残ってしまう。
	void HideCarouselUi(ECS::World& world, const cmp_StageSelectCarousel& carousel)
	{
		for (int i = 0; i < cmp_StageSelectCarousel::kMaxEntries; ++i)
		{
			const std::string& name = carousel.nameEntityNames[static_cast<size_t>(i)];
			if (name.empty()) continue;
			const ECS::Entity entity = FindEntityByName(world, name);
			if (!entity.IsValid() || !world.IsAlive(entity)) continue;
			if (auto* text = world.Get<ECS::cmp_StringRender>(entity)) text->enabled = false;
			if (auto* sprite = world.Get<ECS::cmp_SpriteRenderer>(entity)) sprite->enabled = false;
		}

		if (!carousel.lockUiEntityName.empty())
		{
			const ECS::Entity lockRoot = FindEntityByName(world, carousel.lockUiEntityName);
			if (lockRoot.IsValid() && world.IsAlive(lockRoot))
			{
				HideRenderersInSubtree(world, lockRoot);
			}
		}
	}

	struct CameraBasis
	{
		Math::Vector3 position{};
		Math::Vector3 forward = Math::Vector3::Forward;
		Math::Vector3 up = Math::Vector3::Up;
		float tanHalfX = 0.577f;
		float tanHalfY = 0.577f;
		float nearClip = 0.1f;
		bool valid = false;
	};

	CameraBasis ResolveCameraBasis()
	{
		CameraBasis out{};
		const Camera* camera = Camera::GetActiveCamera();
		if (!camera) return out;

		const Math::Matrix& cam = camera->GetCameraMatrix();
		out.position = Math::Vector3(cam._41, cam._42, cam._43);
		out.up = Math::Vector3(cam._21, cam._22, cam._23);
		out.forward = Math::Vector3(cam._31, cam._32, cam._33);
		if (out.up.LengthSquared() < 1e-6f) out.up = Math::Vector3::Up;
		if (out.forward.LengthSquared() < 1e-6f) out.forward = Math::Vector3::Forward;
		out.up.Normalize();
		out.forward.Normalize();

		const Math::Matrix& proj = camera->GetProjMatrix();
		const float p11 = std::fabs(proj._11);
		const float p22 = std::fabs(proj._22);
		const float p33 = std::fabs(proj._33);
		out.tanHalfY = (p22 > 1e-6f) ? (1.0f / p22) : 0.577f;
		out.tanHalfX = (p11 > 1e-6f) ? (1.0f / p11) : (out.tanHalfY * 1.7778f);
		out.nearClip = (p33 > 1e-6f) ? std::fabs(proj._43 / proj._33) : 0.1f;
		if (!std::isfinite(out.nearClip) || out.nearClip <= 0.0f) out.nearClip = 0.1f;

		out.valid =
			std::isfinite(out.position.x) && std::isfinite(out.position.y) && std::isfinite(out.position.z) &&
			std::isfinite(out.tanHalfX) && std::isfinite(out.tanHalfY);
		return out;
	}

	struct CoverFit
	{
		float radius = 1.0f;
		float distance = 2.0f;
	};

	// 画面を覆い切る球の半径と、カメラからその中心までの距離を出す。
	//
	// 視錐台の隅への角度をθとすると、カメラから距離dの位置にある半径Rの球は
	// R >= d*sinθ で画面全体を覆う。同時に球の手前側 (d - R) がニアクリップより
	// 奥に無いと、覆い切る直前に手前が切り取られて画面が抜ける。
	// 2つを満たす d と R を、ニアクリップから逆算して決める。
	CoverFit ResolveCoverFit(const cmp_StageSelectDomeTransition& dome, const CameraBasis& basis)
	{
		CoverFit out{};
		if (!dome.autoFitCoverage || !basis.valid)
		{
			out.radius = dome.manualCoverRadius;
			out.distance = dome.manualCoverDistance;
			return out;
		}

		const float cornerTan = std::sqrt(basis.tanHalfX * basis.tanHalfX + basis.tanHalfY * basis.tanHalfY);
		const float sinTheta = cornerTan / std::sqrt(1.0f + cornerTan * cornerTan);
		const float k = std::clamp(sinTheta * dome.coverageSafety, 0.05f, 0.90f);

		out.distance = (basis.nearClip * dome.nearMargin) / (1.0f - k);
		out.radius = out.distance * k;
		if (!std::isfinite(out.distance) || out.distance <= 0.0f) out.distance = dome.manualCoverDistance;
		if (!std::isfinite(out.radius) || out.radius <= 0.0f) out.radius = dome.manualCoverRadius;
		return out;
	}

	// ドームモデルのローカル半径。スケール1の時の見かけの大きさを決める。
	float ResolveDomeModelRadius(ECS::World& world, ECS::Entity domeEntity, const cmp_StageSelectDomeTransition& dome)
	{
		if (dome.domeModelRadius > 0.0001f) return dome.domeModelRadius;

		if (const auto* renderer = world.Get<ECS::cmp_ModelRenderer>(domeEntity))
		{
			if (const ModelData* data = renderer->GetModelDataRaw())
			{
				if (data->HasBounds())
				{
					const float radius = data->GetBoundsRadius();
					if (std::isfinite(radius) && radius > 0.0001f) return radius;
				}
			}
		}
		return 1.0f;
	}

	bool ResolveSceneKey(const std::string& key, SceneId& out)
	{
		// World は全て scn_StageSelect + World JSON で動く。旧 scn_StageSelect2 / 3 も読み替える。
		const std::string normalized = StageProgress::NormalizeSceneKey(key);
		return !normalized.empty() && SceneFactory::Instance().TryFindIdByKey(normalized, out);
	}

	cmp_StageSelectCarousel* ResolveCarousel(ECS::World& world, ECS::Entity self, const cmp_StageSelectDomeTransition& dome)
	{
		if (!dome.carouselEntityName.empty())
		{
			const ECS::Entity entity = FindEntityByName(world, dome.carouselEntityName);
			if (entity.IsValid() && world.IsAlive(entity)) return world.Get<cmp_StageSelectCarousel>(entity);
			return nullptr;
		}
		return world.Get<cmp_StageSelectCarousel>(self);
	}

	// 決定したステージの遷移をSceneManagerへ要求する。
	// ここではまだ画面は切り替わらない。FadeOutをこちらの合図待ちにしておき、
	// ドームが覆い切ってから SignalTransitionFadeOutAdvance() でロードへ進める。
	// CPU側の先読みは要求した瞬間から並行して走るので、拡大の間にロードが進む。
	bool RequestStageTransition(const cmp_StageSelectDomeTransition& dome, int index)
	{
		if (index < 0 || index >= cmp_StageSelectDomeTransition::kMaxEntries) return false;
		const auto& destination = dome.destinations[static_cast<size_t>(index)];
		if (!destination.enabled) return false;

		SceneId target{};
		if (!ResolveSceneKey(destination.sceneKey, target)) return false;

		SceneTransitionDesc desc{};
		desc.type = SceneTransitionType::Cut;
		// 標準の黒フェードは出さない。覆いはドーム本体とcoverColorで作る。
		desc.drawStandardFadeOverlay = false;
		desc.showLoadingBar = false;
		desc.loadingText.clear();

		desc.fadeOutSeconds = dome.expandSeconds + dome.coverHoldSeconds;
		desc.minLoadingSeconds = dome.stageViewMinSeconds;
		desc.fadeInSeconds = dome.stageViewOutSeconds;
		desc.asyncCpuLoad = dome.asyncCpuLoad;
		desc.pauseSimulation = true;

		// ロード中に見せるステージビュー画面。FadeInまで残して、抜ける演出もこのWorldで作る。
		desc.loadingSceneJsonPath = dome.stageViewSceneJsonPath;
		desc.transitionSceneDraw3D = true;
		desc.transitionSceneDraw2D = true;
		desc.keepLoadingSceneThroughFadeIn = true;

		// 拡大中はステージセレクトを背面に見せ続けたいので、独立ステージにはしない。
		desc.isolateTransitionScene = false;

		// 覆い切るまではロードへ進ませない。抜ける演出が終わるまでロード画面Worldを保持する。
		desc.waitForFadeOutSignal = true;
		desc.waitForLoadingSignal = false;
		desc.waitForFinishSignal = true;

		// 自動計測用: PROJECT1_BENCH_STAGESELECT_TARGET（例: Data/Stage/scn_Stage3-5.json）があれば、
		// 選んだステージの代わりにそこへ、同じドーム演出の遷移で入る。
		std::string jsonPath = destination.sceneJsonPath;
		{
			char benchTarget[260]{};
			const DWORD n = GetEnvironmentVariableA("PROJECT1_BENCH_STAGESELECT_TARGET", benchTarget, static_cast<DWORD>(sizeof(benchTarget)));
			if (n > 0 && n < sizeof(benchTarget)) jsonPath = benchTarget;
		}
		if (jsonPath.empty())
		{
			SceneManager::Instance().RequestChangeScene(target, desc);
		}
		else
		{
			SceneManager::Instance().RequestChangeSceneWithJson(target, jsonPath, desc);
		}
		return true;
	}

	void BeginExpand(
		ECS::World& world,
		ECS::Entity entity,
		cmp_StageSelectDomeTransition& dome,
		cmp_StageSelectCarousel& carousel,
		int index)
	{
		if (!RequestStageTransition(dome, index))
		{
			dome.runtimeStatus = "行き先が未設定です";
			return;
		}

		dome.runtimeStep = static_cast<int>(cmp_StageSelectDomeTransition::Step::Expand);
		dome.runtimeEntryIndex = index;
		dome.runtimeTime = 0.0f;
		dome.runtimeProgress = 0.0f;
		dome.runtimeCoverAlpha = 0.0f;
		dome.runtimeStatus = "ドーム拡大中";

		// 構図の再計算と入力をここで止め、ドームのTransformの主導権を受け取る。
		carousel.inputEnabled = false;
		carousel.runtimeLayoutSuspended = true;
		HideCarouselUi(world, carousel);

		const auto& destination = dome.destinations[static_cast<size_t>(index)];
		g_pendingStageView.active = true;
		g_pendingStageView.title = destination.viewTitle.empty()
			? carousel.entryLabels[static_cast<size_t>(index)]
			: destination.viewTitle;
		// ロード画面には副題（「静かな夜」など）を出さない。ステージ名だけにする。
		g_pendingStageView.subtitle.clear();
		g_pendingStageView.hasAccent = false;
		{
			std::string themeName;
			DirectX::XMFLOAT3 accent = dome.stageViewAccentColor.x >= 0.0f
				? DirectX::XMFLOAT3(dome.stageViewAccentColor.x, dome.stageViewAccentColor.y, dome.stageViewAccentColor.z)
				: DirectX::XMFLOAT3(0.45f, 0.78f, 1.0f);
			if (LookupStageTheme((std::max)(carousel.runtimeWorldIndex, 1), index, themeName, accent))
			{
				g_pendingStageView.accent = accent;
				g_pendingStageView.hasAccent = true;
			}
		}
		g_pendingStageView.imagePath = destination.viewImagePath;
		// 行き先に絵が無い時は、水晶（ドーム）に貼ってあるステージの絵を使う。
		if (g_pendingStageView.imagePath.empty())
		{
			const std::string& domeName = carousel.domeEntityNames[static_cast<size_t>(index)];
			const ECS::Entity domeEntity = FindEntityByName(world, domeName);
			if (const auto* renderer = (domeEntity.IsValid() && world.IsAlive(domeEntity)) ? world.Get<ECS::cmp_ModelRenderer>(domeEntity) : nullptr)
			{
				for (const auto& ov : renderer->m_partOverrides)
				{
					if (ov.baseColorTexturePath.find("Stageview") == std::string::npos) continue;
					g_pendingStageView.imagePath = ov.baseColorTexturePath;
					break;
				}
				if (g_pendingStageView.imagePath.empty() && !renderer->m_partOverrides.empty())
				{
					g_pendingStageView.imagePath = renderer->m_partOverrides[0].baseColorTexturePath;
				}
			}
		}
		g_pendingStageView.takeoverStarted = false;
		g_pendingStageView.zoomPerSecond = dome.imageZoomPerSecond;
		// ここで読んでおく（GPUへ上げ終えておく）。ロード画面は同じ絵をキャッシュから受け取るので、最初のフレームから出せる。
		LoadTakeoverTexture(g_pendingStageView.imagePath);

		NODEGRAPH_SIGNAL(world, entity, StageSelectDomeExpandBegin);
	}

	// ドームを、カメラの正面で画面を覆い切る位置と大きさへ動かす。
	// 開始姿勢は最初のフレームで1度だけ控え、そこから覆い位置へEaseで補間する。
	void DriveDome(
		ECS::World& world,
		cmp_StageSelectDomeTransition& dome,
		const cmp_StageSelectCarousel& carousel,
		float easedT,
		float dt)
	{
		const int index = dome.runtimeEntryIndex;
		if (index < 0 || index >= cmp_StageSelectCarousel::kMaxEntries) return;

		const std::string& domeName = carousel.domeEntityNames[static_cast<size_t>(index)];
		if (domeName.empty()) return;

		const ECS::Entity domeEntity = FindEntityByName(world, domeName);
		if (!domeEntity.IsValid() || !world.IsAlive(domeEntity)) return;

		auto* transform = world.Get<ECS::TransformComponent>(domeEntity);
		if (!transform) return;

		const CameraBasis basis = ResolveCameraBasis();
		if (!basis.valid) return;

		const CoverFit fit = ResolveCoverFit(dome, basis);
		const float modelRadius = ResolveDomeModelRadius(world, domeEntity, dome);

		if (!dome.runtimeStartCaptured)
		{
			const Math::Vector3& p = transform->transform.position;
			const Math::Vector3& s = transform->transform.scale;
			dome.runtimeStartPosition = { p.x, p.y, p.z };
			dome.runtimeStartScale = { s.x, s.y, s.z };
			dome.runtimeStartCaptured = true;
		}

		const Math::Vector3 startPosition(
			dome.runtimeStartPosition.x, dome.runtimeStartPosition.y, dome.runtimeStartPosition.z);
		const Math::Vector3 startScale(
			dome.runtimeStartScale.x, dome.runtimeStartScale.y, dome.runtimeStartScale.z);
		const float startMaxScale = (std::max)({ std::fabs(startScale.x), std::fabs(startScale.y), std::fabs(startScale.z) });
		if (!(startMaxScale > 0.0001f)) return;

		// 覆い切った時の最大軸スケール。他の軸はドームの比率をそのまま保つ。
		const float targetMaxScale = fit.radius / (std::max)(modelRadius, 0.0001f);
		const float scaleRatio = targetMaxScale / startMaxScale;
		const Math::Vector3 targetScale(
			startScale.x * scaleRatio,
			startScale.y * scaleRatio,
			startScale.z * scaleRatio);

		// 覆いの中心はカメラの正面。半球ドームは原点が底なので、そのぶん下げた位置を狙う。
		const Math::Vector3 coverCenter = basis.position + basis.forward * fit.distance;
		const Math::Vector3 targetPosition = coverCenter - basis.up * (fit.radius * dome.domeAimHeightRatio);

		const float step = Clamp01(easedT);
		// 迫る前に、一度ふわっとふくらむ（決定の手応え）。
		const float rawT = Clamp01(dome.runtimeTime / (std::max)(dome.expandSeconds, 0.0001f));
		const float pulse = (dome.runtimeStep == static_cast<int>(cmp_StageSelectDomeTransition::Step::Expand))
			? 1.0f + 0.10f * std::sin(3.14159265f * Clamp01(rawT / 0.22f))
			: 1.0f;
		transform->transform.position = Math::Vector3(
			startPosition.x + (targetPosition.x - startPosition.x) * step,
			startPosition.y + (targetPosition.y - startPosition.y) * step,
			startPosition.z + (targetPosition.z - startPosition.z) * step);
		transform->transform.scale = Math::Vector3(
			(startScale.x + (targetScale.x - startScale.x) * step) * pulse,
			(startScale.y + (targetScale.y - startScale.y) * step) * pulse,
			(startScale.z + (targetScale.z - startScale.z) * step) * pulse);

		if (std::fabs(dome.expandSpinDegrees) > 0.0001f && dt > 0.0f)
		{
			const float radiansPerSecond =
				DirectX::XMConvertToRadians(dome.expandSpinDegrees) / (std::max)(dome.expandSeconds, 0.0001f);
			transform->transform.rotation.y += radiansPerSecond * dt;
		}

		MarkTransformDirty(*transform);
	}

	void UpdateSelectMode(ECS::World& world, ECS::Entity entity, cmp_StageSelectDomeTransition& dome, float dt)
	{
		cmp_StageSelectCarousel* carousel = ResolveCarousel(world, entity, dome);
		if (!carousel) return;

		using Step = cmp_StageSelectDomeTransition::Step;

		if (dome.runtimeStep == static_cast<int>(Step::Idle))
		{
			// 選んでいるステージの名前を、見えないまま用意しておく（決定した後のロード中は字体のアトラスを作れないため）。
			{
				const int sel = std::clamp(carousel->runtimeSelectedIndex, 0, cmp_StageSelectDomeTransition::kMaxEntries - 1);
				const auto& d = dome.destinations[static_cast<size_t>(sel)];
				static int s_themeWorld = -1, s_themeStage = -1;
				static std::string s_themeName;
				static DirectX::XMFLOAT3 s_themeAccent{};
				const int worldIndex = (std::max)(carousel->runtimeWorldIndex, 1);
				if (worldIndex != s_themeWorld || sel != s_themeStage)
				{
					s_themeWorld = worldIndex;
					s_themeStage = sel;
					s_themeName.clear();
					LookupStageTheme(worldIndex, sel, s_themeName, s_themeAccent);
				}
				const std::string title = d.viewTitle.empty() ? carousel->entryLabels[static_cast<size_t>(sel)] : d.viewTitle;
				const std::string subtitle = d.viewSubtitle.empty() ? s_themeName : d.viewSubtitle;
				DriveLoadingTexts(world, dome, 0.0f, title, subtitle, false, true);
			}
			if (!carousel->runtimeConfirmPending) return;
			const int index = carousel->runtimeConfirmIndex;
			carousel->runtimeConfirmPending = false;
			carousel->runtimeConfirmIndex = -1;

			// 他の遷移が走っている最中に重ねて要求しない。
			if (SceneManager::Instance().IsSwitching()) return;
			BeginExpand(world, entity, dome, *carousel, index);
			return;
		}

		// 決定後に来た入力ラッチは捨てる。
		carousel->runtimeConfirmPending = false;
		// 張った絵の上に、ステージ名と副題を出す（ロード画面へそのまま続く）。
		DriveLoadingTexts(world, dome, SmoothStep01((dome.runtimeTakeoverAlpha - 0.5f) / 0.5f), g_pendingStageView.title, g_pendingStageView.subtitle, false, true);

		if (dome.runtimeStep == static_cast<int>(Step::Expand))
		{
			dome.runtimeTime += dt;
			const float t = Clamp01(dome.runtimeTime / (std::max)(dome.expandSeconds, 0.0001f));
			dome.runtimeProgress = ApplyEase(t, dome.expandEase);
			DriveDome(world, dome, *carousel, dome.runtimeProgress, dt);

			if (dome.drawCoverOverlay)
			{
				const float start = std::clamp(dome.coverOverlayStart, 0.0f, 0.999f);
				dome.runtimeCoverAlpha = SmoothStep01((t - start) / (std::max)(1.0f - start, 0.0001f));
			}
			// 水晶が画面を覆い始めたら、その絵を画面いっぱいに張る。最後の一瞬に白い光。
			const float takeoverStart = dome.imageTakeoverStart;
			dome.runtimeTakeoverAlpha = SmoothStep01((t - takeoverStart) / (std::max)(1.0f - takeoverStart, 0.0001f));
			if (dome.runtimeTakeoverAlpha > 0.0f && !g_pendingStageView.takeoverStarted)
			{
				g_pendingStageView.takeoverStarted = true;
				g_pendingStageView.takeoverStart = std::chrono::steady_clock::now();
			}
			dome.runtimeFlash = dome.takeoverFlashStrength * SmoothStep01((t - 0.88f) / 0.12f);

			if (t >= 1.0f)
			{
				dome.runtimeStep = static_cast<int>(Step::Hold);
				dome.runtimeTime = 0.0f;
				dome.runtimeStatus = "覆い切り";
				NODEGRAPH_SIGNAL(world, entity, StageSelectDomeCovered);
			}
			return;
		}

		if (dome.runtimeStep == static_cast<int>(Step::Hold))
		{
			dome.runtimeTime += dt;
			dome.runtimeProgress = 1.0f;
			if (dome.drawCoverOverlay) dome.runtimeCoverAlpha = 1.0f;
			dome.runtimeTakeoverAlpha = 1.0f;
			dome.runtimeFlash = dome.takeoverFlashStrength * (1.0f - SmoothStep01(dome.runtimeTime / 0.30f));
			DriveDome(world, dome, *carousel, 1.0f, dt);

			if (dome.runtimeTime >= dome.coverHoldSeconds)
			{
				dome.runtimeStep = static_cast<int>(Step::HandedOff);
				dome.runtimeStatus = "ロードへ";
				SceneManager::Instance().SignalTransitionFadeOutAdvance();
			}
			return;
		}

		// HandedOff。ここから先はロード画面World側の担当。
		// Scene切り替えまでの数フレームは絵を張ったままにして、背面が覗かないようにする。
		dome.runtimeProgress = 1.0f;
		dome.runtimeTakeoverAlpha = 1.0f;
		dome.runtimeFlash = 0.0f;
		if (dome.drawCoverOverlay) dome.runtimeCoverAlpha = 1.0f;
		DriveDome(world, dome, *carousel, 1.0f, dt);
	}

	// 決定したステージの絵を、同じEntityのcmp_SpriteRendererへ画面いっぱいに敷く。
	// ドームに貼ってあったテクスチャをそのまま指定しておくと、
	// 覆い切った画がロード画面へ途切れずに続く。
	void DriveStageViewSprite(
		ECS::World& world,
		ECS::Entity entity,
		cmp_StageSelectDomeTransition& dome,
		float backAlpha)
	{
		dome.runtimeImageActive = false;

		auto* sprite = world.Get<ECS::cmp_SpriteRenderer>(entity);
		if (!sprite) return;

		if (!dome.driveStageViewImage || g_pendingStageView.imagePath.empty())
		{
			sprite->enabled = false;
			return;
		}

		if (!sprite->texture || sprite->texturePath != g_pendingStageView.imagePath)
		{
			if (!sprite->LoadTextureFromPath(g_pendingStageView.imagePath))
			{
				sprite->enabled = false;
				return;
			}
		}

		const float screenWidth = Sprite2DCanvas::Width();
		const float screenHeight = Sprite2DCanvas::Height();
		if (!(screenWidth > 1.0f) || !(screenHeight > 1.0f))
		{
			sprite->enabled = false;
			return;
		}

		// 画面を埋める側に合わせて拡大する。余った側ははみ出すので、絵の縦横比は崩れない。
		float width = screenWidth;
		float height = screenHeight;
		uint32_t texWidth = 0;
		uint32_t texHeight = 0;
		sprite->texture->GetSize(texWidth, texHeight);
		if (texWidth > 0 && texHeight > 0)
		{
			const float scale = (std::max)(
				screenWidth / static_cast<float>(texWidth),
				screenHeight / static_cast<float>(texHeight));
			width = static_cast<float>(texWidth) * scale;
			height = static_cast<float>(texHeight) * scale;
		}
		// ステージセレクトで張った時と同じ時計で動き続ける（切り替わりで絵が跳ねない）。
		const TakeoverMotion motion = GetTakeoverMotion();
		const DirectX::XMFLOAT2 pan = TakeoverPanOffset(motion, width, height);
		width *= motion.zoom;
		height *= motion.zoom;

		sprite->enabled = true;
		sprite->SetRect(pan.x, pan.y, width, height);
		sprite->color.w = Clamp01(backAlpha);
		dome.runtimeImageActive = sprite->color.w > 0.002f;
	}

	void UpdateStageViewMode(ECS::World& world, ECS::Entity entity, cmp_StageSelectDomeTransition& dome, float dt)
	{
		const SceneTransitionRuntimeSnapshot transition = SceneTransitionRuntimeState::Get();
		if (!transition.active)
		{
			dome.runtimeViewAlpha = 0.0f;
			dome.runtimeViewFinished = false;
			dome.runtimeImageActive = false;
			if (auto* sprite = world.Get<ECS::cmp_SpriteRenderer>(entity)) sprite->enabled = false;
			return;
		}

		switch (transition.phase)
		{
		case SceneTransitionRuntimePhase::Loading:
		case SceneTransitionRuntimePhase::Switching:
		{
			const float inSeconds = (std::max)(dome.stageViewInSeconds, 0.0001f);
			// ステージセレクトで絵と文字を出し切ってから来た時は、そのまま続けて見せる（いったん消えて出直さない）。
			if (g_pendingStageView.takeoverStarted) dome.runtimeViewAlpha = 1.0f;
			dome.runtimeViewAlpha = Clamp01(dome.runtimeViewAlpha + dt / inSeconds);
			dome.runtimeViewFinished = false;
			break;
		}
		case SceneTransitionRuntimePhase::FadeIn:
		{
			// 新しいステージの準備（地形・草の配置など。初回起動はキャッシュ作りで十数秒かかる）が
			// 終わるまでは、ロード画面を出したまま待つ。以前は FadeIn に入った瞬間から薄れ始め、
			// 準備の途中の何も無い画面や、草の無いステージが見えていた。
			if (transition.fadeInHolding)
			{
				dome.runtimeViewAlpha = 1.0f;
				dome.runtimeViewFinished = false;
				break;
			}
			const float outSeconds = (std::max)(dome.stageViewOutSeconds, 0.0001f);
			dome.runtimeViewAlpha = Clamp01(dome.runtimeViewAlpha - dt / outSeconds);
			if (dome.runtimeViewAlpha <= 0.0f && !dome.runtimeViewFinished)
			{
				dome.runtimeViewFinished = true;
				// ここでロード画面Worldの破棄を許可する。これより前に返すと、
				// 抜ける演出の途中で画面が消える。
				SceneManager::Instance().SignalTransitionFinish();
				g_pendingStageView.active = false;
			}
			break;
		}
		default:
			break;
		}

		// ロード中は敷いた絵をそのまま出し、抜ける時だけ本編と一緒に薄れさせる。
		const float backAlpha = (transition.phase == SceneTransitionRuntimePhase::FadeIn)
			? dome.runtimeViewAlpha
			: 1.0f;
		DriveStageViewSprite(world, entity, dome, backAlpha);
		DriveLoadingTexts(world, dome, dome.runtimeViewAlpha, g_pendingStageView.title, g_pendingStageView.subtitle, true, false);
	}

	void DrawCoverOverlay(const cmp_StageSelectDomeTransition& dome)
	{
		if (!dome.drawCoverOverlay) return;
		if (dome.runtimeCoverAlpha <= 0.002f) return;

		const OverlayRect rect = ResolveOverlayRect();
		if (!rect.valid || !rect.drawList) return;

		rect.drawList->AddRectFilled(rect.min, rect.max, ToImColor(dome.coverColor, dome.runtimeCoverAlpha));
	}

	// ---- ロード画面の文字（ステージ名・副題・NOW LOADING）----
	// ImGui ではなく、ゲームの字体の cmp_StringRender で描く（ImGui は全部の絵より手前に出て、字体もゲームと揃わない）。
	struct LoadingTexts
	{
		ECS::World* world = nullptr;
		ECS::Entity title{};
		ECS::Entity subtitle{};
		ECS::Entity loading{};
	};
	LoadingTexts g_loadingTexts;

	ECS::cmp_StringRender* EnsureLoadingText(ECS::World& world, ECS::Entity& slot)
	{
		ECS::cmp_StringRender* sr = (slot.IsValid() && world.IsAlive(slot)) ? world.Get<ECS::cmp_StringRender>(slot) : nullptr;
		if (sr) return sr;
		slot = world.Create();
		sr = world.Emplace<ECS::cmp_StringRender>(slot);
		if (!sr)
		{
			world.Destroy(slot);
			slot = {};
			return nullptr;
		}
		sr->useFixedScreenPosition = true;
		sr->highQualityLargeText = true;
		sr->fontBakeScale = 1.5f;
		sr->maxFontBakeSize = 256.0f;
		sr->layer = 900;
		return sr;
	}

	float LoadingUiScale()
	{
		return (std::min)(Sprite2DCanvas::Width() / 1920.0f, Sprite2DCanvas::Height() / 1080.0f);
	}

	DirectX::XMFLOAT3 LoadingAccent(const cmp_StageSelectDomeTransition& dome)
	{
		return g_pendingStageView.hasAccent
			? g_pendingStageView.accent
			: DirectX::XMFLOAT3(dome.stageViewAccentColor.x, dome.stageViewAccentColor.y, dome.stageViewAccentColor.z);
	}

	// 文字の配置は 1920x1080 の仮想画面（中心が原点）で決めて、実際の画面へ拡縮する。
	// prewarm: 見えないまま有効にしておく。文字の形（字体のアトラス）を先に作らせるため。
	// ロード中はシーンの読み込みでアトラスを作り直せないので、決定する前から同じ文字・同じ大きさで用意しておく。
	void SetLoadingText(ECS::cmp_StringRender* sr, const std::string& text, const char* font, float x, float y, float size,
		float pivotX, const DirectX::XMFLOAT3& color, float alpha, bool shadow, bool prewarm)
	{
		if (!sr) return;
		const float k = LoadingUiScale();
		if (sr->text != text) sr->text = text;
		if (sr->fontPath != font) sr->fontPath = font;
		sr->enabled = (alpha > 0.002f || prewarm) && !text.empty();
		sr->fixedScreenPosition = { x * k, y * k };
		sr->pivot = { pivotX, 0.5f };
		sr->fontSize = (std::max)(size * k, 1.0f);
		sr->color = { color.x, color.y, color.z, 1.0f };
		sr->displayAlpha = (alpha > 0.002f) ? Clamp01(alpha) : (prewarm ? 0.00005f : 0.0f);
		sr->wrapWidth = 0.0f;
		sr->shadow = shadow;
		sr->shadowOffset = { 2.0f * k, 3.0f * k };
		sr->shadowColor = { 0.0f, 0.0f, 0.0f, 0.65f };
	}

	void DriveLoadingTexts(ECS::World& world, const cmp_StageSelectDomeTransition& dome, float alpha,
		const std::string& title, const std::string& subtitle, bool showLoadingLine, bool prewarm)
	{
		if (g_loadingTexts.world != &world) g_loadingTexts = LoadingTexts{ &world };
		constexpr const char* kTitleFont = "Asset/Font/Kaisei_Opti/KaiseiOpti-Bold.ttf";
		constexpr const char* kBodyFont = "Asset/Font/Kaisei_Opti/KaiseiOpti-Medium.ttf";
		const DirectX::XMFLOAT3 accent = LoadingAccent(dome);
		const DirectX::XMFLOAT3 white(1.0f, 1.0f, 1.0f);
		// 左下にステージ名と副題、右下に NOW LOADING。
		SetLoadingText(EnsureLoadingText(world, g_loadingTexts.subtitle), subtitle, kTitleFont,
			-840.0f, -258.0f, 38.0f, 0.0f, accent, alpha, true, prewarm);
		SetLoadingText(EnsureLoadingText(world, g_loadingTexts.title), title, kTitleFont,
			-840.0f, -335.0f, 82.0f, 0.0f, white, alpha, true, prewarm);
		const float pulse = 0.65f + 0.35f * std::sin(static_cast<float>(ImGui::GetTime()) * 2.6f);
		// 小さな英字は字間を空けると読みやすい（タイトルやステージセレクトの英字と同じ見た目）。
		const std::string loading = "N O W   L O A D I N G";
		SetLoadingText(EnsureLoadingText(world, g_loadingTexts.loading), loading, kBodyFont,
			840.0f, -398.0f, 22.0f, 1.0f, white, showLoadingLine ? alpha * pulse : 0.0f, false, prewarm || !showLoadingLine);
	}

	// 画面の下を暗くして、文字を読みやすくする（ステージセレクトで絵を張った時と、ロード画面で同じもの）。
	void DrawLoadingGradient(float alpha)
	{
		if (alpha <= 0.002f) return;
		if (const auto gradient = LoadTakeoverTexture("Asset/Texture/UI/Settings/gradient_v.png"))
		{
			const float width = Sprite2DCanvas::Width();
			const float height = Sprite2DCanvas::Height();
			const float h = height * 0.46f;
			const DirectX::XMFLOAT4 rect(0.0f, 0.0f, width + 8.0f, h);
			const DirectX::XMFLOAT4 color(0.0f, 0.0f, 0.02f, 0.80f * alpha);
			ShaderManager::Instance().Sprite2D().Draw(*gradient, &rect, &color, DirectX::XMMatrixTranslation(0.0f, -height * 0.5f + h * 0.5f, 0.0f));
		}
	}

	// 表示するロードバーの値。SceneManager の値は節目ごとに段で上がるので、ここで滑らかに追いかける。
	// 戻らない。遷移が終わったら（または新しい遷移で値が大きく下がったら）0 からやり直す。
	struct LoadingBarDisplay
	{
		float value = 0.0f;
		double lastTime = -1.0;
	};
	LoadingBarDisplay g_loadingBarDisplay;

	float UpdateLoadingBarDisplay(bool active, float target)
	{
		LoadingBarDisplay& d = g_loadingBarDisplay;
		const double now = ImGui::GetTime();
		if (!active || d.lastTime < 0.0 || target < d.value - 0.5f)
		{
			d.value = 0.0f;
			d.lastTime = now;
			if (!active) return 0.0f;
		}
		const float dt = std::clamp(static_cast<float>(now - d.lastTime), 0.0f, 0.1f);
		d.lastTime = now;
		target = Clamp01(target);
		if (target > d.value)
		{
			// 指数で追いかけつつ、最低速度も付けて「あと少し」で止まって見えないようにする。
			const float eased = (target - d.value) * (1.0f - std::exp(-dt * 5.0f));
			const float minStep = 0.12f * dt;
			d.value = (std::min)(target, d.value + (std::max)(eased, minStep));
		}
		return d.value;
	}

	// ロード画面の下の暗がりと、進み具合の線（Sprite2D）。
	void DrawLoadingOverlay(const cmp_StageSelectDomeTransition& dome)
	{
		const SceneTransitionRuntimeSnapshot transition = SceneTransitionRuntimeState::Get();
		const float shownProgress = UpdateLoadingBarDisplay(transition.active, transition.loadingProgress);
		if (!transition.active) return;
		const float alpha = dome.runtimeViewAlpha;
		if (alpha <= 0.002f) return;
		auto& sprite = ShaderManager::Instance().Sprite2D();
		const float k = LoadingUiScale();
		DrawLoadingGradient(alpha);
		if (!dome.showProgressBar) return;
		if (const auto white = LoadTakeoverTexture("Asset/Texture/white.png"))
		{
			const DirectX::XMFLOAT3 accent = LoadingAccent(dome);
			const float barRight = 840.0f * k;
			const float barWidth = 420.0f * k;
			const float barY = -430.0f * k;
			const float barH = (std::max)(3.0f * k, 1.0f);
			const float progress = Clamp01(shownProgress);
			const DirectX::XMFLOAT4 back(0.0f, 0.0f, barWidth, barH);
			const DirectX::XMFLOAT4 backColor(1.0f, 1.0f, 1.0f, 0.18f * alpha);
			sprite.Draw(*white, &back, &backColor, DirectX::XMMatrixTranslation(barRight - barWidth * 0.5f, barY, 0.0f));
			if (progress > 0.001f)
			{
				const DirectX::XMFLOAT4 fill(0.0f, 0.0f, barWidth * progress, barH);
				const DirectX::XMFLOAT4 fillColor(accent.x, accent.y, accent.z, alpha);
				sprite.Draw(*white, &fill, &fillColor, DirectX::XMMatrixTranslation(barRight - barWidth + barWidth * progress * 0.5f, barY, 0.0f));

				// 伸びた部分の上を光が流れる（待っている間も動いていると分かるように）。
				const float fillWidth = barWidth * progress;
				const float sweep = static_cast<float>(std::fmod(ImGui::GetTime() * 0.55, 1.0));
				const float glowWidth = (std::min)(fillWidth, 70.0f * k);
				if (glowWidth > 1.0f)
				{
					const float glowCenter = barRight - barWidth + glowWidth * 0.5f + (fillWidth - glowWidth) * sweep;
					const float fade = std::sin(sweep * DirectX::XM_PI);
					const DirectX::XMFLOAT4 glow(0.0f, 0.0f, glowWidth, barH);
					const DirectX::XMFLOAT4 glowColor(1.0f, 1.0f, 1.0f, 0.55f * fade * alpha);
					sprite.Draw(*white, &glow, &glowColor, DirectX::XMMatrixTranslation(glowCenter, barY, 0.0f));
				}
			}
		}
	}
}

void ECS::sys_StageSelectDomeTransition::Update(ECS::World& world, float dt)
{
	if (world.IsInitializationPass()) return;

	// 渡されるdtはゲーム内時間の倍率が掛かっている。
	// 時間を遅くした状態で決定すると拡大が止まって見えるため、実フレーム時間で進める。
	(void)dt;
	float frameDt = DELTA_TIME;
	if (!std::isfinite(frameDt)) frameDt = 0.0f;
	frameDt = std::clamp(frameDt, 0.0f, 0.25f);

	const bool isTransitionWorld = (CurrentSceneForWorld(world) == nullptr);
	// ステージセレクト側はPlay中だけ動かす。ロード画面Worldは本編の実行状態に依存しない。
	if (!isTransitionWorld && !ShouldRunGameSimulationSafe()) return;

	world.View<cmp_StageSelectDomeTransition>([&](ECS::Entity entity, cmp_StageSelectDomeTransition& dome)
	{
		dome.Sanitize();
		if (!dome.enabled) return;

		if (dome.mode == cmp_StageSelectDomeTransition::Mode::Select)
		{
			UpdateSelectMode(world, entity, dome, frameDt);
		}
		else
		{
			UpdateStageViewMode(world, entity, dome, frameDt);
		}
	});
}

void ECS::sys_StageSelectDomeTransition::ExportToEditor(ECS::World& world)
{
	if (!ImGui::GetCurrentContext()) return;

	world.View<cmp_StageSelectDomeTransition>([&](ECS::Entity, cmp_StageSelectDomeTransition& dome)
	{
		if (!dome.enabled) return;
		if (dome.mode == cmp_StageSelectDomeTransition::Mode::Select)
		{
			DrawCoverOverlay(dome);
		}
		// StageView（ロード画面）は Sprite2D と cmp_StringRender で描く（sys_StageSelectDomeTakeover / DriveLoadingTexts）。
	});
}

void ECS::sys_StageSelectDomeTakeover::DrawSprite2D(ECS::World& world)
{
	if (CurrentSceneForWorld(world) == nullptr)
	{
		// ロード画面World: 絵は cmp_SpriteRenderer が敷く。ここでは下の暗がりと進み具合の線を重ねる。
		world.View<cmp_StageSelectDomeTransition>([&](ECS::Entity, cmp_StageSelectDomeTransition& dome)
		{
			if (dome.enabled && dome.mode == cmp_StageSelectDomeTransition::Mode::StageView) DrawLoadingOverlay(dome);
		});
		return;
	}
	world.View<cmp_StageSelectDomeTransition>([&](ECS::Entity, cmp_StageSelectDomeTransition& dome)
	{
		if (!dome.enabled || dome.mode != cmp_StageSelectDomeTransition::Mode::Select) return;
		if (dome.runtimeTakeoverAlpha <= 0.002f && dome.runtimeFlash <= 0.002f) return;

		const float screenWidth = Sprite2DCanvas::Width();
		const float screenHeight = Sprite2DCanvas::Height();
		auto& sprite = ShaderManager::Instance().Sprite2D();
		const DirectX::XMMATRIX identity = DirectX::XMMatrixIdentity();

		// 絵（画面を埋める側に合わせて拡大し、縦横比は保つ）。
		if (dome.runtimeTakeoverAlpha > 0.002f)
		{
			if (const auto image = LoadTakeoverTexture(g_pendingStageView.imagePath))
			{
				uint32_t texWidth = 0;
				uint32_t texHeight = 0;
				image->GetSize(texWidth, texHeight);
				float width = screenWidth;
				float height = screenHeight;
				if (texWidth > 0 && texHeight > 0)
				{
					const float scale = (std::max)(screenWidth / static_cast<float>(texWidth), screenHeight / static_cast<float>(texHeight));
					width = static_cast<float>(texWidth) * scale;
					height = static_cast<float>(texHeight) * scale;
				}
				// 張り始めは少し大きく、ぴったりへ縮みながら現れる（水晶の中から出てくるように）。
				const float settle = 1.0f + 0.10f * (1.0f - dome.runtimeTakeoverAlpha);
				const TakeoverMotion motion = GetTakeoverMotion();
				const DirectX::XMFLOAT2 pan = TakeoverPanOffset(motion, width, height);
				const float zoom = motion.zoom * settle;
				const DirectX::XMFLOAT4 rect(0.0f, 0.0f, width * zoom, height * zoom);
				const DirectX::XMFLOAT4 color(1.0f, 1.0f, 1.0f, Clamp01(dome.runtimeTakeoverAlpha));
				sprite.Draw(*image, &rect, &color, DirectX::XMMatrixTranslation(pan.x, pan.y, 0.0f));
			}
		}

		DrawLoadingGradient(dome.runtimeTakeoverAlpha);

		// 白い光。
		if (dome.runtimeFlash > 0.002f)
		{
			if (const auto white = LoadTakeoverTexture("Asset/Texture/white.png"))
			{
				const DirectX::XMFLOAT4 rect(0.0f, 0.0f, screenWidth + 8.0f, screenHeight + 8.0f);
				const DirectX::XMFLOAT4 color(1.0f, 0.97f, 1.0f, Clamp01(dome.runtimeFlash));
				sprite.Draw(*white, &rect, &color, identity);
			}
		}
	});
}

namespace HRGen_sys_StageSelectDomeTransition
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_StageSelectDomeTransition);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<sys_StageSelectDomeTransition>();
	}

	static void InstallTakeover(ECS::World& world)
	{
		world.AddSystem<sys_StageSelectDomeTakeover>();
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

void Register_sys_StageSelectDomeTransition(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		// sys_StageSelectCarousel(-17)の直後。決定ラッチを同じフレームで拾い、
		// TransformHierarchySystem(order 0)より前にドームのTransformを確定させる。
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_StageSelectDomeTransition, -16, &HRGen_sys_StageSelectDomeTransition::InstallFeature);
		// 絵を張るのは、背景(505)・水晶(506)・HUD(508)・シーンのスプライト(510)より後。
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_StageSelectDomeTakeover, 950, &HRGen_sys_StageSelectDomeTransition::InstallTakeover) && registered;
	}

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_StageSelectDomeTransition, &HRGen_sys_StageSelectDomeTransition::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_StageSelectDomeTransition::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_StageSelectDomeTransition::kTypeKey);
		host.Log(message.c_str());
	}
}
