#include "Pch.h"
#include "Framework/Runtime/RuntimeDisplaySettings.h"

namespace
{
	std::mutex g_runtimeDisplaySettingsMutex;
	bool g_hasWindowSizeRequest = false;
	bool g_hasFramePacingRequest = false;
	bool g_hasApplicationExitRequest = false;
	//bool g_escExitEnabled = true;
	bool g_escExitEnabled = false;
	RuntimeDisplaySettings::WindowSizeRequest g_windowSizeRequest{};
	RuntimeDisplaySettings::FramePacingRequest g_framePacingRequest{};

	RuntimeDisplaySettings::FramePacingMode ClampFramePacingMode(RuntimeDisplaySettings::FramePacingMode mode) noexcept
	{
		const int value = std::clamp(static_cast<int>(mode), 0, 6);
		return static_cast<RuntimeDisplaySettings::FramePacingMode>(value);
	}

	RuntimeDisplaySettings::DxgiLatencyPreset ClampLatencyPreset(RuntimeDisplaySettings::DxgiLatencyPreset preset) noexcept
	{
		const int value = std::clamp(static_cast<int>(preset), 0, 2);
		return static_cast<RuntimeDisplaySettings::DxgiLatencyPreset>(value);
	}
}

void RuntimeDisplaySettings::RequestWindowSize(uint32_t width, uint32_t height, bool fullScreen) noexcept
{
	WindowSizeRequest request{};
	request.fullScreen = fullScreen;
	// 上限は Application 側で作業領域に合わせて決める。
	request.width = fullScreen ? 0u : std::clamp(width, 320u, 7680u);
	request.height = fullScreen ? 0u : std::clamp(height, 240u, 4320u);

	std::lock_guard<std::mutex> lock(g_runtimeDisplaySettingsMutex);
	g_windowSizeRequest = request;
	g_hasWindowSizeRequest = true;
}

bool RuntimeDisplaySettings::ConsumeWindowSizeRequest(WindowSizeRequest& outRequest) noexcept
{
	std::lock_guard<std::mutex> lock(g_runtimeDisplaySettingsMutex);
	if (!g_hasWindowSizeRequest) return false;
	outRequest = g_windowSizeRequest;
	g_hasWindowSizeRequest = false;
	return true;
}

void RuntimeDisplaySettings::RequestFramePacing(FramePacingMode mode, DxgiLatencyPreset latencyPreset) noexcept
{
	FramePacingRequest request{};
	request.mode = ClampFramePacingMode(mode);
	request.latencyPreset = ClampLatencyPreset(latencyPreset);

	std::lock_guard<std::mutex> lock(g_runtimeDisplaySettingsMutex);
	g_framePacingRequest = request;
	g_hasFramePacingRequest = true;
}

bool RuntimeDisplaySettings::ConsumeFramePacingRequest(FramePacingRequest& outRequest) noexcept
{
	std::lock_guard<std::mutex> lock(g_runtimeDisplaySettingsMutex);
	if (!g_hasFramePacingRequest) return false;
	outRequest = g_framePacingRequest;
	g_hasFramePacingRequest = false;
	return true;
}

void RuntimeDisplaySettings::SetEscExitEnabled(bool enabled) noexcept
{
	std::lock_guard<std::mutex> lock(g_runtimeDisplaySettingsMutex);
	g_escExitEnabled = enabled;
}

namespace
{
	std::atomic<bool> g_frameGenerationActive{ false };
}

void RuntimeDisplaySettings::SetFrameGenerationActive(bool active) noexcept
{
	g_frameGenerationActive.store(active, std::memory_order_relaxed);
}

bool RuntimeDisplaySettings::IsFrameGenerationActive() noexcept
{
	return g_frameGenerationActive.load(std::memory_order_relaxed);
}

namespace
{
	std::atomic<bool> g_temporalHistoryResetRequested{ false };
}

void RuntimeDisplaySettings::RequestTemporalHistoryReset() noexcept
{
	g_temporalHistoryResetRequested.store(true, std::memory_order_release);
}

bool RuntimeDisplaySettings::ConsumeTemporalHistoryResetRequest() noexcept
{
	return g_temporalHistoryResetRequested.exchange(false, std::memory_order_acq_rel);
}

bool RuntimeDisplaySettings::IsEscExitEnabled() noexcept
{
	std::lock_guard<std::mutex> lock(g_runtimeDisplaySettingsMutex);
	return g_escExitEnabled;
}

void RuntimeDisplaySettings::RequestApplicationExit() noexcept
{
	std::lock_guard<std::mutex> lock(g_runtimeDisplaySettingsMutex);
	g_hasApplicationExitRequest = true;
}

bool RuntimeDisplaySettings::ConsumeApplicationExitRequest() noexcept
{
	std::lock_guard<std::mutex> lock(g_runtimeDisplaySettingsMutex);
	if (!g_hasApplicationExitRequest) return false;
	g_hasApplicationExitRequest = false;
	return true;
}

const char* RuntimeDisplaySettings::FramePacingModeLabel(FramePacingMode mode) noexcept
{
	switch (ClampFramePacingMode(mode))
	{
	case FramePacingMode::Unlimited:  return "Unlimited / FPS制限なし";
	case FramePacingMode::Fixed30:    return "Fixed 30 FPS";
	case FramePacingMode::Fixed60:    return "Fixed 60 FPS";
	case FramePacingMode::Fixed120:   return "Fixed 120 FPS";
	case FramePacingMode::Fixed144:   return "Fixed 144 FPS";
	case FramePacingMode::VSync:      return "VSync";
	case FramePacingMode::LowLatency: return "LowLatency";
	default:                          return "Fixed 60 FPS";
	}
}

const char* RuntimeDisplaySettings::DxgiLatencyPresetLabel(DxgiLatencyPreset preset) noexcept
{
	switch (ClampLatencyPreset(preset))
	{
	case DxgiLatencyPreset::LowLatency:  return "LowLatency / 1";
	case DxgiLatencyPreset::Performance: return "Performance / 3";
	case DxgiLatencyPreset::Balanced:
	default:                             return "Balanced / 2";
	}
}
