#include "Framework/Runtime/EditorRuntimeState.h"

namespace EditorRuntimeState
{
	namespace
	{
		// 描画スレッドやジョブからも読まれるため atomic にする。
		std::atomic<bool> g_editorAttached{ false };
		std::atomic<bool> g_playMode{ false };
		std::atomic<bool> g_editorUiVisible{ false };
		std::atomic<bool> g_editorUiFrameVisible{ false };
		std::atomic<bool> g_debugDrawSuppressed{ false };
		std::atomic<FreeCameraSuppressionHandler> g_freeCameraSuppressionHandler{ nullptr };

		std::mutex g_viewportMutex;
		GameViewport g_gameViewport{};
	}

	void PublishEditorState(bool playMode, bool editorUiVisible) noexcept
	{
		g_playMode = playMode;
		g_editorUiVisible = editorUiVisible;
		g_editorAttached = true;
	}

	void ClearEditorState() noexcept
	{
		g_editorAttached = false;
		g_playMode = false;
		g_editorUiVisible = false;
		g_editorUiFrameVisible = false;
		g_freeCameraSuppressionHandler = nullptr;
		std::lock_guard<std::mutex> lock(g_viewportMutex);
		g_gameViewport = {};
	}

	bool IsPlayMode() noexcept
	{
		return g_playMode;
	}

	bool ShouldRunGameSimulation() noexcept
	{
		return !g_editorAttached || g_playMode;
	}

	bool IsEditorUiVisible() noexcept
	{
		return g_editorUiVisible;
	}

	void PublishEditorUiFrameVisible(bool visible) noexcept
	{
		g_editorUiFrameVisible = visible;
	}

	bool IsEditorUiFrameVisible() noexcept
	{
		return g_editorUiFrameVisible;
	}

	void SetDebugDrawSuppressed(bool suppressed) noexcept
	{
		g_debugDrawSuppressed = suppressed;
	}

	bool IsDebugDrawSuppressed() noexcept
	{
		return g_debugDrawSuppressed;
	}

	bool HasCurrentFrameDrawTarget(const GameViewport& viewport) noexcept
	{
		if (!viewport.IsValid() || !viewport.drawList) return false;
		if (!ImGui::GetCurrentContext()) return false;
		return viewport.imguiFrame == ImGui::GetFrameCount();
	}

	void SetFreeCameraSuppressionHandler(FreeCameraSuppressionHandler handler) noexcept
	{
		g_freeCameraSuppressionHandler = handler;
	}

	void RequestFreeCameraSuppression(bool suppressed) noexcept
	{
		if (const FreeCameraSuppressionHandler handler = g_freeCameraSuppressionHandler.load())
		{
			handler(suppressed);
		}
	}

	void PublishGameViewport(const GameViewport& viewport) noexcept
	{
		std::lock_guard<std::mutex> lock(g_viewportMutex);
		g_gameViewport = viewport;
	}

	GameViewport GetGameViewport() noexcept
	{
		std::lock_guard<std::mutex> lock(g_viewportMutex);
		return g_gameViewport;
	}
}
