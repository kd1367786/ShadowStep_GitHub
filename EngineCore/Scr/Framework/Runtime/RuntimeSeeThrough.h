#pragma once

#include "Framework/Core/EngineCoreAPI.h"

#include <DirectXMath.h>

// 注目対象（例: 操作キャラクター）が壁の裏などに隠れた時に、手前の物を透かす（シースルー）設定の受け渡し。
//
// ゲーム側が毎フレーム、対象の位置と透かす強さを書き込み、
// StandardShader がそれを読んで描画に反映する。
//
// 透かすのはメインカメラの描画だけ。影・反射・速度のパスには効かないので、
// 透けている間も壁の影は落ち、日なた判定（シャドウマップ）も変わらない。
//
// 描画側の流れ:
//   1. カメラから対象への線分に、境界球が重なる不透明メッシュだけを選ぶ（スキンメッシュは除く）
//   2. 選んだメッシュは深度プリパスから外す（間引いた画素に深度が残ると、奥の対象が隠れたままになる）
//   3. 画素側で「対象より手前」「対象の足元より上」「対象の周りの円の中」の画素だけを
//      ディザで間引く
namespace RuntimeSeeThrough
{
	struct Settings
	{
		// 透かす中心（対象の胸のあたり）のワールド座標。
		DirectX::XMFLOAT3 target{ 0.0f, 0.0f, 0.0f };
		// 透かす強さ。0 で無効、1 で円の中を最低アルファまで抜く。
		float strength = 0.0f;
		// 対象の奥行きで測った、透かす円の半径（m）。
		float radius = 1.6f;
		// これより下（対象の足元の高さ + 少し）は透かさない。床に穴が開かないようにする。
		float floorHeight = -1.0e9f;
		// 円の縁をぼかす幅（半径に対する比率 0..1）。
		float softness = 0.45f;
		// 円の中心で残す濃さ。0 で完全に抜く。
		float minAlpha = 0.12f;
		// この設定を作ったカメラの位置。
		// 描画しているカメラがここから離れていたら（ステージ開始の見渡し演出など）透かさない。
		DirectX::XMFLOAT3 viewPosition{ 0.0f, 0.0f, 0.0f };
	};

	// ゲーム側から毎フレーム呼ぶ。呼ばれなくなった設定は短時間で自動的に無効になる。
	ENGINECORE_API void Set(const Settings& settings) noexcept;
	ENGINECORE_API void Clear() noexcept;

	// 描画側が読む。直近に Set されていない、または強さが 0 なら false。
	ENGINECORE_API bool GetActive(Settings& out) noexcept;

	// 描画側が読む。強さに関係なく、直近に Set されていれば true（隠れたかどうかの判定に使う）。
	ENGINECORE_API bool GetRequest(Settings& out) noexcept;

	// 描画側が、カメラから対象へのレイが「描画されているメッシュ」に遮られたかを書き込む。
	// 物理レイはコライダーを持たない物や、コライダーが見た目とずれている物を見落とすので、
	// ゲーム側はこの結果も合わせて「隠れている」かを決める。結果は1フレーム遅れ。
	ENGINECORE_API void PublishRenderOccluded(bool occluded) noexcept;
	ENGINECORE_API bool WasRenderOccluded() noexcept;
}
