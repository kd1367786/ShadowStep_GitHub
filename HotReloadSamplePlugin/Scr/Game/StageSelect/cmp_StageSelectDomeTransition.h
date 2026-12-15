#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>

#include <DirectXMath.h>
#include <imgui.h>
#include <imgui_stdlib.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

// ステージセレクトの決定演出。
//
// 流れ:
//   Enterで決定
//     -> 選択中のドームが一度ふくらみ、回りながらカメラへ迫って画面いっぱいまで広がる (Select モード / FadeOut)
//     -> 迫り切る直前に、水晶に映していたステージの絵が白い光と一緒に画面いっぱいに張られ、
//        少しの間ゆっくり寄りながら見せる                                         (Select モード / FadeOut)
//     -> 同じ絵のまま、ステージビュー画面へ切り替わってロードが進む              (StageView モード / Loading)
//     -> ロードが終わるとステージ本編へ抜ける                                    (StageView モード / FadeIn)
//   絵は Sprite2D で描く（ImGui の覆いは、ロード画面の絵の上に残って画面を塞ぐため使わない）。
//
// 1つのコンポーネントを2箇所へ置いて使う。
//
//   Mode::Select
//     ステージセレクトのcmp_StageSelectCarouselと同じEntityに付ける。
//     Enterのラッチを拾い、ドームの拡大とSceneTransitionの要求を担当する。
//
//   Mode::StageView
//     stageViewSceneJsonPath で指定したロード演出World(lod_*.json)のルートに付ける。
//     ロード中の画面を描き、抜ける演出まで終わったらSceneManagerへ終了を伝える。
//
// ドーム本体はシーンに置いてあるモデルEntityをそのまま使う。
// どのEntityを動かすかはcmp_StageSelectCarousel側のdomeEntityNamesに従うので、
// ドームのモデル・マテリアル・演出コンポーネントはこれまで通り自由に組める。
namespace ECS
{
struct cmp_StageSelectDomeTransition final : public ECS::IComponent
{
	static constexpr int kMaxEntries = 8;

	enum class Mode : int
	{
		Select = 0,
		StageView = 1,
	};

	enum class Ease : int
	{
		Linear = 0,
		SmoothStep = 1,
		Sine = 2,
		// 手前へ来るほど加速する。ドームが顔へ迫ってくる勢いを出したい時に使う。
		ExpoIn = 3,
	};

	// 決定したステージの行き先。添字はcmp_StageSelectCarouselのステージ番号と揃える。
	struct Destination
	{
		bool enabled = true;
		std::string sceneKey = "scn_Game";
		std::string sceneJsonPath;
		// ステージビュー画面に出す文字。空欄ならCarousel側のentryLabelsを使う。
		std::string viewTitle;
		std::string viewSubtitle;
		// ロード画面の背景に出す絵。ドームに貼ったステージビューのテクスチャを指定すると、
		// 覆い切った画がそのままロード画面へ引き継がれて見える。
		std::string viewImagePath;
	};

	bool enabled = true;
	Mode mode = Mode::Select;

	// ---- Select モード ----

	// cmp_StageSelectCarouselを持つEntity名。空欄ならこのEntity自身。
	std::string carouselEntityName;

	std::array<Destination, kMaxEntries> destinations{};

	// ドームが広がりきるまでの秒数。
	float expandSeconds = 1.15f;
	// 広がりきってからロードへ進むまでの間。ステージの絵が画面に張られている時間。
	float coverHoldSeconds = 0.60f;
	// Expo Inは最後の一瞬まで小さいままで、迫ってくるのが見えないので使わない。
	int expandEase = static_cast<int>(Ease::Sine);
	// 広がる間にドームへ足すY回転。0で回さない。
	float expandSpinDegrees = 160.0f;

	// 画面を覆う大きさを、カメラの画角とニアクリップから自動で決める。
	// OFFにするとmanualCoverRadius / manualCoverDistanceをそのまま使う。
	bool autoFitCoverage = true;
	// 自動計算の余裕。1.0で画面の四隅にちょうど接する。大きいほど深く覆う。
	float coverageSafety = 1.12f;
	// 覆い切った時のドーム前面とニアクリップの間隔の倍率。小さいと near で切り取られる。
	float nearMargin = 1.60f;
	// autoFitCoverage=OFF の時に使う最終半径とカメラからの距離。
	float manualCoverRadius = 1.00f;
	float manualCoverDistance = 1.60f;
	// ドームモデルのローカル半径。0ならモデルの境界球から自動で取る。
	float domeModelRadius = 0.0f;
	// 半球ドームは原点が底なので、画面の中心へ持ってくるぶんだけ狙いを上げる。
	// 半径に対する比率。0で原点、0.5で半球の中ほど。
	float domeAimHeightRatio = 0.50f;

	// ステージの絵を画面いっぱいに張り始める、拡大の進み具合（0〜1）。
	float imageTakeoverStart = 0.72f;
	// 張った絵をゆっくり寄せる速さ（1秒あたりの拡大率）。ロード画面でも同じ速さで寄り続ける。
	float imageZoomPerSecond = 0.035f;
	// 絵が張られる瞬間の白い光の強さ。0で出さない。
	float takeoverFlashStrength = 0.55f;

	// 古い覆い（ImGuiで単色を重ねる）。最前面に描かれ、ロード画面の絵まで塞いでしまうので既定はOFF。
	bool drawCoverOverlay = false;
	DirectX::XMFLOAT4 coverColor{ 0.03f, 0.05f, 0.09f, 1.0f };
	// 覆いを出し始める進行度。1.0で最後まで出さない。
	float coverOverlayStart = 0.74f;

	// ロード中に見せるステージビュー画面のScene JSON。
	// このJSONのルートへ Mode::StageView のこのコンポーネントを置いておく。
	std::string stageViewSceneJsonPath = "Data/SceneTransition/Loading/lod_StageView.json";
	// ステージビュー画面を最低限見せる秒数。ロードが速すぎて一瞬で消えるのを防ぐ。
	float stageViewMinSeconds = 1.20f;
	// ステージ本編へ抜ける時間。
	float stageViewOutSeconds = 0.45f;
	bool asyncCpuLoad = true;

	// ---- StageView モード ----

	// ロード画面が出るまでの時間。
	float stageViewInSeconds = 0.35f;
	// 同じEntityのcmp_SpriteRendererへ、Select側から渡されたステージビュー画像を流し込む。
	// 画面いっぱいに切り出して敷くので、テクスチャの縦横比は保たれる。
	bool driveStageViewImage = true;
	DirectX::XMFLOAT4 stageViewAccentColor{ 0.45f, 0.78f, 1.00f, 1.0f };
	bool showProgressBar = true;

	// ---- Runtime only. 保存しない。----
	enum class Step : int
	{
		Idle = 0,
		Expand = 1,
		Hold = 2,
		HandedOff = 3,
	};

	int runtimeStep = static_cast<int>(Step::Idle);
	int runtimeEntryIndex = -1;
	float runtimeTime = 0.0f;
	float runtimeProgress = 0.0f;
	float runtimeCoverAlpha = 0.0f;
	// ステージの絵を張る濃さと、その瞬間の白い光（Sprite2Dで描く）。
	float runtimeTakeoverAlpha = 0.0f;
	float runtimeFlash = 0.0f;
	std::string runtimeStatus = "Idle";
	// 拡大を始めた瞬間のドームの姿勢。ここから覆い位置へ、指定したEaseで一度だけ補間する。
	// 毎フレーム現在値から寄せる作りにすると、Ease曲線が指数の追従に化けてしまう。
	bool runtimeStartCaptured = false;
	DirectX::XMFLOAT3 runtimeStartPosition{ 0.0f, 0.0f, 0.0f };
	DirectX::XMFLOAT3 runtimeStartScale{ 1.0f, 1.0f, 1.0f };

	// StageView モード。
	float runtimeViewAlpha = 0.0f;
	bool runtimeViewFinished = false;
	// ステージビュー画像を敷けているか。敷けている間は背景の単色を重ねない。
	bool runtimeImageActive = false;

	void Sanitize()
	{
		mode = static_cast<Mode>(std::clamp(static_cast<int>(mode), 0, 1));
		expandEase = std::clamp(expandEase, 0, 3);
		if (!std::isfinite(expandSeconds)) expandSeconds = 0.90f;
		expandSeconds = std::clamp(expandSeconds, 0.05f, 10.0f);
		if (!std::isfinite(coverHoldSeconds)) coverHoldSeconds = 0.15f;
		coverHoldSeconds = std::clamp(coverHoldSeconds, 0.0f, 5.0f);
		if (!std::isfinite(expandSpinDegrees)) expandSpinDegrees = 0.0f;
		expandSpinDegrees = std::clamp(expandSpinDegrees, -3600.0f, 3600.0f);
		if (!std::isfinite(coverageSafety)) coverageSafety = 1.12f;
		coverageSafety = std::clamp(coverageSafety, 1.0f, 2.0f);
		if (!std::isfinite(nearMargin)) nearMargin = 1.60f;
		nearMargin = std::clamp(nearMargin, 1.05f, 20.0f);
		if (!std::isfinite(manualCoverRadius)) manualCoverRadius = 1.0f;
		manualCoverRadius = std::clamp(manualCoverRadius, 0.01f, 1000.0f);
		if (!std::isfinite(manualCoverDistance)) manualCoverDistance = 1.60f;
		manualCoverDistance = std::clamp(manualCoverDistance, 0.02f, 1000.0f);
		if (!std::isfinite(domeModelRadius)) domeModelRadius = 0.0f;
		domeModelRadius = std::clamp(domeModelRadius, 0.0f, 1000.0f);
		if (!std::isfinite(domeAimHeightRatio)) domeAimHeightRatio = 0.5f;
		domeAimHeightRatio = std::clamp(domeAimHeightRatio, -2.0f, 2.0f);
		if (!std::isfinite(imageTakeoverStart)) imageTakeoverStart = 0.72f;
		imageTakeoverStart = std::clamp(imageTakeoverStart, 0.0f, 0.99f);
		if (!std::isfinite(imageZoomPerSecond)) imageZoomPerSecond = 0.035f;
		imageZoomPerSecond = std::clamp(imageZoomPerSecond, 0.0f, 1.0f);
		if (!std::isfinite(takeoverFlashStrength)) takeoverFlashStrength = 0.55f;
		takeoverFlashStrength = std::clamp(takeoverFlashStrength, 0.0f, 1.0f);
		if (!std::isfinite(coverOverlayStart)) coverOverlayStart = 0.74f;
		coverOverlayStart = std::clamp(coverOverlayStart, 0.0f, 1.0f);
		if (!std::isfinite(stageViewMinSeconds)) stageViewMinSeconds = 1.20f;
		stageViewMinSeconds = std::clamp(stageViewMinSeconds, 0.0f, 30.0f);
		if (!std::isfinite(stageViewOutSeconds)) stageViewOutSeconds = 0.45f;
		stageViewOutSeconds = std::clamp(stageViewOutSeconds, 0.05f, 10.0f);
		if (!std::isfinite(stageViewInSeconds)) stageViewInSeconds = 0.35f;
		stageViewInSeconds = std::clamp(stageViewInSeconds, 0.0f, 10.0f);
		runtimeStep = std::clamp(runtimeStep, 0, 3);
		runtimeEntryIndex = std::clamp(runtimeEntryIndex, -1, kMaxEntries - 1);
	}

	bool IsRunning() const
	{
		return runtimeStep != static_cast<int>(Step::Idle);
	}

	void ResetRuntime()
	{
		runtimeStep = static_cast<int>(Step::Idle);
		runtimeEntryIndex = -1;
		runtimeTime = 0.0f;
		runtimeProgress = 0.0f;
		runtimeCoverAlpha = 0.0f;
		runtimeTakeoverAlpha = 0.0f;
		runtimeFlash = 0.0f;
		runtimeStatus = "Idle";
		runtimeStartCaptured = false;
		runtimeStartPosition = { 0.0f, 0.0f, 0.0f };
		runtimeStartScale = { 1.0f, 1.0f, 1.0f };
		runtimeViewAlpha = 0.0f;
		runtimeViewFinished = false;
		runtimeImageActive = false;
	}

	void SaveData(Json& json) const override;

	void LoadData(const Json& json) override;

	void ExposeToEditor() override;

private:
	static void LoadColor(const Json& json, const char* key, DirectX::XMFLOAT4& target)
	{
		const auto it = json.find(key);
		if (it == json.end() || !it->is_array() || it->size() < 4) return;
		target.x = (*it)[0].get<float>();
		target.y = (*it)[1].get<float>();
		target.z = (*it)[2].get<float>();
		target.w = (*it)[3].get<float>();
	}
};
} // namespace ECS

// 旧コード向けの型名。保存データ・HotReload登録キーは変更しません。
using cmp_StageSelectDomeTransition = ECS::cmp_StageSelectDomeTransition;

void Register_cmp_StageSelectDomeTransition(HotReload::HostContext& host, HotReload::SceneContext& scene);
