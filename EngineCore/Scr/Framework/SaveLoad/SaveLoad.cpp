#include "SaveLoad.h"
#include "Framework/Core/ExceptionDiagnostics.h"
#include "Framework/Asset/AssetMeta.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Security/ContentIntegrity.h"

namespace
{
	constexpr std::uint32_t kJsonCacheMagic = 0x4E43534Au; // "JSCN" little-endian
	constexpr std::uint32_t kJsonCacheVersion = 1u;
	constexpr std::uint64_t kJsonCacheMinSourceBytes = 64ull * 1024ull;
	constexpr std::uint64_t kJsonCacheMaxPayloadBytes = 512ull * 1024ull * 1024ull;

	struct MemoryJsonCacheEntry
	{
		std::uint64_t sourceSize = 0;
		std::int64_t sourceWriteStamp = 0;
		std::shared_ptr<const Json> json;
	};
	std::mutex g_memoryJsonCacheMutex;
	std::unordered_map<std::string, MemoryJsonCacheEntry> g_memoryJsonCache;


	constexpr std::uint32_t kSceneRuntimeMagic = 0x324E4353u; // "SCN2"
	constexpr std::uint32_t kSceneRuntimeVersion = 3u;
	constexpr std::uint32_t kSceneTerrainMagic = 0x32524354u; // "TCR2"
	constexpr std::uint32_t kSceneTerrainVersion = 1u;
	constexpr std::uint64_t kSceneRuntimeMaxBlobBytes = 512ull * 1024ull * 1024ull;
	constexpr std::uint32_t kSceneRuntimeMaxStrings = 1000000u;
	constexpr std::uint32_t kSceneRuntimeMaxEntities = 1000000u;
	constexpr std::uint32_t kSceneRuntimeMaxComponents = 4000000u;

	struct MemorySceneRuntimeCacheEntry
	{
		std::uint64_t sourceSize = 0;
		std::int64_t sourceWriteStamp = 0;
		std::uint64_t sourceHash = 0;
		std::shared_ptr<const SceneRuntimeCache> cache;
	};
	std::mutex g_memorySceneRuntimeCacheMutex;
	std::unordered_map<std::string, MemorySceneRuntimeCacheEntry> g_memorySceneRuntimeCache;

	template<class T>
	bool ReadPod(std::istream& in, T& value)
	{
		in.read(reinterpret_cast<char*>(&value), sizeof(T));
		return static_cast<bool>(in);
	}

	template<class T>
	bool WritePod(std::ostream& out, const T& value)
	{
		out.write(reinterpret_cast<const char*>(&value), sizeof(T));
		return static_cast<bool>(out);
	}

	// Engine内のstd::stringパスはUTF-8。std::filesystem::path(std::string)はACP(CP932)として
	// 変換するため、日本語を含むUTF-8パスでstd::system_errorを投げる。必ずこの関数を経由する。
	std::filesystem::path Utf8PathToFs(const std::string& utf8)
	{
		return Win32PathUtils::Utf8ToFsPath(utf8);
	}

	std::string PathToUtf8(const std::filesystem::path& path)
	{
		const auto u8 = path.generic_u8string();
		return std::string(u8.begin(), u8.end());
	}

	std::filesystem::path SceneRuntimeBinaryPath(const std::filesystem::path& source)
	{
		auto path = source;
		path.replace_extension(".scene.bin");
		return path;
	}

	AssetMeta::AssetType GuessAssetTypeFromPath(const std::filesystem::path& path)
	{
		return AssetMeta::GuessAssetType(path);
	}

	void StoreRecentSceneRuntimeSourcePath(const std::filesystem::path& source)
	{
		static std::mutex s_recentMutex;
		std::lock_guard<std::mutex> lock(s_recentMutex);
		const std::filesystem::path path = std::filesystem::path("AssetCache") / "StartupWarmup" / "RecentSceneRuntime.txt";
		std::error_code ec;
		std::filesystem::create_directories(path.parent_path(), ec);
		if (ec) return;
		auto tmp = path;
		tmp += ".tmp";
		std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
		if (!out.is_open()) return;
		const std::string text = PathToUtf8(source);
		out.write(text.data(), static_cast<std::streamsize>(text.size()));
		out.close();
		std::filesystem::remove(path, ec);
		ec.clear();
		std::filesystem::rename(tmp, path, ec);
		if (ec) std::filesystem::remove(tmp, ec);
	}

	std::filesystem::path SceneRuntimeMetaPath(const std::filesystem::path& source)
	{
		auto path = source;
		path += ".meta";
		return path;
	}

	std::filesystem::path SceneTerrainSidecarPath(const std::filesystem::path& source, std::size_t ordinal)
	{
		auto path = source;
		path.replace_extension();
		path += ".terrain";
		path += std::to_string(ordinal);
		path += ".bin";
		return path;
	}

	std::uint64_t HashBytesFnv1a(std::uint64_t hash, const void* data, std::size_t size)
	{
		constexpr std::uint64_t kPrime = 1099511628211ull;
		const auto* bytes = static_cast<const unsigned char*>(data);
		for (std::size_t i = 0; i < size; ++i)
		{
			hash ^= static_cast<std::uint64_t>(bytes[i]);
			hash *= kPrime;
		}
		return hash;
	}

	bool GetSceneRuntimeQuickMetadata(const std::filesystem::path& source, std::uint64_t& outSize, std::int64_t& outStamp)
	{
		std::error_code ec;
		const auto size = std::filesystem::file_size(source, ec);
		if (ec) return false;
		ec.clear();
		const auto writeTime = std::filesystem::last_write_time(source, ec);
		if (ec) return false;
		outSize = static_cast<std::uint64_t>(size);
		outStamp = static_cast<std::int64_t>(writeTime.time_since_epoch().count());
		return true;
	}

	bool ComputeSourceContentHash(
		const std::filesystem::path& source,
		std::uint64_t& outSize,
		std::uint64_t& outHash)
	{
		std::ifstream file(source, std::ios::binary);
		if (!file.is_open()) return false;

		constexpr std::uint64_t kOffset = 1469598103934665603ull;
		// This function also runs on the cold-start warmup worker. Allocating a 1 MiB std::array
		// here can exhaust the default Windows thread stack before the first read (0xC00000FD).
		// Put the I/O buffer on the heap and keep it modest; throughput is still sequential.
		constexpr std::size_t kHashBufferBytes = 256u * 1024u;
		std::vector<char> buffer(kHashBufferBytes);
		std::uint64_t total = 0;
		std::uint64_t hash = kOffset;
		while (file)
		{
			file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
			const std::streamsize got = file.gcount();
			if (got <= 0) break;
			hash = HashBytesFnv1a(hash, buffer.data(), static_cast<std::size_t>(got));
			total += static_cast<std::uint64_t>(got);
			if (total > 512ull * 1024ull * 1024ull) return false;
		}
		if (!file.eof() && file.fail()) return false;
		hash = HashBytesFnv1a(hash, &total, sizeof(total));
		outSize = total;
		outHash = hash;
		return total > 0;
	}

	bool WriteSizedBytes(std::ostream& out, const std::vector<std::uint8_t>& bytes)
	{
		const std::uint64_t size = static_cast<std::uint64_t>(bytes.size());
		if (!WritePod(out, size)) return false;
		if (!bytes.empty())
			out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
		return static_cast<bool>(out);
	}

	bool ReadSizedBytes(std::istream& in, std::vector<std::uint8_t>& bytes)
	{
		std::uint64_t size = 0;
		if (!ReadPod(in, size) || size > kSceneRuntimeMaxBlobBytes) return false;
		bytes.resize(static_cast<std::size_t>(size));
		if (!bytes.empty())
			in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
		return static_cast<bool>(in);
	}

	bool WriteSizedString(std::ostream& out, const std::string& value)
	{
		if (value.size() > 16ull * 1024ull * 1024ull) return false;
		const std::uint32_t size = static_cast<std::uint32_t>(value.size());
		if (!WritePod(out, size)) return false;
		if (!value.empty()) out.write(value.data(), static_cast<std::streamsize>(value.size()));
		return static_cast<bool>(out);
	}

	bool ReadSizedString(std::istream& in, std::string& value)
	{
		std::uint32_t size = 0;
		if (!ReadPod(in, size) || size > 16u * 1024u * 1024u) return false;
		value.resize(size);
		if (size != 0) in.read(value.data(), static_cast<std::streamsize>(size));
		return static_cast<bool>(in);
	}

	bool LooksLikeSceneAssetPathForRuntimeCache(const std::string& value)
	{
		if (value.size() < 5 || value.size() > 2048) return false;
		// Extension判定だけなのでfilesystemへ変換しない。日本語UTF-8 pathをWindows ACPで
		// 誤変換する余地をなくし、最後の'.'以降のASCII suffixだけを見る。
		const std::size_t dot = value.find_last_of('.');
		if (dot == std::string::npos) return false;
		std::string ext = value.substr(dot);
		for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		static const std::unordered_set<std::string> kExtensions =
		{
			".gltf", ".glb", ".fbx", ".obj", ".bin",
			".png", ".jpg", ".jpeg", ".dds", ".tga", ".bmp", ".hdr", ".exr", ".tif", ".tiff",
			".efkefc", ".efk", ".efkproj",
			".wav", ".xwb", ".ogg", ".mp3", ".flac", ".wma",
			".ttf", ".ttc", ".otf"
		};
		return kExtensions.find(ext) != kExtensions.end();
	}

	void CollectSceneAssetPathsForRuntimeCache(const Json& value, std::unordered_set<std::string>& out)
	{
		// Do not recurse through a large Scene JSON here. A deeply nested/corrupt graph can consume
		// the relatively small Windows worker-thread stack while cold-start cache validation runs.
		// Keep traversal state on the heap instead.
		std::vector<const Json*> pending;
		pending.reserve(256);
		pending.push_back(&value);

		constexpr std::size_t kMaxVisitedNodes = 4'000'000u;
		std::size_t visited = 0;
		while (!pending.empty() && visited < kMaxVisitedNodes)
		{
			const Json* current = pending.back();
			pending.pop_back();
			if (!current) continue;
			++visited;

			if (current->is_string())
			{
				const std::string& text = current->get_ref<const std::string&>();
				if (LooksLikeSceneAssetPathForRuntimeCache(text)) out.insert(text);
				continue;
			}
			if (current->is_array())
			{
				for (const Json& child : *current) pending.push_back(&child);
				continue;
			}
			if (current->is_object())
			{
				for (auto it = current->begin(); it != current->end(); ++it)
					pending.push_back(&it.value());
			}
		}
	}

	int DecodeBase64Value(char c)
	{
		if (c >= 'A' && c <= 'Z') return c - 'A';
		if (c >= 'a' && c <= 'z') return c - 'a' + 26;
		if (c >= '0' && c <= '9') return c - '0' + 52;
		if (c == '+') return 62;
		if (c == '/') return 63;
		return -1;
	}

	bool DecodeBase64ForSceneCache(const std::string& text, std::vector<std::uint8_t>& out)
	{
		out.clear();
		if (text.empty()) return true;
		if ((text.size() & 3u) != 0u) return false;
		out.reserve((text.size() / 4u) * 3u);
		for (std::size_t i = 0; i < text.size(); i += 4u)
		{
			const char c0 = text[i + 0u];
			const char c1 = text[i + 1u];
			const char c2 = text[i + 2u];
			const char c3 = text[i + 3u];
			const int a = DecodeBase64Value(c0);
			const int b = DecodeBase64Value(c1);
			const int c = c2 == '=' ? 0 : DecodeBase64Value(c2);
			const int d = c3 == '=' ? 0 : DecodeBase64Value(c3);
			if (a < 0 || b < 0 || (c2 != '=' && c < 0) || (c3 != '=' && d < 0)) return false;
			const std::uint32_t triple =
				(static_cast<std::uint32_t>(a) << 18u) |
				(static_cast<std::uint32_t>(b) << 12u) |
				(static_cast<std::uint32_t>(c) << 6u) |
				static_cast<std::uint32_t>(d);
			out.push_back(static_cast<std::uint8_t>((triple >> 16u) & 0xffu));
			if (c2 != '=') out.push_back(static_cast<std::uint8_t>((triple >> 8u) & 0xffu));
			if (c3 != '=') out.push_back(static_cast<std::uint8_t>(triple & 0xffu));
		}
		return true;
	}

	bool TryWriteTerrainRuntimeSidecar(
		const std::filesystem::path& path,
		const Json& data,
		Json& outCompactData)
	{
		if (!data.is_object()) return false;
		auto hIt = data.find("heightDataBase64");
		auto wIt = data.find("weightDataBase64");
		if (hIt == data.end() || wIt == data.end() || !hIt->is_string() || !wIt->is_string()) return false;

		const std::uint64_t heightCount = data.value("heightSampleCount", static_cast<std::uint64_t>(0));
		const std::uint64_t weightCount = data.value("weightCellCount", static_cast<std::uint64_t>(0));
		if (heightCount == 0 || weightCount == 0) return false;

		const std::string& heightText = hIt->get_ref<const std::string&>();
		const std::string& weightText = wIt->get_ref<const std::string&>();
		std::vector<std::uint8_t> heightBytes;
		std::vector<std::uint8_t> weightBytes;
		if (!DecodeBase64ForSceneCache(heightText, heightBytes) ||
			!DecodeBase64ForSceneCache(weightText, weightBytes)) return false;
		constexpr std::uint64_t kWeightStride = 8ull;
		if (heightBytes.size() != heightCount * sizeof(float) ||
			weightBytes.size() != weightCount * kWeightStride) return false;

		std::error_code ec;
		if (!path.parent_path().empty()) std::filesystem::create_directories(path.parent_path(), ec);
		if (ec) return false;
		auto tmp = path;
		tmp += ".tmp";
		std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
		if (!out.is_open()) return false;
		const std::uint64_t hBytes = static_cast<std::uint64_t>(heightBytes.size());
		const std::uint64_t wBytes = static_cast<std::uint64_t>(weightBytes.size());
		if (!WritePod(out, kSceneTerrainMagic) || !WritePod(out, kSceneTerrainVersion) ||
			!WritePod(out, heightCount) || !WritePod(out, weightCount) ||
			!WritePod(out, hBytes) || !WritePod(out, wBytes)) return false;
		if (!heightBytes.empty()) out.write(reinterpret_cast<const char*>(heightBytes.data()), static_cast<std::streamsize>(heightBytes.size()));
		if (!weightBytes.empty()) out.write(reinterpret_cast<const char*>(weightBytes.data()), static_cast<std::streamsize>(weightBytes.size()));
		out.flush();
		if (!out.good())
		{
			out.close();
			std::filesystem::remove(tmp, ec);
			return false;
		}
		out.close();
		std::filesystem::remove(path, ec);
		ec.clear();
		std::filesystem::rename(tmp, path, ec);
		if (ec)
		{
			std::filesystem::remove(tmp, ec);
			return false;
		}

		outCompactData = data;
		outCompactData.erase("heightDataBase64");
		outCompactData.erase("weightDataBase64");
		outCompactData["__compiledTerrainRawPath"] = PathToUtf8(path);
		return true;
	}

	bool SceneRuntimeHeaderMatches(
		const std::filesystem::path& source,
		std::uint64_t sourceSize,
		std::int64_t sourceWriteStamp,
		std::uint64_t sourceHash)
	{
		std::ifstream in(SceneRuntimeBinaryPath(source), std::ios::binary);
		if (!in.is_open()) return false;
		std::uint32_t magic = 0, version = 0;
		std::uint64_t storedSize = 0, storedHash = 0;
		std::int64_t storedWriteStamp = 0;
		return ReadPod(in, magic) && ReadPod(in, version) && ReadPod(in, storedSize) && ReadPod(in, storedHash) &&
			ReadPod(in, storedWriteStamp) &&
			magic == kSceneRuntimeMagic && version == kSceneRuntimeVersion &&
			storedSize == sourceSize && storedHash == sourceHash && storedWriteStamp == sourceWriteStamp;
	}

	// Scene Runtime Cache を組み立てる間の作業データ。Component の種類と中身 (msgpack) は重複を1つにまとめる。
	struct SceneRuntimeCompileState
	{
		std::unordered_map<std::string, std::uint32_t> typeIndex;
		// キーは payloadBytes 内のバイト列を指す。内側の vector はムーブしても領域が変わらないので、
		// 中身を文字列へ複製せずに重複判定できる。
		std::unordered_map<std::string_view, std::uint32_t> payloadIndex;
		std::vector<std::vector<std::uint8_t>> payloadBytes;
		std::size_t terrainOrdinal = 0;
	};

	// Scene 固有値・外部状態 (Environment)・旧 GameObject・参照アセット。
	void CompileSceneRuntimeTopLevel(const Json& root, SceneRuntimeCache& cache)
	{
		for (auto it = root.begin(); it != root.end(); ++it)
		{
			const std::string& key = it.key();
			if (key == "gameObjects" || key == "ecsObjects" || key == "ecsGameObjects" ||
				key == "environment" || key == "sceneEnvironment") continue;
			cache.sceneData[key] = it.value();
		}
		if (auto it = root.find("environment"); it != root.end()) cache.externalState["environment"] = *it;
		else if (auto legacy = root.find("sceneEnvironment"); legacy != root.end()) cache.externalState["sceneEnvironment"] = *legacy;
		if (auto it = root.find("gameObjects"); it != root.end() && it->is_array()) cache.gameObjects = *it;

		std::unordered_set<std::string> assetSet;
		CollectSceneAssetPathsForRuntimeCache(root, assetSet);
		cache.assetPaths.assign(assetSet.begin(), assetSet.end());
		std::sort(cache.assetPaths.begin(), cache.assetPaths.end());
	}

	// Component 1つを種類番号と中身番号の組へ。Terrain は高さ等を別ファイル (sidecar) へ出して軽くする。上限超過なら false。
	bool CompileSceneRuntimeComponent(const std::filesystem::path& source, const Json& component,
		SceneRuntimeCache& cache, SceneRuntimeCompileState& state, SceneRuntimeEntity& entity)
	{
		const std::string type = component.value("type", std::string{});
		if (type.empty()) return true;
		std::uint32_t tIndex = 0;
		if (auto typeFound = state.typeIndex.find(type); typeFound != state.typeIndex.end())
		{
			tIndex = typeFound->second;
		}
		else
		{
			if (cache.componentTypes.size() >= kSceneRuntimeMaxStrings) return false;
			tIndex = static_cast<std::uint32_t>(cache.componentTypes.size());
			cache.componentTypes.push_back(type);
			state.typeIndex.emplace(type, tIndex);
		}

		static const Json kEmpty = Json::object();
		const auto dataIt = component.find("data");
		const Json& data = dataIt != component.end() ? *dataIt : kEmpty;
		Json compactTerrain;
		const Json* payloadSource = &data;
		if (type == "cmp_TerrainRenderer")
		{
			const auto terrainPath = SceneTerrainSidecarPath(source, state.terrainOrdinal++);
			if (TryWriteTerrainRuntimeSidecar(terrainPath, data, compactTerrain)) payloadSource = &compactTerrain;
		}

		std::vector<std::uint8_t> bytes = Json::to_msgpack(*payloadSource);
		if (bytes.size() > kSceneRuntimeMaxBlobBytes) return false;
		const std::string_view payloadKey(reinterpret_cast<const char*>(bytes.data()), bytes.size());
		std::uint32_t pIndex = 0;
		if (auto payloadFound = state.payloadIndex.find(payloadKey); payloadFound != state.payloadIndex.end())
		{
			pIndex = payloadFound->second;
		}
		else
		{
			if (state.payloadBytes.size() >= kSceneRuntimeMaxStrings) return false;
			pIndex = static_cast<std::uint32_t>(state.payloadBytes.size());
			state.payloadBytes.push_back(std::move(bytes));
			const auto& stored = state.payloadBytes.back();
			state.payloadIndex.emplace(std::string_view(reinterpret_cast<const char*>(stored.data()), stored.size()), pIndex);
		}

		entity.components.push_back(SceneRuntimeComponentRef{ tIndex, pIndex });
		++cache.componentRefCount;
		return cache.componentRefCount <= kSceneRuntimeMaxComponents;
	}

	bool CompileSceneRuntimeEntities(const std::filesystem::path& source, const Json& ecsArray,
		SceneRuntimeCache& cache, SceneRuntimeCompileState& state)
	{
		cache.entities.reserve(ecsArray.size());
		for (const Json& object : ecsArray)
		{
			if (!object.is_object()) continue;
			SceneRuntimeEntity entity;
			if (auto n = object.find("name"); n != object.end() && n->is_string()) entity.name = n->get_ref<const std::string&>();
			entity.updateMask = object.value("updateMask", 0x1ffu);
			if (auto e = object.find("entity"); e != object.end() && e->is_object())
			{
				entity.sourceIndex = e->value("index", UINT32_MAX);
				entity.sourceGeneration = e->value("generation", 0u);
			}
			if (auto comps = object.find("components"); comps != object.end() && comps->is_array())
			{
				entity.components.reserve(comps->size());
				for (const Json& component : *comps)
				{
					if (component.is_object() && !CompileSceneRuntimeComponent(source, component, cache, state, entity)) return false;
				}
			}
			cache.entities.push_back(std::move(entity));
			if (cache.entities.size() > kSceneRuntimeMaxEntities) return false;
		}
		return true;
	}

	// .scene.bin を一時ファイルへ書いてから置き換える (書き込み途中で壊れた bin を残さない)。
	bool WriteSceneRuntimeBinary(const std::filesystem::path& binaryPath, const SceneRuntimeCache& cache,
		const std::vector<std::vector<std::uint8_t>>& payloadBytes, std::int64_t sourceWriteStamp)
	{
		std::error_code ec;
		if (!binaryPath.parent_path().empty()) std::filesystem::create_directories(binaryPath.parent_path(), ec);
		if (ec) return false;
		auto tempPath = binaryPath;
		tempPath += ".tmp";
		std::ofstream out(tempPath, std::ios::binary | std::ios::trunc);
		if (!out.is_open()) return false;

		const std::uint32_t typeCount = static_cast<std::uint32_t>(cache.componentTypes.size());
		const std::uint32_t payloadCount = static_cast<std::uint32_t>(payloadBytes.size());
		const std::uint32_t entityCount = static_cast<std::uint32_t>(cache.entities.size());
		const std::uint32_t assetCount = static_cast<std::uint32_t>(cache.assetPaths.size());
		const std::uint64_t componentCount = static_cast<std::uint64_t>(cache.componentRefCount);
		if (!WritePod(out, kSceneRuntimeMagic) || !WritePod(out, kSceneRuntimeVersion) ||
			!WritePod(out, cache.sourceSize) || !WritePod(out, cache.sourceHash) || !WritePod(out, sourceWriteStamp) ||
			!WritePod(out, typeCount) || !WritePod(out, payloadCount) ||
			!WritePod(out, entityCount) || !WritePod(out, assetCount) || !WritePod(out, componentCount)) return false;
		if (!WriteSizedBytes(out, Json::to_msgpack(cache.sceneData)) ||
			!WriteSizedBytes(out, Json::to_msgpack(cache.externalState)) ||
			!WriteSizedBytes(out, Json::to_msgpack(cache.gameObjects))) return false;
		for (const std::string& type : cache.componentTypes) if (!WriteSizedString(out, type)) return false;
		for (const auto& bytes : payloadBytes) if (!WriteSizedBytes(out, bytes)) return false;
		for (const std::string& asset : cache.assetPaths) if (!WriteSizedString(out, asset)) return false;
		for (const auto& entity : cache.entities)
		{
			const std::uint32_t compCount = static_cast<std::uint32_t>(entity.components.size());
			if (!WritePod(out, entity.sourceIndex) || !WritePod(out, entity.sourceGeneration) ||
				!WritePod(out, entity.updateMask) || !WriteSizedString(out, entity.name) || !WritePod(out, compCount)) return false;
			for (const auto& ref : entity.components)
			{
				if (!WritePod(out, ref.typeIndex) || !WritePod(out, ref.payloadIndex)) return false;
			}
		}
		out.flush();
		const bool good = out.good();
		out.close();
		if (!good)
		{
			std::filesystem::remove(tempPath, ec);
			return false;
		}
		std::filesystem::remove(binaryPath, ec);
		ec.clear();
		std::filesystem::rename(tempPath, binaryPath, ec);
		if (!ec) return true;
		std::filesystem::remove(tempPath, ec);
		return false;
	}

	// 人が読める .json.meta (検証方法・件数)。
	void WriteSceneRuntimeMetaJson(const std::filesystem::path& source, const std::filesystem::path& binaryPath,
		const SceneRuntimeCache& cache, std::size_t payloadCount, std::int64_t sourceWriteStamp)
	{
		char hashText[32]{};
		std::snprintf(hashText, sizeof(hashText), "%016llx", static_cast<unsigned long long>(cache.sourceHash));
		Json meta = Json::object();
		meta["format"] = "Project1 Scene Runtime Cache";
		meta["version"] = kSceneRuntimeVersion;
		meta["source"] = PathToUtf8(source);
		meta["sourceBytes"] = cache.sourceSize;
		meta["sourceHashFnv1a64"] = hashText;
		meta["sourceWriteStamp"] = sourceWriteStamp;
		meta["validation"] = "fast=size+writeStamp; fallback=full FNV1a64 only when source timestamp changes";
		meta["compiledBinary"] = PathToUtf8(binaryPath);
		meta["entityCount"] = static_cast<std::uint32_t>(cache.entities.size());
		meta["componentCount"] = static_cast<std::uint64_t>(cache.componentRefCount);
		meta["uniqueComponentPayloads"] = static_cast<std::uint32_t>(payloadCount);
		meta["componentTypeCount"] = static_cast<std::uint32_t>(cache.componentTypes.size());
		meta["assetDependencyCount"] = static_cast<std::uint32_t>(cache.assetPaths.size());
		meta["note"] = "JSON is authoritative. Delete this file or .scene.bin at any time; it will be rebuilt automatically.";
		std::ofstream metaOut(SceneRuntimeMetaPath(source), std::ios::binary | std::ios::trunc);
		if (metaOut.is_open()) metaOut << meta.dump(2);
	}

	// v8: .json.meta is also the common asset metadata sidecar. Keep the human-readable
	// Scene fields above and merge GUID/dependencies/cache records under root["assetMeta"].
	void CommitSceneRuntimeAssetMeta(const std::filesystem::path& source, const std::filesystem::path& binaryPath,
		const SceneRuntimeCache& cache, std::size_t terrainCount)
	{
		std::vector<std::filesystem::path> logicalDependencies;
		logicalDependencies.reserve(cache.assetPaths.size());
		for (const std::string& asset : cache.assetPaths)
		{
			if (!asset.empty()) logicalDependencies.push_back(Win32PathUtils::Utf8ToFsPath(
				Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(asset.c_str())));
		}
		// Create metadata for referenced assets while the editor is already compiling/saving the Scene.
		// This moves sidecar creation out of the next cold runtime load. Missing external assets are
		// still recorded safely and will become valid when the source appears.
		for (const auto& dependency : logicalDependencies)
		{
			if (dependency.empty()) continue;
			const auto type = GuessAssetTypeFromPath(dependency);
			// Raw .bin etc. are model dependencies, not standalone assets. Keep them in the
			// parent model/scene dependency token without scattering extra sidecars.
			if (type != AssetMeta::AssetType::Other) AssetMeta::EnsureMeta(dependency, type);
		}

		AssetMeta::CommitExternalCache(source, AssetMeta::AssetType::Scene, "scene-runtime",
			kSceneRuntimeVersion, binaryPath, {}, logicalDependencies);
		for (std::size_t i = 0; i < terrainCount; ++i)
		{
			const auto terrainPath = SceneTerrainSidecarPath(source, i);
			std::error_code terrainEc;
			if (std::filesystem::exists(terrainPath, terrainEc) && !terrainEc)
			{
				AssetMeta::CommitExternalCache(source, AssetMeta::AssetType::Scene,
					std::string("terrain-raw-") + std::to_string(i), kSceneTerrainVersion,
					terrainPath, {}, logicalDependencies);
			}
		}
	}

	bool WriteSceneRuntimeCacheFiles(
		const std::filesystem::path& source,
		std::uint64_t sourceSize,
		std::uint64_t sourceHash,
		const Json& root)
	{
		if (!root.is_object()) return false;
		// プレイヤーの PC ではキャッシュを書かない（署名済みのキャッシュを壊さない・偽キャッシュを作らせない）。
		if (Security::ContentIntegrity::IsEnforced()) return false;
		std::uint64_t quickSize = 0;
		std::int64_t sourceWriteStamp = 0;
		if (!GetSceneRuntimeQuickMetadata(source, quickSize, sourceWriteStamp) || quickSize != sourceSize) return false;
		if (SceneRuntimeHeaderMatches(source, sourceSize, sourceWriteStamp, sourceHash)) return true;

		SceneRuntimeCache cache;
		cache.sourceSize = sourceSize;
		cache.sourceHash = sourceHash;
		cache.sourcePath = PathToUtf8(source);
		CompileSceneRuntimeTopLevel(root, cache);

		SceneRuntimeCompileState state;
		const Json* ecsArray = nullptr;
		if (auto it = root.find("ecsObjects"); it != root.end() && it->is_array()) ecsArray = &(*it);
		else if (auto legacy = root.find("ecsGameObjects"); legacy != root.end() && legacy->is_array()) ecsArray = &(*legacy);
		if (ecsArray && !CompileSceneRuntimeEntities(source, *ecsArray, cache, state)) return false;

		const auto binaryPath = SceneRuntimeBinaryPath(source);
		if (!WriteSceneRuntimeBinary(binaryPath, cache, state.payloadBytes, sourceWriteStamp)) return false;
		WriteSceneRuntimeMetaJson(source, binaryPath, cache, state.payloadBytes.size(), sourceWriteStamp);
		CommitSceneRuntimeAssetMeta(source, binaryPath, cache, state.terrainOrdinal);
		return true;
	}

	std::shared_ptr<const SceneRuntimeCache> LoadSceneRuntimeCacheInternal(const std::filesystem::path& source)
	{
		const std::string memoryKey = PathToUtf8(SceneRuntimeBinaryPath(source));
		std::uint64_t quickSize = 0;
		std::int64_t quickStamp = 0;
		const bool hasQuickMetadata = GetSceneRuntimeQuickMetadata(source, quickSize, quickStamp);
		if (hasQuickMetadata)
		{
			std::shared_ptr<const SceneRuntimeCache> cached;
			{
				std::lock_guard<std::mutex> lock(g_memorySceneRuntimeCacheMutex);
				auto it = g_memorySceneRuntimeCache.find(memoryKey);
				if (it != g_memorySceneRuntimeCache.end() && it->second.sourceSize == quickSize &&
					it->second.sourceWriteStamp == quickStamp && it->second.cache)
				{
					cached = it->second.cache;
				}
				else if (it != g_memorySceneRuntimeCache.end())
				{
					g_memorySceneRuntimeCache.erase(it);
				}
			}
			if (cached)
			{
				StoreRecentSceneRuntimeSourcePath(source);
				return cached;
			}
		}

		// プレイヤーの PC: 元 JSON と .scene.bin（と地形の sidecar）が署名どおりの時だけキャッシュを使う。
		// 1つでも違えば null を返し、呼び出し側は署名確認付きの JSON 読み込みにフォールバックする。
		const bool contentEnforced = Security::ContentIntegrity::IsEnforced();
		if (contentEnforced)
		{
			if (!Security::ContentIntegrity::VerifyContentFile(PathToUtf8(source))) return {};
			if (!Security::ContentIntegrity::IsCacheFileTrusted(PathToUtf8(SceneRuntimeBinaryPath(source)))) return {};
			for (std::size_t i = 0;; ++i)
			{
				const auto terrainPath = SceneTerrainSidecarPath(source, i);
				std::error_code terrainEc;
				if (!std::filesystem::exists(terrainPath, terrainEc) || terrainEc) break;
				if (!Security::ContentIntegrity::IsCacheFileTrusted(PathToUtf8(terrainPath))) return {};
			}
		}

		// v3: normal repeat startup never reads the source JSON at all. Size + last_write_time are
		// enough to prove that the locally generated sidecar still belongs to the same source file.
		// If the timestamp changed (copy/extract/editor save), do one full FNV check. When the hash
		// still matches, patch only the sidecar stamp so every later Visual Studio run is fast again.
		const auto binaryPath = SceneRuntimeBinaryPath(source);
		std::error_code binarySizeEc;
		const std::uintmax_t binaryBytes = std::filesystem::file_size(binaryPath, binarySizeEc);
		constexpr std::uintmax_t kSceneRuntimeMinHeaderBytes =
			sizeof(std::uint32_t) * 6u + sizeof(std::uint64_t) * 3u + sizeof(std::int64_t);
		if (!binarySizeEc && binaryBytes < kSceneRuntimeMinHeaderBytes)
		{
			// A zero/truncated sidecar can be left behind by an interrupted copy/save.
			// Remove only files that cannot even contain a complete header; stale-but-valid
			// caches are kept so the normal source hash validation can decide safely.
			std::error_code removeEc;
			std::filesystem::remove(binaryPath, removeEc);
			return {};
		}
		std::ifstream in(binaryPath, std::ios::binary);
		if (!in.is_open() || !hasQuickMetadata) return {};
		std::uint32_t magic = 0, version = 0;
		std::uint64_t storedSize = 0, storedHash = 0, componentCount = 0;
		std::int64_t storedWriteStamp = 0;
		std::uint32_t typeCount = 0, payloadCount = 0, entityCount = 0, assetCount = 0;
		if (!ReadPod(in, magic) || !ReadPod(in, version) || !ReadPod(in, storedSize) || !ReadPod(in, storedHash) ||
			!ReadPod(in, storedWriteStamp) || !ReadPod(in, typeCount) || !ReadPod(in, payloadCount) || !ReadPod(in, entityCount) ||
			!ReadPod(in, assetCount) || !ReadPod(in, componentCount) ||
			magic != kSceneRuntimeMagic || version != kSceneRuntimeVersion || storedSize != quickSize ||
			typeCount > kSceneRuntimeMaxStrings || payloadCount > kSceneRuntimeMaxStrings ||
			entityCount > kSceneRuntimeMaxEntities || assetCount > kSceneRuntimeMaxStrings || componentCount > kSceneRuntimeMaxComponents)
			return {};

		std::uint64_t sourceSize = quickSize;
		std::uint64_t sourceHash = storedHash;
		if (storedWriteStamp != quickStamp)
		{
			std::uint64_t verifiedSize = 0, verifiedHash = 0;
			if (!ComputeSourceContentHash(source, verifiedSize, verifiedHash) ||
				verifiedSize != storedSize || verifiedHash != storedHash) return {};
			sourceSize = verifiedSize;
			sourceHash = verifiedHash;

			// Portable/prebuilt Data.zip may acquire a different timestamp after extraction. Patch
			// only this fixed-size field after hash verification; payload data remains untouched.
			// プレイヤーの PC では書き換えない（書き換えると署名と一致しなくなる）。
			std::fstream patch;
			if (!contentEnforced) patch.open(binaryPath, std::ios::binary | std::ios::in | std::ios::out);
			if (patch.is_open())
			{
				constexpr std::streamoff kWriteStampOffset =
					static_cast<std::streamoff>(sizeof(std::uint32_t) * 2u + sizeof(std::uint64_t) * 2u);
				patch.seekp(kWriteStampOffset, std::ios::beg);
				patch.write(reinterpret_cast<const char*>(&quickStamp), sizeof(quickStamp));
			}
		}

		auto cache = std::make_shared<SceneRuntimeCache>();
		cache->sourceSize = sourceSize;
		cache->sourceHash = sourceHash;
		cache->sourcePath = PathToUtf8(source);
		cache->componentRefCount = static_cast<std::size_t>(componentCount);
		std::vector<std::uint8_t> bytes;
		auto readJsonBlob = [&](Json& outJson) -> bool
		{
			if (!ReadSizedBytes(in, bytes)) return false;
			Json value = Json::from_msgpack(bytes, true, false);
			if (value.is_discarded()) return false;
			outJson = std::move(value);
			return true;
		};
		if (!readJsonBlob(cache->sceneData) || !readJsonBlob(cache->externalState) || !readJsonBlob(cache->gameObjects)) return {};

		cache->componentTypes.resize(typeCount);
		for (std::string& type : cache->componentTypes) if (!ReadSizedString(in, type)) return {};
		cache->uniquePayloads.reserve(payloadCount);
		for (std::uint32_t i = 0; i < payloadCount; ++i)
		{
			if (!ReadSizedBytes(in, bytes)) return {};
			Json payload = Json::from_msgpack(bytes, true, false);
			if (payload.is_discarded()) return {};
			cache->uniquePayloads.push_back(std::move(payload));
		}
		cache->assetPaths.resize(assetCount);
		for (std::string& asset : cache->assetPaths) if (!ReadSizedString(in, asset)) return {};

		cache->entities.reserve(entityCount);
		std::uint64_t observedComponents = 0;
		for (std::uint32_t i = 0; i < entityCount; ++i)
		{
			SceneRuntimeEntity entity;
			std::uint32_t compCount = 0;
			if (!ReadPod(in, entity.sourceIndex) || !ReadPod(in, entity.sourceGeneration) ||
				!ReadPod(in, entity.updateMask) || !ReadSizedString(in, entity.name) || !ReadPod(in, compCount) ||
				compCount > kSceneRuntimeMaxComponents) return {};
			entity.components.resize(compCount);
			for (auto& ref : entity.components)
			{
				if (!ReadPod(in, ref.typeIndex) || !ReadPod(in, ref.payloadIndex) ||
					ref.typeIndex >= typeCount || ref.payloadIndex >= payloadCount) return {};
			}
			observedComponents += compCount;
			if (observedComponents > componentCount) return {};
			cache->entities.push_back(std::move(entity));
		}
		if (observedComponents != componentCount) return {};

		std::shared_ptr<const SceneRuntimeCache> immutable = cache;
		{
			std::lock_guard<std::mutex> lock(g_memorySceneRuntimeCacheMutex);
			g_memorySceneRuntimeCache[memoryKey] = MemorySceneRuntimeCacheEntry{ sourceSize, hasQuickMetadata ? quickStamp : 0, sourceHash, immutable };
		}
		StoreRecentSceneRuntimeSourcePath(source);
		return immutable;
	}

	void EnsureParentDirectoryExists(const std::string& filename)
	{
		if (filename.empty()) return;

		std::error_code ec;
		const std::filesystem::path path = Utf8PathToFs(filename);
		const std::filesystem::path dir = path.parent_path();
		if (!dir.empty() && !std::filesystem::exists(dir, ec))
		{
			ec.clear();
			std::filesystem::create_directories(dir, ec);
		}
	}

	std::uint64_t Fnv1a64(std::string_view text)
	{
		std::uint64_t hash = 1469598103934665603ull;
		for (const unsigned char c : text)
		{
			hash ^= static_cast<std::uint64_t>(c);
			hash *= 1099511628211ull;
		}
		return hash;
	}

	bool GetSourceMetadata(
		const std::filesystem::path& source,
		std::uint64_t& outSize,
		std::int64_t& outWriteStamp)
	{
		std::error_code ec;
		const auto size = std::filesystem::file_size(source, ec);
		if (ec) return false;
		ec.clear();
		const auto writeTime = std::filesystem::last_write_time(source, ec);
		if (ec) return false;
		outSize = static_cast<std::uint64_t>(size);
		outWriteStamp = static_cast<std::int64_t>(writeTime.time_since_epoch().count());
		return true;
	}

	std::filesystem::path MakeJsonCachePath(const std::filesystem::path& source)
	{
		std::error_code ec;
		std::filesystem::path keyPath = std::filesystem::absolute(source, ec);
		if (ec) keyPath = source;
		keyPath = keyPath.lexically_normal();

#if defined(_WIN32)
		auto u8 = keyPath.generic_u8string();
		std::string key(u8.begin(), u8.end());
		// Windows paths are case-insensitive in the normal project setup. Unifying case prevents
		// Asset/... and asset/... from creating independent caches for the same scene.
		for (char& ch : key)
		{
			const unsigned char u = static_cast<unsigned char>(ch);
			if (u >= 'A' && u <= 'Z') ch = static_cast<char>(u - 'A' + 'a');
		}
#else
		const std::string key = keyPath.generic_string();
#endif
		char name[32]{};
		std::snprintf(name, sizeof(name), "%016llx.scenebin",
			static_cast<unsigned long long>(Fnv1a64(key)));
		return std::filesystem::path("AssetCache") / "SceneJsonCache" / name;
	}

	bool TryLoadPersistentJsonCache(
		const std::filesystem::path& source,
		std::uint64_t sourceSize,
		std::int64_t sourceWriteStamp,
		Json& outJson)
	{
		if (sourceSize < kJsonCacheMinSourceBytes) return false;

		const std::filesystem::path cachePath = MakeJsonCachePath(source);
		std::ifstream cache(cachePath, std::ios::binary);
		if (!cache.is_open()) return false;

		std::uint32_t magic = 0;
		std::uint32_t version = 0;
		std::uint64_t cachedSourceSize = 0;
		std::int64_t cachedWriteStamp = 0;
		std::uint64_t payloadSize = 0;
		cache.read(reinterpret_cast<char*>(&magic), sizeof(magic));
		cache.read(reinterpret_cast<char*>(&version), sizeof(version));
		cache.read(reinterpret_cast<char*>(&cachedSourceSize), sizeof(cachedSourceSize));
		cache.read(reinterpret_cast<char*>(&cachedWriteStamp), sizeof(cachedWriteStamp));
		cache.read(reinterpret_cast<char*>(&payloadSize), sizeof(payloadSize));
		if (!cache.good() || magic != kJsonCacheMagic || version != kJsonCacheVersion ||
			cachedSourceSize != sourceSize || cachedWriteStamp != sourceWriteStamp ||
			payloadSize == 0 || payloadSize > kJsonCacheMaxPayloadBytes)
		{
			return false;
		}

		std::vector<std::uint8_t> payload(static_cast<size_t>(payloadSize));
		cache.read(reinterpret_cast<char*>(payload.data()), static_cast<std::streamsize>(payload.size()));
		if (!cache || static_cast<size_t>(cache.gcount()) != payload.size()) return false;

		Json loaded = Json::from_msgpack(payload, true, false);
		if (!loaded.is_object()) return false;
		outJson = std::move(loaded);
		return true;
	}

	void WritePersistentJsonCache(
		const std::filesystem::path& source,
		std::uint64_t sourceSize,
		std::int64_t sourceWriteStamp,
		const Json& json)
	{
		if (sourceSize < kJsonCacheMinSourceBytes || !json.is_object()) return;
		if (Security::ContentIntegrity::IsEnforced()) return;

		try
		{
			std::vector<std::uint8_t> payload = Json::to_msgpack(json);
			if (payload.empty() || payload.size() > kJsonCacheMaxPayloadBytes) return;

			const std::filesystem::path cachePath = MakeJsonCachePath(source);
			std::error_code ec;
			std::filesystem::create_directories(cachePath.parent_path(), ec);
			if (ec) return;

			std::filesystem::path tempPath = cachePath;
			tempPath += ".tmp";
			std::ofstream cache(tempPath, std::ios::binary | std::ios::trunc);
			if (!cache.is_open()) return;

			const std::uint32_t magic = kJsonCacheMagic;
			const std::uint32_t version = kJsonCacheVersion;
			const std::uint64_t payloadSize = static_cast<std::uint64_t>(payload.size());
			cache.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
			cache.write(reinterpret_cast<const char*>(&version), sizeof(version));
			cache.write(reinterpret_cast<const char*>(&sourceSize), sizeof(sourceSize));
			cache.write(reinterpret_cast<const char*>(&sourceWriteStamp), sizeof(sourceWriteStamp));
			cache.write(reinterpret_cast<const char*>(&payloadSize), sizeof(payloadSize));
			cache.write(reinterpret_cast<const char*>(payload.data()), static_cast<std::streamsize>(payload.size()));
			cache.flush();
			if (!cache.good())
			{
				cache.close();
				std::filesystem::remove(tempPath, ec);
				return;
			}
			cache.close();

			// The cache is disposable. Replacing it after a complete temp write is enough; the JSON
			// source remains the fallback even if the process exits between remove/rename.
			ec.clear();
			std::filesystem::remove(cachePath, ec);
			ec.clear();
			std::filesystem::rename(tempPath, cachePath, ec);
			if (ec) std::filesystem::remove(tempPath, ec);
		}
		catch (...)
		{
			// Cache failure must never make scene loading fail.
		}
	}

	std::shared_ptr<const Json> LoadJsonObjectSharedFromFile(const std::string& filename)
	{
		static const auto kEmptyJson = std::make_shared<const Json>(Json::object());
		if (filename.empty()) return kEmptyJson;
		const std::filesystem::path source = Utf8PathToFs(filename);

		std::uint64_t sourceSize = 0;
		std::int64_t sourceWriteStamp = 0;
		const bool hasMetadata = GetSourceMetadata(source, sourceSize, sourceWriteStamp);
		const std::string memoryKey = MakeJsonCachePath(source).generic_string();
		if (hasMetadata)
		{
			std::lock_guard<std::mutex> lock(g_memoryJsonCacheMutex);
			auto it = g_memoryJsonCache.find(memoryKey);
			if (it != g_memoryJsonCache.end() &&
				it->second.sourceSize == sourceSize &&
				it->second.sourceWriteStamp == sourceWriteStamp &&
				it->second.json)
			{
				return it->second.json;
			}
			if (it != g_memoryJsonCache.end()) g_memoryJsonCache.erase(it);
		}

		Json loaded = Json::object();
		// AssetCache/SceneJsonCache は署名の対象外なので、プレイヤーの PC では使わない。
		const bool contentEnforced = Security::ContentIntegrity::IsEnforced();
		if (hasMetadata && !contentEnforced && TryLoadPersistentJsonCache(source, sourceSize, sourceWriteStamp, loaded))
		{
			// Old v1 scenebin can still be the JSON fallback, but also generate the v2 sidecars
			// once so the next Visual Studio process can skip rebuilding the whole root JSON tree.
			std::uint64_t runtimeSourceSize = 0, runtimeSourceHash = 0;
			if (ComputeSourceContentHash(source, runtimeSourceSize, runtimeSourceHash))
				(void)WriteSceneRuntimeCacheFiles(source, runtimeSourceSize, runtimeSourceHash, loaded);
			auto shared = std::make_shared<const Json>(std::move(loaded));
			std::lock_guard<std::mutex> lock(g_memoryJsonCacheMutex);
			g_memoryJsonCache[memoryKey] = MemoryJsonCacheEntry{ sourceSize, sourceWriteStamp, shared };
			return shared;
		}

		// Read the complete file once. This avoids the high per-character istream overhead of
		// operator>> in Debug builds and is also the authoritative fallback for a stale cache.
		std::ifstream ifs(source, std::ios::binary | std::ios::ate);
		if (!ifs.is_open()) return kEmptyJson;

		const std::streamoff end = ifs.tellg();
		if (end <= 0) return kEmptyJson;
		if (end > static_cast<std::streamoff>(512ull * 1024ull * 1024ull)) return kEmptyJson;

		std::string text(static_cast<size_t>(end), '\0');
		ifs.seekg(0, std::ios::beg);
		ifs.read(text.data(), static_cast<std::streamsize>(text.size()));
		if (!ifs && static_cast<size_t>(ifs.gcount()) != text.size()) return kEmptyJson;

		// プレイヤーの PC: 署名と違う JSON（改ざん・追加されたステージ等）は読まない。
		if (!Security::ContentIntegrity::VerifyContentBytes(filename, text.data(), text.size())) return kEmptyJson;

		std::string_view view(text);
		if (view.size() >= 3 &&
			static_cast<unsigned char>(view[0]) == 0xEF &&
			static_cast<unsigned char>(view[1]) == 0xBB &&
			static_cast<unsigned char>(view[2]) == 0xBF)
		{
			view.remove_prefix(3);
		}

		loaded = Json::parse(view.begin(), view.end(), nullptr, false);
		if (!loaded.is_object()) return kEmptyJson;

		if (hasMetadata) WritePersistentJsonCache(source, sourceSize, sourceWriteStamp, loaded);
		std::uint64_t runtimeSourceSize = 0, runtimeSourceHash = 0;
		if (ComputeSourceContentHash(source, runtimeSourceSize, runtimeSourceHash))
			(void)WriteSceneRuntimeCacheFiles(source, runtimeSourceSize, runtimeSourceHash, loaded);
		auto shared = std::make_shared<const Json>(std::move(loaded));
		if (hasMetadata)
		{
			std::lock_guard<std::mutex> lock(g_memoryJsonCacheMutex);
			g_memoryJsonCache[memoryKey] = MemoryJsonCacheEntry{ sourceSize, sourceWriteStamp, shared };
		}
		return shared;
	}

	Json LoadJsonObjectFromFile(const std::string& filename)
	{
		const auto shared = LoadJsonObjectSharedFromFile(filename);
		return (shared && shared->is_object()) ? *shared : Json::object();
	}

}
Json SaveLoad::BeginSave(std::string filename)
{
	m_filename = std::move(filename);
	EnsureParentDirectoryExists(m_filename);
	m_jsonData = Json::object();
	return m_jsonData;
}

Json SaveLoad::BeginSave()
{
	EnsureParentDirectoryExists(m_filename);
	m_jsonData = Json::object();
	return m_jsonData;
}

void SaveLoad::EndSave(Json json)
{
	m_jsonData = std::move(json);

	std::ofstream ofs(Utf8PathToFs(m_filename), std::ios::out | std::ios::trunc | std::ios::binary);
	if (ofs.is_open())
	{
		ofs << m_jsonData.dump();
		ofs.flush();
		const bool saved = ofs.good();
		ofs.close();
		if (saved) RefreshJsonFileCache(m_filename, m_jsonData);
	}
}

Json SaveLoad::BeginLoad(std::string filename)
{
	m_filename = std::move(filename);
	// Load時のm_jsonData保持は不要。memberをreturnすると巨大Scene JSONを
	// もう1回deep-copyするため、読込結果をそのままmove/NRVOで呼び出し側へ渡す。
	return LoadJsonObjectFromFile(m_filename);
}

Json SaveLoad::BeginLoad()
{
	return LoadJsonObjectFromFile(m_filename);
}

void SaveLoad::EndLoad(Json json)
{
	// 読み込み完了後の追加処理が必要になった場合に使う。現状では未使用。
	(void)json;
}

Json SaveLoad::LoadJsonFileCached(const std::string& filename)
{
	return LoadJsonObjectFromFile(filename);
}

std::shared_ptr<const Json> SaveLoad::LoadJsonFileSharedCached(const std::string& filename)
{
	return LoadJsonObjectSharedFromFile(filename);
}

void SaveLoad::RefreshJsonFileCache(const std::string& filename, const Json& json)
{
	if (filename.empty() || !json.is_object()) return;
	const std::filesystem::path source = Utf8PathToFs(filename);
	std::uint64_t sourceSize = 0;
	std::int64_t sourceWriteStamp = 0;
	if (!GetSourceMetadata(source, sourceSize, sourceWriteStamp)) return;
	WritePersistentJsonCache(source, sourceSize, sourceWriteStamp, json);
	const std::string memoryKey = MakeJsonCachePath(source).generic_string();
	auto shared = std::make_shared<const Json>(json);
	{
		std::lock_guard<std::mutex> lock(g_memoryJsonCacheMutex);
		g_memoryJsonCache[memoryKey] = MemoryJsonCacheEntry{ sourceSize, sourceWriteStamp, std::move(shared) };
	}
	RefreshSceneRuntimeCache(filename, json);
}

std::shared_ptr<const SceneRuntimeCache> SaveLoad::LoadSceneRuntimeCacheShared(const std::string& filename)
{
	if (filename.empty()) return {};
	try { return LoadSceneRuntimeCacheInternal(Utf8PathToFs(filename)); }
	catch (...) { return {}; }
}

bool SaveLoad::PrimeSceneRuntimeCache(const std::string& filename)
{
	return static_cast<bool>(LoadSceneRuntimeCacheShared(filename));
}

void SaveLoad::RefreshSceneRuntimeCache(const std::string& filename, const Json& json)
{
	if (filename.empty() || !json.is_object()) return;
	try
	{
		const std::filesystem::path source = Utf8PathToFs(filename);
		std::uint64_t sourceSize = 0, sourceHash = 0;
		if (!ComputeSourceContentHash(source, sourceSize, sourceHash)) return;
		if (!WriteSceneRuntimeCacheFiles(source, sourceSize, sourceHash, json)) return;
		const std::string memoryKey = PathToUtf8(SceneRuntimeBinaryPath(source));
		std::lock_guard<std::mutex> lock(g_memorySceneRuntimeCacheMutex);
		g_memorySceneRuntimeCache.erase(memoryKey);
	}
	catch (...)
	{
		Debug::LogCaughtExceptionNoThrow("SaveLoad", "設定データの変換（既存値を維持）");
	}
}

SaveLoad& SaveLoad::Instance()
{
	static SaveLoad instance;
	return instance;
}
