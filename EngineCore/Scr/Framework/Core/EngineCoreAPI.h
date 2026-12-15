#pragma once

#if defined(ENGINECORE_EXPORTS)
	#define ENGINECORE_API __declspec(dllexport)
#else
	#define ENGINECORE_API __declspec(dllimport)
#endif
