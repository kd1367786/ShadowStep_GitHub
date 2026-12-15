#include "Framework/Graphics/Lighting/HdriLoader.h"

#include <ppl.h>
#include "Framework/Core/Logger.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Core/FiniteMath.h"
#include "Framework/Graphics/RayTracing/DxrSceneRegistration.h"
#include "Framework/Graphics/Lighting/IblBaker.h"

using namespace FiniteMath;

namespace Lighting
{
	uint64_t NowMsForHdriLog()
	{
		using namespace std::chrono;
		return static_cast<uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
	}
	namespace
	{

	std::wstring Utf8ToWide(const std::string& utf8)
	{
		if (utf8.empty()) return std::wstring();
		const int len = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), nullptr, 0);
		if (len <= 0) return std::wstring();
		std::wstring wide(static_cast<size_t>(len), L'\0');
		MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), wide.data(), len);
		return wide;
	}
	}

	uint64_t Fnv1aAppendForHdri(uint64_t hash, const void* data, size_t size)
	{
		const uint8_t* bytes = static_cast<const uint8_t*>(data);
		for (size_t i = 0; i < size; ++i)
		{
			hash ^= bytes[i];
			hash *= 1099511628211ull;
		}
		return hash;
	}
	std::string Hex16ForHdri(uint64_t value)
	{
		std::ostringstream ss;
		ss << std::hex << std::setw(16) << std::setfill('0') << value;
		return ss.str();
	}
	bool TryBuildHdriBinaryCachePath(const std::string& openPath, uint32_t maxStoredWidth, std::filesystem::path& outPath)
	{
		outPath.clear();
		if (openPath.empty()) return false;

		std::error_code ec;
		std::filesystem::path src(Utf8ToWide(openPath));
		if (!std::filesystem::exists(src, ec) || ec) return false;
		if (!std::filesystem::is_regular_file(src, ec) || ec) return false;

		const uint64_t size = static_cast<uint64_t>(std::filesystem::file_size(src, ec));
		if (ec) return false;
		const auto time = std::filesystem::last_write_time(src, ec);
		if (ec) return false;
		const int64_t ticks = time.time_since_epoch().count();

		std::wstring normalized = std::filesystem::absolute(src, ec).wstring();
		if (ec) normalized = src.wstring();
		std::transform(normalized.begin(), normalized.end(), normalized.begin(), [](wchar_t c)
			{
				wchar_t r = static_cast<wchar_t>(std::towlower(c));
				return r == L'\\' ? L'/' : r;
			});

		uint64_t hash = 1469598103934665603ull;
		hash = Fnv1aAppendForHdri(hash, normalized.data(), normalized.size() * sizeof(wchar_t));
		hash = Fnv1aAppendForHdri(hash, &size, sizeof(size));
		hash = Fnv1aAppendForHdri(hash, &ticks, sizeof(ticks));
		hash = Fnv1aAppendForHdri(hash, &maxStoredWidth, sizeof(maxStoredWidth));

		const std::filesystem::path dir = std::filesystem::path(L"AssetCache") / L"HdriCache";
		std::filesystem::create_directories(dir, ec);
		if (ec) return false;

		outPath = dir / (Hex16ForHdri(hash) + "_" + std::to_string(maxStoredWidth) + ".hdrc");
		return true;
	}
	namespace
	{

	#pragma pack(push, 1)
	struct HdriBinaryCacheHeader
	{
		uint32_t magic = 0x43524448u; // 'HDRC'
		uint32_t version = 1;
		uint32_t width = 0;
		uint32_t height = 0;
		uint64_t floatCount = 0;
		float medianLuminance = 0.18f;
		float p95Luminance = 1.0f;
		float sunKneeLuminance = 3.0f;
		float sunLimitLuminance = 8.0f;
		float maxLuminance = 1.0f;
	};
	#pragma pack(pop)

	bool TryLoadHdriBinaryCache(const std::filesystem::path& cachePath, const std::string& openPath, StandardShader::HdriSource& outSource)
	{
		outSource = StandardShader::HdriSource{};
		if (cachePath.empty()) return false;

		std::ifstream in(cachePath, std::ios::binary);
		if (!in) return false;

		HdriBinaryCacheHeader header{};
		in.read(reinterpret_cast<char*>(&header), sizeof(header));
		if (!in || header.magic != 0x43524448u || header.version != 1) return false;
		if (header.width == 0 || header.height == 0) return false;
		const uint64_t expectedCount = static_cast<uint64_t>(header.width) * header.height * 4ull;
		if (header.floatCount != expectedCount || header.floatCount > (1ull << 32)) return false;

		StandardShader::HdriSource src{};
		src.pathUtf8 = openPath;
		src.width = header.width;
		src.height = header.height;
		src.medianLuminance = header.medianLuminance;
		src.p95Luminance = header.p95Luminance;
		src.sunKneeLuminance = header.sunKneeLuminance;
		src.sunLimitLuminance = header.sunLimitLuminance;
		src.maxLuminance = header.maxLuminance;
		src.rgba32f.resize(static_cast<size_t>(header.floatCount));
		in.read(reinterpret_cast<char*>(src.rgba32f.data()), static_cast<std::streamsize>(src.rgba32f.size() * sizeof(float)));
		if (!in) return false;

		src.valid = true;
		outSource = std::move(src);
		return true;
	}

	void TrySaveHdriBinaryCache(const std::filesystem::path& cachePath, const StandardShader::HdriSource& source)
	{
		if (cachePath.empty() || !source.valid || source.rgba32f.empty()) return;

		std::error_code ec;
		std::filesystem::create_directories(cachePath.parent_path(), ec);
		if (ec) return;

		HdriBinaryCacheHeader header{};
		header.width = source.width;
		header.height = source.height;
		header.floatCount = static_cast<uint64_t>(source.rgba32f.size());
		header.medianLuminance = source.medianLuminance;
		header.p95Luminance = source.p95Luminance;
		header.sunKneeLuminance = source.sunKneeLuminance;
		header.sunLimitLuminance = source.sunLimitLuminance;
		header.maxLuminance = source.maxLuminance;

		std::ofstream out(cachePath, std::ios::binary | std::ios::trunc);
		if (!out) return;
		out.write(reinterpret_cast<const char*>(&header), sizeof(header));
		out.write(reinterpret_cast<const char*>(source.rgba32f.data()), static_cast<std::streamsize>(source.rgba32f.size() * sizeof(float)));
	}

	int ScanRadianceResolutionLine(const char* text, const char* format, int* height, int* width)
	{
	#if defined(_MSC_VER)
		return sscanf_s(text, format, height, width);
	#else
		return std::sscanf(text, format, height, width);
	#endif
	}

	bool ParseRadianceResolution(const std::string& line, uint32_t& width, uint32_t& height, bool& flipY)
	{
		int w = 0;
		int h = 0;
		flipY = false;

		if (ScanRadianceResolutionLine(line.c_str(), "-Y %d +X %d", &h, &w) == 2)
		{
			width = static_cast<uint32_t>((std::max)(w, 0));
			height = static_cast<uint32_t>((std::max)(h, 0));
			return width > 0 && height > 0;
		}
		if (ScanRadianceResolutionLine(line.c_str(), "+Y %d +X %d", &h, &w) == 2)
		{
			width = static_cast<uint32_t>((std::max)(w, 0));
			height = static_cast<uint32_t>((std::max)(h, 0));
			flipY = true;
			return width > 0 && height > 0;
		}
		if (ScanRadianceResolutionLine(line.c_str(), "-Y %d -X %d", &h, &w) == 2 ||
			ScanRadianceResolutionLine(line.c_str(), "+Y %d -X %d", &h, &w) == 2)
		{
			width = static_cast<uint32_t>((std::max)(w, 0));
			height = static_cast<uint32_t>((std::max)(h, 0));
			return width > 0 && height > 0;
		}
		return false;
	}

	IblVec3 RgbeToFloat(const uint8_t* p)
	{
		if (!p || p[3] == 0) return MakeVec3(0.0f, 0.0f, 0.0f);
		const float scale = std::ldexp(1.0f, static_cast<int>(p[3]) - (128 + 8));
		return MakeVec3(static_cast<float>(p[0]) * scale, static_cast<float>(p[1]) * scale, static_cast<float>(p[2]) * scale);
	}
	}

	// ファイル全体を読み込んだバイト列を前から読む。1 バイトずつ fgetc するより大幅に速い。
	struct HdriByteReader
	{
		const uint8_t* cur = nullptr;
		const uint8_t* end = nullptr;

		int Get() { return cur < end ? *cur++ : EOF; }
		size_t Remaining() const { return static_cast<size_t>(end - cur); }

		bool ReadAsciiLine(std::string& line)
		{
			line.clear();
			while (cur < end)
			{
				const char c = static_cast<char>(*cur++);
				if (c == '\r') continue;
				if (c == '\n') return true;
				line.push_back(c);
				if (line.size() > 4096) return true;
			}
			return !line.empty();
		}
	};

	bool ReadWholeFile(const std::wstring& widePath, std::vector<uint8_t>& out)
	{
		FILE* fp = nullptr;
		if (_wfopen_s(&fp, widePath.c_str(), L"rb") != 0 || !fp) return false;
		struct FileCloser { FILE* f = nullptr; ~FileCloser() { if (f) std::fclose(f); } } closer{ fp };
		if (_fseeki64(fp, 0, SEEK_END) != 0) return false;
		const long long size = _ftelli64(fp);
		if (size < 0 || _fseeki64(fp, 0, SEEK_SET) != 0) return false;
		out.resize(static_cast<size_t>(size));
		return out.empty() || std::fread(out.data(), 1, out.size(), fp) == out.size();
	}

	// Radiance ヘッダ (#? ... FORMAT=32-bit_rle_rgbe ... 解像度行) を読む。失敗時は理由を返す。
	const char* ReadRadianceHeader(HdriByteReader& reader, uint32_t& outWidth, uint32_t& outHeight, bool& outFlipY)
	{
		std::string line;
		if (!reader.ReadAsciiLine(line) || line.rfind("#?", 0) != 0) return "HDRI header is invalid. Use Radiance .hdr / .rgbe.";
		bool hasFormat = false;
		outWidth = 0;
		outHeight = 0;
		while (reader.ReadAsciiLine(line))
		{
			if (line.find("FORMAT=32-bit_rle_rgbe") != std::string::npos)
			{
				hasFormat = true;
				continue;
			}
			if (ParseRadianceResolution(line, outWidth, outHeight, outFlipY)) break;
		}
		if (!hasFormat || outWidth == 0 || outHeight == 0) return "HDRI is not a supported Radiance RLE RGBE file.";
		if (outWidth > 32767) return "HDRI image size is unsupported.";
		return nullptr;
	}

	// 新形式 RLE の 1 走査線 (成分ごとに srcW 個) を scanline へ展開する。失敗時は理由を返す。
	const char* DecodeRleScanline(HdriByteReader& reader, uint32_t srcW, std::vector<uint8_t>& scanline)
	{
		for (uint32_t ch = 0; ch < 4; ++ch)
		{
			uint8_t* channel = scanline.data() + static_cast<size_t>(ch) * srcW;
			uint32_t x = 0;
			while (x < srcW)
			{
				const int code = reader.Get();
				if (code == EOF || code == 0) return "HDRI RLE data is invalid.";
				if (code > 128)
				{
					const uint32_t count = static_cast<uint32_t>(code - 128);
					const int value = reader.Get();
					if (value == EOF || x + count > srcW) return "HDRI RLE run is invalid.";
					std::memset(channel + x, value, count);
					x += count;
				}
				else
				{
					const uint32_t count = static_cast<uint32_t>(code);
					if (x + count > srcW) return "HDRI RLE literal is invalid.";
					if (reader.Remaining() < count) return "HDRI RLE literal ended unexpectedly.";
					std::memcpy(channel + x, reader.cur, count);
					reader.cur += count;
					x += count;
				}
			}
		}
		return nullptr;
	}

	// 全走査線を RGBE (1画素4バイト、上から下) へ展開する。失敗時は理由を返す。
	const char* DecodeRadiancePixels(HdriByteReader& reader, uint32_t srcW, uint32_t srcH, bool flipY, std::vector<uint8_t>& rgbe)
	{
		rgbe.resize(static_cast<size_t>(srcW) * srcH * 4u);
		std::vector<uint8_t> scanline(static_cast<size_t>(srcW) * 4u);
		for (uint32_t y = 0; y < srcH; ++y)
		{
			if (reader.Remaining() < 4) return "HDRI ended unexpectedly while reading scanlines.";
			const uint8_t b0 = reader.cur[0], b1 = reader.cur[1], b2 = reader.cur[2], b3 = reader.cur[3];
			reader.cur += 4;

			const uint32_t dstY = flipY ? (srcH - 1u - y) : y;
			uint8_t* dst = rgbe.data() + static_cast<size_t>(dstY) * srcW * 4u;
			const bool isNewRle = srcW >= 8 && b0 == 2 && b1 == 2 && ((b2 << 8) | b3) == static_cast<int>(srcW);
			if (!isNewRle)
			{
				// 非圧縮の走査線。先頭4バイトは既に1画素目として読んでいる。
				dst[0] = b0;
				dst[1] = b1;
				dst[2] = b2;
				dst[3] = b3;
				const size_t remaining = (static_cast<size_t>(srcW) - 1u) * 4u;
				if (reader.Remaining() < remaining) return "HDRI flat data ended unexpectedly.";
				std::memcpy(dst + 4, reader.cur, remaining);
				reader.cur += remaining;
				continue;
			}

			if (const char* error = DecodeRleScanline(reader, srcW, scanline)) return error;
			for (uint32_t x = 0; x < srcW; ++x)
			{
				dst[static_cast<size_t>(x) * 4u + 0] = scanline[x];
				dst[static_cast<size_t>(x) * 4u + 1] = scanline[static_cast<size_t>(srcW) + x];
				dst[static_cast<size_t>(x) * 4u + 2] = scanline[static_cast<size_t>(srcW) * 2u + x];
				dst[static_cast<size_t>(x) * 4u + 3] = scanline[static_cast<size_t>(srcW) * 3u + x];
			}
		}
		return nullptr;
	}

	// 最近傍で maxStoredWidth 以下へ縮小しながら float RGBA へ直す。
	void ResampleRgbeToFloat(const std::vector<uint8_t>& rgbe, uint32_t srcW, uint32_t srcH, uint32_t maxStoredWidth,
		StandardShader::HdriSource& outSource)
	{
		uint32_t dstW = srcW;
		uint32_t dstH = srcH;
		if (dstW > maxStoredWidth)
		{
			dstW = maxStoredWidth;
			dstH = (std::max)(1u, static_cast<uint32_t>((static_cast<uint64_t>(srcH) * dstW) / srcW));
		}
		outSource.width = dstW;
		outSource.height = dstH;
		outSource.rgba32f.resize(static_cast<size_t>(dstW) * dstH * 4u);
		for (uint32_t y = 0; y < dstH; ++y)
		{
			const uint32_t sy = (std::min)(srcH - 1u, static_cast<uint32_t>((static_cast<uint64_t>(y) * srcH) / dstH));
			float* dst = outSource.rgba32f.data() + static_cast<size_t>(y) * dstW * 4u;
			for (uint32_t x = 0; x < dstW; ++x)
			{
				const uint32_t sx = (std::min)(srcW - 1u, static_cast<uint32_t>((static_cast<uint64_t>(x) * srcW) / dstW));
				const IblVec3 c = RgbeToFloat(rgbe.data() + (static_cast<size_t>(sy) * srcW + sx) * 4u);
				dst[static_cast<size_t>(x) * 4u + 0] = c.x;
				dst[static_cast<size_t>(x) * 4u + 1] = c.y;
				dst[static_cast<size_t>(x) * 4u + 2] = c.z;
				dst[static_cast<size_t>(x) * 4u + 3] = 1.0f;
			}
		}
	}

	// 自動HDRI補正用の頑健な輝度統計を作る。
	// 屋外HDRIの多くには、小さいが非常に明るい撮影済みの太陽が含まれる。
	// それをIBLへ焼き込むと、エンジン側の太陽と二重になり反射が不安定になる。
	void ComputeUpperHemisphereLuminanceStats(StandardShader::HdriSource& source)
	{
		const uint32_t w = source.width;
		const uint32_t h = source.height;
		// Equirectangularの上半球は、おおよそ画像上半分に相当する。
		const uint32_t upperRows = h / 2u + 1u;
		std::vector<float> upperLuminance;
		upperLuminance.reserve(static_cast<size_t>(w) * upperRows);
		float maxLum = 0.0f;
		for (uint32_t y = 0; y < (std::min)(upperRows, h); ++y)
		{
			const float* row = source.rgba32f.data() + static_cast<size_t>(y) * w * 4u;
			for (uint32_t x = 0; x < w; ++x)
			{
				const float lum = Luminance(MakeVec3(row[static_cast<size_t>(x) * 4u + 0], row[static_cast<size_t>(x) * 4u + 1], row[static_cast<size_t>(x) * 4u + 2]));
				if (!std::isfinite(lum)) continue;
				upperLuminance.push_back(lum);
				maxLum = (std::max)(maxLum, lum);
			}
		}
		if (upperLuminance.empty()) return;

		std::sort(upperLuminance.begin(), upperLuminance.end());
		const auto percentile = [&](float p) -> float
		{
			const size_t last = upperLuminance.size() - 1u;
			return upperLuminance[(std::min)(last, static_cast<size_t>(static_cast<double>(last) * p))];
		};
		source.medianLuminance = (std::max)(percentile(0.50f), 0.02f);
		source.p95Luminance = (std::max)(percentile(0.95f), source.medianLuminance);
		source.sunKneeLuminance = (std::max)(source.p95Luminance * 1.35f, source.medianLuminance * 5.0f);
		source.sunLimitLuminance = (std::max)(source.sunKneeLuminance * 2.35f, source.medianLuminance * 14.0f);
		source.sunLimitLuminance = (std::max)(source.sunLimitLuminance, 4.0f);
		source.maxLuminance = maxLum;
	}

	bool LoadRadianceHdriDownsampled(const std::string& pathUtf8, uint32_t maxStoredWidth, StandardShader::HdriSource& outSource, std::string& outStatus, std::atomic<int>* stage)
	{
		outSource = StandardShader::HdriSource{};
		outStatus.clear();
		const auto setStage = [&](int value) { if (stage) stage->store(value); };
		const auto fail = [&](const char* message)
		{
			outStatus = message;
			setStage(-1);
			return false;
		};
		setStage(1);

		const std::string resolvedPath = Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(pathUtf8.c_str());
		const std::string& openPath = resolvedPath.empty() ? pathUtf8 : resolvedPath;
		const std::wstring widePath = Utf8ToWide(openPath);
		if (widePath.empty()) return fail("HDRI path could not be converted from UTF-8 to UTF-16.");

		std::filesystem::path hdriCachePath;
		if (TryBuildHdriBinaryCachePath(openPath, maxStoredWidth, hdriCachePath))
		{
			StandardShader::HdriSource cachedSource{};
			if (TryLoadHdriBinaryCache(hdriCachePath, openPath, cachedSource))
			{
				outSource = std::move(cachedSource);
				outStatus = "HDRI binary cache loaded. Source Radiance decode was skipped.";
				setStage(4);
				return true;
			}
		}

		std::vector<uint8_t> fileBytes;
		if (!ReadWholeFile(widePath, fileBytes)) return fail("HDRI file could not be opened. Check the path and permission.");
		HdriByteReader reader{ fileBytes.data(), fileBytes.data() + fileBytes.size() };

		uint32_t srcW = 0;
		uint32_t srcH = 0;
		bool flipY = false;
		if (const char* error = ReadRadianceHeader(reader, srcW, srcH, flipY)) return fail(error);

		setStage(2);
		std::vector<uint8_t> rgbe;
		if (const char* error = DecodeRadiancePixels(reader, srcW, srcH, flipY, rgbe)) return fail(error);
		fileBytes.clear();
		fileBytes.shrink_to_fit();

		setStage(3);
		StandardShader::HdriSource newSource{};
		newSource.pathUtf8 = openPath;
		ResampleRgbeToFloat(rgbe, srcW, srcH, maxStoredWidth, newSource);
		ComputeUpperHemisphereLuminanceStats(newSource);
		newSource.valid = true;
		TrySaveHdriBinaryCache(hdriCachePath, newSource);
		outSource = std::move(newSource);
		outStatus = "HDRI decoded and binary cache was updated. Sun/ground cleanup is applied while building the skybox and IBL maps.";
		setStage(4);
		return true;
	}
}
