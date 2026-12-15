#pragma once

// Radiance(.hdr)画像の縮小読み込みとバイナリキャッシュ。

#include <atomic>
#include <cstdint>
#include <string>
#include "Framework/Shader/StandardShader/StandardShader.h"

namespace Lighting
{
	uint64_t NowMsForHdriLog();



	uint64_t Fnv1aAppendForHdri(uint64_t hash, const void* data, size_t size);


	std::string Hex16ForHdri(uint64_t value);


	bool TryBuildHdriBinaryCachePath(const std::string& openPath, uint32_t maxStoredWidth, std::filesystem::path& outPath);


	bool LoadRadianceHdriDownsampled(const std::string& pathUtf8, uint32_t maxStoredWidth, StandardShader::HdriSource& outSource, std::string& outStatus, std::atomic<int>* stage);

}
