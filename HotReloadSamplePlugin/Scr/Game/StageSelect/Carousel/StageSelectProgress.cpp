#include "Pch.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectProgress.h"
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
#include "Scr/Game/StageSelect/Carousel/StageSelectLockState.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectLockDraw.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectLayout.h"

using namespace StageSelectSignals;

namespace StageSelectRuntime
{
	int CarouselWorldIndex(const cmp_StageSelectCarousel& carousel)
	{
		const std::string& path = carousel.progressCsvPath;
		const size_t pos = path.rfind("World");
		if (pos == std::string::npos) return 1;
		const int index = StageProgress::ParsePositiveInt(path, pos + 5);
		return index > 0 ? index : 1;
	}
	namespace
	{

	bool StageFileExists(int worldIndex, int stageIndex)
	{
		std::error_code ec;
		const std::string path = StageProgress::StageJsonPath(worldIndex, stageIndex);
		return !path.empty() && std::filesystem::exists(Win32PathUtils::Utf8ToFsPath(path), ec) && !ec;
	}
	}

	int DetectWorldCount()
	{
		int count = 0;
		for (int w = 1; w <= 9; ++w)
		{
			if (!StageFileExists(w, 1)) break;
			count = w;
		}
		return count;
	}
	namespace
	{

	// そのワールドのステージ数。並べられるドームの数までに収める。
	int DetectStageCount(const cmp_StageSelectCarousel& carousel, int worldIndex)
	{
		int domes = 0;
		for (const auto& name : carousel.domeEntityNames) if (!name.empty()) ++domes;
		int count = 0;
		for (int s = 1; s <= cmp_StageSelectCarousel::kMaxEntries && s <= domes; ++s)
		{
			if (!StageFileExists(worldIndex, s)) break;
			count = s;
		}
		return count;
	}

	bool IsStageCleared(int worldIndex, int stageIndex)
	{
		return StageProgress::ReadState(worldIndex, stageIndex).cleared;
	}

	bool IsWorldUnlocked(const cmp_StageSelectCarousel& carousel, int worldIndex)
	{
		if (worldIndex <= 1) return true;
		const int prevCount = DetectStageCount(carousel, worldIndex - 1);
		if (prevCount > 0 && IsStageCleared(worldIndex - 1, prevCount)) return true;
		// 前のワールドの記録が欠けていても、このワールドを一度でも遊べていたなら開いたままにする。
		const int count = DetectStageCount(carousel, worldIndex);
		for (int s = 1; s <= count; ++s)
			if (IsStageCleared(worldIndex, s)) return true;
		return false;
	}

	std::string ResolveStagePreview(const cmp_StageSelectCarousel& carousel, int worldIndex, int stageIndex)
	{
		auto exists = [](const std::string& path)
			{
				std::error_code ec;
				return !path.empty() && std::filesystem::exists(Win32PathUtils::Utf8ToFsPath(path), ec) && !ec;
			};
		const std::string folder = carousel.stagePreviewFolder;
		const std::string own = folder + "/Stage" + std::to_string(worldIndex) + "-" + std::to_string(stageIndex) + ".png";
		if (exists(own)) return own;
		// 無い時は、同じワールドの別のステージ → ワールド全体の絵の順に代わりを探す。
		for (int s = 1; s <= cmp_StageSelectCarousel::kMaxEntries; ++s)
		{
			const std::string other = folder + "/Stage" + std::to_string(worldIndex) + "-" + std::to_string(s) + ".png";
			if (exists(other)) return other;
		}
		const std::string worldImage = folder + "/Stage" + std::to_string(worldIndex) + ".png";
		if (exists(worldImage)) return worldImage;
		return folder + "/Stage1.png";
	}

	void SetDomePreview(ECS::World& world, ECS::Entity dome, const std::string& imagePath)
	{
		auto* renderer = world.Get<ECS::cmp_ModelRenderer>(dome);
		if (!renderer || renderer->m_partOverrides.empty()) return;
		// ステージの絵を貼っているパーツ（Stageview の画像か、最初のパーツ）を差し替える。
		bool changed = false;
		bool found = false;
		for (auto& ov : renderer->m_partOverrides)
		{
			if (ov.baseColorTexturePath.find("Stageview") == std::string::npos) continue;
			found = true;
			if (ov.baseColorTexturePath != imagePath) { ov.baseColorTexturePath = imagePath; changed = true; }
		}
		if (!found && renderer->m_partOverrides[0].baseColorTexturePath != imagePath)
		{
			renderer->m_partOverrides[0].baseColorTexturePath = imagePath;
			changed = true;
		}
		if (changed) renderer->ApplyAllMaterialOverrides();
	}
	}

	void ApplyWorld(ECS::World& world, ECS::Entity self, cmp_StageSelectCarousel& carousel, int worldIndex, int preferStage)
	{
		const int stageCount = (std::max)(DetectStageCount(carousel, worldIndex), 1);
		carousel.runtimeWorldIndex = worldIndex;
		carousel.entryCount = stageCount;
		carousel.useProgressUnlocks = true;
		carousel.progressCsvPath = StageProgress::ProgressCsvPath(worldIndex);
		carousel.progressKeyColumn = "Stage";
		carousel.progressClearColumn = "Clear 0:1";
		carousel.progressValueMeansLocked = false;
		carousel.runtimeWorldLocked = !IsWorldUnlocked(carousel, worldIndex);
		carousel.nameOverrideText = true; // 上の帯のステージ名もワールドに合わせて書き換える
		g_lastCarouselWorld = worldIndex;

		auto* dome = world.Get<cmp_StageSelectDomeTransition>(self);
		for (int i = 0; i < cmp_StageSelectCarousel::kMaxEntries; ++i)
		{
			const size_t k = static_cast<size_t>(i);
			const int stage = i + 1;
			const bool used = i < stageCount;
			carousel.entryLabels[k] = "STAGE " + std::to_string(worldIndex) + "-" + std::to_string(stage);
			carousel.entryUnlockKeys[k] = i == 0 ? std::string() : StageProgress::StageKey(i);
			carousel.entryEnabled[k] = used;
			carousel.runtimeStageCleared[k] = used && IsStageCleared(worldIndex, stage);
			const std::string preview = used ? ResolveStagePreview(carousel, worldIndex, stage) : std::string();

			if (dome)
			{
				auto& d = dome->destinations[k];
				d.enabled = used;
				d.sceneKey = "scn_Game";
				d.sceneJsonPath = used ? StageProgress::StageJsonPath(worldIndex, stage) : std::string();
				d.viewTitle = used ? "STAGE " + std::to_string(worldIndex) + "-" + std::to_string(stage) : std::string();
				d.viewImagePath = preview;
			}

			const std::string& domeName = carousel.domeEntityNames[k];
			if (!domeName.empty())
			{
				const ECS::Entity domeEntity = ResolveNamedEntity(world, ECS::Entity{}, domeName);
				if (domeEntity.IsValid() && world.IsAlive(domeEntity))
				{
					if (auto* renderer = world.Get<ECS::cmp_ModelRenderer>(domeEntity)) renderer->enabled = used;
					if (used) SetDomePreview(world, domeEntity, preview);
					else if (auto* tr = world.Get<ECS::TransformComponent>(domeEntity)) tr->transform.scale = Math::Vector3(0.0f, 0.0f, 0.0f);
				}
			}
			const std::string& nameEntityName = carousel.nameEntityNames[k];
			if (!nameEntityName.empty() && !used)
			{
				const ECS::Entity nameEntity = ResolveNamedEntity(world, ECS::Entity{}, nameEntityName);
				if (nameEntity.IsValid() && world.IsAlive(nameEntity))
					if (auto* sr = world.Get<ECS::cmp_StringRender>(nameEntity)) sr->enabled = false;
			}
		}

		// 選択位置: 指定があればそれ、無ければまだクリアしていない最初の開放済みステージ。
		int selected = 0;
		if (preferStage >= 1 && preferStage <= stageCount) selected = preferStage - 1;
		else
		{
			for (int i = 0; i < stageCount; ++i)
			{
				if (!carousel.runtimeStageCleared[static_cast<size_t>(i)]) { selected = i; break; }
				selected = i;
			}
		}
		carousel.runtimeSelectedIndex = selected;
		carousel.runtimeVisualIndex = static_cast<float>(selected);
		carousel.runtimeVisualTarget = carousel.runtimeVisualIndex;
		carousel.runtimeSlideFrom = carousel.runtimeVisualIndex;
		carousel.runtimeSlideElapsed = carousel.slideSeconds;
		carousel.runtimeVisualInitialized = true;
		carousel.runtimeLockInitialized = false;
	}
	void RefreshProgressUnlocks(cmp_StageSelectCarousel& carousel)
	{
		if (!carousel.useProgressUnlocks)
		{
			carousel.runtimeProgressUnlocked.fill(true);
			return;
		}

		// ワールドの進行（WorldN_Clear.csv）で決める時は、
		//   1つ目のステージ / 1つ前のステージをクリア済み / そのステージ自身をクリア済み
		// のどれかなら開く。記録が飛び飛びでも（3だけクリア済みなど）、遊べたステージが閉じて見えない。
		if (carousel.runtimeWorldIndex > 0 && !carousel.progressValueMeansLocked)
		{
			const int worldIndex = carousel.runtimeWorldIndex;
			for (int i = 0; i < cmp_StageSelectCarousel::kMaxEntries; ++i)
			{
				const int stage = i + 1;
				carousel.runtimeProgressUnlocked[static_cast<size_t>(i)] =
					i == 0 || IsStageCleared(worldIndex, stage - 1) || IsStageCleared(worldIndex, stage);
			}
			if (carousel.runtimeWorldLocked) carousel.runtimeProgressUnlocked.fill(false);
			return;
		}

		auto& csv = GameData::CsvDatabase::Instance();
		for (int i = 0; i < cmp_StageSelectCarousel::kMaxEntries; ++i)
		{
			const std::string& requiredKey = carousel.entryUnlockKeys[static_cast<size_t>(i)];
			if (requiredKey.empty())
			{
				carousel.runtimeProgressUnlocked[static_cast<size_t>(i)] = true;
				continue;
			}

			// 行や列が見つからない時は false が返る。ロック列として読む場合は
			// それを反転すると「データが無い＝開放」になり、進行式と同じく開放側へ倒れる。
			const bool value = csv.GetBoolByKey(
				carousel.progressCsvPath,
				carousel.progressKeyColumn,
				requiredKey,
				carousel.progressClearColumn,
				false);
			carousel.runtimeProgressUnlocked[static_cast<size_t>(i)] =
				carousel.progressValueMeansLocked ? !value : value;
		}
		if (carousel.runtimeWorldLocked) carousel.runtimeProgressUnlocked.fill(false);
	}
	namespace
	{

	// ---- 開放の演出 ----
	// 流れ: 戻ってきた画面（クリアしたステージが正面）→ 0.6秒後に次のステージへ列が動く
	//       （次のステージは最初から鎖が巻き付いたまま滑り込む）→ 止まったら鎖が震えて錠前が光り、力をためる
	//       → 鎖が砕けて一気にほどける（閃光・火花・揺れ・「開放！」の文字と音）→ すぐ操作を返す
	// 以前は「動く → 鎖が一から巻き付く（1.6秒）→ 待つ → 砕ける → ゆっくりほどける」で、
	// 開いて見える→閉じる→開く の回り道になり、操作が戻るまで約4.5秒かかっていた。今は約2.3秒。
	constexpr float kUnlockMoveAt = 0.6f;        // 次のステージへ動き出す（クリアしたステージを一瞬見せてから）
	constexpr float kUnlockCharge = 0.55f;       // 列が止まってから砕けるまで（鎖が震えて力をためる）
	constexpr float kUnlockAfterBreak = 0.9f;    // 砕けてから操作を返すまで（文字はもう少し残る）
	}

	void BeginUnlockPresentationIfPending(cmp_StageSelectCarousel& carousel, int worldIndex, int preferStage)
	{
		carousel.runtimeUnlockTime = -1.0f;
		carousel.runtimeUnlockIndex = -1;
		carousel.runtimeUnlockFromIndex = -1;
		carousel.runtimeUnlockWorld = 0;
		carousel.runtimeUnlockBreakAt = -1.0f;
		carousel.runtimeUnlockMoved = false;
		if (worldIndex <= 0) return;

		const int count = (std::max)(DetectStageCount(carousel, worldIndex), 1);
		// 「初回クリア」が立っているステージ。今遊んだステージを優先する。
		int fresh = 0;
		if (preferStage >= 1 && preferStage <= count)
		{
			const StageProgress::State st = StageProgress::ReadState(worldIndex, preferStage);
			if (st.cleared && st.firstClearPending) fresh = preferStage;
		}
		for (int s = 1; s <= count && fresh == 0; ++s)
		{
			const StageProgress::State st = StageProgress::ReadState(worldIndex, s);
			if (st.cleared && st.firstClearPending) fresh = s;
		}
		// 演出は一度きり。どのステージの印も消しておく（古い印で毎回演出しない）。
		for (int s = 1; s <= count; ++s)
		{
			const StageProgress::State st = StageProgress::ReadState(worldIndex, s);
			if (st.firstClearPending) StageProgress::SetFirstClearPending(worldIndex, s, false);
		}
		if (fresh == 0) return;

		if (fresh < count)
		{
			// 次のステージが、このクリアで初めて開く時だけ（既にクリア済みなら開放ではない）。
			if (IsStageCleared(worldIndex, fresh + 1)) return;
			carousel.runtimeUnlockFromIndex = fresh - 1;
			carousel.runtimeUnlockIndex = fresh;
			carousel.runtimeUnlockTime = 0.0f;
			// 演出はクリアしたステージを正面にして始める（そこから次のステージへ列が動く）。
			carousel.runtimeSelectedIndex = fresh - 1;
			carousel.runtimeVisualIndex = static_cast<float>(fresh - 1);
			carousel.runtimeVisualTarget = carousel.runtimeVisualIndex;
			carousel.runtimeSlideFrom = carousel.runtimeVisualIndex;
			carousel.runtimeSlideElapsed = carousel.slideSeconds;
			carousel.runtimeLockInitialized = false;
			char text[64];
			std::snprintf(text, sizeof(text), "ステージ %d-%d 開放！", worldIndex, fresh + 1);
			carousel.runtimeUnlockBanner = text;
		}
		else
		{
			// ワールドの最後のステージ: 次のワールドが開く。
			const int worlds = (std::max)(DetectWorldCount(), 1);
			if (worldIndex + 1 > worlds) return;
			const int nextCount = DetectStageCount(carousel, worldIndex + 1);
			bool alreadyOpen = false;
			for (int s = 1; s <= nextCount; ++s) alreadyOpen = alreadyOpen || IsStageCleared(worldIndex + 1, s);
			if (alreadyOpen) return;
			carousel.runtimeUnlockFromIndex = fresh - 1;
			carousel.runtimeUnlockIndex = -1;
			carousel.runtimeUnlockWorld = worldIndex + 1;
			carousel.runtimeUnlockTime = 0.0f;
			char text[64];
			std::snprintf(text, sizeof(text), "ワールド %d 開放！", worldIndex + 1);
			carousel.runtimeUnlockBanner = text;
		}
	}
	void UpdateUnlockPresentation(ECS::World& world, ECS::Entity self, cmp_StageSelectCarousel& carousel, float dt)
	{
		const float before = carousel.runtimeUnlockTime;
		carousel.runtimeUnlockTime += dt;
		const float t = carousel.runtimeUnlockTime;
		const int count = carousel.EntryCountSafe();

		auto burst = [&]()
			{
				// 鎖が砕ける: いちばん強い閃光と揺れ、金色の火花を大きく散らす。
				carousel.runtimeUnlockBreakAt = t;
				carousel.runtimeLockFlash = 1.0f;
				carousel.runtimeLockShake = 1.0f;
				LockFxShared& shared = LockSharedFor(world);
				float x = 0.0f, y = 0.0f;
				const CrystalCanvasAnchor anchor = ResolveSelectedCrystalAnchor(world, carousel);
				if (anchor.valid) LockWrapCrossCanvas(carousel, anchor, x, y);
				SpawnLockSparks(shared, x, y, 48, 980.0f, 26.0f);
				SpawnLockSparks(shared, x, y, 24, 520.0f, 34.0f);
				++carousel.runtimeUnlockSerial;
				carousel.runtimeUnlockBannerTime = 0.0f;
			};

		if (carousel.runtimeUnlockIndex >= 0 && carousel.runtimeUnlockIndex < count)
		{
			// 次のステージへ列を動かす（ループ中は近い向きへ）。
			if (!carousel.runtimeUnlockMoved && before < kUnlockMoveAt && t >= kUnlockMoveAt)
			{
				carousel.runtimeUnlockMoved = true;
				const int previous = carousel.runtimeSelectedIndex;
				if (carousel.LoopActive())
				{
					int delta = carousel.runtimeUnlockIndex - previous;
					if (delta > count / 2) delta -= count;
					if (delta < -count / 2) delta += count;
					carousel.runtimeVisualTarget += static_cast<float>(delta);
				}
				else
				{
					carousel.runtimeVisualTarget = static_cast<float>(carousel.runtimeUnlockIndex);
				}
				carousel.runtimeSelectedIndex = carousel.runtimeUnlockIndex;
				carousel.RestartSlide();
				// 次のステージは「ずっと閉じていた」ので、鎖は最初から巻き付いた状態で滑り込ませる
				// （ここで一から巻き付けると、開いて見えたものを閉じ直す回り道になる）。
				carousel.runtimeLockInitialized = true;
				carousel.runtimeLockProgress = 1.0f;
				carousel.runtimeLockClosing = true;
				carousel.runtimeLockChainsLanded = true;
				carousel.runtimeLockPadlockLanded = true;
				NODEGRAPH_SIGNAL(world, self, StageSelectCarouselSelectionChanged);
			}
			// 列が止まったら、鎖が震えて錠前が光り始め、だんだん強くなって砕ける。
			const float arriveAt = kUnlockMoveAt + carousel.slideSeconds;
			const float breakAt = arriveAt + kUnlockCharge;
			if (carousel.runtimeUnlockBreakAt < 0.0f && carousel.runtimeUnlockMoved && t >= arriveAt)
			{
				const float u = std::clamp((t - arriveAt) / kUnlockCharge, 0.0f, 1.0f);
				carousel.runtimeLockShake = (std::max)(carousel.runtimeLockShake, 0.22f + 0.48f * u * u);
				carousel.runtimeLockFlash = (std::max)(carousel.runtimeLockFlash, 0.45f * u * u);
			}
			if (carousel.runtimeUnlockBreakAt < 0.0f && t >= breakAt) burst();
		}
		else if (carousel.runtimeUnlockWorld > 0)
		{
			// 次のワールドが開いた: 文字と光だけ（右下のワールド表示が光る）。
			if (carousel.runtimeUnlockBreakAt < 0.0f && t >= kUnlockMoveAt) burst();
		}
		else
		{
			carousel.runtimeUnlockTime = -1.0f;
			return;
		}

		if (carousel.runtimeUnlockBreakAt >= 0.0f && t >= carousel.runtimeUnlockBreakAt + kUnlockAfterBreak)
		{
			carousel.runtimeUnlockTime = -1.0f;   // 操作を返す（文字はもうしばらく残る）
		}
	}
}
