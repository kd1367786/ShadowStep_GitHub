#pragma once

#include "Pch.h"

#include <cstdint>
#include <string>
#include <vector>

// =====================================================================
// Live2D Cubism SDK for Native の入口。
//
// SDK は MyLibrary/CubismSdkForNative に置いてある。
//   Framework: MyLibrary/CubismSdkForNative/Lib/x64/<構成>/CubismFramework.lib（Build/CubismFramework.vcxproj でビルド）
//   Core:      MyLibrary/CubismSdkForNative/Core/lib/windows/x86_64/143/Live2DCubismCore_MDd.lib
// 公式の描画部分（D3D11 など）は使わず、HRLive2D::Renderer（D3D12）が描く。
// =====================================================================
namespace HRLive2D
{
	// Framework を起動する（何度呼んでもよい）。失敗したら false。
	// 起動したまま止めない（ホットリロードで DLL ごと入れ替わる時に、使っているモデルより先に止めないため）。
	bool EnsureFramework();

	// ファイルをまるごと読む。パスは UTF-8（プロジェクトルートからの相対でもよい）。
	bool ReadFileBytes(const std::string& pathUtf8, std::vector<uint8_t>& out);
}
