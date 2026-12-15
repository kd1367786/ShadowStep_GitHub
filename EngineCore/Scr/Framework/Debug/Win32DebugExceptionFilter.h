#pragma once

#include "Framework/Core/EngineCoreAPI.h"

namespace Win32DebugExceptionFilter
{
	ENGINECORE_API void InstallIgnoreD3D12BreakOnSeverity();
	ENGINECORE_API void UninstallIgnoreD3D12BreakOnSeverity();
}
