#pragma once

// HotReloadエディタ全体で使う共通定数・文字列変換・DLLマネージャ取得。

#include <cstddef>
#include <cstdint>
#include <array>
#include <string>
#include <vector>
#include <filesystem>
#include <system_error>
#include <Windows.h>
#include "Framework/HotReload/HotReloadDllManager.h"
#include "Framework/Platform/Win32PathUtils.h"

// ImGuiやログに表示する文字列をUTF-8として扱うための補助。
#if defined(__cpp_char8_t) && (__cpp_char8_t >= 201811L)
#define HR_U8(x) reinterpret_cast<const char*>(u8##x)
#else
#define HR_U8(x) u8##x
#endif

namespace HotReloadTools
{
	constexpr size_t kHotReloadPathBufferSize = 512;

	constexpr size_t kProcessReadBufferSize = 4096;

	constexpr DWORD kProcessPollSleepMs = 10;

	constexpr uint64_t kBuildStampSequenceMask = 0xffull;

	constexpr int kSolutionSearchMaxDepth = 6;

	// --------------------------------------------------------

	HotReload::DllManager& HotReloadMgr();


	bool TryGetLoadedHotReloadSourcePath(std::wstring& outDllPathW, std::string& outMessage);


	std::wstring Utf8ToWide(const char* s);


	std::string WideToUtf8(const std::wstring& w);


	std::wstring GetExePathW();

}
