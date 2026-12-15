#pragma once

// CPUでのIBL生成（環境キューブ・放射照度・プリフィルタ・BRDF LUT）とディスクキャッシュ。

#include <cstdint>
#include <vector>
#include <Windows.h>
#include "Framework/Shader/StandardShader/StandardShader.h"
#include <filesystem>

namespace Lighting
{
	struct IblVec3
	{
		float x = 0.0f;
		float y = 0.0f;
		float z = 0.0f;
	};


	struct IblFloatTexture
	{
		UINT width = 0;
		UINT height = 0;
		UINT arraySize = 1;
		UINT mipLevels = 1;
		std::vector<std::vector<float>> subresources; // RGBA32F、array 優先、その内側で mip 優先。
	};


	// ランタイムHDRI変更はImGuiから実行されるため、再構築は軽量に保つ。
	// 以前の値では1回のUI操作で数百万サンプルをCPU生成し、フリーズしたように見えることがあった。
	static constexpr UINT     kRuntimeEnvironmentCubeSize = 64;

	static constexpr UINT     kRuntimeIrradianceCubeSize = 8;

	static constexpr UINT     kRuntimePrefilteredCubeSize = 32;

	static constexpr UINT     kRuntimePrefilteredMipCount = 6;

	static constexpr UINT     kRuntimeBrdfLutSize = 32;


	// Apply Selected HDRI はエディタが固まったように見えないよう、このプレビュー値を使う。
	// 高品質ベイクが必要な場合だけ Rebuild Real IBL Maps を使う。
	static constexpr UINT     kPreviewEnvironmentCubeSize = 32;

	static constexpr UINT     kPreviewIrradianceCubeSize = 4;

	static constexpr UINT     kPreviewPrefilteredCubeSize = 8;

	static constexpr UINT     kPreviewPrefilteredMipCount = 4;

	static constexpr UINT     kPreviewBrdfLutSize = 8;

	static constexpr uint32_t kRuntimeMaxStoredHdriWidth = 512u;


	std::uint64_t BuildGeneratedIblCacheKey(
		const LightConstantBuffer& light,
		const StandardShader::HdriSource* hdri,
		bool preview);


	bool TryLoadGeneratedIblCache(
		std::uint64_t key,
		IblFloatTexture& environment,
		IblFloatTexture& irradiance,
		IblFloatTexture& prefiltered,
		IblFloatTexture& brdf);


	void StoreGeneratedIblCache(
		std::uint64_t key,
		const IblFloatTexture& environment,
		const IblFloatTexture& irradiance,
		const IblFloatTexture& prefiltered,
		const IblFloatTexture& brdf);


	IblVec3 MakeVec3(float x, float y, float z);

	float Luminance(IblVec3 c);


	IblFloatTexture GenerateEnvironmentCube(const LightConstantBuffer& light, const StandardShader::HdriSource* hdri, UINT size);


	IblFloatTexture GenerateIrradianceCube(const LightConstantBuffer& light, const StandardShader::HdriSource* hdri, UINT size);


	IblFloatTexture GeneratePrefilteredCube(const LightConstantBuffer& light, const StandardShader::HdriSource* hdri, UINT baseSize, UINT mipLevels);


	IblFloatTexture GenerateBrdfLut(UINT size);

}
