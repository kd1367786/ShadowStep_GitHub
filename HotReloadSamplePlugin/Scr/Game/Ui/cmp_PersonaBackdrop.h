#pragma once

#include <algorithm>
#include <cmath>
#include <string>

#include <DirectXMath.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
	// 全画面の平面グラフィック背景。
	//
	// 斜めストライプ・ハーフトーン・放射バーストを別速度で流し、
	// 3D背景の代わりに画面を作る。cmp_SpriteRenderer より前に描くので、
	// シーンに置いた2D UIはこの上へ普通に乗る。
	//
	// 描画物を持つのはこのコンポーネント1つだけでよい。
	// シーンには空のEntityを1つ置いて、これを付けるだけで背景になる。
	struct cmp_PersonaBackdrop final : public IComponent
	{
		bool enabled = true;

		// 画面をどれだけ覆うか。1で後ろの3D描画を完全に隠す。
		// 3Dのオブジェクトを見せたい時は下げるか、Hole Radius で中心を抜く。
		float opacity = 1.0f;

		// ---- 斜めストライプ ----
		float stripeAngleDegrees = -22.0f;
		// 帯1本ぶんの幅。画面の高さを1とした比率。
		float stripeWidth = 0.24f;
		float stripeScrollSpeed = 0.055f;
		// 帯の縁のぼけ幅。小さいほど版画のようにパキッと切れる。
		float stripeSoftness = 0.06f;
		float stripeStrength = 1.0f;

		// ---- ハーフトーン ----
		float halftoneScale = 26.0f;
		float halftoneStrength = 0.55f;
		float halftoneScrollSpeed = 0.09f;

		// ---- 放射バースト ----
		float burstStrength = 0.45f;
		float burstSpinSpeed = 0.10f;
		// 画面中心を原点、縦を1とした座標。選択中の主役と逆側へ置くと視線が流れる。
		float burstCenterX = -0.18f;
		float burstCenterY = 0.06f;
		float rayCount = 14.0f;

		// ---- 仕上げ ----
		float vignetteStrength = 0.55f;
		float grainStrength = 0.035f;

		// ---- 中心の抜き ----
		// 後ろの3Dを丸く覗かせる。0なら抜かない。
		float holeRadius = 0.0f;
		float holeSoftness = 0.18f;

		// ---- 斜めの窓 ----
		// 画面を横切る傾いた帯だけ抜いて、後ろの3Dを覗かせる。0なら窓なし。
		// 寸法は画面の高さを1とした比率。Center Y は+で下へ動く。
		float windowHalfHeight = 0.0f;
		float windowCenterY = 0.0f;
		float windowAngleDegrees = -6.0f;
		float windowSoftness = 0.003f;
		// 窓の上下に出す縁の太さ。Flash Color で塗る。
		float windowEdgeWidth = 0.012f;
		// 縁のギザギザの深さ。0でまっすぐ。
		float windowJag = 0.0f;
		// 窓の中へ Accent Color を薄く乗せる量。0で素通し。
		float windowTintStrength = 0.25f;

		// ---- ステージセレクト連動 ----
		// 同じシーンの cmp_StageSelectCarousel の選択変更で輪、
		// cmp_StageSelectDomeTransition の決定でフラッシュを出す。
		bool reactToStageSelect = true;
		// 決定演出でドームが広がる間、背景を開いて消していく。
		// 残したままだと、広がるドームが窓の外で背景に隠れてしまう。
		bool openOnStageTransition = true;
		float transitionOpenSeconds = 0.45f;

		// ---- 反応演出 ----
		// 選択が変わった時に走る輪と、決定時のフラッシュ。
		// 外から1を入れるだけで、減衰はこのコンポーネントが持つ。
		float selectionKickSeconds = 0.42f;
		float flashSeconds = 0.22f;

		DirectX::XMFLOAT4 backColor{ 0.055f, 0.020f, 0.035f, 1.0f };
		DirectX::XMFLOAT4 stripeColor{ 0.85f, 0.055f, 0.085f, 1.0f };
		DirectX::XMFLOAT4 halftoneColor{ 0.10f, 0.030f, 0.045f, 1.0f };
		DirectX::XMFLOAT4 accentColor{ 1.00f, 0.20f, 0.16f, 1.0f };
		DirectX::XMFLOAT4 flashColor{ 1.00f, 0.97f, 0.92f, 1.0f };

		// ---- 光と影の切り抜き ----
		// ゴーストのモデルをその場で別の描画先へ描き（ModelCaptureRenderer）、
		// 光の帯・壁の影・下端の帯と一緒に平面の版面として組む。アニメーションもそのまま動く。
		// 座標は背景と同じく画面中心が原点、縦を1、+Yが下。
		bool cutInEnabled = false;

		// ---- ふれあい ----
		// つつく・なでる・ぐるぐる・放置で眠る、などに反応する（PersonaGhostBrain）。
		// 3Dモデルでは、気分ごとにモーションを切り替え、カメラを回してカーソルの方へ向かせる。
		bool interactionEnabled = true;
		// 気分ごとに重ねるモーション。待機に回転だけを重ねる。モデルに無い名前なら重ねない。
		std::string pokeAnimation = "Damage";      // つつかれた（1回）
		std::string grumpyAnimation = "Attack1";   // ぷんぷん
		// なでられ中・目が回った間ずっと重ねるもの。空なら重ねず、体の揺れ（PersonaGhostBrain）だけで表す。
		// StageClear / Attack1 はルートごと170°以上回るので、ずっと重ねるものには使わない。
		std::string pettedAnimation = "Pet";
		std::string dizzyAnimation = "";
		// なでている手に合わせて頭を傾けるもの。再生位置を手の左右の位置として使う（先頭: 左端 / 末尾: 右端）。
		std::string strokeAnimation = "PetStroke";
		// 手と頭の傾きが逆に見える時だけ ON にする。
		bool mirrorStrokeDirection = false;
		// 手に合わせて傾く強さ。1 で喜ぶ揺れ（Pet）を全部上書き、小さいほど喜ぶ揺れが透けて見える。
		float strokeWeight = 0.6f;
		// なでた手の軌跡の色
		DirectX::XMFLOAT4 trailColor{ 0.86f, 0.74f, 1.0f, 1.0f };
		// 追加で読み込むモーション（アニメーションだけの glTF）。"Pet"（なでられ）が入っている。
		// 作り方は同じフォルダの make_pet_animation.py。空なら読み込まない。
		std::string extraAnimationPath = "Asset/Model/MyGame/キャラクター/ダウンロードアセット/gost/Gost2_Pet.gltf";
		// カーソルの方へ向く角度（顔の向き1.0あたり）。
		float gazeYawDegrees = 30.0f;
		float gazePitchDegrees = 10.0f;
		// 右下の操作案内に「ふれあう」を出す（sys_StageSelectHud）。
		bool showInteractionHint = true;
		// なでた時に昇る人魂の色
		DirectX::XMFLOAT4 heartColor{ 0.72f, 0.55f, 1.0f, 1.0f };
		DirectX::XMFLOAT4 sparkleColor{ 1.0f, 0.95f, 0.72f, 1.0f };
		float interactionSeVolume = 0.6f;
		std::string cutInModelPath = "Asset/Model/MyGame/キャラクター/ダウンロードアセット/gost/Gost2.gltf";
		// 待機・選択切り替え・決定で流すモーション名。モデルに無ければ何も流さない。
		std::string cutInIdleAnimation = "Idle";
		std::string cutInKickAnimation = "Move";
		std::string cutInConfirmAnimation = "StageStart";

		float cutInOpacity = 1.0f;

		// モデルを見るカメラ。Yaw 0 でモデルの正面（-Z側）から見る。
		float captureYawDegrees = -25.0f;
		float capturePitchDegrees = 8.0f;
		float captureResolution = 1024.0f;

		// 描いた正方形を置く場所。高さはその一辺。
		DirectX::XMFLOAT2 ghostCenter{ -0.58f, -0.11f };
		float ghostHeight = 0.46f;
		float ghostRotationDegrees = 4.0f;

		// ふわふわ浮く量と速さ。ゴーストなので止めない。
		float ghostBobAmplitude = 0.01f;
		float ghostBobHz = 0.35f;
		float ghostSwayDegrees = 1.5f;
		// シーンに入った時に左から滑り込む時間。0で最初から置いておく。
		float ghostIntroSeconds = 0.55f;
		// 選択を変えた時に進む向きへ跳ねる量。
		float ghostKickDistance = 0.05f;
		float trailStrength = 0.65f;

		// 光源の位置。主役の画面上の陰影も、この位置から当たるように描く。
		DirectX::XMFLOAT2 sunPosition{ -1.35f, 0.02f };
		float beamHalfAngleDegrees = 10.0f;
		float beamStrength = 0.24f;
		float beamSlats = 1.0f;
		float windowBeamKeep = 0.2f;

		// 壁の影。光源→主役の向きへこの距離だけ先に落とす。Offset で微調整する。
		float echoDistance = 1.0f;
		DirectX::XMFLOAT2 echoOffset{ -0.05f, 0.12f };
		float echoHeight = 0.9f;
		float echoRotationDegrees = -6.0f;
		float echoStrength = 0.8f;
		float echoWindowKeep = 0.22f;

		// 文字の下敷き。窓の下縁より下を模様の無い1色で塗る（ステージセレクトの文字は sys_GameMenu が描く）。
		// Calm Start〜End の高さで、光の帯と壁の影を消していく。下の文字の後ろを静かにするため。
		// 上辺は水平。文字（横一列）と線が交差しないように、情報の列と区切り線の間へ置く。
		float plateTop = 0.392f;
		float plateLineWidth = 0.0035f;
		float plateStrength = 1.0f;
		float calmStart = 0.10f;
		float calmEnd = 0.22f;

		// 階調。Ink は地の明るさ、Dark/Light は光の当たり具合で切る。
		float inkThreshold = 0.16f;
		float darkThreshold = 0.56f;
		float lightThreshold = 0.8f;
		float cutInHalftoneScale = 150.0f;
		float fresnelRim = 0.6f;

		float outlineWidth = 0.009f;
		float rimWidth = 0.01f;
		DirectX::XMFLOAT2 dropOffset{ 0.03f, -0.012f };
		float dropStrength = 1.0f;

		DirectX::XMFLOAT4 plateColor{ 0.02f, 0.008f, 0.045f, 1.0f };
		DirectX::XMFLOAT4 ghostInkColor{ 0.03f, 0.015f, 0.07f, 1.0f };
		DirectX::XMFLOAT4 ghostDarkColor{ 0.16f, 0.1f, 0.34f, 1.0f };
		DirectX::XMFLOAT4 ghostMidColor{ 0.5f, 0.42f, 0.8f, 1.0f };
		DirectX::XMFLOAT4 ghostLightColor{ 0.94f, 0.92f, 1.0f, 1.0f };
		DirectX::XMFLOAT4 outlineColor{ 1.0f, 1.0f, 1.0f, 1.0f };
		DirectX::XMFLOAT4 rimColor{ 1.0f, 0.88f, 0.6f, 1.0f };
		DirectX::XMFLOAT4 dropColor{ 0.45f, 0.12f, 0.95f, 1.0f };
		DirectX::XMFLOAT4 beamColor{ 1.0f, 0.86f, 0.58f, 1.0f };
		DirectX::XMFLOAT4 echoColor{ 0.008f, 0.004f, 0.02f, 1.0f };

		// ---- ワールド切り替えの影 ----
		// 主役が足元の影へ沈み、影が画面を覆い、新しいワールドで影から出てくる。
		// 時間割は cmp_StageSelectCarousel::EvaluateWorldShadow。OFFにすると sys_GameMenu の帯の演出に戻る。
		bool worldSwitchShadow = true;
		// ON の間、ワールド切り替えの影を繰り返し流す（調整用）。実際のワールドは切り替えない。
		bool previewWorldSwitchLoop = false;
		// 沈む深さ（Ghost Height に対する倍率）。描いた正方形には余白があり、足元は下端より少し上にある。
		// 1 だとモーションや浮遊の揺れで角の先が面の上に残るので、余裕を持たせる。
		float sinkDepth = 1.3f;
		DirectX::XMFLOAT4 floodColor{ 0.012f, 0.004f, 0.030f, 1.0f };

		// ---- Runtime only. 保存しない。----
		// ワールド切り替えの影の今の状態。水晶と文字の側がこれを読んで、影に合わせて消える。
		bool runtimeFloodActive = false;
		// 「Test World Switch」で1回だけ流す時の経過秒。負で無し。
		float runtimePreviewSwitchTime = -1.0f;
		float runtimeFloodAmount = 0.0f;   // 0..1 画面を覆った量
		float runtimeFloodRadius = 0.0f;   // 今の半径（画面の縦を1）
		DirectX::XMFLOAT2 runtimeFloodOrigin{ 0.0f, 0.0f };
		float runtimeShadowSink = 0.0f;
		float runtimeShadowPool = 0.0f;
		float runtimeShadowRipple = -1.0f;
		// 選択が進んだ向き。+1で右、-1で左。残像と跳ねる向きに使う。
		float runtimeKickDirection = 1.0f;
		float runtimeTime = 0.0f;
		// 1で押した瞬間、0で演出終わり。sys側が毎フレーム0へ落とす。
		float runtimeSelectionKick = 0.0f;
		float runtimeFlash = 0.0f;
		// 決定演出で背景を開く進み。0で通常、1で完全に開いて見えない。
		float runtimeTransitionOpen = 0.0f;
		int runtimeLastCarouselIndex = -1;
		bool runtimeTransitionWasRunning = false;
		// エディタのテストボタン。sys 側が読んで0/-1へ戻す。
		bool runtimeDebugPoke = false;
		bool runtimeDebugPet = false;
		int runtimeDebugMood = -1;   // PersonaGhostBrain::Mood
		// 今の気分（表示用）。
		int runtimeGhostMood = 0;
		// カーソルがゴーストに重なっている / ゴーストを押している。
		// ステージセレクトのドラッグが、ゴーストへの「ふれあい」を横取りしないために見る。
		bool runtimeGhostPointerOver = false;
		bool runtimeGhostPressed = false;

		// 選択切り替えの輪を出す。NodeGraphなどから叩く。
		void TriggerSelectionKick() { runtimeSelectionKick = 1.0f; }
		// 決定フラッシュを出す。
		void TriggerFlash() { runtimeFlash = 1.0f; }

		void Sanitize();

		void ExposeToEditor() override;
		void EditorBackdrop_Pattern();
		void EditorBackdrop_WindowAndReaction();
		void EditorBackdrop_Colors();
		void EditorBackdrop_CutIn();
		void EditorBackdrop_Interaction();
		void SaveData(Json& json) const override;
		void LoadData(const Json& json) override;
	};
}

void Register_cmp_PersonaBackdrop(HotReload::HostContext& host, HotReload::SceneContext& scene);
