#include "Framework/Graphics/Lighting/IblBaker.h"

#include <ppl.h>
#include "Framework/Core/Logger.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Core/FiniteMath.h"
#include "Framework/Graphics/RayTracing/DxrSceneRegistration.h"
#include "Framework/Graphics/Lighting/HdriLoader.h"

using namespace FiniteMath;

namespace Lighting
{
	namespace
	{
	IblVec3 Mul(IblVec3 a, IblVec3 b);


	static constexpr float kIblPi = 3.14159265359f;
	static constexpr uint32_t kRuntimeIrradianceSamples = 4;
	static constexpr uint32_t kRuntimePrefilterSamples = 4;
	static constexpr uint32_t kRuntimeBrdfSamples = 16;

	constexpr std::uint32_t kGeneratedIblCacheMagic = 0x344C4249u; // "IBL4"
	constexpr std::uint32_t kGeneratedIblCacheVersion = 1u;
	constexpr std::uint64_t kGeneratedIblMaxFloats = 256ull * 1024ull * 1024ull;
	}

	std::uint64_t BuildGeneratedIblCacheKey(
		const LightConstantBuffer& light,
		const StandardShader::HdriSource* hdri,
		bool preview)
	{
		std::uint64_t hash = 1469598103934665603ull;
		hash = Fnv1aAppendForHdri(hash, &kGeneratedIblCacheVersion, sizeof(kGeneratedIblCacheVersion));
		const std::uint8_t previewByte = preview ? 1u : 0u;
		hash = Fnv1aAppendForHdri(hash, &previewByte, sizeof(previewByte));
		const UINT dimensions[] =
		{
			preview ? kPreviewEnvironmentCubeSize : kRuntimeEnvironmentCubeSize,
			preview ? kPreviewIrradianceCubeSize : kRuntimeIrradianceCubeSize,
			preview ? kPreviewPrefilteredCubeSize : kRuntimePrefilteredCubeSize,
			preview ? kPreviewPrefilteredMipCount : kRuntimePrefilteredMipCount,
			preview ? kPreviewBrdfLutSize : kRuntimeBrdfLutSize,
			kRuntimeIrradianceSamples,
			kRuntimePrefilterSamples,
			kRuntimeBrdfSamples
		};
		hash = Fnv1aAppendForHdri(hash, dimensions, sizeof(dimensions));

		if (hdri && hdri->valid)
		{
			const std::uint8_t external = 1u;
			hash = Fnv1aAppendForHdri(hash, &external, sizeof(external));
			std::filesystem::path sourceCachePath;
			if (TryBuildHdriBinaryCachePath(hdri->pathUtf8, kRuntimeMaxStoredHdriWidth, sourceCachePath))
			{
				const std::wstring stable = sourceCachePath.lexically_normal().wstring();
				hash = Fnv1aAppendForHdri(hash, stable.data(), stable.size() * sizeof(wchar_t));
			}
			else
			{
				hash = Fnv1aAppendForHdri(hash, hdri->pathUtf8.data(), hdri->pathUtf8.size());
			}
			hash = Fnv1aAppendForHdri(hash, &hdri->width, sizeof(hdri->width));
			hash = Fnv1aAppendForHdri(hash, &hdri->height, sizeof(hdri->height));
			hash = Fnv1aAppendForHdri(hash, &hdri->medianLuminance, sizeof(hdri->medianLuminance));
			hash = Fnv1aAppendForHdri(hash, &hdri->p95Luminance, sizeof(hdri->p95Luminance));
			hash = Fnv1aAppendForHdri(hash, &hdri->sunKneeLuminance, sizeof(hdri->sunKneeLuminance));
			hash = Fnv1aAppendForHdri(hash, &hdri->sunLimitLuminance, sizeof(hdri->sunLimitLuminance));
		}
		else
		{
			const std::uint8_t external = 0u;
			hash = Fnv1aAppendForHdri(hash, &external, sizeof(external));
			// These are exactly the fields sampled by SampleDefaultEnvironment().
			hash = Fnv1aAppendForHdri(hash, &light.environmentGroundColor, sizeof(light.environmentGroundColor));
			hash = Fnv1aAppendForHdri(hash, &light.environmentHorizonColor, sizeof(light.environmentHorizonColor));
			hash = Fnv1aAppendForHdri(hash, &light.environmentZenithColor, sizeof(light.environmentZenithColor));
			hash = Fnv1aAppendForHdri(hash, &light.skySunDirection, sizeof(light.skySunDirection));
			hash = Fnv1aAppendForHdri(hash, &light.timeOfDayParams, sizeof(light.timeOfDayParams));
			hash = Fnv1aAppendForHdri(hash, &light.skySunColor, sizeof(light.skySunColor));
		}
		return hash;
	}
	namespace
	{

	std::filesystem::path GeneratedIblCachePath(std::uint64_t key)
	{
		return std::filesystem::path("AssetCache") / "IblCache" / (Hex16ForHdri(key) + ".iblcache");
	}

	bool ReadGeneratedIblTexture(std::ifstream& in, IblFloatTexture& tex)
	{
		std::uint32_t width = 0, height = 0, arraySize = 0, mipLevels = 0, subCount = 0;
		in.read(reinterpret_cast<char*>(&width), sizeof(width));
		in.read(reinterpret_cast<char*>(&height), sizeof(height));
		in.read(reinterpret_cast<char*>(&arraySize), sizeof(arraySize));
		in.read(reinterpret_cast<char*>(&mipLevels), sizeof(mipLevels));
		in.read(reinterpret_cast<char*>(&subCount), sizeof(subCount));
		if (!in || width == 0 || height == 0 || arraySize == 0 || mipLevels == 0 ||
			width > 16384u || height > 16384u || arraySize > 64u || mipLevels > 16u ||
			subCount != arraySize * mipLevels || subCount > 4096u) return false;
		tex = {};
		tex.width = width;
		tex.height = height;
		tex.arraySize = arraySize;
		tex.mipLevels = mipLevels;
		tex.subresources.resize(subCount);
		std::uint64_t totalFloats = 0;
		for (std::uint32_t subIndex = 0; subIndex < subCount; ++subIndex)
		{
			auto& sub = tex.subresources[subIndex];
			std::uint64_t count = 0;
			in.read(reinterpret_cast<char*>(&count), sizeof(count));
			const std::uint32_t mip = subIndex % mipLevels;
			const std::uint64_t mipW = (std::max<std::uint64_t>)(1ull, static_cast<std::uint64_t>(width) >> mip);
			const std::uint64_t mipH = (std::max<std::uint64_t>)(1ull, static_cast<std::uint64_t>(height) >> mip);
			const std::uint64_t expectedCount = mipW * mipH * 4ull;
			if (!in || count != expectedCount || count > kGeneratedIblMaxFloats ||
				totalFloats + count > kGeneratedIblMaxFloats) return false;
			totalFloats += count;
			sub.resize(static_cast<std::size_t>(count));
			if (count != 0) in.read(reinterpret_cast<char*>(sub.data()), static_cast<std::streamsize>(count * sizeof(float)));
			if (!in) return false;
		}
		return true;
	}

	void WriteGeneratedIblTexture(std::ofstream& out, const IblFloatTexture& tex)
	{
		const std::uint32_t width = tex.width;
		const std::uint32_t height = tex.height;
		const std::uint32_t arraySize = tex.arraySize;
		const std::uint32_t mipLevels = tex.mipLevels;
		const std::uint32_t subCount = static_cast<std::uint32_t>(tex.subresources.size());
		out.write(reinterpret_cast<const char*>(&width), sizeof(width));
		out.write(reinterpret_cast<const char*>(&height), sizeof(height));
		out.write(reinterpret_cast<const char*>(&arraySize), sizeof(arraySize));
		out.write(reinterpret_cast<const char*>(&mipLevels), sizeof(mipLevels));
		out.write(reinterpret_cast<const char*>(&subCount), sizeof(subCount));
		for (const auto& sub : tex.subresources)
		{
			const std::uint64_t count = static_cast<std::uint64_t>(sub.size());
			out.write(reinterpret_cast<const char*>(&count), sizeof(count));
			if (!sub.empty()) out.write(reinterpret_cast<const char*>(sub.data()), static_cast<std::streamsize>(sub.size() * sizeof(float)));
		}
	}
	}

	bool TryLoadGeneratedIblCache(
		std::uint64_t key,
		IblFloatTexture& environment,
		IblFloatTexture& irradiance,
		IblFloatTexture& prefiltered,
		IblFloatTexture& brdf)
	{
		std::ifstream in(GeneratedIblCachePath(key), std::ios::binary);
		if (!in) return false;
		std::uint32_t magic = 0, version = 0;
		std::uint64_t storedKey = 0;
		in.read(reinterpret_cast<char*>(&magic), sizeof(magic));
		in.read(reinterpret_cast<char*>(&version), sizeof(version));
		in.read(reinterpret_cast<char*>(&storedKey), sizeof(storedKey));
		if (!in || magic != kGeneratedIblCacheMagic || version != kGeneratedIblCacheVersion || storedKey != key) return false;
		return ReadGeneratedIblTexture(in, environment) &&
			ReadGeneratedIblTexture(in, irradiance) &&
			ReadGeneratedIblTexture(in, prefiltered) &&
			ReadGeneratedIblTexture(in, brdf);
	}
	void StoreGeneratedIblCache(
		std::uint64_t key,
		const IblFloatTexture& environment,
		const IblFloatTexture& irradiance,
		const IblFloatTexture& prefiltered,
		const IblFloatTexture& brdf)
	{
		const auto path = GeneratedIblCachePath(key);
		std::error_code ec;
		std::filesystem::create_directories(path.parent_path(), ec);
		if (ec) return;
		auto temp = path;
		temp += ".tmp";
		std::ofstream out(temp, std::ios::binary | std::ios::trunc);
		if (!out) return;
		out.write(reinterpret_cast<const char*>(&kGeneratedIblCacheMagic), sizeof(kGeneratedIblCacheMagic));
		out.write(reinterpret_cast<const char*>(&kGeneratedIblCacheVersion), sizeof(kGeneratedIblCacheVersion));
		out.write(reinterpret_cast<const char*>(&key), sizeof(key));
		WriteGeneratedIblTexture(out, environment);
		WriteGeneratedIblTexture(out, irradiance);
		WriteGeneratedIblTexture(out, prefiltered);
		WriteGeneratedIblTexture(out, brdf);
		out.flush();
		if (!out.good())
		{
			out.close();
			std::filesystem::remove(temp, ec);
			return;
		}
		out.close();
		std::filesystem::remove(path, ec);
		ec.clear();
		std::filesystem::rename(temp, path, ec);
		if (ec) std::filesystem::remove(temp, ec);
	}
	IblVec3 MakeVec3(float x, float y, float z)
	{
		IblVec3 v{};
		v.x = x; v.y = y; v.z = z;
		return v;
	}
	namespace
	{

	IblVec3 Add(IblVec3 a, IblVec3 b) { return MakeVec3(a.x + b.x, a.y + b.y, a.z + b.z); }
	IblVec3 Sub(IblVec3 a, IblVec3 b) { return MakeVec3(a.x - b.x, a.y - b.y, a.z - b.z); }
	IblVec3 Mul(IblVec3 a, float s) { return MakeVec3(a.x * s, a.y * s, a.z * s); }
	IblVec3 Mul(IblVec3 a, IblVec3 b) { return MakeVec3(a.x * b.x, a.y * b.y, a.z * b.z); }
	float Dot(IblVec3 a, IblVec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
	IblVec3 Cross(IblVec3 a, IblVec3 b)
	{
		return MakeVec3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
	}
	IblVec3 Normalize(IblVec3 v)
	{
		const float lenSq = (std::max)(Dot(v, v), 1.0e-12f);
		const float invLen = 1.0f / std::sqrt(lenSq);
		return Mul(v, invLen);
	}
	IblVec3 Lerp(IblVec3 a, IblVec3 b, float t)
	{
		return MakeVec3(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t);
	}
	float Saturate(float x) { return (std::min)((std::max)(x, 0.0f), 1.0f); }
	float Smooth01(float t)
	{
		t = Saturate(t);
		return t * t * (3.0f - 2.0f * t);
	}
	}

	float Luminance(IblVec3 c)
	{
		return (std::max)(0.0f, c.x * 0.2126f + c.y * 0.7152f + c.z * 0.0722f);
	}
	namespace
	{
	IblVec3 ClampRgbPositive(IblVec3 c)
	{
		return MakeVec3((std::max)(0.0f, c.x), (std::max)(0.0f, c.y), (std::max)(0.0f, c.z));
	}
	IblVec3 CompressLuminance(IblVec3 c, float knee, float limit)
	{
		c = ClampRgbPositive(c);
		const float lum = Luminance(c);
		if (lum <= knee || lum <= 1.0e-6f)
			return c;

		limit = (std::max)(limit, knee + 0.25f);
		const float range = (std::max)(limit - knee, 0.25f);
		const float compressedLum = knee + range * (1.0f - std::exp(-(lum - knee) / range));
		return Mul(c, compressedLum / lum);
	}

	IblVec3 ToVec3(const DirectX::XMFLOAT4& c)
	{
		return MakeVec3(c.x, c.y, c.z);
	}

	IblVec3 DirectionFromCubeFace(UINT face, float u, float v)
	{
		switch (face)
		{
		default:
		case 0: return Normalize(MakeVec3(1.0f, -v, -u)); // +X
		case 1: return Normalize(MakeVec3(-1.0f, -v, u)); // -X
		case 2: return Normalize(MakeVec3(u, 1.0f, v)); // +Y
		case 3: return Normalize(MakeVec3(u, -1.0f, -v)); // -Y
		case 4: return Normalize(MakeVec3(u, -v, 1.0f)); // +Z
		case 5: return Normalize(MakeVec3(-u, -v, -1.0f)); // -Z
		}
	}

	IblVec3 SampleDefaultEnvironmentNoSun(IblVec3 dir, const LightConstantBuffer& light)
	{
		dir = Normalize(dir);
		const IblVec3 ground = ToVec3(light.environmentGroundColor);
		const IblVec3 horizon = ToVec3(light.environmentHorizonColor);
		const IblVec3 zenith = ToVec3(light.environmentZenithColor);

		// 外部HDRI未読み込み時にフォールバック元cubemapとして使う手続き型HDR空。
		const float upper = Saturate(dir.y);
		const float lower = Saturate(-dir.y);
		const float horizonBand = std::pow(1.0f - Saturate(std::fabs(dir.y)), 2.5f);

		IblVec3 sky = Lerp(horizon, zenith, upper * upper);
		IblVec3 below = Lerp(horizon, ground, lower * 0.85f);
		IblVec3 env = (dir.y >= 0.0f) ? sky : below;
		env = Add(env, Mul(horizon, horizonBand * 0.18f));
		return env;
	}

	IblVec3 SampleDefaultEnvironment(IblVec3 dir, const LightConstantBuffer& light)
	{
		dir = Normalize(dir);
		IblVec3 env = SampleDefaultEnvironmentNoSun(dir, light);

		IblVec3 sunDir = Normalize(MakeVec3(light.skySunDirection.x, light.skySunDirection.y, light.skySunDirection.z));
		if (Dot(sunDir, sunDir) <= 1.0e-10f)
			sunDir = Normalize(MakeVec3(-0.35f, 0.72f, -0.45f));
		const float sunset = Saturate(light.timeOfDayParams.z);
		const float night = Saturate(light.timeOfDayParams.w);
		const float sunCore = std::pow(Saturate(Dot(dir, sunDir)), 6400.0f) * (0.42f + 0.62f * sunset) * (1.0f - night);
		const float sunGlow = std::pow(Saturate(Dot(dir, sunDir)), 84.0f) * (0.010f + 0.038f * sunset) * (1.0f - night);
		const IblVec3 sunColor = MakeVec3(light.skySunColor.x, light.skySunColor.y, light.skySunColor.z);
		env = Add(env, Mul(sunColor, sunCore + sunGlow));
		return env;
	}

	IblVec3 SampleExternalHdriRaw(IblVec3 dir, const StandardShader::HdriSource* hdri)
	{
		if (!hdri || !hdri->valid || hdri->width == 0 || hdri->height == 0 || hdri->rgba32f.empty())
			return MakeVec3(0.0f, 0.0f, 0.0f);

		dir = Normalize(dir);
		// Equirectangularマッピング: uは水平方向にラップし、vは垂直方向にクランプする。
		// atan2の符号を反転し、読み込んだHDRIがおおよそ手続き型skyboxと同じ方向を向くようにする。
		float u = 0.5f - std::atan2(dir.z, dir.x) / (2.0f * kIblPi);
		const float dirY = std::clamp(dir.y, -1.0f, 1.0f);
		float v = std::acos(dirY) / kIblPi;
		u = u - std::floor(u);
		v = Saturate(v);

		const float x = u * static_cast<float>(hdri->width);
		const float y = v * static_cast<float>(hdri->height - 1u);
		const int x0 = static_cast<int>(std::floor(x)) % static_cast<int>(hdri->width);
		const int x1 = (x0 + 1) % static_cast<int>(hdri->width);
		const int y0 = (std::max)(0, (std::min)(static_cast<int>(hdri->height) - 1, static_cast<int>(std::floor(y))));
		const int y1 = (std::max)(0, (std::min)(static_cast<int>(hdri->height) - 1, y0 + 1));
		const float tx = x - std::floor(x);
		const float ty = y - std::floor(y);

		auto fetch = [&](int px, int py) -> IblVec3
		{
			const size_t idx = (static_cast<size_t>(py) * hdri->width + static_cast<size_t>(px)) * 4u;
			return MakeVec3(hdri->rgba32f[idx + 0], hdri->rgba32f[idx + 1], hdri->rgba32f[idx + 2]);
		};

		const IblVec3 c00 = fetch(x0, y0);
		const IblVec3 c10 = fetch(x1, y0);
		const IblVec3 c01 = fetch(x0, y1);
		const IblVec3 c11 = fetch(x1, y1);
		return Lerp(Lerp(c00, c10, tx), Lerp(c01, c11, tx), ty);
	}

	IblVec3 SampleExternalHdriNeutralFallbackNoSun(IblVec3 dir)
	{
		// 外部HDRIは読み込み/再構築時だけcubemapへベイクされる。
		// そのため、このフォールバックは現在のTime of Day色に依存させない。
		dir = Normalize(dir);
		const IblVec3 ground = MakeVec3(0.055f, 0.060f, 0.065f);
		const IblVec3 horizon = MakeVec3(0.54f, 0.66f, 0.78f);
		const IblVec3 zenith = MakeVec3(0.16f, 0.31f, 0.56f);

		const float upper = Saturate(dir.y);
		const float lower = Saturate(-dir.y);
		const float horizonBand = std::pow(1.0f - Saturate(std::fabs(dir.y)), 2.5f);

		IblVec3 sky = Lerp(horizon, zenith, upper * upper);
		IblVec3 below = Lerp(horizon, ground, lower * 0.85f);
		IblVec3 env = (dir.y >= 0.0f) ? sky : below;
		env = Add(env, Mul(horizon, horizonBand * 0.18f));
		return env;
	}

	IblVec3 SampleExternalHdriCleaned(IblVec3 dir, const LightConstantBuffer& light, const StandardShader::HdriSource* hdri)
	{
		(void)light;
		dir = Normalize(dir);
		IblVec3 c = SampleExternalHdriRaw(dir, hdri);
		const IblVec3 neutralNoSun = SampleExternalHdriNeutralFallbackNoSun(dir);

		// 下半球に写り込んだ地面や建物を、安定した
		// ニュートラルな下側の空へ置き換える。ここではTime of Day色を使わない。
		const float lowerMask = Smooth01((0.080f - dir.y) / 0.220f);
		c = Lerp(c, neutralNoSun, lowerMask);

		// 撮影済みの太陽など、小さく極端に明るいハイライトを除去する。
		const float lum = Luminance(c);
		const float knee = (std::max)(hdri ? hdri->sunKneeLuminance : 3.0f, 1.0f);
		const float limit = (std::max)(hdri ? hdri->sunLimitLuminance : 8.0f, knee + 0.25f);
		if (lum > knee)
		{
			IblVec3 compressed = CompressLuminance(c, knee, limit);
			const float sunMask = Smooth01((lum - knee) / (limit - knee));
			c = Lerp(compressed, neutralNoSun, sunMask * 0.88f);
		}

		return ClampRgbPositive(c);
	}

	IblVec3 SampleEnvironment(IblVec3 dir, const LightConstantBuffer& light, const StandardShader::HdriSource* hdri)
	{
		return (hdri && hdri->valid) ? SampleExternalHdriCleaned(dir, light, hdri) : SampleDefaultEnvironment(dir, light);
	}

	void MakeTangentBasis(IblVec3 n, IblVec3& t, IblVec3& b)
	{
		const IblVec3 up = (std::fabs(n.y) < 0.999f) ? MakeVec3(0.0f, 1.0f, 0.0f) : MakeVec3(1.0f, 0.0f, 0.0f);
		t = Normalize(Cross(up, n));
		b = Cross(n, t);
	}

	float RadicalInverseVdC(uint32_t bits)
	{
		bits = (bits << 16u) | (bits >> 16u);
		bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
		bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
		bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
		bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
		return static_cast<float>(bits) * 2.3283064365386963e-10f;
	}

	DirectX::XMFLOAT2 Hammersley(uint32_t i, uint32_t n)
	{
		return DirectX::XMFLOAT2(static_cast<float>(i) / static_cast<float>((std::max)(n, 1u)), RadicalInverseVdC(i));
	}

	IblVec3 ImportanceSampleGGX(const DirectX::XMFLOAT2& xi, IblVec3 n, float roughness)
	{
		const float a = roughness * roughness;
		const float phi = 2.0f * kIblPi * xi.x;
		const float cosTheta = std::sqrt((1.0f - xi.y) / (1.0f + (a * a - 1.0f) * xi.y));
		const float sinTheta = std::sqrt((std::max)(0.0f, 1.0f - cosTheta * cosTheta));

		const IblVec3 hLocal = MakeVec3(std::cos(phi) * sinTheta, std::sin(phi) * sinTheta, cosTheta);
		IblVec3 t, b;
		MakeTangentBasis(n, t, b);
		return Normalize(Add(Add(Mul(t, hLocal.x), Mul(b, hLocal.y)), Mul(n, hLocal.z)));
	}

	float GeometrySchlickGGXForIBL(float ndotv, float roughness)
	{
		const float a = roughness;
		const float k = (a * a) * 0.5f;
		return ndotv / (ndotv * (1.0f - k) + k + 1.0e-6f);
	}

	float GeometrySmithForIBL(float ndotv, float ndotl, float roughness)
	{
		return GeometrySchlickGGXForIBL(ndotv, roughness) * GeometrySchlickGGXForIBL(ndotl, roughness);
	}

	void StorePixel(std::vector<float>& dst, UINT width, UINT x, UINT y, IblVec3 c, float a = 1.0f)
	{
		const size_t idx = (static_cast<size_t>(y) * width + x) * 4u;
		dst[idx + 0] = c.x;
		dst[idx + 1] = c.y;
		dst[idx + 2] = c.z;
		dst[idx + 3] = a;
	}
	}

	IblFloatTexture GenerateEnvironmentCube(const LightConstantBuffer& light, const StandardShader::HdriSource* hdri, UINT size)
	{
		IblFloatTexture tex{};
		tex.width = size;
		tex.height = size;
		tex.arraySize = 6;
		tex.mipLevels = 1;
		tex.subresources.resize(6);
		for (UINT face = 0; face < 6; ++face)
		{
			auto& data = tex.subresources[face];
			data.resize(static_cast<size_t>(size) * size * 4u);
			for (UINT y = 0; y < size; ++y)
			{
				for (UINT x = 0; x < size; ++x)
				{
					const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(size) * 2.0f - 1.0f;
					const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(size) * 2.0f - 1.0f;
					const IblVec3 dir = DirectionFromCubeFace(face, u, v);
					StorePixel(data, size, x, y, SampleEnvironment(dir, light, hdri));
				}
			}
		}
		return tex;
	}
	IblFloatTexture GenerateIrradianceCube(const LightConstantBuffer& light, const StandardShader::HdriSource* hdri, UINT size)
	{
		constexpr uint32_t kSampleCount = kRuntimeIrradianceSamples;
		IblFloatTexture tex{};
		tex.width = size;
		tex.height = size;
		tex.arraySize = 6;
		tex.mipLevels = 1;
		tex.subresources.resize(6);

		for (UINT face = 0; face < 6; ++face)
		{
			auto& data = tex.subresources[face];
			data.resize(static_cast<size_t>(size) * size * 4u);
			for (UINT y = 0; y < size; ++y)
			{
				for (UINT x = 0; x < size; ++x)
				{
					const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(size) * 2.0f - 1.0f;
					const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(size) * 2.0f - 1.0f;
					const IblVec3 n = DirectionFromCubeFace(face, u, v);
					IblVec3 t, b;
					MakeTangentBasis(n, t, b);

					IblVec3 sum = MakeVec3(0, 0, 0);
					for (uint32_t i = 0; i < kSampleCount; ++i)
					{
						const DirectX::XMFLOAT2 xi = Hammersley(i, kSampleCount);
						const float phi = 2.0f * kIblPi * xi.x;
						const float cosTheta = std::sqrt(1.0f - xi.y);
						const float sinTheta = std::sqrt(xi.y);
						const IblVec3 local = MakeVec3(std::cos(phi) * sinTheta, std::sin(phi) * sinTheta, cosTheta);
						const IblVec3 sampleDir = Normalize(Add(Add(Mul(t, local.x), Mul(b, local.y)), Mul(n, local.z)));
						sum = Add(sum, SampleEnvironment(sampleDir, light, hdri));
					}
					StorePixel(data, size, x, y, Mul(sum, kIblPi / static_cast<float>(kSampleCount)));
				}
			}
		}
		return tex;
	}
	IblFloatTexture GeneratePrefilteredCube(const LightConstantBuffer& light, const StandardShader::HdriSource* hdri, UINT baseSize, UINT mipLevels)
	{
		constexpr uint32_t kSampleCount = kRuntimePrefilterSamples;
		IblFloatTexture tex{};
		tex.width = baseSize;
		tex.height = baseSize;
		tex.arraySize = 6;
		tex.mipLevels = mipLevels;
		tex.subresources.resize(static_cast<size_t>(6) * mipLevels);

		for (UINT face = 0; face < 6; ++face)
		{
			for (UINT mip = 0; mip < mipLevels; ++mip)
			{
				const UINT size = (std::max)(1u, baseSize >> mip);
				const float roughness = (mipLevels <= 1) ? 0.0f : static_cast<float>(mip) / static_cast<float>(mipLevels - 1);
				auto& data = tex.subresources[static_cast<size_t>(face) * mipLevels + mip];
				data.resize(static_cast<size_t>(size) * size * 4u);

				for (UINT y = 0; y < size; ++y)
				{
					for (UINT x = 0; x < size; ++x)
					{
						const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(size) * 2.0f - 1.0f;
						const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(size) * 2.0f - 1.0f;
						const IblVec3 r = DirectionFromCubeFace(face, u, v);
						const IblVec3 n = r;
						const IblVec3 view = r;

						IblVec3 prefiltered = MakeVec3(0, 0, 0);
						float totalWeight = 0.0f;
						for (uint32_t i = 0; i < kSampleCount; ++i)
						{
							const DirectX::XMFLOAT2 xi = Hammersley(i, kSampleCount);
							const IblVec3 h = ImportanceSampleGGX(xi, n, (std::max)(roughness, 0.03f));
							const IblVec3 l = Normalize(Sub(Mul(h, 2.0f * Dot(view, h)), view));
							const float ndotl = Saturate(Dot(n, l));
							if (ndotl > 0.0f)
							{
								prefiltered = Add(prefiltered, Mul(SampleEnvironment(l, light, hdri), ndotl));
								totalWeight += ndotl;
							}
						}
						prefiltered = Mul(prefiltered, 1.0f / (std::max)(totalWeight, 1.0e-5f));
						StorePixel(data, size, x, y, prefiltered);
					}
				}
			}
		}
		return tex;
	}
	IblFloatTexture GenerateBrdfLut(UINT size)
	{
		constexpr uint32_t kSampleCount = kRuntimeBrdfSamples;
		IblFloatTexture tex{};
		tex.width = size;
		tex.height = size;
		tex.arraySize = 1;
		tex.mipLevels = 1;
		tex.subresources.resize(1);
		auto& data = tex.subresources[0];
		data.resize(static_cast<size_t>(size) * size * 4u);

		const IblVec3 n = MakeVec3(0.0f, 0.0f, 1.0f);
		for (UINT y = 0; y < size; ++y)
		{
			for (UINT x = 0; x < size; ++x)
			{
				const float ndotv = (static_cast<float>(x) + 0.5f) / static_cast<float>(size);
				const float roughness = (static_cast<float>(y) + 0.5f) / static_cast<float>(size);
				const IblVec3 v = Normalize(MakeVec3(std::sqrt((std::max)(0.0f, 1.0f - ndotv * ndotv)), 0.0f, ndotv));

				float a = 0.0f;
				float b = 0.0f;
				for (uint32_t i = 0; i < kSampleCount; ++i)
				{
					const DirectX::XMFLOAT2 xi = Hammersley(i, kSampleCount);
					const IblVec3 h = ImportanceSampleGGX(xi, n, roughness);
					const IblVec3 l = Normalize(Sub(Mul(h, 2.0f * Dot(v, h)), v));

					const float ndotl = Saturate(l.z);
					const float ndoth = Saturate(h.z);
					const float vdoth = Saturate(Dot(v, h));
					if (ndotl > 0.0f)
					{
						const float g = GeometrySmithForIBL(ndotv, ndotl, roughness);
						const float gVis = (g * vdoth) / ((std::max)(ndoth * ndotv, 1.0e-6f));
						const float fc = std::pow(1.0f - vdoth, 5.0f);
						a += (1.0f - fc) * gVis;
						b += fc * gVis;
					}
				}

				a /= static_cast<float>(kSampleCount);
				b /= static_cast<float>(kSampleCount);
				StorePixel(data, size, x, y, MakeVec3(a, b, 0.0f));
			}
		}
		return tex;
	}
}
