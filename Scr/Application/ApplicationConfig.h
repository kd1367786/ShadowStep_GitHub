#pragma once
#include "Framework/Graphics/Renderer/RenderConfig.h"

#include <cstddef>
#include <cstdint>

// アプリ (ウィンドウ・スレッド) 側の既定値。
namespace ApplicationConfig
{
	inline constexpr uint32_t kDefaultWindowWidth = 1280;
	inline constexpr uint32_t kDefaultWindowHeight = 720;
	inline constexpr size_t kWorkerThreadStackSizeBytes = 64ull * 1024ull * 1024ull;
}
