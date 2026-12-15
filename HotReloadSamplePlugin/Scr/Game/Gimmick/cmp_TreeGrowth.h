#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>

#include <DirectXMath.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

class ModelData;

namespace ECS
{
	// ゲーム内時刻の進んだぶんで木を育てる。
	//
	// 成長度は「累計した経過時刻」だけの関数として持つ。実秒もフレーム数も使わない。
	// 時間操作で時刻を進めれば育ち、巻き戻せば時刻自体が戻るのでそのまま縮む。
	// このため cmp_TimeRewindable へ登録して履歴を録る必要がない。
	//
	// 影は cmp_ShadowZone が毎フレーム Transform の world スケールを見ているので、
	// 木を大きくするだけで日陰も広がる。ただし幹の伸び方と日陰の広がり方は違うため、
	// 影ゾーンだけ別Entityに分けて別カーブで育てられるようにしてある。
	struct cmp_TreeGrowth final : public IComponent
	{
		static constexpr int kMaxStages = 4;

		enum class EaseMode : int
		{
			Linear = 0,
			SmoothStep = 1,
			SmootherStep = 2,
		};

		bool enabled = true;

		// ---- 成長の基準 ----
		// 芽から満開までに必要なゲーム内時間。
		// ステージ標準の 0.50 hour/sec なら、24時間ぶんで実時間48秒くらい。
		float growthHours = 12.0f;
		// 芽が出るまでの待ち時間。ここを過ぎてから成長度が動き出す。
		float startDelayHours = 0.0f;
		// 未使用（旧データ用）。読み込み時に sproutAtHours へ置き換える。
		float initialProgress = 0.0f;
		// 芽が出る時刻（Play開始からの時間）。
		//   マイナス: Play開始より前に芽が出ている。-8 なら開始時点で8時間育った姿で、
		//             時間を巻き戻すと芽へ戻る（最初は木、戻すと芽 のような置き方）。
		//   プラス  : Play開始からその時間待ってから芽が出る。
		float sproutAtHours = 0.0f;
		// 未使用（旧データの読み書きのためだけに残す）。
		// 木の姿は常に「累計時間 = 時計の時刻」だけで決める。満開・枯れた後に進めた時間も
		// すべて貯めるので、同じ時刻へ巻き戻せば必ず同じ姿になる（Stage3-4 の解き方の前提）。
		// 以前はここで貯める量を止めたり上限を付けたりしていたため、時刻と姿がずれていた。
		bool clampAtFull = false;
		float maxOverflowHours = 240.0f;

		// 使っていない（古いシーンJSONの読み書きのためだけに残す）。
		// 以前は1フレームでこれを超える時刻変化を捨てていたが、加速の大きいフレームで木が時計から遅れる原因だった。
		float maxHourStepPerFrame = 6.0f;

		int easeMode = static_cast<int>(EaseMode::SmoothStep);

		// ---- 見た目 ----
		// Play開始時のTransform Scaleを「満開の大きさ」として取得し、
		// そこへ下の倍率を掛ける。シーンには育ちきった状態で置いておく。
		bool animateScale = true;
		DirectX::XMFLOAT3 seedScaleMultiplier{ 0.12f, 0.08f, 0.12f };
		DirectX::XMFLOAT3 fullScaleMultiplier{ 1.0f, 1.0f, 1.0f };

		// ---- 影 ----
		// cmp_ShadowZone を持つ別Entityを、幹とは別のカーブで育てる。
		// 空欄なら何もしない（同じEntityに影を付けている場合は幹の倍率がそのまま効く）。
		bool driveShadeEntity = false;
		std::string shadeEntityName = "木の影";
		DirectX::XMFLOAT3 shadeSeedScaleMultiplier{ 0.10f, 1.0f, 0.10f };
		DirectX::XMFLOAT3 shadeFullScaleMultiplier{ 1.0f, 1.0f, 1.0f };
		// 日陰として成立し始める成長度。ここに届くまで cmp_ShadowZone をOFFにする。
		// 幼木の足元がいきなり安全地帯になるのを防ぐ。
		float shadeAppearProgress = 0.25f;

		// ---- 段階モデル ----
		// 苗・若木・成木を成長度に応じて切り替える。
		//   Models   : このEntity1つの cmp_ModelRenderer のモデルを段階ごとに差し替える（推奨）
		//   Entities : 段階ごとに別Entityを置いて出し入れする（旧方式）
		enum class StageSource : int
		{
			Models = 0,
			Entities = 1,
		};

		bool driveStageEntities = false;
		int stageSource = static_cast<int>(StageSource::Models);
		int stageCount = 3;
		// Models 用。段階ごとのモデルパス。
		std::array<std::string, kMaxStages> stageModelPaths{ "", "", "", "" };
		// Entities 用。段階ごとのEntity名。
		std::array<std::string, kMaxStages> stageEntityNames{ "苗", "若木", "成木", "" };
		// 各段階へ切り替わる成長度。昇順に並べる。
		std::array<float, kMaxStages> stageThresholds{ 0.0f, 0.35f, 0.75f, 1.0f };
		// 段階ごとの大きさ。ONの段階は、自分の区間（このしきい値〜次のしきい値）の中で
		// Start → End へ Transform Scale を補間する。値は倍率ではなく Scale そのもの。
		// OFFの段階はシーンに置いたScaleのまま（持ち主Entityなら Visual の倍率が効く）。
		std::array<bool, kMaxStages> stageUseCustomScale{ false, false, false, false };
		std::array<DirectX::XMFLOAT3, kMaxStages> stageStartScale{ {
			{ 1.0f, 1.0f, 1.0f }, { 1.0f, 1.0f, 1.0f }, { 1.0f, 1.0f, 1.0f }, { 1.0f, 1.0f, 1.0f } } };
		std::array<DirectX::XMFLOAT3, kMaxStages> stageEndScale{ {
			{ 1.0f, 1.0f, 1.0f }, { 1.0f, 1.0f, 1.0f }, { 1.0f, 1.0f, 1.0f }, { 1.0f, 1.0f, 1.0f } } };

		// ---- 段階の切り替え方 ----
		//   Pop    : 今のモデルが足元へ縮みきったところで入れ替え、新しいモデルが少し弾んで伸びる（既定）
		//   Sphere : 頂点を球へ寄せて入れ替える（旧方式）。途中の形がいびつに見えるので非推奨
		enum class StageTransition : int
		{
			Pop = 0,
			Sphere = 1,
		};
		int stageTransition = static_cast<int>(StageTransition::Pop);
		// 縮む秒数 / 伸びる秒数（実時間）。
		float popOutSeconds = 0.28f;
		float popInSeconds = 0.45f;
		// 縮む前に少しふくらみ、伸びた後に少し行き過ぎて戻る量。0 で弾まない。
		float popOvershoot = 0.12f;

		// ---- 段階の切り替え演出（Sphere 用） ----
		// 旧段階の頂点を球へ寄せ、球になりきった瞬間に新段階へ入れ替え、
		// 同じ球から新段階の形へ戻す。頂点の変形は cmp_SphereMorphEffect を使う。
		// 段階Entityに cmp_SphereMorphEffect が無ければ Play開始時に追加する（Add Morph If Missing）。
		// 時間・半径はここの値で上書きするので、段階ごとの cmp_SphereMorphEffect を調整する必要はない。
		bool morphOnStageChange = true;
		bool addMorphIfMissing = true;
		float morphToSphereSeconds = 0.35f;
		float morphFromSphereSeconds = 0.45f;
		float morphSphereRadiusMultiplier = 0.42f;
		// 球は旧段階モデルの足元（AABBの底）に置く。モデルの中心に置くと、高い木は空中で縮んで見える。
		// 0 = 球の中心が地面（半分埋まる）、1 = 球が地面の上に乗る。
		float morphSphereGroundLift = 0.6f;
		// 旧段階と新段階の小さいほうの大きさで球を作る。大きい木が小さな塊へ地面に吸い込まれる形になる。
		bool morphUseSmallerSphere = true;
		// cmp_SphereMorphEffect::EaseMode と同じ並び（Linear / SmoothStep / Sine）。
		int morphEaseMode = 2;

		// ---- 枯れる ----
		// 満開のあと、さらに時間が経つと枯れ木のモデルへ入れ替わり、その場ですぐ縮む。
		// 満開後の時間は累計時間の「超過分」をそのまま使うので、巻き戻せば緑の木へ戻る。
		// 段階の入れ替えと同じ演出（縮んで → 伸びる）で切り替わる。
		// Stage Source = Models の時だけ使える（このEntityのモデルを枯れ木へ差し替える）。
		// 新しく付けた木は枯れる。項目の無い古いデータは LoadData で OFF として読む。
		bool enableWither = true;
		std::string witherModelPath = "Asset/Model/新規追加/植物/枯れ木/Old_Wood.gltf";
		// 満開になってから枯れ木へ変わるまでのゲーム内時間。
		float witherDelayHours = 12.0f;
		// 枯れ木へ入れ替わってから縮みきるまでの実時間（秒）。時刻ではなく実時間なので、
		// 枯れた瞬間に「その場ですぐ縮む」。0 なら入れ替わった時点で縮んだ大きさ。
		float witherShrinkSeconds = 0.9f;
		// 枯れ木の大きさ。Transform Scale そのもの（段階の Custom Scale と同じ扱い）。
		// 入れ替わった直後が Start、縮みきると End。
		DirectX::XMFLOAT3 witherStartScale{ 1.0f, 1.0f, 1.0f };
		DirectX::XMFLOAT3 witherEndScale{ 0.15f, 0.15f, 0.15f };
		int witherEaseMode = static_cast<int>(EaseMode::SmoothStep);
		// 枯れて縮むのに合わせて、Drive Shade Entity の日陰も縮めて消す。
		bool witherShrinksShade = true;

		// ---- 時計UI ----
		// 木の上に24時間の時計を出す。針は今の時刻、弧は次に変化するまでの時間（満開後は超過分）、
		// 弧の先の宝石が変化する時刻。丸ごとの日数は時計の下のバッジ（太陽 + 数字）で出し、
		// 色も日数で変わる（成長中: 若葉→水色→青→すみれ / 満開後: 金→橙→珊瑚→赤紫）。
		bool showClockUi = true;
		float clockRadiusPixels = 40.0f;
		// モデルの上端からどれだけ上に出すか（m）。
		float clockHeightOffset = 0.8f;
		// 地面（木の根元）からの高さの上限（m）。木が育っても時計はこの高さより上へ行かない。
		// 満開の木の上端に出すと、近くで見るには真上を向く必要があるため。0 以下で上限なし（以前の動き）。
		float clockMaxHeightAboveGround = 2.4f;
		// カメラからこれより遠いと出さない（m）。手前の2割でフェードする。
		float clockMaxDistance = 45.0f;

		// ---- 幹の当たり判定 ----
		// 木の段階（芽・枯れ木を除く）が見えている間だけ、幹を包むカプセルの当たり判定を出す。
		// メッシュではなくカプセルなので、葉に引っかからず軽い。
		// Play中だけ子Entityを作って木にぶら下げるので、木の大きさ・Pop演出に合わせて伸び縮みする。
		// Stage Source = Models の時だけ使える（見た目が持ち主Entityの1つだけなので）。
		// 値はモデルの単位（Scale 1 の時）。既定は 木.gltf の幹（地面で半径0.64・高さ11.1）にちょうど合わせてある。
		bool trunkCollider = true;
		// この段階から当たり判定を出す。0 = 芽、1 = 木。
		int trunkColliderFromStage = 1;
		float trunkRadius = 0.65f;
		// カプセルの全長（両端の丸みを含む）。
		float trunkHeight = 11.6f;
		// カプセルの下端の高さ。マイナスで地面へ埋め、地面の所でも幹の太さのまま当たるようにする。
		float trunkBottom = -0.6f;

		// ---- Editor ----
		// ONの間だけ、下の成長度でTransformを書き換えて見た目を確認する。
		// OFFへ戻すか再生を止めた時点で、必ず取得した基準Scaleへ復元する。
		// 既定はOFF。育ちかけのScaleをうっかりシーンへ保存しないため。
		bool previewInEditor = false;
		float editorPreviewProgress = 1.0f;
		// 1段階だけを表示して大きさを確認する。-1で解除。保存しない。
		// 苗と木を同じ位置に置くと重なって見えないため、調整時はこれで片方だけにする。
		int editorSoloStage = -1;
		// Solo中に見せる大きさ。false=その段階の始まり（Start）、true=終わり（End）。
		bool editorSoloShowEnd = true;
		// 「配置Scaleを取り込む」ボタンの要求。Entityを引けるSystem側で処理する。保存しない。
		int editorCaptureStage = -1;
		bool editorCaptureToEnd = false;

		// ---- Runtime only. 保存しない。----
		bool runtimeInitialized = false;
		// 足し込んだゲーム内時間。巻き戻すと減る。
		float runtimeAccumulatedHours = 0.0f;
		float runtimePreviousHour = 0.0f;
		bool runtimeHasPreviousHour = false;
		// 前回足し込んだ時点の GamePauseState::GetTimeOfDayElapsedHours()。
		double runtimePreviousElapsedHours = 0.0;
		float runtimeProgress = 0.0f;
		int runtimeStage = 0;
		bool runtimeReachedFull = false;
		bool runtimeBaseScaleCaptured = false;
		DirectX::XMFLOAT3 runtimeBaseScale{ 1.0f, 1.0f, 1.0f };
		bool runtimeShadeBaseScaleCaptured = false;
		DirectX::XMFLOAT3 runtimeShadeBaseScale{ 1.0f, 1.0f, 1.0f };
		bool runtimeShadeZoneCaptured = false;
		bool runtimeShadeZoneOriginalEnabled = true;
		std::array<bool, kMaxStages> runtimeStageBaseScaleCaptured{ false, false, false, false };
		// Models 用。段階モデルを先読みして持っておく（差し替えの瞬間に読み込みで止まらないように）。
		std::array<std::shared_ptr<ModelData>, kMaxStages> runtimeStageModels{};
		std::shared_ptr<ModelData> runtimeWitherModel{};
		// 枯れているか。-1 = 枯れていない、1 = 枯れた（Solo の確認中だけ 0 = 縮む前）。
		float runtimeWitherT = -1.0f;
		// 枯れ木の縮み具合（実時間で進む）。0 = 入れ替わった直後の大きさ、1 = 縮みきった。
		float runtimeWitherShrink01 = 0.0f;
		// Pop の切り替え。見えているモデルの大きさへ掛ける倍率（0 = 縮みきり）と経過。
		float runtimeTransitionScale = 1.0f;
		float runtimeTransitionTimer = 0.0f;
		// 見えているモデルが入れ替わった回数と、入れ替わった先。演出（エフェクト）が見て使う。
		uint32_t runtimeStageSwapCount = 0;
		int runtimeLastSwapStage = -1;
		bool runtimeOriginalModelCaptured = false;
		std::string runtimeOriginalModelPath;
		std::array<DirectX::XMFLOAT3, kMaxStages> runtimeStageBaseScale{};
		// 今見えている段階。演出中は成長度から出した段階（runtimeStage）より遅れる。
		int runtimeDisplayedStage = -1;
		int runtimeTransitionTarget = -1;
		int runtimeTransitionPhase = 0;
		// Editorプレビューで書き換えた後かどうか。復元の要否をこれで見る。
		bool runtimeEditorPreviewApplied = false;
		// 幹の当たり判定用にPlay中だけ作る子Entity。
		Entity runtimeTrunkEntity{};
		std::string runtimeStatus;

		// 時計UI（毎フレーム計算。保存しない）
		// mode 0 = 次の変化までの残り / 1 = 満開後の超過分
		int runtimeClockMode = 0;
		float runtimeClockArcStart01 = 0.0f;
		float runtimeClockArcLength01 = 0.0f;
		int runtimeClockDays = 0;
		std::array<float, 3> runtimeClockMarkers{ -1.0f, -1.0f, -1.0f };
		float runtimeHoursToNextChange = 0.0f;
		float runtimeOverflowHours = 0.0f;
		// 巻き戻しで前の姿へ戻る時刻（直前の変化点）。-1 = 24時間以内に無い。
		// 弧の長さは「直前の変化点 → 今」。宝石の時期は戻った先の時期（0=成長中 / 2=満開）。
		float runtimeClockBackMarker01 = -1.0f;
		float runtimeClockBackLength01 = 0.0f;
		int runtimeClockBackPhase = 0;
		// 時計を出したい位置（今のモデルの上端）。段階が切り替わると一気に変わる。
		DirectX::XMFLOAT3 runtimeClockAnchor{ 0.0f, 0.0f, 0.0f };
		// 今見えているモデルの上端（ワールドのY）。時計は高さに上限があるので、背丈はこちらで読む。
		float runtimeModelTop = 0.0f;
		// 実際に出している位置。上の位置へ実時間でなめらかに寄せるので、切り替わりで跳ねない。
		DirectX::XMFLOAT3 runtimeClockAnchorSmoothed{ 0.0f, 0.0f, 0.0f };
		bool runtimeClockAnchorSmoothedValid = false;
		bool runtimeClockReady = false;

		enum class TransitionPhase : int
		{
			None = 0,
			// 旧段階が球へ縮んでいる途中。
			Out = 1,
			// 新段階が球から元の形へ戻っている途中。
			In = 2,
		};

		int StageCountSafe() const { return std::clamp(stageCount, 1, kMaxStages); }
		bool UsesStageModels() const { return stageSource == static_cast<int>(StageSource::Models); }

		float StageStartProgress(int stage) const
		{
			return stageThresholds[static_cast<size_t>(std::clamp(stage, 0, kMaxStages - 1))];
		}

		// 段階の終わり。最後の段階は満開（1）まで。
		float StageEndProgress(int stage) const
		{
			const int next = stage + 1;
			if (next >= StageCountSafe()) return 1.0f;
			return stageThresholds[static_cast<size_t>(next)];
		}

		// 段階の区間の中で、どこまで進んだか（0〜1）。
		float ResolveStageLocalProgress(int stage, float progress) const
		{
			const float start = StageStartProgress(stage);
			const float end = StageEndProgress(stage);
			if (end - start <= 1.0e-4f) return progress >= start ? 1.0f : 0.0f;
			return std::clamp((progress - start) / (end - start), 0.0f, 1.0f);
		}

		DirectX::XMFLOAT3 ResolveStageScale(int stage, float progress) const
		{
			const size_t index = static_cast<size_t>(std::clamp(stage, 0, kMaxStages - 1));
			const float t = ResolveStageLocalProgress(stage, progress);
			const DirectX::XMFLOAT3& a = stageStartScale[index];
			const DirectX::XMFLOAT3& b = stageEndScale[index];
			return { a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t };
		}

		static DirectX::XMFLOAT3 LerpScale(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b, float t)
		{
			return { a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t };
		}

		static float Ease01(float t, int mode)
		{
			t = std::clamp(t, 0.0f, 1.0f);
			switch (static_cast<EaseMode>(std::clamp(mode, 0, 2)))
			{
			case EaseMode::SmoothStep:   return t * t * (3.0f - 2.0f * t);
			case EaseMode::SmootherStep: return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
			case EaseMode::Linear:
			default:                     return t;
			}
		}

		// 累計時間から生の成長度を出す。イージングはまだ掛けない。
		float ResolveRawProgress() const
		{
			const float span = (std::max)(growthHours, 0.0001f);
			const float grown = runtimeAccumulatedHours - startDelayHours;
			return std::clamp(grown / span, 0.0f, 1.0f);
		}

		// 見た目に使う成長度。
		float ResolveProgress() const
		{
			return Ease01(ResolveRawProgress(), easeMode);
		}

		// 成長度から段階の添字を出す。しきい値は昇順の想定。
		int ResolveStage(float progress) const
		{
			const int count = StageCountSafe();
			int stage = 0;
			for (int i = 0; i < count; ++i)
			{
				if (progress >= stageThresholds[static_cast<size_t>(i)]) stage = i;
			}
			return stage;
		}

		// 成長度を直接指定する。Node Functionとデバッグから使う。
		// 見た目の成長度（イージング後）が t になる生の成長度。しきい値を時間へ直すのに使う。
		float RawProgressForEased(float t) const
		{
			t = std::clamp(t, 0.0f, 1.0f);
			float lo = 0.0f, hi = 1.0f;
			for (int i = 0; i < 24; ++i)
			{
				const float mid = (lo + hi) * 0.5f;
				if (Ease01(mid, easeMode) < t) lo = mid; else hi = mid;
			}
			return hi;
		}

		// 累計時間で見た、満開になる時点。
		float FullGrownHours() const { return startDelayHours + (std::max)(growthHours, 0.0001f); }

		// Play開始時点の累計時間。芽が出る時刻（sproutAtHours）が -8 なら、開始時点で8時間育っている。
		float PlayStartAccumulatedHours() const { return startDelayHours - sproutAtHours; }
		// 累計時間 → Play開始からの時刻（エディタの表示用。表の「いつ」と同じ物差し）。
		float ToHoursFromPlayStart(float accumulated) const { return accumulated - PlayStartAccumulatedHours(); }

		// 開始時刻より前へ巻き戻したぶんは、0で止めずに負の値として貯める。
		// 0で止めると、その後に時間を進めた時に戻した分だけ早く育ち、変化する時刻がずれる。
		static constexpr float kMaxRewindDebtHours = 24.0f * 60.0f;
		float MinAccumulatedHours() const { return -kMaxRewindDebtHours; }
		// 最後の変化（満開 / 枯れ木）の後も、開始前と同じだけ（60日）貯める。
		// ここで止めると、止めた後に進めた時間のぶん時刻と姿がずれる。
		float MaxAccumulatedHours() const
		{
			const float lastChange = WitherUsable() ? WitherStartHours() : FullGrownHours();
			return lastChange + kMaxRewindDebtHours;
		}

		// ---- 枯れる ----
		bool WitherUsable() const
		{
			return enableWither && driveStageEntities && UsesStageModels() && !witherModelPath.empty();
		}
		// 枯れ木は「最後の段階の次」の表示段階として扱う。
		int WitherStageIndex() const { return StageCountSafe(); }
		bool IsWitherStage(int stage) const { return WitherUsable() && stage == WitherStageIndex(); }
		// 表示段階の数（枯れ木を含む）。
		int DisplayStageCount() const { return StageCountSafe() + (WitherUsable() ? 1 : 0); }
		float WitherStartHours() const { return FullGrownHours() + witherDelayHours; }
		// 枯れたら実時間ですぐ縮むので、時刻で見た「枯れの終わり」は枯れ始めと同じ。
		float WitherEndHours() const { return WitherStartHours(); }
		// 累計時間から枯れているかを出す。枯れていれば 1、いなければ -1。
		float ResolveWitherT() const
		{
			if (!WitherUsable() || runtimeAccumulatedHours < WitherStartHours()) return -1.0f;
			return 1.0f;
		}
		DirectX::XMFLOAT3 ResolveWitherScale(float shrink01) const
		{
			return LerpScale(witherStartScale, witherEndScale, Ease01(shrink01, witherEaseMode));
		}
		bool UsesPopTransition() const
		{
			return UsesStageModels() && stageTransition == static_cast<int>(StageTransition::Pop);
		}

		void SetProgress(float progress)
		{
			progress = std::clamp(progress, 0.0f, 1.0f);
			runtimeAccumulatedHours = startDelayHours + progress * (std::max)(growthHours, 0.0001f);
		}

		void Sanitize();

		// ---- Play中の編集を停止後へ持ち帰る ----
		// Editor の Play 停止は開始前のスナップショットへ戻すため、Play中に Inspector で変えた
		// 値は普通は消える。木の時間は Play しながら合わせることが多いので、Play中に変えた
		// 保存値をここに控え、停止後の最初の EditorPreview で書き戻して Undo にも積む。
		static void RememberPlayEdit(World& world, Entity entity, const Json& data);
		static bool HasPendingPlayEdits();
		// 名前（と Entity index）が一致する控えを取り出す。見つかったら消す。
		static bool TakePlayEdit(const std::string& name, uint32_t index, Json& outData);
		static void ClearPlayEdits();

		void ExposeToEditor() override;
		void SaveData(Json& json) const override;
		void LoadData(const Json& json) override;
		void LoadStageSettings(const Json& json);
		void ResetRuntimeState();
	};
}

void Register_cmp_TreeGrowth(HotReload::HostContext& host, HotReload::SceneContext& scene);
