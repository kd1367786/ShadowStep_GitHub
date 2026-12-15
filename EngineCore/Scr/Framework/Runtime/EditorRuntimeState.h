#pragma once

#include "Framework/Core/EngineCoreAPI.h"

struct ImDrawList;
struct ImGuiWindow;

// エディタの状態のうち、基盤 (Framework) 側が判断に使うものだけを置く。
// エディタ (EditorManager / GameScreen) が書き、Framework は読むだけにする。
// 基盤からエディタのクラスを直接参照しないための仲介。
// エディタが居ない時は「Play 中ではないが、ゲームは常に動かす」既定値になる。
namespace EditorRuntimeState
{
	// エディタの Play/Edit 状態と UI 表示状態。エディタが変更した時に呼ぶ。
	ENGINECORE_API void PublishEditorState(bool playMode, bool editorUiVisible) noexcept;
	// エディタ終了時に既定値へ戻す。
	ENGINECORE_API void ClearEditorState() noexcept;

	ENGINECORE_API bool IsPlayMode() noexcept;
	// ゲームの更新・物理を進めてよいか。エディタが居れば Play 中だけ、居なければ常に true。
	ENGINECORE_API bool ShouldRunGameSimulation() noexcept;
	ENGINECORE_API bool IsEditorUiVisible() noexcept;

	// 現在の ImGui フレームで Editor/Debug 用ウィンドウを作ってよいか（F1 非表示中は false）。
	// ImGui フレーム自体は F1 非表示中も存在する（ForegroundDrawList への描画用）。
	ENGINECORE_API void PublishEditorUiFrameVisible(bool visible) noexcept;
	ENGINECORE_API bool IsEditorUiFrameVisible() noexcept;

	// 実行（ゲーム）モード中など、デバッグ描画（物理ワイヤ・コライダー・判定線など）を一切出さない時に true。
	// エディタの個別設定（物理デバッグ線画 ON など）より優先する。PhysicsWorld などの基盤側が読む。
	ENGINECORE_API void SetDebugDrawSuppressed(bool suppressed) noexcept;
	ENGINECORE_API bool IsDebugDrawSuppressed() noexcept;

	// エディタの Game ウィンドウに表示している画面の矩形 (ImGui のスクリーン座標)。
	struct GameViewport
	{
		float x = 0.0f;
		float y = 0.0f;
		float width = 0.0f;
		float height = 0.0f;
		// Game ウィンドウに画像を描けたフレームで true。
		bool valid = false;
		// マウスが Game 画面上にあるか / Game ウィンドウにフォーカスがあるか。
		bool hovered = false;
		bool focused = false;
		// ImGui の同じフレームの間だけ使える描画先。imguiFrame で照合してから使う。
		ImDrawList* drawList = nullptr;
		// ImGuizmo などがこのウィンドウを入力対象にするための ImGuiWindow（drawList と同じく同一フレーム限定）。
		ImGuiWindow* window = nullptr;
		int imguiFrame = -1;

		bool IsValid() const noexcept { return valid && width > 1.0f && height > 1.0f; }
	};
	ENGINECORE_API void PublishGameViewport(const GameViewport& viewport) noexcept;
	ENGINECORE_API GameViewport GetGameViewport() noexcept;

	// viewport.drawList へ今のフレームで描画してよいか（ImDrawList* はフレームをまたいで使えない）。
	ENGINECORE_API bool HasCurrentFrameDrawTarget(const GameViewport& viewport) noexcept;

	// Runtime（例: カメラの Editor Preview）から、エディタの FreeCamera を一時的に止めたい時の要求。
	// エディタが受け手を登録する。エディタが居なければ何もしない。
	using FreeCameraSuppressionHandler = void(*)(bool suppressed);
	ENGINECORE_API void SetFreeCameraSuppressionHandler(FreeCameraSuppressionHandler handler) noexcept;
	ENGINECORE_API void RequestFreeCameraSuppression(bool suppressed) noexcept;
}
