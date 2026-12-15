#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>

#include <DirectXMath.h>
#include <imgui.h>
#include <imgui_stdlib.h>

#include "Framework/Core/Transform.h"

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

// ドーム並びのステージセレクト。
//
// ドームはカメラを囲む輪の上に並べる。選択中は画面の左寄りに大きく置き、
// 前のステージは左端から覗き、次のステージは右奥へ小さく引く。
// それより遠いものは画面の外なので出さない。
// 左右キーで輪が回り、ドームは常に円弧の上を滑って移動する。
//
// 輪の中心はこのEntityのTransform位置。カメラと同じ位置に置くと、
// ステージ間の角度がそのまま画面上の角度になるので構図を合わせやすい。
//
// このコンポーネント自身は描画物を持たない。domeEntityNames で指定した
// 「既にシーンに置いてあるドームEntity」のTransformを毎フレーム書き換えるだけなので、
// ドーム側のモデル・マテリアル・演出コンポーネントはそのまま自由に組める。
// ドームEntityは親を持たない想定。
namespace ECS
{
struct cmp_StageSelectCarousel final : public ECS::IComponent
{
	static constexpr int kMaxEntries = 8;

	bool enabled = true;
	// OFFにすると左右キー/決定を受け付けない。演出中や遷移中にノードから止められる。
	bool inputEnabled = true;
	// A/Dでも選択を動かす。既定はOFF。
	bool useAdKeys = false;

	int entryCount = 5;
	std::array<std::string, kMaxEntries> entryLabels{
		"ステージ1", "ステージ2", "ステージ3", "ステージ4",
		"ステージ5", "ステージ6", "ステージ7", "ステージ8"
	};
	// 手動ゲート。falseのステージは選択位置には来るが決定できない。
	std::array<bool, kMaxEntries> entryEnabled{
		true, true, true, true, true, true, true, true
	};
	// 並べるドームEntityの名前。空文字なら、その番号のドームは動かさない。
	std::array<std::string, kMaxEntries> domeEntityNames{
		"Dome1", "Dome2", "Dome3", "Dome4",
		"Dome5", "Dome6", "Dome7", "Dome8"
	};

	// CSVで決定可否を切り替える。読み方は2通り。
	//
	//   progressValueMeansLocked = false（既定）
	//     「前のステージをクリアしたか」を見る進行式。
	//     entryUnlockKeys[i] には1つ前のステージのキーを入れ、その行のClear列が1なら開放。
	//
	//   progressValueMeansLocked = true
	//     ロック列を直接見る方式。
	//     entryUnlockKeys[i] にはそのステージ自身のキーを入れ、その行の値が1ならロック。
	//
	// どちらもキーが空欄なら常に開放。行や列が見つからない時も開放側へ倒す。
	bool useProgressUnlocks = false;
	std::string progressCsvPath = "Data/CSV/World1_Clear.csv";
	std::string progressKeyColumn = "Stage";
	std::string progressClearColumn = "Clear 0:1";
	bool progressValueMeansLocked = false;
	std::array<std::string, kMaxEntries> entryUnlockKeys{};

	// ---- 構図（カメラを囲む輪 / 左右非対称） ----
	// 選択中を基準に、左へ行くほど手前で大きく、右へ行くほど奥で小さくする。
	// 左右で別々の値を持たせているので、鏡写しにはならない。

	// 選択中ドームまでの距離。中心がカメラなら、そのまま見かけの大きさを決める。
	// 小さくするほど選択中が手前に来て画面上で大きくなる。
	float ringRadius = 5.60f;
	// 輪の中心から見たドームの高さ。中心をカメラに合わせるなら、カメラの高さぶん下げる。
	// 距離が変わっても高さは変えないので、手前のドームほど画面の下に来る。
	float ringHeightOffset = -1.80f;
	// 輪全体の回転。マイナスで選択中が画面の左へ寄る。
	float ringYawOffsetDegrees = -24.0f;

	// 右（次のステージ側）: 遠く・小さく、大きく開いて引いていく。
	float rightAngleDegrees = 48.0f;
	float rightDepthScale = 1.45f;
	float rightScaleFalloff = 0.46f;

	// 左（前のステージ側）: カメラには近いが、モデル自体は選択中よりはっきり小さくする。
	// 距離だけ近くしてスケールを揃えると、見かけの大きさが選択中と並んでしまい主役が消える。
	// 角度は狭くとって画面の左端から一部だけ覗く形にする。広げすぎると完全に画面外へ出る。
	float leftAngleDegrees = 21.0f;
	float leftDepthScale = 0.78f;
	float leftScaleFalloff = 0.52f;

	// ドーム1個ぶんの基準スケール。モデルの大きさに合わせてここで揃える。
	// 実際に書き込まれるスケールは domeBaseScale * (下のスケール倍率) になる。
	Math::Vector3 domeBaseScale{ 1.00f, 1.00f, 1.00f };
	// 選択中ドームのスケール倍率。domeBaseScaleに掛ける。
	float selectedScale = 1.00f;
	// 選択の左右に何個まで見せるか。1なら「前のステージと次のステージだけ」。
	int visibleNeighbors = 1;

	// 端で止めずに一周させる。
	bool loopSelection = true;
	// 選択切り替えのスライド時間。
	float slideSeconds = 0.26f;
	// スライド終わりの行き過ぎ量。目標を一度追い越してから戻る量を決める。
	// 0で行き過ぎなし（従来の指数補間と同じ、目標へ下から漸近するだけの動き）。
	// 1.7前後でカードを弾いたような詰まった動きになり、短いslideSecondsでも手応えが出る。
	float slideOvershoot = 1.70f;
	// Play中でなくても構図をプレビューする。OFFにするとEditor中はドームのTransformに触らない。
	bool previewInEditor = true;

	// ---- ステージ名 ----
	// セレクトライン上に置いた cmp_StringRender のEntityを、担当ドームの投影位置へ動かす。
	// 横位置だけドームに追従し、縦はセレクトラインの高さで固定するので、名前はライン上を滑る。
	bool driveNameEntities = true;
	std::array<std::string, kMaxEntries> nameEntityNames{
		"ステージネーム1", "ステージネーム2", "ステージネーム3", "ステージネーム4",
		"ステージネーム5", "ステージネーム6", "ステージネーム7", "ステージネーム8"
	};
	// Sprite2Dと同じ座標系での縦位置。画面中心が原点、1単位=1px、+Yが上。
	float nameBarY = 255.0f;
	float nameOffsetX = 0.0f;
	// Transform Scale。選択中と、選択から1つ離れた時の値。
	float nameSelectedScale = 1.00f;
	float nameNeighborScale = 0.62f;
	// entryLabels で cmp_StringRender の文字を上書きする。
	// OFFなら各Entityにシーンで書いた文字（"Stage:1-1" など）をそのまま使う。
	bool nameOverrideText = false;

	// ---- ロック表示 ----
	// 選択中のステージが未開放の時だけ、鎖と錠前を表示する。
	// シーンに置いたUI Entity（鎖のリンクと錠前のスプライト）は「配置の型」として使い、
	// Play中はそのTransformを基準に、sys_StageSelectLockFx が縁取り・影・動き付きで描き直す。
	// （シーンのスプライト自体はPlay中は非表示。Editorでは従来どおりそのまま見えるので配置を調整できる）
	bool driveLockUi = true;
	std::string lockUiEntityName = "ステージロックUI";
	// 錠前のEntity。これ以外の配下スプライトは鎖として扱う。
	// 鎖は親Entity（「鎖1本」など）ごとに1本の鎖としてまとめ、親のローカルX方向を鎖の向きとして扱う。
	std::string lockPadlockEntityName = "錠前";

	// 施錠/解除の時間。施錠はじっくり、解除は素早く。
	//   施錠: 鎖が画面の外から飛び込んで交差点で噛み合う → 錠前が上から落ちて「ガチャン」
	//   解除: 錠前が弾けて消え、鎖は来た方向へ引き戻される
	float lockInSeconds = 0.80f;
	float lockOutSeconds = 0.30f;
	// 施錠しきった時の不透明度。
	float lockChainAlpha = 1.00f;
	float lockPadlockAlpha = 1.00f;

	// 色（見たままの色 = sRGB で指定。描く時にリニアへ直す。HUD と同じ扱い）。
	// 背景（ワールドごとに紫・青緑・夕焼け・緑）と被らないよう、
	// 鎖は鋼の銀、錠前は金、どちらも暗い縁取りで背景から切り離す。
	DirectX::XMFLOAT4 lockChainColor{ 0.70f, 0.73f, 0.80f, 1.0f };
	DirectX::XMFLOAT4 lockPadlockColor{ 0.98f, 0.66f, 0.12f, 1.0f };
	DirectX::XMFLOAT4 lockOutlineColor{ 0.06f, 0.04f, 0.10f, 1.0f };
	// 錠前の後ろの光と、施錠の瞬間の閃光。
	DirectX::XMFLOAT4 lockGlowColor{ 1.00f, 0.62f, 0.16f, 1.0f };
	// 施錠中のステージで決定を押した時の、錠前の点滅色。
	DirectX::XMFLOAT4 lockDeniedColor{ 1.00f, 0.22f, 0.22f, 1.0f };
	// ONなら鎖を水晶に巻き付け、錠前を水晶の正面に吊る（シーンの鎖の並びは素材と色だけ使う）。
	// OFFなら従来どおり、シーンに置いた配置のまま平面に描く。
	bool lockWrapCrystal = true;
	// 巻き付ける鎖の傾き（画面の水平からの角度）。2本を±この角度で交差させる。
	float lockWrapTiltDegrees = 38.0f;
	// 鎖のリンク1個の長さ。水晶の画面上の半径に対する比率。
	float lockWrapSegmentRatio = 0.34f;
	// 錠前の高さ。水晶の画面上の半径に対する比率。
	float lockWrapPadlockRatio = 0.66f;
	// 巻き付ける時の施錠/解除の時間。鎖が画面の外から飛んで来て球を回り込むので、平面の時より長めに取る。
	float lockWrapInSeconds = 1.60f;
	float lockWrapOutSeconds = 0.60f;
	// 錠前から離れた鎖は薄くして消す（画面px）。画面の端まで伸びた鎖が、
	// 左下のステージ情報や操作説明の文字に重なって読めなくなるのを防ぐ。開始 >= 終了ならフェードしない。
	float lockChainFadeStart = 300.0f;
	float lockChainFadeEnd = 520.0f;
	// 縁取りの太さ（画面px）と、落ち影のずれ（画面px、+Yが上）。
	float lockOutlinePixels = 3.0f;
	float lockShadowOffsetX = 6.0f;
	float lockShadowOffsetY = -8.0f;
	float lockShadowAlpha = 0.45f;
	// 施錠中、鎖の上を光が流れる周期（秒）。0で流さない。
	float lockGlintPeriod = 2.6f;

	std::string hint = "左右キー: ステージ選択   Enter: 決定";

	// ---- ワールド切り替え ----
	// ONなら Q / E（↑ / ↓、パッドの LB / RB）でワールドを切り替える。
	// ワールドは Data/Stage/scn_Stage<W>-1.json がある数だけ自動で並び、
	// ラベル・進行CSV・開放条件・行き先・ドームの絵（stagePreviewFolder/Stage<W>-<N>.png）を差し替える。
	// 開放条件: ステージNは1つ前のステージのクリアで開放。ワールドWは1つ前のワールドの最後のステージのクリアで開放。
	bool worldSwitchEnabled = true;
	std::string stagePreviewFolder = "Asset/Texture/MyGame/Stageview";

	// ---- 水晶の見た目 ----
	// ドームの水晶パーツの真上へ、専用シェーダーの水晶玉を重ねて描く（sys_StageSelectCrystalFx）。
	// 球メッシュのUVへ画像を巻くと魚眼のように歪み、正面に画像の一部しか来ないため、
	// 中の景色は「球の中心に立てた板」を屈折したレイで覗く形で描く（中央は正立、縁へ行くほど寄る）。
	// 映す画像は、ドームのパーツ上書きに入っているステージビュー画像（SetDomePreviewが書く）をそのまま使う。
	bool crystalEnabled = true;
	// ONならモデルの水晶パーツ（ノード名に crystal / 水晶 を含む、無ければステージ画像を貼ったパーツ）から
	// 中心と半径を自動で取る。OFFなら下の手動値（ドームEntityのローカル座標）を使う。
	bool crystalAutoFit = true;
	// 2Dは描いた後に最終の露出とACESトーンマップを通るため、そのままだと白っぽく浅くなる。
	// ONなら水晶だけその分を打ち消して、シェーダーで作った色がそのまま画面に出るようにする。
	bool crystalCompensateTonemap = true;
	Math::Vector3 crystalLocalCenter{ 0.0f, 5.7764f, 0.0f };
	float crystalLocalRadius = 3.3258f;
	// メッシュの輪郭（多角形）を確実に覆うための半径の倍率。
	float crystalRadiusScale = 1.006f;
	// メッシュの水晶パーツを消して、シェーダーの水晶だけを見せる。
	// 消さないと、水晶を小さくしたり台座へ座らせた時に元の大きな球がはみ出る。
	bool crystalHideMesh = true;
	// モデルの水晶に対する大きさ。元の球は台座より大きく頭でっかちに見えるので一回り小さくする。
	float crystalSizeScale = 0.84f;
	// ONなら台座の上面に座らせる（元のモデルは台座から少し浮いている）。
	bool crystalSeatOnBase = true;
	// 台座（Dome.gltf の円柱）の上面の高さと半径。ドームEntityのローカル座標。
	float crystalBaseTopLocalY = 2.11f;
	float crystalBaseRadiusLocal = 3.12f;
	// 台座の上面に落とす接地の影と、水晶を通って集まった光の濃さ。
	float crystalContactShadow = 0.55f;
	float crystalBaseCaustic = 0.35f;
	// 1で「水晶の直径 = 画像の高さ」。大きいほど寄る。屈折で中央は IOR 倍ほど拡大されるので、
	// 1未満にして景色を広めに入れておくと、中央が寄りすぎず縁に周りの景色が回り込んで水晶らしくなる。
	float crystalImageZoom = 0.62f;
	float crystalImageBrightness = 1.00f;
	// 1で物理どおりの屈折。0にすると中の景色は全く歪まない（その代わりガラス玉らしさが消える）。
	float crystalRefraction = 1.00f;
	float crystalChromatic = 0.02f;
	float crystalIor = 1.30f;
	float crystalHighlight = 1.00f;
	float crystalEnvStrength = 1.00f;
	float crystalCaustic = 0.70f;
	float crystalSparkle = 0.50f;
	float crystalHalo = 0.20f;
	// 縁の厚みの帯（暗いガラスと、全反射で映る逆さまの小さな景色）の濃さ。
	float crystalEdgeDarken = 0.85f;
	// 中の景色の彩度とコントラストを上げる量。ガラス越しの景色が白っぽく浅く見えるのを防ぐ。
	float crystalVibrance = 0.50f;
	float crystalLockedBlur = 2.5f;
	// 選択した時に走る光の帯の秒数と、選択中に繰り返す間隔（0で繰り返さない）。
	float crystalSweepSeconds = 0.70f;
	float crystalSweepInterval = 5.0f;
	// 見たままの色（sRGB）。描く時にリニアへ直す。
	DirectX::XMFLOAT4 crystalGlassColor{ 0.155f, 0.27f, 0.40f, 1.0f };
	DirectX::XMFLOAT4 crystalGlowColor{ 0.76f, 0.93f, 1.00f, 1.0f };

	// ---- Runtime only. 保存しない。----
	int runtimeSelectedIndex = 0;
	// 施錠演出の進捗。0=解除、1=施錠。
	float runtimeLockProgress = 0.0f;
	bool runtimeLockInitialized = false;
	// 施錠へ向かっている途中ならtrue。解除は別の見せ方（錠前が弾ける）をするため向きを覚える。
	bool runtimeLockClosing = true;
	// 施錠演出の経過時間（光の流れや錠前の揺れに使う）。
	float runtimeLockTime = 0.0f;
	// 着地の「ガチャン」を1回だけ鳴らすための印。
	bool runtimeLockChainsLanded = false;
	bool runtimeLockPadlockLanded = false;
	// 揺れの強さ（0..1、時間で減る）と、決定を拒まれた時の揺さぶり（秒、減っていく）。
	float runtimeLockShake = 0.0f;
	float runtimeLockDenied = 0.0f;
	// 着地の閃光（0..1、時間で減る）。
	float runtimeLockFlash = 0.0f;
	// ワールド切り替えや決定演出の間は鎖ごと隠す。そのための表示量（0..1）。
	float runtimeLockPresence = 1.0f;
	// 実際に描画へ使う連続値。runtimeVisualTargetへ滑らかに追従する。
	float runtimeVisualIndex = 0.0f;
	// 連続値の目標。ループ時は押した方向へ±1ずつ動かすので、
	// 5→1でも輪が逆回りせず、そのまま前へ回り込む。
	float runtimeVisualTarget = 0.0f;
	bool runtimeVisualInitialized = false;
	// 行き過ぎ補間はtで進む必要があるため、スライド開始時の値と経過時間を持つ。
	// 目標が動くたびに現在値から引き直すので、連打しても位置が飛ばない。
	float runtimeSlideFrom = 0.0f;
	float runtimeSlideElapsed = 0.0f;
	std::array<bool, kMaxEntries> runtimeProgressUnlocked{
		true, true, true, true, true, true, true, true
	};
	// Enterで決定した瞬間のラッチ。cmp_StageSelectDomeTransitionが読み取ってクリアする。
	// ここで持たせておくと、決定演出側はNodeGraphを組まなくても決定を拾える。
	bool runtimeConfirmPending = false;
	int runtimeConfirmIndex = -1;
	// 決定後の遷移演出中。trueの間はドームのTransformとUIの主導権を演出側へ渡し、
	// 構図の再計算も入力も止める。演出が書いた位置とスケールを毎フレーム上書きしないため。
	bool runtimeLayoutSuspended = false;

	// ワールド切り替え（保存しない）
	int runtimeWorldIndex = 0;          // 0 = まだ決めていない
	int runtimeWorldCount = 0;
	int runtimeWorldRequest = 0;        // 切り替え先（0 = 無し）
	float runtimeWorldSwitchTime = -1.0f; // 切り替え演出の経過秒（負 = 無し）
	int runtimeWorldSwitchDir = 0;
	bool runtimeWorldLocked = false;

	// ---- ワールド切り替えの時間割 ----
	// 影に沈む → 影だけの画面でワールドを差し替える → 影から出てくる。
	// 背景（sys_PersonaBackdrop）・水晶・文字（sys_GameMenu）が同じ値を読んで動きをそろえる。
	static constexpr float kWorldSwapAt = 0.55f;
	static constexpr float kWorldEmergeAt = 0.70f;
	static constexpr float kWorldSwitchSeconds = 1.25f;

	struct WorldShadowPhase
	{
		bool active = false;
		// 影が画面へ広がった量。0で無し、1で画面全体。
		float flood = 0.0f;
		// 主役が足元の影だまりへ沈んだ量。0で通常、1で全身が沈んだ。
		float sink = 0.0f;
		// 足元の影だまりの大きさ。0..1
		float pool = 0.0f;
		// 主役が影の面へ触れた瞬間からの波紋。0..1（負なら無し）
		float ripple = -1.0f;
	};

	static WorldShadowPhase EvaluateWorldShadow(float t)
	{
		WorldShadowPhase p{};
		if (t < 0.0f) return p;
		p.active = true;
		auto sat = [](float v) { return std::clamp(v, 0.0f, 1.0f); };
		auto smooth = [&](float a, float b, float v) { const float x = sat((v - a) / (b - a)); return x * x * (3.0f - 2.0f * x); };
		if (t < kWorldSwapAt)
		{
			// 沈む: 影だまりが開き、主役が吸い込まれ、そこから影があふれて画面を覆う。
			const float a = t / kWorldSwapAt;
			p.pool = smooth(0.0f, 0.30f, a);
			const float s = sat((a - 0.08f) / 0.47f);
			p.sink = s * s * s;
			const float f = sat((a - 0.38f) / 0.62f);
			p.flood = f * f;
			p.ripple = sat((a - 0.30f) / 0.70f);
		}
		else if (t < kWorldEmergeAt)
		{
			// 影だけの画面。ここでワールドを差し替え、名前だけが浮かぶ。
			p.pool = 1.0f;
			p.sink = 1.0f;
			p.flood = 1.0f;
		}
		else
		{
			// 出る: 影が影だまりへ引いていき、主役が影の中から浮かび上がる。
			const float b = sat((t - kWorldEmergeAt) / (kWorldSwitchSeconds - kWorldEmergeAt));
			const float f = sat(b / 0.62f);
			p.flood = 1.0f - (1.0f - (1.0f - f) * (1.0f - f));
			const float r = sat((b - 0.30f) / 0.62f);
			// 少し行き過ぎてから落ち着く。
			const float c1 = 1.5f, c3 = c1 + 1.0f, u = r - 1.0f;
			p.sink = 1.0f - (1.0f + c3 * u * u * u + c1 * u * u);
			p.pool = 1.0f - smooth(0.70f, 1.0f, b);
			p.ripple = sat((b - 0.28f) / 0.72f);
		}
		return p;
	}
	std::array<bool, kMaxEntries> runtimeStageCleared{};

	// ステージをはじめてクリアして戻った時の「開放」の演出（保存しない）。
	// クリアしたステージから次のステージへ列が動き、鎖が巻き付いた水晶の鎖が砕けて開く。
	int runtimeUnlockFromIndex = -1;      // クリアしたステージ（列の添字）
	int runtimeUnlockIndex = -1;          // 開くステージ（列の添字。-1 = 無し）
	int runtimeUnlockWorld = 0;           // 最後のステージをクリアして開いたワールド（0 = 無し）
	float runtimeUnlockTime = -1.0f;      // 演出の経過秒（負 = 演出していない）
	float runtimeUnlockBreakAt = -1.0f;   // 鎖が砕けた時刻（負 = まだ）
	bool runtimeUnlockMoved = false;      // 次のステージへ列を動かしたか
	uint32_t runtimeUnlockSerial = 0;     // 鎖が砕けるたびに増える（HUD が音と文字を出す合図）
	std::string runtimeUnlockBanner;      // 「ステージ 1-3 開放！」など
	float runtimeUnlockBannerTime = -1.0f; // 文字を出してからの秒（負 = 出していない）

	bool UnlockPresentationActive() const { return runtimeUnlockTime >= 0.0f; }

	int EntryCountSafe() const { return std::clamp(entryCount, 1, kMaxEntries); }

	// ドームが1個しかないと輪が作れないため、その時だけループを落とす。
	bool LoopActive() const { return loopSelection && EntryCountSafe() >= 2; }

	void Sanitize()
	{
		entryCount = std::clamp(entryCount, 1, kMaxEntries);
		if (!std::isfinite(ringRadius)) ringRadius = 5.6f;
		ringRadius = std::clamp(ringRadius, 0.10f, 200.0f);
		if (!std::isfinite(ringHeightOffset)) ringHeightOffset = -1.8f;
		ringHeightOffset = std::clamp(ringHeightOffset, -100.0f, 100.0f);
		if (!std::isfinite(ringYawOffsetDegrees)) ringYawOffsetDegrees = 0.0f;
		ringYawOffsetDegrees = std::clamp(ringYawOffsetDegrees, -180.0f, 180.0f);
		if (!std::isfinite(rightAngleDegrees)) rightAngleDegrees = 48.0f;
		rightAngleDegrees = std::clamp(rightAngleDegrees, 2.0f, 170.0f);
		if (!std::isfinite(leftAngleDegrees)) leftAngleDegrees = 21.0f;
		leftAngleDegrees = std::clamp(leftAngleDegrees, 2.0f, 170.0f);
		if (!std::isfinite(rightDepthScale)) rightDepthScale = 1.45f;
		rightDepthScale = std::clamp(rightDepthScale, 0.20f, 5.00f);
		if (!std::isfinite(leftDepthScale)) leftDepthScale = 0.78f;
		leftDepthScale = std::clamp(leftDepthScale, 0.20f, 5.00f);
		if (!std::isfinite(rightScaleFalloff)) rightScaleFalloff = 0.46f;
		rightScaleFalloff = std::clamp(rightScaleFalloff, 0.05f, 2.00f);
		if (!std::isfinite(leftScaleFalloff)) leftScaleFalloff = 0.52f;
		leftScaleFalloff = std::clamp(leftScaleFalloff, 0.05f, 2.00f);
		if (!std::isfinite(selectedScale)) selectedScale = 1.0f;
		selectedScale = std::clamp(selectedScale, 0.01f, 20.0f);
		visibleNeighbors = std::clamp(visibleNeighbors, 0, kMaxEntries);
		if (!std::isfinite(slideSeconds)) slideSeconds = 0.26f;
		slideSeconds = std::clamp(slideSeconds, 0.0f, 2.0f);
		if (!std::isfinite(slideOvershoot)) slideOvershoot = 1.70f;
		slideOvershoot = std::clamp(slideOvershoot, 0.0f, 4.0f);
		if (!std::isfinite(runtimeSlideFrom)) runtimeSlideFrom = runtimeVisualIndex;
		if (!std::isfinite(runtimeSlideElapsed)) runtimeSlideElapsed = 0.0f;
		runtimeSlideElapsed = std::clamp(runtimeSlideElapsed, 0.0f, 10.0f);
		if (!std::isfinite(nameBarY)) nameBarY = 255.0f;
		nameBarY = std::clamp(nameBarY, -8000.0f, 8000.0f);
		if (!std::isfinite(nameOffsetX)) nameOffsetX = 0.0f;
		nameOffsetX = std::clamp(nameOffsetX, -8000.0f, 8000.0f);
		if (!std::isfinite(nameSelectedScale)) nameSelectedScale = 1.0f;
		nameSelectedScale = std::clamp(nameSelectedScale, 0.01f, 20.0f);
		if (!std::isfinite(nameNeighborScale)) nameNeighborScale = 0.62f;
		nameNeighborScale = std::clamp(nameNeighborScale, 0.01f, 20.0f);
		if (!std::isfinite(lockInSeconds)) lockInSeconds = 0.80f;
		lockInSeconds = std::clamp(lockInSeconds, 0.0f, 5.0f);
		if (!std::isfinite(lockOutSeconds)) lockOutSeconds = 0.30f;
		lockOutSeconds = std::clamp(lockOutSeconds, 0.0f, 5.0f);
		if (!std::isfinite(lockOutlinePixels)) lockOutlinePixels = 3.0f;
		lockOutlinePixels = std::clamp(lockOutlinePixels, 0.0f, 16.0f);
		if (!std::isfinite(lockShadowOffsetX)) lockShadowOffsetX = 6.0f;
		if (!std::isfinite(lockShadowOffsetY)) lockShadowOffsetY = -8.0f;
		lockShadowOffsetX = std::clamp(lockShadowOffsetX, -64.0f, 64.0f);
		lockShadowOffsetY = std::clamp(lockShadowOffsetY, -64.0f, 64.0f);
		if (!std::isfinite(lockShadowAlpha)) lockShadowAlpha = 0.45f;
		lockShadowAlpha = std::clamp(lockShadowAlpha, 0.0f, 1.0f);
		if (!std::isfinite(lockChainFadeStart)) lockChainFadeStart = 300.0f;
		if (!std::isfinite(lockChainFadeEnd)) lockChainFadeEnd = 520.0f;
		lockChainFadeStart = std::clamp(lockChainFadeStart, 0.0f, 8000.0f);
		lockChainFadeEnd = std::clamp(lockChainFadeEnd, 0.0f, 8000.0f);
		if (!std::isfinite(lockGlintPeriod)) lockGlintPeriod = 2.6f;
		lockGlintPeriod = std::clamp(lockGlintPeriod, 0.0f, 20.0f);
		if (!std::isfinite(lockChainAlpha)) lockChainAlpha = 1.0f;
		lockChainAlpha = std::clamp(lockChainAlpha, 0.0f, 1.0f);
		if (!std::isfinite(lockPadlockAlpha)) lockPadlockAlpha = 1.0f;
		lockPadlockAlpha = std::clamp(lockPadlockAlpha, 0.0f, 1.0f);
		if (!std::isfinite(runtimeLockProgress)) runtimeLockProgress = 0.0f;
		runtimeLockProgress = std::clamp(runtimeLockProgress, 0.0f, 1.0f);
		auto clampCrystal = [](float& v, float lo, float hi, float fallback)
		{
			v = std::isfinite(v) ? std::clamp(v, lo, hi) : fallback;
		};
		if (!std::isfinite(crystalLocalCenter.x) || !std::isfinite(crystalLocalCenter.y) || !std::isfinite(crystalLocalCenter.z))
		{
			crystalLocalCenter = Math::Vector3(0.0f, 5.7764f, 0.0f);
		}
		clampCrystal(crystalLocalRadius, 0.001f, 1000.0f, 3.3258f);
		clampCrystal(crystalRadiusScale, 0.5f, 2.0f, 1.006f);
		clampCrystal(crystalImageZoom, 0.3f, 4.0f, 0.62f);
		clampCrystal(crystalImageBrightness, 0.0f, 4.0f, 1.0f);
		clampCrystal(crystalRefraction, 0.0f, 1.0f, 1.0f);
		clampCrystal(crystalChromatic, 0.0f, 0.2f, 0.02f);
		clampCrystal(crystalIor, 1.0f, 3.0f, 1.30f);
		clampCrystal(crystalHighlight, 0.0f, 4.0f, 1.0f);
		clampCrystal(crystalEnvStrength, 0.0f, 4.0f, 1.0f);
		clampCrystal(crystalCaustic, 0.0f, 4.0f, 0.7f);
		clampCrystal(crystalSparkle, 0.0f, 4.0f, 0.5f);
		clampCrystal(crystalHalo, 0.0f, 4.0f, 0.2f);
		clampCrystal(crystalEdgeDarken, 0.0f, 1.0f, 0.85f);
		clampCrystal(crystalVibrance, 0.0f, 1.0f, 0.5f);
		clampCrystal(crystalLockedBlur, 0.0f, 8.0f, 2.5f);
		clampCrystal(crystalSweepSeconds, 0.05f, 5.0f, 0.7f);
		clampCrystal(crystalSweepInterval, 0.0f, 60.0f, 5.0f);
		clampCrystal(crystalSizeScale, 0.3f, 1.5f, 0.84f);
		clampCrystal(crystalBaseTopLocalY, -1000.0f, 1000.0f, 2.11f);
		clampCrystal(crystalBaseRadiusLocal, 0.0f, 1000.0f, 3.12f);
		clampCrystal(crystalContactShadow, 0.0f, 1.0f, 0.55f);
		clampCrystal(crystalBaseCaustic, 0.0f, 2.0f, 0.35f);
		clampCrystal(lockWrapTiltDegrees, 0.0f, 80.0f, 38.0f);
		clampCrystal(lockWrapSegmentRatio, 0.08f, 1.0f, 0.34f);
		clampCrystal(lockWrapInSeconds, 0.0f, 5.0f, 1.6f);
		clampCrystal(lockWrapOutSeconds, 0.0f, 5.0f, 0.6f);
		clampCrystal(lockWrapPadlockRatio, 0.1f, 2.0f, 0.66f);
		runtimeSelectedIndex = std::clamp(runtimeSelectedIndex, 0, entryCount - 1);
		if (!std::isfinite(runtimeVisualIndex)) runtimeVisualIndex = static_cast<float>(runtimeSelectedIndex);
		if (!std::isfinite(runtimeVisualTarget)) runtimeVisualTarget = static_cast<float>(runtimeSelectedIndex);
	}

	bool IsEntrySelectable(int index) const
	{
		if (index < 0 || index >= entryCount || index >= kMaxEntries) return false;
		const size_t i = static_cast<size_t>(index);
		// 開放の演出中は、鎖が砕けるまで「まだ閉じている」ものとして見せる。
		if (runtimeUnlockTime >= 0.0f && runtimeUnlockBreakAt < 0.0f && index == runtimeUnlockIndex) return false;
		return entryEnabled[i] && runtimeProgressUnlocked[i];
	}

	// 選択位置からの相対距離。ループ中は [-entryCount/2, +entryCount/2) へ畳む。
	// 左右対称に畳むので、5→1へ回った時も「次のステージ」は必ず右から入ってくる。
	float RailCoordinate(int index, float visualIndex) const
	{
		float r = static_cast<float>(index) - visualIndex;
		if (!LoopActive()) return r;

		const float period = static_cast<float>(EntryCountSafe());
		const float half = period * 0.5f;
		r = std::fmod(r + half, period);
		if (r < 0.0f) r += period;
		return r - half;
	}

	// 見え方のフェード。1で完全に見える、0で消える。
	// ループ中は畳んだ窓の端でちょうど0になるようにして、一周した瞬間のポップを防ぐ。
	float ResolveVisibility(float r, int neighbors) const
	{
		const float distance = std::fabs(r);
		float fadeEnd = static_cast<float>(neighbors) + 1.0f;
		if (LoopActive())
		{
			fadeEnd = (std::min)(fadeEnd, static_cast<float>(EntryCountSafe()) * 0.5f);
		}
		const float fadeSpan = (std::max)((std::min)(1.0f, fadeEnd), 0.0001f);
		return std::clamp((fadeEnd - distance) / fadeSpan, 0.0f, 1.0f);
	}

	// 選択からの隔たりに対する大きさの倍率。r=0で1.0。
	// 左右で別の減衰を使うので、前のステージと次のステージは同じ大きさにならない。
	// 名前バーの文字サイズもこの値から作って、ドームと大小関係を揃える。
	float SizeFactor(float r) const
	{
		const float distance = std::fabs(r);
		return std::pow((r >= 0.0f) ? rightScaleFalloff : leftScaleFalloff, distance);
	}

	static float SmoothStep01(float t)
	{
		t = std::clamp(t, 0.0f, 1.0f);
		return t * t * (3.0f - 2.0f * t);
	}

	// 目標を一度追い越してから戻る補間。t=0で0、t=1でちょうど1へ収束する。
	// 指数補間は必ず下から漸近するため、どれだけ時間を詰めても「止まりに行く」動きにしかならない。
	// 行き過ぎを1回入れると、同じ秒数でも到達が早く見えて、止まった位置も強調される。
	// overshootは追い越す量。0なら三次のease-outになり、行き過ぎは起きない。
	static float EaseBackOut01(float t, float overshoot)
	{
		t = std::clamp(t, 0.0f, 1.0f);
		const float c1 = (std::max)(overshoot, 0.0f);
		const float c3 = c1 + 1.0f;
		const float u = t - 1.0f;
		return 1.0f + c3 * u * u * u + c1 * u * u;
	}

	// スライドの再スタート。目標が変わるたびに、いまの見た目の位置から引き直す。
	// 連打しても前回の残りを引きずらないので、押した回数と動きが1対1で合う。
	void RestartSlide()
	{
		runtimeSlideFrom = runtimeVisualIndex;
		runtimeSlideElapsed = 0.0f;
	}

	// ---- 施錠演出のタイムライン（進捗 runtimeLockProgress 0..1 に対する割り当て） ----
	// 0.00-0.62  鎖1本目が画面の外から飛び込む（2本目は少し遅れて反対側から）
	// 0.55-1.00  錠前が上から落ちてきて、交差点に噛み合う
	static constexpr float kChainSlideSpan = 0.55f;
	static constexpr float kChainSecondDelay = 0.08f;
	static constexpr float kPadlockStart = 0.55f;
	// 鎖・錠前が「ガチャン」と止まる進捗。ここを越えた瞬間に閃光と揺れを出す。
	static constexpr float kChainLandAt = kChainSecondDelay + kChainSlideSpan * 0.82f;
	static constexpr float kPadlockLandAt = kPadlockStart + (1.0f - kPadlockStart) * 0.62f;

	// 鎖 chainIndex 本目の飛び込みの進み具合（0..1）。
	float ResolveChainSlide(int chainIndex) const
	{
		const float delay = chainIndex > 0 ? kChainSecondDelay : 0.0f;
		return std::clamp((runtimeLockProgress - delay) / kChainSlideSpan, 0.0f, 1.0f);
	}

	// 錠前の落下の進み具合（0..1）。
	float ResolvePadlockDrop() const
	{
		return std::clamp((runtimeLockProgress - kPadlockStart) / (1.0f - kPadlockStart), 0.0f, 1.0f);
	}

	// Editorのプレビュー用の不透明度。Play中の見た目は sys_StageSelectLockFx が作る。
	float ResolveChainLinkAlpha(int chainIndex) const
	{
		return lockChainAlpha * SmoothStep01(ResolveChainSlide(chainIndex) * 4.0f);
	}

	float ResolvePadlockAlpha() const
	{
		return lockPadlockAlpha * SmoothStep01(ResolvePadlockDrop() * 4.0f);
	}

	struct DomeLayout
	{
		Math::Vector3 offset{ 0.0f, 0.0f, 0.0f };
		float scale = 0.0f;
		bool visible = false;
	};

	// 相対距離 r に対する構図を返す。
	// 角度・距離・大きさの3つを左右別の値で作るので、
	// 左は手前で大きく広がり、右は奥で小さく詰まる非対称な並びになる。
	// r が連続に動く間、ドームは輪の上の円弧を滑って移動する。
	DomeLayout ResolveLayout(float r) const
	{
		const bool toRight = (r >= 0.0f);
		const float distance = std::fabs(r);

		const float angle = toRight
			? (rightAngleDegrees * distance)
			: (-leftAngleDegrees * distance);
		const float depth = std::pow(toRight ? rightDepthScale : leftDepthScale, distance);

		const float yaw = DirectX::XMConvertToRadians(ringYawOffsetDegrees + angle);
		const float radius = ringRadius * depth;

		DomeLayout out{};
		out.offset = Math::Vector3(
			std::sin(yaw) * radius,
			ringHeightOffset,
			std::cos(yaw) * radius);

		const float fade = ResolveVisibility(r, visibleNeighbors);
		out.scale = selectedScale * SizeFactor(r) * fade;
		out.visible = fade > 0.001f;
		return out;
	}

	void SaveData(Json& json) const override;

	void LoadData(const Json& json) override;
	void ResetRuntimeState();
	// 保存する設定を (キー名, メンバー) の組で visit へ渡す。保存と読込で共用する。
	template <class Self, class Visitor>
	static void VisitSerializedSettings(Self& self, Visitor&& visit);

	void ExposeToEditor() override;

	// ExposeToEditor の区画。
	void EditorCarousel_Ring();
	void EditorCarousel_Crystal();
	void EditorCarousel_LockUi();
};
} // namespace ECS

// 旧コード向けの型名。保存データ・HotReload登録キーは変更しません。
using cmp_StageSelectCarousel = ECS::cmp_StageSelectCarousel;

void Register_cmp_StageSelectCarousel(HotReload::HostContext& host, HotReload::SceneContext& scene);
