#pragma once
#include "Framework/Core/EngineCoreAPI.h"
#include <Windows.h>
#include <d3d12.h>
#include <functional>

#include "EditorManager.h"

class ENGINECORE_API ImGuiManager
{
public:
	bool Init(HWND hWnd, ID3D12Device* device);
	void Shutdown();

	// 1フレーム分の ImGui 描画を開始する。enableDocking=false の場合は DockSpace を作らない。
	void BeginFrame(bool enableDocking = true);
	// フレーム内コマンド管理。
	void EndFrame(ID3D12GraphicsCommandList* cmd);
	// 既に構築済みの ImGui 描画データを、現在バインド中のレンダーターゲットへ描画する。
	// 同じ UI を同一フレーム内で複数ターゲットへ描画したい場合に使う。
	void RenderDrawData(ID3D12GraphicsCommandList* cmd);
	bool WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

	void CreateDocking();


	void Update();
	void PreDraw();
	void Editor_Draw(ID3D12GraphicsCommandList* cmd);

	// アプリ側から追加のエディター UI をここへ登録できる。
	// 通常の ImGui フレーム内でのみ呼ばれるため、スライダーやボタンを安全に使える。
	void SetRenderTechUiCallback(std::function<void()> callback);
	void DrawRenderTechUi();

	// 特定エディターへデータを渡すためのエディターインスタンス取得。
	template<class TEditor>
	std::shared_ptr<TEditor> GetEditor()
	{
		if (!m_editorManager) return nullptr;
		return m_editorManager->GetEditor<TEditor>();
	}

	bool GetEditorMode()
	{
		if (!m_editorManager) return false;
		return m_editorManager->IsEditorMode();
	}

	bool GetEditorUiVisible()
	{
		if (!m_editorManager) return false;
		return m_editorManager->IsEditorUiVisible();
	}

	// 現在のImGuiフレームでEditor用ウィンドウを描画してよいか。
	// F1非表示中でも当たり判定の線だけはImGuiのForegroundDrawListへ描くため、
	// 「ImGuiフレームは存在する」ことと「Debugウィンドウを作ってよい」ことを分離する。
	bool IsEditorUiFrameVisible() const { return m_editorUiFrameVisible; }

	bool GetPlayMode()
	{
		if (!m_editorManager) return false;
		return m_editorManager->IsPlayMode();
	}

	bool ShouldRunGameSimulation()
	{
		if (!m_editorManager) return true;
		return m_editorManager->ShouldRunGameSimulation();
	}

	// 自動ベンチマークなど、キー入力なしで F1 / F5 相当を行うための入口。
	void SetEditorUiVisible(bool visible);
	bool StartPlayMode();
	bool StopPlayMode();

	// 実行（ゲーム）モード: Play + エディタUI非表示 + デバッグ描画なし。起動設定（Data/LaunchSettings.json）から使う。
	// allowEditorHotkey=true なら、実行モード中に Ctrl+Shift+F1 でエディタへ切り替えられる。
	bool EnterGameMode(bool allowEditorHotkey = true);
	void ExitGameModeToEditor();
	bool IsGameMode() const;

	void SetEditorFreeCameraSuppressedByExternalPreview(bool suppressed);
	bool IsEditorFreeCameraSuppressedByExternalPreview() const;

	HWND GetWindowHandle() const { return m_hWnd; }

	// Play中のTPS視点用。OSカーソルをクライアント中央へ固定し、無限に回せる相対移動量を返す。
	bool CaptureRelativeMouseForPlay(float& outDeltaX, float& outDeltaY, bool hideCursor = true);
	void ReleaseRelativeMouseForPlay();


private:
	bool m_initialized = false;
	HWND m_hWnd = nullptr;
	bool m_editorUiFrameVisible = false;
	bool m_relativeMouseLocked = false;
	bool m_relativeMouseFirstFrame = true;
	bool m_relativeMouseHidden = false;

	std::shared_ptr<EditorManager> m_editorManager;
	std::function<void()> m_renderTechUiCallback;

public:
	static ImGuiManager& Instance();

};
