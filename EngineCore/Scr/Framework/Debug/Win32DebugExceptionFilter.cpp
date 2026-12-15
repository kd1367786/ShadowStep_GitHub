#include "Pch.h"
#include "Framework/Debug/Win32DebugExceptionFilter.h"

namespace
{
	void* g_handler = nullptr;

	LONG CALLBACK IgnoreD3D12BreakOnSeverity(PEXCEPTION_POINTERS info)
	{
		constexpr DWORD kD3D12BreakOnSeverityException = 0x0000087D;
		if (info && info->ExceptionRecord && info->ExceptionRecord->ExceptionCode == kD3D12BreakOnSeverityException)
		{
			::OutputDebugStringW(L"[Debug] D3D12/DXGI break-on-severity exception 0x0000087D を無視しました。\n");
			return EXCEPTION_CONTINUE_EXECUTION;
		}

		return EXCEPTION_CONTINUE_SEARCH;
	}
}

namespace Win32DebugExceptionFilter
{
	void InstallIgnoreD3D12BreakOnSeverity()
	{
		if (!g_handler)
			g_handler = ::AddVectoredExceptionHandler(1, IgnoreD3D12BreakOnSeverity);
	}

	void UninstallIgnoreD3D12BreakOnSeverity()
	{
		if (g_handler)
		{
			::RemoveVectoredExceptionHandler(g_handler);
			g_handler = nullptr;
		}
	}
}
