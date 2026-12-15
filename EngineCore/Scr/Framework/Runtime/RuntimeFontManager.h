#pragma once

// cmp_StringRender などゲーム中の文字描画が使うランタイムフォント管理。
// エディタ機能ではないため Framework/Runtime に置く（旧: Editor/RuntimeFontManager.h）。

#include "Framework/Core/EngineCoreAPI.h"

#include <string>
#include <unordered_map>
#include <unordered_set>
#include <mutex>
#include <utility>
#include <vector>
#include <memory>
#include <imgui.h>

class ENGINECORE_API RuntimeFontManager
{
public:
	static RuntimeFontManager& Instance();

	// ImGuiフレーム中から呼んでも安全。
	// 未ロードのフォントは次フレーム開始前に読み込まれ、それまではdefault fontを返す。
	// 注意: Dear ImGui 1.92+ はフォントサイズごとの動的BakeでFontAtlas Textureを更新する。
	// D3D12バックエンドのTexture更新とStringRenderのサイズ変更がぶつかるとCopyTextureRegionで落ちるため、
	// RuntimeFontManagerでは表示サイズに近い数段階のBakeサイズだけを持つ。
	// 小さい文字は従来通り軽く、大きい文字は大きめのAtlasを使って拡大時の粗さを抑える。
	ImFont* RequestFont(const std::string& pathUtf8, float fontSize, bool* outFailed = nullptr);
	static float GetRuntimeBakeSize(float requestedPixelSize = 0.0f);
	static int RoundRuntimeBakeSize(float requestedPixelSize);

	// ImGui::NewFrame() より前に呼ぶ。
	void ProcessPendingBeforeNewFrame();

	void Clear();
	int GetCachedFontCount() const;
	int GetPendingFontCount() const;

private:
	RuntimeFontManager() = default;

	struct FontEntry
	{
		ImFont* font = nullptr;
		bool failed = false;
		// ImGui 1.92+ may keep the font source alive for dynamic glyph bake.
		// Keep the shared cached bytes until ImGui::DestroyContext().
		std::shared_ptr<std::vector<unsigned char>> sourceBytes;
	};

	static std::string MakeKey(const std::string& resolvedPath, int roundedSize);
	static std::string ResolvePath(const std::string& pathUtf8);

	mutable std::mutex m_mutex;
	std::unordered_map<std::string, FontEntry> m_fonts;
	std::unordered_map<std::string, std::pair<std::string, int>> m_pending;
	std::unordered_map<std::string, std::shared_ptr<std::vector<unsigned char>>> m_fontSources;
};
