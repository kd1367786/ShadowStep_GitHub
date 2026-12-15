#include "Pch.h"
#include "Framework/Asset/AssetMeta.h"
#include "Framework/Core/ExceptionDiagnostics.h"
#include "Framework/Platform/Win32PathUtils.h"

namespace AssetMeta
{
namespace
{
	using Json = nlohmann::json;

	constexpr std::uint32_t kMetaVersion = 1u;
	constexpr std::uint32_t kDatabaseMagic = 0x31424441u; // ADB1
	constexpr std::uint32_t kDatabaseVersion = 1u;
	constexpr std::uint32_t kDatabaseRecordMagic = 0x31434552u; // REC1
	constexpr std::uint64_t kMaxDatabaseRecordBytes = 8ull * 1024ull * 1024ull;
	constexpr std::uint64_t kMaxMetaBytes = 8ull * 1024ull * 1024ull;

	struct FileStamp
	{
		std::uint64_t bytes = 0;
		std::int64_t writeStamp = 0;
		bool exists = false;
	};

	struct LoadedMeta
	{
		Json root = Json::object();
		Json asset = Json::object();
		std::filesystem::path source;
		std::string sourceKey;
		std::filesystem::path metaPath;
		bool cameFromDatabase = false;
		bool needsPersist = false;
	};

	std::mutex g_mutex;
	std::mutex g_sourceCopyMutex;
	std::unordered_map<std::string, Json> g_assetMetaMemory;
	std::unordered_map<std::string, Json> g_databaseEntries;
	bool g_databaseLoaded = false;
	std::size_t g_databaseRecordCount = 0;

	std::uint64_t Fnv1a(std::uint64_t h, const void* data, std::size_t bytes)
	{
		const auto* p = static_cast<const std::uint8_t*>(data);
		for (std::size_t i = 0; i < bytes; ++i)
		{
			h ^= static_cast<std::uint64_t>(p[i]);
			h *= 1099511628211ull;
		}
		return h;
	}

	std::filesystem::path ResolveProjectPath(const std::filesystem::path& input)
	{
		if (input.empty()) return {};
		try
		{
			std::filesystem::path p = input.lexically_normal();
			const auto root = Win32PathUtils::GetProjectRootPath();
			if (p.is_relative() && !root.empty())
			{
				return (root / p).lexically_normal();
			}

			if (p.is_absolute())
			{
				const std::string utf8 = Win32PathUtils::FsPathToUtf8Generic(p);
				const std::string resolved = Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(utf8.c_str());
				if (!resolved.empty()) return Win32PathUtils::Utf8ToFsPath(resolved).lexically_normal();
			}
			return p;
		}
		catch (...) { return input.lexically_normal(); }
	}

	std::string NormalizeSourceKey(const std::filesystem::path& input)
	{
		std::filesystem::path p = ResolveProjectPath(input);
		std::string s = Win32PathUtils::FsPathToUtf8Generic(p);
#if defined(_WIN32)
		for (char& c : s)
		{
			const unsigned char u = static_cast<unsigned char>(c);
			if (u >= 'A' && u <= 'Z') c = static_cast<char>(u - 'A' + 'a');
		}
#endif
		return s;
	}

	std::string PortablePath(const std::filesystem::path& p)
	{
		const std::string utf8 = Win32PathUtils::FsPathToUtf8Generic(p.lexically_normal());
		const std::string portable = Win32PathUtils::MakePortableProjectPathUtf8NoThrow(utf8.c_str());
		return portable.empty() ? utf8 : portable;
	}

	std::filesystem::path ResolveStoredPath(const std::string& s)
	{
		if (s.empty()) return {};
		return Win32PathUtils::Utf8ToFsPath(Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(s.c_str()));
	}

	FileStamp GetStamp(const std::filesystem::path& path)
	{
		FileStamp out{};
		const std::filesystem::path resolved = ResolveProjectPath(path);
		std::error_code ec;
		if (!std::filesystem::exists(resolved, ec) || ec || !std::filesystem::is_regular_file(resolved, ec) || ec) return out;
		const auto size = std::filesystem::file_size(resolved, ec);
		if (ec) return out;
		const auto wt = std::filesystem::last_write_time(resolved, ec);
		if (ec) return out;
		out.bytes = static_cast<std::uint64_t>(size);
		out.writeStamp = static_cast<std::int64_t>(wt.time_since_epoch().count());
		out.exists = true;
		return out;
	}

	std::filesystem::path DatabasePath()
	{
		return ResolveProjectPath(std::filesystem::path("AssetCache") / "AssetDatabase.bin");
	}

	template<class T>
	bool ReadPod(std::ifstream& in, T& value)
	{
		in.read(reinterpret_cast<char*>(&value), sizeof(value));
		return static_cast<bool>(in);
	}

	template<class T>
	void WritePod(std::ofstream& out, const T& value)
	{
		out.write(reinterpret_cast<const char*>(&value), sizeof(value));
	}

	bool ReadSizedString(std::ifstream& in, std::string& value, std::uint64_t maxBytes = kMaxDatabaseRecordBytes)
	{
		std::uint32_t count = 0;
		if (!ReadPod(in, count) || count > maxBytes) return false;
		value.resize(count);
		if (count != 0) in.read(value.data(), static_cast<std::streamsize>(count));
		return static_cast<bool>(in);
	}

	void WriteSizedString(std::ofstream& out, const std::string& value)
	{
		const std::uint32_t count = static_cast<std::uint32_t>((std::min)(value.size(), static_cast<std::size_t>(0xffffffffu)));
		WritePod(out, count);
		if (count != 0) out.write(value.data(), static_cast<std::streamsize>(count));
	}

	bool ReadSizedBytes(std::ifstream& in, std::vector<std::uint8_t>& value)
	{
		std::uint32_t count = 0;
		if (!ReadPod(in, count) || count > kMaxDatabaseRecordBytes) return false;
		value.resize(count);
		if (count != 0) in.read(reinterpret_cast<char*>(value.data()), static_cast<std::streamsize>(count));
		return static_cast<bool>(in);
	}

	void WriteSizedBytes(std::ofstream& out, const std::vector<std::uint8_t>& value)
	{
		const std::uint32_t count = static_cast<std::uint32_t>((std::min)(value.size(), static_cast<std::size_t>(0xffffffffu)));
		WritePod(out, count);
		if (count != 0) out.write(reinterpret_cast<const char*>(value.data()), static_cast<std::streamsize>(count));
	}

	bool RewriteDatabaseSnapshotLocked()
	{
		const auto path = DatabasePath();
		std::error_code ec;
		std::filesystem::create_directories(path.parent_path(), ec);
		if (ec) return false;
		auto temp = path;
		temp += ".tmp";
		std::ofstream out(temp, std::ios::binary | std::ios::trunc);
		if (!out) return false;
		WritePod(out, kDatabaseMagic);
		WritePod(out, kDatabaseVersion);
		std::size_t written = 0;
		for (const auto& [sourceKey, asset] : g_databaseEntries)
		{
			if (sourceKey.empty() || !asset.is_object()) continue;
			std::vector<std::uint8_t> bytes;
			try { bytes = Json::to_msgpack(asset); }
			catch (...) { continue; }
			if (bytes.size() > kMaxDatabaseRecordBytes) continue;
			WritePod(out, kDatabaseRecordMagic);
			WriteSizedString(out, sourceKey);
			WriteSizedBytes(out, bytes);
			if (!out) break;
			++written;
		}
		out.flush();
		if (!out.good()) { out.close(); std::filesystem::remove(temp, ec); return false; }
		out.close();
		std::filesystem::remove(path, ec);
		ec.clear();
		std::filesystem::rename(temp, path, ec);
		if (ec) { std::filesystem::remove(temp, ec); return false; }
		g_databaseRecordCount = written;
		return true;
	}

	void LoadDatabaseLocked()
	{
		if (g_databaseLoaded) return;
		g_databaseLoaded = true;
		const auto path = DatabasePath();
		std::ifstream in(path, std::ios::binary);
		if (!in) return;
		std::uint32_t magic = 0, version = 0;
		if (!ReadPod(in, magic) || !ReadPod(in, version) || magic != kDatabaseMagic || version != kDatabaseVersion) return;
		while (in)
		{
			std::uint32_t recordMagic = 0;
			if (!ReadPod(in, recordMagic)) break;
			if (recordMagic != kDatabaseRecordMagic) break;
			std::string sourceKey;
			std::vector<std::uint8_t> bytes;
			if (!ReadSizedString(in, sourceKey) || !ReadSizedBytes(in, bytes)) break;
			try
			{
				Json asset = Json::from_msgpack(bytes);
				if (asset.is_object() && !sourceKey.empty())
				{
					g_databaseEntries[sourceKey] = std::move(asset);
					++g_databaseRecordCount;
				}
			}
			catch (...)
			{
				static std::atomic_flag s_exceptionReported = ATOMIC_FLAG_INIT;
				Debug::LogCaughtExceptionOnceNoThrow(s_exceptionReported, "AssetMeta", "設定データの変換（既存値を維持）");
			}
		}
		in.close();

		// The database is an append log so writes stay cheap. Compact only when stale records
		// clearly dominate; cold startup then reads one record per asset instead of years of history.
		std::error_code sizeEc;
		const auto databaseBytes = std::filesystem::file_size(path, sizeEc);
		const std::size_t live = g_databaseEntries.size();
		if (!sizeEc && databaseBytes > 16ull * 1024ull * 1024ull &&
			g_databaseRecordCount > live * 4ull + 64ull)
		{
			RewriteDatabaseSnapshotLocked();
		}
	}

	void AppendDatabaseLocked(const std::string& sourceKey, const Json& asset)
	{
		if (sourceKey.empty() || !asset.is_object()) return;
		std::vector<std::uint8_t> bytes;
		try { bytes = Json::to_msgpack(asset); }
		catch (...) { return; }
		if (bytes.size() > kMaxDatabaseRecordBytes) return;

		const auto path = DatabasePath();
		std::error_code ec;
		std::filesystem::create_directories(path.parent_path(), ec);
		if (ec) return;
		bool validExisting = false;
		if (std::filesystem::exists(path, ec) && !ec)
		{
			std::ifstream headerIn(path, std::ios::binary);
			std::uint32_t magic = 0, version = 0;
			validExisting = headerIn && ReadPod(headerIn, magic) && ReadPod(headerIn, version) &&
				magic == kDatabaseMagic && version == kDatabaseVersion;
		}
		ec.clear();
		if (!validExisting)
		{
			std::ofstream reset(path, std::ios::binary | std::ios::trunc);
			if (!reset) return;
			WritePod(reset, kDatabaseMagic);
			WritePod(reset, kDatabaseVersion);
			reset.flush();
			if (!reset.good()) return;
		}
		std::ofstream out(path, std::ios::binary | std::ios::app);
		if (!out) return;
		WritePod(out, kDatabaseRecordMagic);
		WriteSizedString(out, sourceKey);
		WriteSizedBytes(out, bytes);
		out.flush();
		if (out.good())
		{
			g_databaseEntries[sourceKey] = asset;
			++g_databaseRecordCount;
			std::error_code sizeEc;
			const auto databaseBytes = std::filesystem::file_size(path, sizeEc);
			const std::size_t live = g_databaseEntries.size();
			if (!sizeEc && databaseBytes > 32ull * 1024ull * 1024ull &&
				g_databaseRecordCount > live * 6ull + 128ull)
			{
				// Close this append stream before the atomic rewrite.
				out.close();
				RewriteDatabaseSnapshotLocked();
			}
		}
	}

	std::string RandomGuid32()
	{
		std::random_device rd;
		std::mt19937_64 rng((static_cast<std::uint64_t>(rd()) << 32) ^ rd() ^
			static_cast<std::uint64_t>(std::chrono::high_resolution_clock::now().time_since_epoch().count()));
		const std::uint64_t a = rng();
		const std::uint64_t b = rng();
		std::ostringstream ss;
		ss << std::hex << std::setfill('0') << std::setw(16) << a << std::setw(16) << b;
		return ss.str();
	}

	bool IsGuid(const std::string& guid)
	{
		if (guid.size() != 32) return false;
		return std::all_of(guid.begin(), guid.end(), [](char c)
			{
				return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
			});
	}

	std::string SanitizeVariant(std::string_view variant)
	{
		std::string out;
		out.reserve(variant.size());
		for (char c : variant)
		{
			if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_') out.push_back(c);
		}
		return out;
	}

	std::uint64_t DependencyToken(const std::filesystem::path& source, const FileStamp& sourceStamp,
		const std::vector<std::filesystem::path>& dependencies)
	{
		std::uint64_t h = 1469598103934665603ull;
		const std::string sourceKey = NormalizeSourceKey(source);
		h = Fnv1a(h, sourceKey.data(), sourceKey.size());
		h = Fnv1a(h, &sourceStamp.bytes, sizeof(sourceStamp.bytes));
		h = Fnv1a(h, &sourceStamp.writeStamp, sizeof(sourceStamp.writeStamp));
		for (const auto& dep : dependencies)
		{
			const std::string key = NormalizeSourceKey(dep);
			const FileStamp stamp = GetStamp(dep);
			h = Fnv1a(h, key.data(), key.size());
			h = Fnv1a(h, &stamp.bytes, sizeof(stamp.bytes));
			h = Fnv1a(h, &stamp.writeStamp, sizeof(stamp.writeStamp));
			const std::uint8_t exists = stamp.exists ? 1u : 0u;
			h = Fnv1a(h, &exists, sizeof(exists));
		}
		return h;
	}

	Json MakeDependencyArray(const std::vector<std::filesystem::path>& deps)
	{
		Json arr = Json::array();
		std::unordered_set<std::string> seen;
		for (const auto& dep : deps)
		{
			if (dep.empty()) continue;
			const std::string key = NormalizeSourceKey(dep);
			if (!seen.emplace(key).second) continue;
			const FileStamp stamp = GetStamp(dep);
			Json item = Json::object();
			item["path"] = PortablePath(dep);
			item["bytes"] = stamp.bytes;
			item["writeStamp"] = stamp.writeStamp;
			item["exists"] = stamp.exists;
			arr.push_back(std::move(item));
		}
		return arr;
	}

	std::vector<std::filesystem::path> DependencyPathsFromAsset(const Json& asset)
	{
		std::vector<std::filesystem::path> out;
		auto it = asset.find("dependencies");
		if (it == asset.end() || !it->is_array()) return out;
		out.reserve(it->size());
		for (const auto& item : *it)
		{
			if (!item.is_object()) continue;
			const std::string path = item.value("path", std::string{});
			if (!path.empty()) out.push_back(ResolveStoredPath(path));
		}
		return out;
	}

	bool ReadMetaRoot(const std::filesystem::path& metaPath, Json& root)
	{
		root = Json::object();
		std::error_code ec;
		if (!std::filesystem::exists(metaPath, ec) || ec) return false;
		const auto size = std::filesystem::file_size(metaPath, ec);
		if (ec || size > kMaxMetaBytes) return false;
		std::ifstream in(metaPath, std::ios::binary);
		if (!in) return false;
		try
		{
			in >> root;
			if (!root.is_object()) root = Json::object();
			return true;
		}
		catch (...)
		{
			root = Json::object();
			return false;
		}
	}

	bool WriteMetaRootAtomic(const std::filesystem::path& metaPath, const Json& root)
	{
		std::error_code ec;
		if (!metaPath.parent_path().empty()) std::filesystem::create_directories(metaPath.parent_path(), ec);
		if (ec) return false;
		auto tmp = metaPath;
		tmp += ".tmp";
		std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
		if (!out) return false;
		out << root.dump(2);
		out.flush();
		if (!out.good()) { out.close(); std::filesystem::remove(tmp, ec); return false; }
		out.close();
		std::filesystem::remove(metaPath, ec); ec.clear();
		std::filesystem::rename(tmp, metaPath, ec);
		if (ec) { std::filesystem::remove(tmp, ec); return false; }
		return true;
	}

	LoadedMeta LoadMetaLocked(const std::filesystem::path& source, AssetType type)
	{
		LoadDatabaseLocked();
		LoadedMeta loaded{};
		loaded.source = ResolveProjectPath(source);
		loaded.sourceKey = NormalizeSourceKey(loaded.source);
		loaded.metaPath = loaded.source;
		loaded.metaPath += ".meta";

		auto mem = g_assetMetaMemory.find(loaded.sourceKey);
		if (mem != g_assetMetaMemory.end())
		{
			loaded.asset = mem->second;
			return loaded;
		}

		auto db = g_databaseEntries.find(loaded.sourceKey);
		if (db != g_databaseEntries.end() && db->second.is_object())
		{
			loaded.asset = db->second;
			loaded.cameFromDatabase = true;
		}
		else
		{
			ReadMetaRoot(loaded.metaPath, loaded.root);
			auto ait = loaded.root.find("assetMeta");
			if (ait != loaded.root.end() && ait->is_object()) loaded.asset = *ait;
		}

		if (!loaded.asset.is_object()) { loaded.asset = Json::object(); loaded.needsPersist = true; }
		std::string guid = loaded.asset.value("guid", std::string{});
		if (!IsGuid(guid)) { loaded.asset["guid"] = RandomGuid32(); loaded.needsPersist = true; }
		if (loaded.asset.value("format", std::string{}) != "Project1 Asset Meta") { loaded.asset["format"] = "Project1 Asset Meta"; loaded.needsPersist = true; }
		if (loaded.asset.value("version", 0u) != kMetaVersion) { loaded.asset["version"] = kMetaVersion; loaded.needsPersist = true; }
		if (type != AssetType::Unknown || !loaded.asset.contains("type"))
		{
			const std::string typeText = ToString(type);
			if (loaded.asset.value("type", std::string{}) != typeText) { loaded.asset["type"] = typeText; loaded.needsPersist = true; }
		}
		const std::string portableSource = PortablePath(source);
		if (loaded.asset.value("source", std::string{}) != portableSource) { loaded.asset["source"] = portableSource; loaded.needsPersist = true; }
		g_assetMetaMemory[loaded.sourceKey] = loaded.asset;
		return loaded;
	}

	void PersistAssetLocked(LoadedMeta& loaded)
	{
		// Database hit can avoid parsing sidecar on hot path. Only load root when we actually need to write,
		// so Scene's existing human-readable fields are preserved.
		if (!loaded.root.is_object() || loaded.root.empty()) ReadMetaRoot(loaded.metaPath, loaded.root);
		if (!loaded.root.is_object()) loaded.root = Json::object();
		loaded.root["assetMeta"] = loaded.asset;
		if (WriteMetaRootAtomic(loaded.metaPath, loaded.root))
		{
			g_assetMetaMemory[loaded.sourceKey] = loaded.asset;
			AppendDatabaseLocked(loaded.sourceKey, loaded.asset);
		}
	}

	FileStamp UpdateCurrentAssetFields(LoadedMeta& loaded, AssetType type,
		const std::vector<std::filesystem::path>& logicalDependencies, bool& changed)
	{
		const FileStamp stamp = GetStamp(loaded.source);
		auto setIfDifferent = [&](const char* key, const Json& value)
			{
				auto it = loaded.asset.find(key);
				if (it == loaded.asset.end() || *it != value) { loaded.asset[key] = value; changed = true; }
			};
		setIfDifferent("format", "Project1 Asset Meta");
		setIfDifferent("version", kMetaVersion);
		setIfDifferent("type", ToString(type));
		setIfDifferent("source", PortablePath(loaded.source));
		setIfDifferent("sourceBytes", stamp.bytes);
		setIfDifferent("sourceWriteStamp", stamp.writeStamp);
		setIfDifferent("sourceExists", stamp.exists);
		if (!logicalDependencies.empty()) setIfDifferent("dependencies", MakeDependencyArray(logicalDependencies));
		else if (!loaded.asset.contains("dependencies")) setIfDifferent("dependencies", Json::array());
		if (!loaded.asset.contains("caches")) { loaded.asset["caches"] = Json::object(); changed = true; }
		return stamp;
	}

	bool CacheRecordValid(const Json& cache, std::uint32_t version, const std::filesystem::path& cachePath,
		const FileStamp& sourceStamp, std::uint64_t token)
	{
		if (!cache.is_object()) return false;
		if (cache.value("version", 0u) != version) return false;
		if (cache.value("sourceBytes", 0ull) != sourceStamp.bytes) return false;
		if (cache.value("sourceWriteStamp", 0ll) != sourceStamp.writeStamp) return false;
		const std::string tokenText = cache.value("validationToken", std::string{});
		char expected[32]{};
		std::snprintf(expected, sizeof(expected), "%016llx", static_cast<unsigned long long>(token));
		if (tokenText != expected) return false;
		const std::string storedPath = cache.value("path", std::string{});
		if (!storedPath.empty() && NormalizeSourceKey(ResolveStoredPath(storedPath)) != NormalizeSourceKey(cachePath)) return false;
		const FileStamp cacheStamp = GetStamp(cachePath);
		if (!cacheStamp.exists) return false;
		if (cache.contains("cacheBytes") && cache.value("cacheBytes", 0ull) != cacheStamp.bytes) return false;
		if (cache.contains("cacheWriteStamp") && cache.value("cacheWriteStamp", 0ll) != cacheStamp.writeStamp) return false;
		return true;
	}
}

const char* ToString(AssetType type)
{
	switch (type)
	{
	case AssetType::Scene: return "scene";
	case AssetType::Model: return "model";
	case AssetType::Texture: return "texture";
	case AssetType::Animation: return "animation";
	case AssetType::Effect: return "effect";
	case AssetType::Sound: return "sound";
	case AssetType::Font: return "font";
	case AssetType::Other: return "other";
	default: return "unknown";
	}
}

AssetType GuessAssetType(const std::filesystem::path& source)
{
	std::string ext = Win32PathUtils::FsPathToUtf8Generic(source.extension());
	std::transform(ext.begin(), ext.end(), ext.begin(), [](char c)
	{
		const unsigned char u = static_cast<unsigned char>(c);
		return (u >= 'A' && u <= 'Z') ? static_cast<char>(u - 'A' + 'a') : c;
	});

	if (ext == ".json") return AssetType::Scene;
	if (ext == ".gltf" || ext == ".glb" || ext == ".fbx" || ext == ".obj") return AssetType::Model;
	if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".tga" ||
		ext == ".dds" || ext == ".bmp" || ext == ".hdr" || ext == ".exr" ||
		ext == ".tif" || ext == ".tiff") return AssetType::Texture;
	if (ext == ".efkefc" || ext == ".efk" || ext == ".efkproj") return AssetType::Effect;
	if (ext == ".wav" || ext == ".xwb" || ext == ".ogg" || ext == ".mp3" ||
		ext == ".flac" || ext == ".wma") return AssetType::Sound;
	if (ext == ".ttf" || ext == ".ttc" || ext == ".otf") return AssetType::Font;
	return AssetType::Other;
}

std::filesystem::path GetMetaPath(const std::filesystem::path& source)
{
	std::filesystem::path path = ResolveProjectPath(source);
	path += ".meta";
	return path;
}

void EnsureMeta(const std::filesystem::path& source, AssetType type,
	const std::vector<std::filesystem::path>& logicalDependencies)
{
	if (source.empty()) return;
	std::lock_guard<std::mutex> lock(g_mutex);
	LoadedMeta loaded = LoadMetaLocked(source, type);
	bool changed = loaded.needsPersist || !std::filesystem::exists(loaded.metaPath);
	(void)UpdateCurrentAssetFields(loaded, type, logicalDependencies, changed);
	if (changed) PersistAssetLocked(loaded);
	else if (g_databaseEntries.find(loaded.sourceKey) == g_databaseEntries.end()) AppendDatabaseLocked(loaded.sourceKey, loaded.asset);
}

CacheLookup ResolveCache(const std::filesystem::path& source, AssetType type, std::string_view cacheName,
	std::uint32_t cacheVersion, const std::filesystem::path& cacheDirectory, std::string_view extension,
	std::string_view variant, const std::vector<std::filesystem::path>& validationDependencies,
	const std::vector<std::filesystem::path>& logicalDependencies)
{
	CacheLookup result{};
	if (source.empty() || cacheName.empty()) return result;
	std::lock_guard<std::mutex> lock(g_mutex);
	LoadedMeta loaded = LoadMetaLocked(source, type);
	bool changed = loaded.needsPersist || !std::filesystem::exists(loaded.metaPath);
	const bool hasRecordedDependencies = loaded.asset.contains("dependencies") &&
		loaded.asset["dependencies"].is_array() && !loaded.asset["dependencies"].empty();
	static const std::vector<std::filesystem::path> kNoDependencies;
	const auto& dependenciesForMeta = !logicalDependencies.empty()
		? logicalDependencies
		: (hasRecordedDependencies ? kNoDependencies : validationDependencies);
	const FileStamp sourceStamp = UpdateCurrentAssetFields(loaded, type, dependenciesForMeta, changed);

	const std::string guid = loaded.asset.value("guid", std::string{});
	result.guid = guid;
	result.metaPath = loaded.metaPath;
	std::string name = guid;
	const std::string cleanVariant = SanitizeVariant(variant);
	if (!cleanVariant.empty()) name += "_" + cleanVariant;
	std::string ext(extension);
	if (!ext.empty() && ext.front() != '.') ext.insert(ext.begin(), '.');
	result.cachePath = ResolveProjectPath(cacheDirectory / (name + ext));

	result.validationToken = DependencyToken(source, sourceStamp, validationDependencies);
	const Json caches = loaded.asset.value("caches", Json::object());
	auto it = caches.find(std::string(cacheName));
	if (it != caches.end()) result.valid = CacheRecordValid(*it, cacheVersion, result.cachePath, sourceStamp, result.validationToken);

	if (changed) PersistAssetLocked(loaded);
	else if (g_databaseEntries.find(loaded.sourceKey) == g_databaseEntries.end()) AppendDatabaseLocked(loaded.sourceKey, loaded.asset);
	return result;
}

CacheLookup EnsureSourceCopyCache(const std::filesystem::path& source, AssetType type,
	std::string_view cacheName, std::uint32_t cacheVersion,
	const std::filesystem::path& cacheDirectory, std::string_view extension,
	std::string_view variant, const std::vector<std::filesystem::path>& logicalDependencies)
{
	const std::filesystem::path resolvedSource = ResolveProjectPath(source);
	CacheLookup lookup = ResolveCache(resolvedSource, type, cacheName, cacheVersion, cacheDirectory,
		extension, variant, {}, logicalDependencies);
	if (lookup.valid || lookup.cachePath.empty()) return lookup;

	// ResolveCache deliberately releases the metadata mutex before file I/O. Serialize source-copy
	// generation so warmup/main-thread callers cannot race on the same .tmp/cache file.
	std::lock_guard<std::mutex> copyLock(g_sourceCopyMutex);
	lookup = ResolveCache(resolvedSource, type, cacheName, cacheVersion, cacheDirectory,
		extension, variant, {}, logicalDependencies);
	if (lookup.valid || lookup.cachePath.empty()) return lookup;

	std::error_code ec;
	if (!std::filesystem::exists(resolvedSource, ec) || ec || !std::filesystem::is_regular_file(resolvedSource, ec) || ec) return lookup;
	std::filesystem::create_directories(lookup.cachePath.parent_path(), ec);
	if (ec) return lookup;

	auto temp = lookup.cachePath;
	temp += ".tmp";
	std::filesystem::remove(temp, ec);
	ec.clear();
	std::filesystem::copy_file(resolvedSource, temp, std::filesystem::copy_options::overwrite_existing, ec);
	if (ec) { std::filesystem::remove(temp, ec); return lookup; }

	std::filesystem::remove(lookup.cachePath, ec);
	ec.clear();
	std::filesystem::rename(temp, lookup.cachePath, ec);
	if (ec) { std::filesystem::remove(temp, ec); return lookup; }

	CommitCache(resolvedSource, type, cacheName, cacheVersion, lookup.cachePath, {}, logicalDependencies);
	lookup.valid = true;
	return lookup;
}

void CommitCache(const std::filesystem::path& source, AssetType type, std::string_view cacheName,
	std::uint32_t cacheVersion, const std::filesystem::path& cachePath,
	const std::vector<std::filesystem::path>& validationDependencies,
	const std::vector<std::filesystem::path>& logicalDependencies)
{
	CommitExternalCache(source, type, cacheName, cacheVersion, cachePath, validationDependencies, logicalDependencies);
}

void CommitExternalCache(const std::filesystem::path& source, AssetType type, std::string_view cacheName,
	std::uint32_t cacheVersion, const std::filesystem::path& cachePath,
	const std::vector<std::filesystem::path>& validationDependencies,
	const std::vector<std::filesystem::path>& logicalDependencies)
{
	if (source.empty() || cacheName.empty() || cachePath.empty()) return;
	std::error_code ec;
	if (!std::filesystem::exists(cachePath, ec) || ec) return;
	std::lock_guard<std::mutex> lock(g_mutex);
	LoadedMeta loaded = LoadMetaLocked(source, type);
	bool changed = loaded.needsPersist || !std::filesystem::exists(loaded.metaPath);
	const bool hasRecordedDependencies = loaded.asset.contains("dependencies") &&
		loaded.asset["dependencies"].is_array() && !loaded.asset["dependencies"].empty();
	static const std::vector<std::filesystem::path> kNoDependencies;
	const auto& dependenciesForMeta = !logicalDependencies.empty()
		? logicalDependencies
		: (hasRecordedDependencies ? kNoDependencies : validationDependencies);
	const FileStamp sourceStamp = UpdateCurrentAssetFields(loaded, type, dependenciesForMeta, changed);
	const std::uint64_t token = DependencyToken(source, sourceStamp, validationDependencies);
	char tokenText[32]{};
	std::snprintf(tokenText, sizeof(tokenText), "%016llx", static_cast<unsigned long long>(token));
	Json cache = Json::object();
	cache["path"] = PortablePath(cachePath);
	cache["version"] = cacheVersion;
	cache["sourceBytes"] = sourceStamp.bytes;
	cache["sourceWriteStamp"] = sourceStamp.writeStamp;
	cache["validationToken"] = tokenText;
	cache["validationDependencies"] = MakeDependencyArray(validationDependencies);
	const FileStamp cacheStamp = GetStamp(cachePath);
	cache["cacheBytes"] = cacheStamp.bytes;
	cache["cacheWriteStamp"] = cacheStamp.writeStamp;
	const std::string cacheKey(cacheName);
	auto existing = loaded.asset["caches"].find(cacheKey);
	if (existing == loaded.asset["caches"].end() || *existing != cache)
	{
		loaded.asset["caches"][cacheKey] = std::move(cache);
		changed = true;
	}
	if (changed) PersistAssetLocked(loaded);
	else if (g_databaseEntries.find(loaded.sourceKey) == g_databaseEntries.end()) AppendDatabaseLocked(loaded.sourceKey, loaded.asset);
}

std::vector<std::filesystem::path> GetRecordedDependencies(const std::filesystem::path& source)
{
	if (source.empty()) return {};
	std::lock_guard<std::mutex> lock(g_mutex);
	LoadedMeta loaded = LoadMetaLocked(source, AssetType::Unknown);
	return DependencyPathsFromAsset(loaded.asset);
}

std::string GetGuid(const std::filesystem::path& source, AssetType type)
{
	if (source.empty()) return {};
	std::lock_guard<std::mutex> lock(g_mutex);
	LoadedMeta loaded = LoadMetaLocked(source, type);
	bool changed = loaded.needsPersist || !std::filesystem::exists(loaded.metaPath);
	(void)UpdateCurrentAssetFields(loaded, type, {}, changed);
	if (changed) PersistAssetLocked(loaded);
	else if (g_databaseEntries.find(loaded.sourceKey) == g_databaseEntries.end()) AppendDatabaseLocked(loaded.sourceKey, loaded.asset);
	return loaded.asset.value("guid", std::string{});
}
}
