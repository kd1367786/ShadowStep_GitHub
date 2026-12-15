#pragma once

//===============================================
//
// {
//
//===============================================
#pragma comment(lib, "winmm.lib")

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <stdio.h>

#include <wrl/client.h>

//===============================================
//
// 標準ライブラリ。
//
//===============================================
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <string>
#include <array>
#include <vector>
#include <stack>
#include <list>
#include <iterator>
#include <queue>
#include <algorithm>
#include <memory>
#include <random>
#include <fstream>
#include <iostream>
#include <sstream>
#include <functional>
#include <thread>
#include <atomic>
#include <mutex>
#include <future>
#include <filesystem>
#include <iomanip>
#include <set>
#include <utility>
#include <limits>
#include <chrono>
#include <system_error>
// C 標準ヘッダー。多くの .cpp が個別に include していたので PCH にまとめる。
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cctype>
#include <cwctype>
#include <cfloat>
#include <climits>

#include <mmsystem.h>
#include <objbase.h>
#pragma comment(lib, "ole32.lib")


#include <string_view>
#include <wrl.h>
#include <cstdint>
#include <dxgi1_6.h>
#include "d3d12.h"
#include <d3dcompiler.h>
#include "Framework/Shader/ShaderBytecodeCache.h"
#include <cstddef>
#include <DirectXMath.h>
#include <DirectXTex.h>
#include "SpriteBatch.h"
#include "ResourceUploadBatch.h"
#include "SimpleMath.h"
#include "Audio.h"
#include "tiny_gltf.h"


//===============================================
//
//
//===============================================
#ifndef IMGUI_DEFINE_MATH_OPERATORS
#define IMGUI_DEFINE_MATH_OPERATORS
#endif
#include "imgui.h"

//===============================================
//
// GW
//
//===============================================
#pragma comment(lib,"Bullet3Common.lib")
#pragma comment(lib,"BulletCollision.lib")
#pragma comment(lib,"BulletDynamics.lib")
#pragma comment(lib,"BulletInverseDynamics.lib")
#pragma comment(lib,"BulletSoftBody.lib")
#pragma comment(lib,"LinearMath.lib")


//===============================================
//
//
//===============================================
#include <magic_enum.hpp>


//===============================================
//
// FSR3 / アップスケール関連。
//
//===============================================
#if !defined(_WIN64)
#error "FSR3 libraries in this project are x64 only. Build with x64."
#endif

#if defined(_DEBUG) || defined(DEBUG)
#pragma comment(lib, "ffx_backend_dx12_x64d.lib")
#pragma comment(lib, "ffx_fsr3upscaler_x64d.lib")
#pragma comment(lib, "ffx_fsr3_x64d.lib")
#pragma comment(lib, "ffx_opticalflow_x64d.lib")
#pragma comment(lib, "ffx_frameinterpolation_x64d.lib")
#pragma comment(lib, "ffx_spd_x64d.lib")

#else
#pragma comment(lib, "ffx_backend_dx12_x64.lib")
#pragma comment(lib, "ffx_fsr3upscaler_x64.lib")
#pragma comment(lib, "ffx_fsr3_x64.lib")
#pragma comment(lib, "ffx_opticalflow_x64.lib")
#pragma comment(lib, "ffx_frameinterpolation_x64.lib")
#pragma comment(lib, "ffx_spd_x64.lib")
#endif


#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "DirectXTK12.lib")
#pragma comment(lib, "DirectXTex.lib")


//===============================================
//
//
//===============================================
#include <json.hpp>
#ifndef ENGINECORE_JSON_ALIAS_DEFINED
#define ENGINECORE_JSON_ALIAS_DEFINED
using Json = nlohmann::json;
#endif

#ifndef ENGINECORE_SIMPLEMATH_ALIAS_DEFINED
#define ENGINECORE_SIMPLEMATH_ALIAS_DEFINED
namespace Math = DirectX::SimpleMath;
#endif
using Microsoft::WRL::ComPtr;
using namespace DirectX;


#include "Framework/Framework.h"
// エディタ (ImGui のデバッグ UI) は全プロジェクトの GameObject / Component から使うため、PCH で取り込む。
// Runtime 側（ゲームプラグイン等）は ENGINECORE_PCH_EXCLUDE_EDITOR を定義して取り込まない。
// その場合、エディタ機能を使うファイルは自分で Editor/... を include する（依存を明示し、漏れを検出するため）。
// Runtime から使ってよいエディタ状態は Framework/Runtime/EditorRuntimeState.h 経由で読む。
#ifndef ENGINECORE_PCH_EXCLUDE_EDITOR
#include "Editor/ImGuiManager.h"
#endif
