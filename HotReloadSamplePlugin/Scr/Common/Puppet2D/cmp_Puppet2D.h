#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <DirectXMath.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

// =====================================================================
// cmp_Puppet2D: Puppet2D（Live2D と同じ考え方の 2D パペット）を画面へ出すコンポーネント。
//
// *.puppet.json（パーツの PNG・パラメータ・揺れもの・表情・モーション）を読み、
// sys_Puppet2D が毎フレーム動かして、丸い台座（枠）ごと 2D UI の上へ重ねる。
//
// 動かす側（例: sys_TutorialNavigator）は role で自分のパペットを見つけ、
// SetLook / SetTalking / SetExpression / PlayMotion などで「どう動くか」だけを伝える。
// 読み込み・変形・描画はすべて sys_Puppet2D が受け持つ。
// =====================================================================
namespace ECS
{
	struct cmp_Puppet2D final : public IComponent
	{
		enum Anchor : int { Anchor_Center = 0, Anchor_BottomLeft, Anchor_BottomRight, Anchor_TopLeft, Anchor_TopRight, Anchor_Count };

		bool enabled = true;
		// パペットのリグ（Asset/Puppet2D/<名前>/<名前>.puppet.json）。パーツの PNG は同じフォルダから読む。
		// *.riv なら Rive で動かす（RivePuppet）。表情 → 入力 "mood"、モーション → 同じ名前の Trigger / Bool、
		// しゃべる → "talking"、視線 → "lookX" / "lookY"。映す範囲（view*）はアートボードの中心が原点・+Y が上。
		std::string puppetPath = "Asset/Puppet2D/Ghost/ghost.puppet.json";
		// 動かす側が探すための名前（例: "TutorialNavigator"）。空ならパペット自身の待機だけで動く。
		std::string role;

		// ---- 置き場所（HUD 座標: 1920x1080 基準・+Y が上） ----
		int anchor = Anchor_BottomLeft;
		float offsetX = 190.0f;      // 画面の角（anchor）から枠の中心まで
		float offsetY = 190.0f;
		float drawSize = 300.0f;     // パペットの絵の幅（drawHeight が 0 なら正方形の一辺）
		float drawHeight = 0.0f;     // 絵の高さ。0 なら drawSize と同じ（正方形）。横長の絵（タイトルロゴなど）に使う。*.riv だけ
		float slideDistance = 420.0f; // 出てくる時に、画面の外からすべり込む距離

		// ---- パペットのどこを映すか（キャンバス単位: 中心が原点・+Y が上） ----
		float viewCenterX = 0.0f;
		float viewCenterY = -6.0f;
		float viewSize = 500.0f;
		int targetSize = 1024;       // 一度描く絵の解像度（ピクセル。横長の時は幅）
		bool fitArtboard = false;    // *.riv で、view* を使わずアートボード全体を絵の四角いっぱいに映す

		// ---- 動き ----
		bool startVisible = true;    // 動かす側がいない時に出しておくか
		std::string idleMotion = "idle"; // ずっと流す待機モーション（ループ）。空なら流さない
		std::string expression;      // 既定の表情（空なら普通の顔）
		bool autoLook = true;        // 視線を指示されない時、ゆっくり見回す

		// ---- 枠（丸い台座） ----
		bool drawFrame = true;
		bool clipToFrame = true;     // パペットを枠の内側で切り抜く（枠は必ず一周つながって見える）
		float frameRadius = 132.0f;  // HUD 座標
		float ringWidth = 4.0f;      // 金のふちの太さ（HUD 座標）
		float glowWidth = 56.0f;     // 枠の外の後光の広がり（HUD 座標）
		float outlineWidth = 2.6f;   // パペットの白い縁取りの太さ（HUD 座標）
		DirectX::XMFLOAT4 plateTopColor{ 0.10f, 0.06f, 0.22f, 0.92f };
		DirectX::XMFLOAT4 plateBottomColor{ 0.02f, 0.01f, 0.06f, 0.92f };
		DirectX::XMFLOAT4 ringColor{ 1.00f, 0.82f, 0.38f, 1.0f };
		DirectX::XMFLOAT4 outlineColor{ 1.00f, 1.00f, 1.00f, 1.0f };
		DirectX::XMFLOAT4 glowColor{ 0.62f, 0.30f, 1.00f, 1.0f };

		// ================= 実行時（保存しない） =================
		// 動かす側が書く（毎フレーム書き直す値と、一度だけの依頼がある）
		float runtimeShowTarget = -1.0f; // 0: しまう / 1: 出す。負なら startVisible に従う
		float runtimeLookX = 0.0f, runtimeLookY = 0.0f;
		bool runtimeLookSet = false;     // このフレームで視線を指示されたか（sys_Puppet2D が毎フレーム戻す）
		bool runtimeTalking = false;
		std::string runtimeExpression;   // 動かす側が決めた表情。runtimeExpressionSet が false なら expression を使う
		bool runtimeExpressionSet = false;
		float runtimeFlash = 0.0f;       // 枠が光る強さ（1 から自然に消える）
		std::vector<std::string> runtimeMotionRequests;
		std::vector<std::string> runtimeStopRequests;
		std::vector<std::pair<std::string, float>> runtimeParamAdds; // このフレームだけ足す値
		// 動かす側が毎フレーム置き場所を決める時（Place）。sys_Puppet2D が描いたら戻す。
		bool runtimePlaced = false;
		float runtimePlaceX = 0.0f, runtimePlaceY = 0.0f, runtimePlaceW = 0.0f, runtimePlaceH = 0.0f;
		float runtimeOpacity = 1.0f;
		bool runtimeReloadRequest = false;

		// sys_Puppet2D が書く
		bool runtimeLoaded = false;
		std::string runtimeError;
		float runtimeShow = 0.0f;        // いまの出具合（0..1）
		float runtimeScreenX = 0.0f;     // 枠の中心（HUD 座標・すべり込みを除いた止まる位置）
		float runtimeScreenY = 0.0f;
		float runtimeArtboardW = 0.0f;   // *.riv のアートボードの大きさ（取り込んだ後。まだなら 0）
		float runtimeArtboardH = 0.0f;

		// ---- 動かす側の窓口 ----
		void Show(bool visible) { runtimeShowTarget = visible ? 1.0f : 0.0f; }
		void SetLook(float x, float y) { runtimeLookX = x; runtimeLookY = y; runtimeLookSet = true; }
		void SetTalking(bool talking) { runtimeTalking = talking; }
		void SetExpression(std::string_view name) { runtimeExpression = std::string(name); runtimeExpressionSet = true; }
		void PlayMotion(std::string_view name) { runtimeMotionRequests.emplace_back(name); }
		void StopMotion(std::string_view name) { runtimeStopRequests.emplace_back(name); }
		void AddParam(std::string_view id, float value) { runtimeParamAdds.emplace_back(std::string(id), value); }
		void Flash(float strength = 1.0f) { runtimeFlash = (std::max)(runtimeFlash, strength); }
		// このフレームの置き場所（HUD 座標の中心・幅・高さ）と不透明度。anchor / offset / drawSize とすべり込みの代わりに使う。
		// 他の UI の動き（タイトルのロゴの登場・浮遊・メニューでの縮小）に合わせて動かす時用。毎フレーム呼ぶ。
		void Place(float x, float y, float w, float h, float opacity = 1.0f)
		{
			runtimePlaced = true;
			runtimePlaceX = x; runtimePlaceY = y; runtimePlaceW = w; runtimePlaceH = h;
			runtimeOpacity = opacity;
		}

		void ExposeToEditor() override;
		void SaveData(Json& json) const override;
		void LoadData(const Json& json) override;
	};
}

void Register_cmp_Puppet2D(HotReload::HostContext& host, HotReload::SceneContext& scene);
