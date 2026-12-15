#pragma once

#include <d3dcompiler.h>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>
#include <mutex>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <algorithm>

#include "Framework/Shader/ShaderHotReload/ShaderHotReload.h"

// Persistent D3DCompiler bytecode cache.
// The cache survives process/Visual Studio restarts and is automatically invalidated when the
// shader itself or one of its quoted/standard include dependencies changes.
namespace EngineShaderBytecodeCache
{
	constexpr std::uint32_t kMagic = 0x43424853u; // "SHBC"
	constexpr std::uint32_t kVersion = 2u;
	constexpr std::uint64_t kMaxBlobBytes = 128ull * 1024ull * 1024ull;

	inline std::mutex& CacheMutex()
	{
		static std::mutex m;
		return m;
	}

	inline std::uint64_t FnvAppend(std::uint64_t h, const void* data, size_t size)
	{
		const auto* p = static_cast<const std::uint8_t*>(data);
		for (size_t i = 0; i < size; ++i)
		{
			h ^= static_cast<std::uint64_t>(p[i]);
			h *= 1099511628211ull;
		}
		return h;
	}

	inline std::uint64_t FnvString(std::uint64_t h, std::string_view s)
	{
		return FnvAppend(h, s.data(), s.size());
	}

	inline std::string NarrowPathKey(const std::filesystem::path& p)
	{
		std::error_code ec;
		std::filesystem::path q = std::filesystem::absolute(p, ec);
		if (ec) q = p;
		q = q.lexically_normal();
#if defined(_WIN32)
		auto u8 = q.generic_u8string();
		std::string out(u8.begin(), u8.end());
		for (char& c : out)
		{
			const unsigned char uc = static_cast<unsigned char>(c);
			if (uc >= 'A' && uc <= 'Z') c = static_cast<char>(uc - 'A' + 'a');
		}
		return out;
#else
		return q.generic_string();
#endif
	}

	inline bool ReadWholeFile(const std::filesystem::path& p, std::string& out)
	{
		out.clear();
		std::ifstream f(p, std::ios::binary | std::ios::ate);
		if (!f.is_open()) return false;
		const std::streamoff end = f.tellg();
		if (end < 0 || end > static_cast<std::streamoff>(64ull * 1024ull * 1024ull)) return false;
		out.resize(static_cast<size_t>(end));
		f.seekg(0, std::ios::beg);
		if (!out.empty()) f.read(out.data(), static_cast<std::streamsize>(out.size()));
		return static_cast<size_t>(f.gcount()) == out.size() || (out.empty() && f.good());
	}

	inline std::filesystem::path ResolveInclude(const std::filesystem::path& parent, std::string_view name)
	{
		std::u8string includeUtf8;
		includeUtf8.reserve(name.size());
		for (const unsigned char c : name) includeUtf8.push_back(static_cast<char8_t>(c));
		std::filesystem::path inc(includeUtf8);
		std::error_code ec;
		const std::filesystem::path candidates[] =
		{
			parent / inc,
			std::filesystem::current_path(ec) / inc,
			std::filesystem::path("EngineCore/Scr/Framework/Shader") / inc,
			std::filesystem::path("EngineCore/Scr/Framework") / inc
		};
		for (const auto& c : candidates)
		{
			ec.clear();
			if (std::filesystem::exists(c, ec) && !ec) return c.lexically_normal();
		}
		return {};
	}

	inline void CollectDependencyFiles(
		const std::filesystem::path& file,
		std::unordered_set<std::string>& visited,
		std::vector<std::filesystem::path>& out)
	{
		const std::string key = NarrowPathKey(file);
		if (key.empty() || !visited.insert(key).second) return;
		out.push_back(file);

		std::string text;
		if (!ReadWholeFile(file, text)) return;

		size_t cursor = 0;
		while (cursor < text.size())
		{
			size_t lineEnd = text.find('\n', cursor);
			if (lineEnd == std::string::npos) lineEnd = text.size();
			std::string_view line(text.data() + cursor, lineEnd - cursor);
			cursor = lineEnd + (lineEnd < text.size() ? 1u : 0u);

			size_t p = 0;
			while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
			if (p >= line.size() || line[p] != '#') continue;
			++p;
			while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
			constexpr std::string_view includeWord = "include";
			if (line.substr(p, includeWord.size()) != includeWord) continue;
			p += includeWord.size();
			while (p < line.size() && (line[p] == ' ' || line[p] == '\t')) ++p;
			if (p >= line.size() || (line[p] != '"' && line[p] != '<')) continue;
			const char close = line[p] == '"' ? '"' : '>';
			++p;
			const size_t e = line.find(close, p);
			if (e == std::string_view::npos || e <= p) continue;

			const std::filesystem::path resolved = ResolveInclude(file.parent_path(), line.substr(p, e - p));
			if (!resolved.empty()) CollectDependencyFiles(resolved, visited, out);
		}
	}

	inline std::uint64_t ComputeDependencyStamp(const std::filesystem::path& source)
	{
		std::unordered_set<std::string> visited;
		std::vector<std::filesystem::path> deps;
		CollectDependencyFiles(source, visited, deps);
		if (deps.empty()) deps.push_back(source);

		std::sort(deps.begin(), deps.end(), [](const auto& a, const auto& b)
		{
			return NarrowPathKey(a) < NarrowPathKey(b);
		});

		std::uint64_t h = 1469598103934665603ull;
		for (const auto& dep : deps)
		{
			const std::string key = NarrowPathKey(dep);
			h = FnvString(h, key);
			std::error_code ec;
			const std::uint64_t size = static_cast<std::uint64_t>(std::filesystem::file_size(dep, ec));
			if (ec) return 0;
			ec.clear();
			const auto wt = std::filesystem::last_write_time(dep, ec);
			if (ec) return 0;
			const std::int64_t ticks = static_cast<std::int64_t>(wt.time_since_epoch().count());
			h = FnvAppend(h, &size, sizeof(size));
			h = FnvAppend(h, &ticks, sizeof(ticks));
		}
		return h;
	}

	inline std::uint64_t BuildCacheKey(
		const std::filesystem::path& source,
		const D3D_SHADER_MACRO* defines,
		const char* entry,
		const char* target,
		UINT flags1,
		UINT flags2)
	{
		std::uint64_t h = 1469598103934665603ull;
		const std::string pathKey = NarrowPathKey(source);
		h = FnvString(h, pathKey);
		if (entry) h = FnvString(h, entry);
		if (target) h = FnvString(h, target);
		h = FnvAppend(h, &flags1, sizeof(flags1));
		h = FnvAppend(h, &flags2, sizeof(flags2));
		if (defines)
		{
			for (const D3D_SHADER_MACRO* m = defines; m->Name; ++m)
			{
				h = FnvString(h, m->Name ? m->Name : "");
				h = FnvString(h, m->Definition ? m->Definition : "");
			}
		}
		return h;
	}

	inline std::filesystem::path CachePath(std::uint64_t key)
	{
		char name[40]{};
		std::snprintf(name, sizeof(name), "%016llx.cso", static_cast<unsigned long long>(key));
		return std::filesystem::path("AssetCache") / "ShaderBytecode" / name;
	}

	inline bool TryLoad(std::uint64_t key, std::uint64_t dependencyStamp, ID3DBlob** out)
	{
		if (!out || dependencyStamp == 0) return false;
		std::ifstream f(CachePath(key), std::ios::binary);
		if (!f.is_open()) return false;

		std::uint32_t magic = 0, version = 0;
		std::uint64_t stamp = 0, bytes = 0;
		f.read(reinterpret_cast<char*>(&magic), sizeof(magic));
		f.read(reinterpret_cast<char*>(&version), sizeof(version));
		f.read(reinterpret_cast<char*>(&stamp), sizeof(stamp));
		f.read(reinterpret_cast<char*>(&bytes), sizeof(bytes));
		if (!f.good() || magic != kMagic || version != kVersion || stamp != dependencyStamp || bytes == 0 || bytes > kMaxBlobBytes)
			return false;

		ID3DBlob* blob = nullptr;
		if (FAILED(D3DCreateBlob(static_cast<SIZE_T>(bytes), &blob)) || !blob) return false;
		f.read(static_cast<char*>(blob->GetBufferPointer()), static_cast<std::streamsize>(bytes));
		if (!f || static_cast<std::uint64_t>(f.gcount()) != bytes)
		{
			blob->Release();
			return false;
		}
		*out = blob;
		return true;
	}

	inline void Store(std::uint64_t key, std::uint64_t dependencyStamp, ID3DBlob* blob)
	{
		if (!blob || dependencyStamp == 0 || blob->GetBufferSize() == 0 || blob->GetBufferSize() > kMaxBlobBytes) return;
		std::scoped_lock lock(CacheMutex());
		const std::filesystem::path path = CachePath(key);
		std::error_code ec;
		std::filesystem::create_directories(path.parent_path(), ec);
		if (ec) return;
		std::filesystem::path tmp = path;
		tmp += ".tmp";
		std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
		if (!f.is_open()) return;
		const std::uint32_t magic = kMagic, version = kVersion;
		const std::uint64_t bytes = static_cast<std::uint64_t>(blob->GetBufferSize());
		f.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
		f.write(reinterpret_cast<const char*>(&version), sizeof(version));
		f.write(reinterpret_cast<const char*>(&dependencyStamp), sizeof(dependencyStamp));
		f.write(reinterpret_cast<const char*>(&bytes), sizeof(bytes));
		f.write(static_cast<const char*>(blob->GetBufferPointer()), static_cast<std::streamsize>(bytes));
		f.flush();
		if (!f.good())
		{
			f.close();
			std::filesystem::remove(tmp, ec);
			return;
		}
		f.close();
		std::filesystem::remove(path, ec);
		ec.clear();
		std::filesystem::rename(tmp, path, ec);
		if (ec) std::filesystem::remove(tmp, ec);
	}

	inline std::uint64_t BuildWideShaderCacheKey(
		const std::filesystem::path& source,
		std::wstring_view entry,
		std::wstring_view target,
		std::string_view modeTag)
	{
		std::uint64_t h = 1469598103934665603ull;
		const std::string pathKey = NarrowPathKey(source);
		h = FnvString(h, pathKey);
		h = FnvAppend(h, entry.data(), entry.size() * sizeof(wchar_t));
		h = FnvAppend(h, target.data(), target.size() * sizeof(wchar_t));
		h = FnvString(h, modeTag);
		return h;
	}

	inline std::filesystem::path DxilCachePath(std::uint64_t key)
	{
		char name[40]{};
		std::snprintf(name, sizeof(name), "%016llx.dxil", static_cast<unsigned long long>(key));
		return std::filesystem::path("AssetCache") / "ShaderBytecodeDXC" / name;
	}

	inline bool TryLoadRawPayload(
		const std::filesystem::path& path,
		std::uint32_t magic,
		std::uint32_t version,
		std::uint64_t dependencyStamp,
		std::vector<std::uint8_t>& out)
	{
		out.clear();
		if (dependencyStamp == 0) return false;
		std::ifstream f(path, std::ios::binary);
		if (!f.is_open()) return false;
		std::uint32_t storedMagic = 0, storedVersion = 0;
		std::uint64_t storedStamp = 0, bytes = 0;
		f.read(reinterpret_cast<char*>(&storedMagic), sizeof(storedMagic));
		f.read(reinterpret_cast<char*>(&storedVersion), sizeof(storedVersion));
		f.read(reinterpret_cast<char*>(&storedStamp), sizeof(storedStamp));
		f.read(reinterpret_cast<char*>(&bytes), sizeof(bytes));
		if (!f.good() || storedMagic != magic || storedVersion != version || storedStamp != dependencyStamp ||
			bytes == 0 || bytes > kMaxBlobBytes)
			return false;
		out.resize(static_cast<size_t>(bytes));
		f.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
		if (!f || static_cast<size_t>(f.gcount()) != out.size())
		{
			out.clear();
			return false;
		}
		return true;
	}

	inline void StoreRawPayload(
		const std::filesystem::path& path,
		std::uint32_t magic,
		std::uint32_t version,
		std::uint64_t dependencyStamp,
		const void* data,
		size_t bytes)
	{
		if (!data || bytes == 0 || bytes > kMaxBlobBytes || dependencyStamp == 0) return;
		std::scoped_lock lock(CacheMutex());
		std::error_code ec;
		std::filesystem::create_directories(path.parent_path(), ec);
		if (ec) return;
		auto tmp = path;
		tmp += ".tmp";
		std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
		if (!f.is_open()) return;
		const std::uint64_t byteCount = static_cast<std::uint64_t>(bytes);
		f.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
		f.write(reinterpret_cast<const char*>(&version), sizeof(version));
		f.write(reinterpret_cast<const char*>(&dependencyStamp), sizeof(dependencyStamp));
		f.write(reinterpret_cast<const char*>(&byteCount), sizeof(byteCount));
		f.write(static_cast<const char*>(data), static_cast<std::streamsize>(bytes));
		f.flush();
		if (!f.good())
		{
			f.close();
			std::filesystem::remove(tmp, ec);
			return;
		}
		f.close();
		std::filesystem::remove(path, ec);
		ec.clear();
		std::filesystem::rename(tmp, path, ec);
		if (ec) std::filesystem::remove(tmp, ec);
	}
}

// Persistent cache for shaders compiled from an in-memory source string. This is used by the
// hot-reload fullscreen shaders that are rebuilt every process. Sources containing #include are
// deliberately left to D3DCompile because there is no reliable parent path/dependency stamp here.
inline HRESULT CachedD3DCompile(
	LPCVOID pSrcData,
	SIZE_T SrcDataSize,
	LPCSTR pSourceName,
	const D3D_SHADER_MACRO* pDefines,
	ID3DInclude* pInclude,
	LPCSTR pEntrypoint,
	LPCSTR pTarget,
	UINT Flags1,
	UINT Flags2,
	ID3DBlob** ppCode,
	ID3DBlob** ppErrorMsgs)
{
	if (!pSrcData || SrcDataSize == 0 || !ppCode)
		return D3DCompile(pSrcData, SrcDataSize, pSourceName, pDefines, pInclude, pEntrypoint, pTarget,
			Flags1, Flags2, ppCode, ppErrorMsgs);

	*ppCode = nullptr;
	if (ppErrorMsgs) *ppErrorMsgs = nullptr;

	const std::string_view source(static_cast<const char*>(pSrcData), static_cast<size_t>(SrcDataSize));
	if (source.find("#include") != std::string_view::npos)
		return D3DCompile(pSrcData, SrcDataSize, pSourceName, pDefines, pInclude, pEntrypoint, pTarget,
			Flags1, Flags2, ppCode, ppErrorMsgs);

	std::uint64_t key = 1469598103934665603ull;
	constexpr std::uint32_t kMemoryShaderTag = 0x344D454Du; // "MEM4"
	key = EngineShaderBytecodeCache::FnvAppend(key, &kMemoryShaderTag, sizeof(kMemoryShaderTag));
	key = EngineShaderBytecodeCache::FnvAppend(key, pSrcData, static_cast<size_t>(SrcDataSize));
	if (pSourceName) key = EngineShaderBytecodeCache::FnvString(key, pSourceName);
	if (pEntrypoint) key = EngineShaderBytecodeCache::FnvString(key, pEntrypoint);
	if (pTarget) key = EngineShaderBytecodeCache::FnvString(key, pTarget);
	key = EngineShaderBytecodeCache::FnvAppend(key, &Flags1, sizeof(Flags1));
	key = EngineShaderBytecodeCache::FnvAppend(key, &Flags2, sizeof(Flags2));
	if (pDefines)
	{
		for (const D3D_SHADER_MACRO* m = pDefines; m->Name; ++m)
		{
			key = EngineShaderBytecodeCache::FnvString(key, m->Name ? m->Name : "");
			key = EngineShaderBytecodeCache::FnvString(key, m->Definition ? m->Definition : "");
		}
	}
	std::uint64_t stamp = key ^ 0x9E3779B97F4A7C15ull;
	if (stamp == 0) stamp = 1;
	if (EngineShaderBytecodeCache::TryLoad(key, stamp, ppCode)) return S_OK;

	const HRESULT hr = D3DCompile(pSrcData, SrcDataSize, pSourceName, pDefines, pInclude, pEntrypoint, pTarget,
		Flags1, Flags2, ppCode, ppErrorMsgs);
	if (SUCCEEDED(hr) && *ppCode) EngineShaderBytecodeCache::Store(key, stamp, *ppCode);
	return hr;
}

inline HRESULT CachedD3DCompileFromFile(
	LPCWSTR pFileName,
	const D3D_SHADER_MACRO* pDefines,
	ID3DInclude* pInclude,
	LPCSTR pEntrypoint,
	LPCSTR pTarget,
	UINT Flags1,
	UINT Flags2,
	ID3DBlob** ppCode,
	ID3DBlob** ppErrorMsgs)
{
	if (!ppCode || !pFileName)
	{
		return D3DCompileFromFile(pFileName, pDefines, pInclude, pEntrypoint, pTarget, Flags1, Flags2, ppCode, ppErrorMsgs);
	}
	*ppCode = nullptr;
	if (ppErrorMsgs) *ppErrorMsgs = nullptr;

	// Custom include handlers can have virtual dependencies that filesystem metadata cannot track.
	// Fall back to the original compiler for those calls.
	const bool cacheableInclude = (pInclude == nullptr || pInclude == D3D_COMPILE_STANDARD_FILE_INCLUDE);
	if (!cacheableInclude)
	{
		return D3DCompileFromFile(pFileName, pDefines, pInclude, pEntrypoint, pTarget, Flags1, Flags2, ppCode, ppErrorMsgs);
	}

	const std::filesystem::path source(pFileName);
	// 実行中にファイルが保存されたら作り直せるよう、コンパイル条件を覚えておく。
	ShaderHotReload::Instance().RecordFileCompile(source, pDefines, pEntrypoint, pTarget, Flags1, Flags2);
	const std::uint64_t stamp = EngineShaderBytecodeCache::ComputeDependencyStamp(source);
	const std::uint64_t key = EngineShaderBytecodeCache::BuildCacheKey(source, pDefines, pEntrypoint, pTarget, Flags1, Flags2);
	if (stamp != 0 && EngineShaderBytecodeCache::TryLoad(key, stamp, ppCode))
	{
		return S_OK;
	}

	const HRESULT hr = D3DCompileFromFile(
		pFileName, pDefines, pInclude, pEntrypoint, pTarget, Flags1, Flags2, ppCode, ppErrorMsgs);
	if (SUCCEEDED(hr) && ppCode && *ppCode && stamp != 0)
	{
		EngineShaderBytecodeCache::Store(key, stamp, *ppCode);
	}
	return hr;
}
