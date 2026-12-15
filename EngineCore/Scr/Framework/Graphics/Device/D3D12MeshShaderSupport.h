#pragma once

#include <d3d12.h>

// enum 名は #if defined(...) で判定できないため、MSBuild 側から明示する。
// EngineCore.vcxproj の D3D12AgilitySdk PropertyGroup が Microsoft.Direct3D.D3D12 1.619.3 を見つけた時だけ
// ENGINECORE_HAS_MESH_SHADER_API=1 にする。
#ifndef ENGINECORE_HAS_MESH_SHADER_API
#define ENGINECORE_HAS_MESH_SHADER_API 0
#endif

#ifndef ENGINECORE_D3D12_AGILITY_SDK_VERSION
#define ENGINECORE_D3D12_AGILITY_SDK_VERSION 0
#endif

#if ENGINECORE_HAS_MESH_SHADER_API
#define ENGINECORE_MESH_SHADER_COMPILE_STATUS "compiled with Microsoft.Direct3D.D3D12 / Agility SDK mesh shader headers"
#else
#define ENGINECORE_MESH_SHADER_COMPILE_STATUS "compiled without Microsoft.Direct3D.D3D12 / Agility SDK mesh shader headers"
#endif
