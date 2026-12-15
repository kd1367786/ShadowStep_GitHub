#include "ModelColliderBuilder.h"

#include "Framework/Asset/AssetMeta.h"

#if USE_BULLET_PHYSICS
#include <BulletCollision/CollisionShapes/btCompoundShape.h>
#include <BulletCollision/CollisionShapes/btShapeHull.h>
#include <BulletCollision/Gimpact/btGImpactShape.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <limits>
#include <string>
#include <unordered_map>
#include <vector>
#endif

namespace Physics
{
#if USE_BULLET_PHYSICS

	using namespace DirectX;

	static constexpr float kModelColliderMargin = 0.001f;

	static bool IsFiniteFloat(float v)
	{
		return std::isfinite(v);
	}

	static bool IsFiniteBt(const btVector3& v)
	{
		return IsFiniteFloat((float)v.x()) && IsFiniteFloat((float)v.y()) && IsFiniteFloat((float)v.z());
	}

	static btVector3 ToBtVec3(const XMFLOAT3& v) { return btVector3(v.x, v.y, v.z); }

	static btVector3 TransformPointToBt(const XMFLOAT3& p, const XMMATRIX& m)
	{
		XMVECTOR v = XMLoadFloat3(&p);
		v = XMVector3TransformCoord(v, m);
		XMFLOAT3 out;
		XMStoreFloat3(&out, v);
		return ToBtVec3(out);
	}

	static BuiltMeshShape BuildStaticTriangleMeshShapeInternal(
		const ModelWork& model,
		const Transform& ownerTransform,
		const XMMATRIX& ownerWorldBake,
		bool bakeOwnerWorld,
		bool includeSkinned)
	{
		BuiltMeshShape out{};

		const auto& parts = model.GetMeshParts();
		if (parts.empty())
		{
			return out;
		}

		out.triangleMesh = new btTriangleMesh(true, false);
		// Bullet's duplicate-vertex search is O(N^2) for btTriangleMesh and is catastrophic on
		// large environment meshes. Keep triangle vertices independent and reserve once.
		std::size_t estimatedIndexCount = 0;
		for (const auto& part : parts)
		{
			if (!includeSkinned && part.skinned) continue;
			const auto& idx = part.mesh.GetCpuIndices();
			const auto& vtx = part.mesh.GetCpuVertices();
			estimatedIndexCount += idx.empty() ? (vtx.size() / 3u) * 3u : (idx.size() / 3u) * 3u;
		}
		const int reserveCount = static_cast<int>((std::min)(estimatedIndexCount, static_cast<std::size_t>((std::numeric_limits<int>::max)())));
		out.triangleMesh->preallocateVertices(reserveCount);
		out.triangleMesh->preallocateIndices(reserveCount);

		const auto& worlds = model.GetMeshWorlds();
		uint32_t triCount = 0;

		const size_t partCount = parts.size();
		for (size_t pi = 0; pi < partCount; ++pi)
		{
			const auto& part = parts[pi];
			if (!includeSkinned && part.skinned) continue;

			const auto& vtx = part.mesh.GetCpuVertices();
			const auto& idx = part.mesh.GetCpuIndices();
			if (vtx.size() < 3) continue;

			const XMMATRIX local = (pi < worlds.size()) ? XMLoadFloat4x4(&worlds[pi]) : XMMatrixIdentity();
			// Transform は row-vector 規約で local * ownerWorld。描画と同じ順序で焼き込む。
			const XMMATRIX vertexMatrix = bakeOwnerWorld
				? XMMatrixMultiply(local, ownerWorldBake)
				: local;

			auto addTri = [&](uint32_t i0, uint32_t i1, uint32_t i2)
				{
					if (i0 >= vtx.size() || i1 >= vtx.size() || i2 >= vtx.size()) return;

					const btVector3 p0 = TransformPointToBt(vtx[i0].position, vertexMatrix);
					const btVector3 p1 = TransformPointToBt(vtx[i1].position, vertexMatrix);
					const btVector3 p2 = TransformPointToBt(vtx[i2].position, vertexMatrix);

					if (!IsFiniteBt(p0) || !IsFiniteBt(p1) || !IsFiniteBt(p2)) return;

					const btVector3 e0 = p1 - p0;
					const btVector3 e1 = p2 - p0;
					const btVector3 c = e0.cross(e1);
					if (c.length2() < 1e-12f) return;

					out.triangleMesh->addTriangle(p0, p1, p2, false);
					++triCount;
				};

			if (!idx.empty())
			{
				for (size_t i = 0; i + 2 < idx.size(); i += 3)
					addTri(idx[i + 0], idx[i + 1], idx[i + 2]);
			}
			else
			{
				for (uint32_t i = 0; i + 2 < (uint32_t)vtx.size(); i += 3)
					addTri(i, i + 1, i + 2);
			}
		}

		if (triCount == 0)
		{
			delete out.triangleMesh;
			out.triangleMesh = nullptr;
			return out;
		}

		// Quantized BVHを維持する。巨大地形でもNon-Quantized化せず、FPS/メモリを悪化させない。
		// World bake時はBVH自体を最終ワールド寸法で構築するため、local BVH誤差の巨大Scale増幅も起きない。
		out.shape = new btBvhTriangleMeshShape(out.triangleMesh, true, true);
		out.shape->setMargin(kModelColliderMargin);

		if (bakeOwnerWorld)
		{
			out.shape->setLocalScaling(btVector3(1.0f, 1.0f, 1.0f));
		}
		else
		{
			const float sx = std::fabs(ownerTransform.scale.x);
			const float sy = std::fabs(ownerTransform.scale.y);
			const float sz = std::fabs(ownerTransform.scale.z);
			const btVector3 scl(
				(sx > 1e-6f) ? sx : 1.0f,
				(sy > 1e-6f) ? sy : 1.0f,
				(sz > 1e-6f) ? sz : 1.0f);
			out.shape->setLocalScaling(scl);
		}
		return out;
	}

	BuiltMeshShape BuildStaticTriangleMeshShapeFromModel(
		const ModelWork& model,
		const Transform& ownerTransform,
		bool includeSkinned)
	{
		const XMMATRIX identity = XMMatrixIdentity();
		return BuildStaticTriangleMeshShapeInternal(model, ownerTransform, identity, false, includeSkinned);
	}

	BuiltMeshShape BuildStaticTriangleMeshShapeFromModelData(
		const std::shared_ptr<ModelData>& modelData,
		const Transform& ownerTransform,
		bool includeSkinned)
	{
		if (!modelData)
		{
			return {};
		}
		ModelWork tmp(modelData);
		tmp.Update(0.0f);
		return BuildStaticTriangleMeshShapeFromModel(tmp, ownerTransform, includeSkinned);
	}


	namespace
	{
		constexpr std::uint32_t kStaticColliderDiskMagic = 0x434F4C34u; // "COL4"
		constexpr std::uint32_t kStaticColliderDiskVersion = 1u;

		struct StaticColliderDiskHeader
		{
			std::uint32_t magic = kStaticColliderDiskMagic;
			std::uint32_t version = kStaticColliderDiskVersion;
			std::uint64_t vertexCount = 0;
		};

		std::uint64_t HashBytes64(std::uint64_t h, const void* data, std::size_t size)
		{
			constexpr std::uint64_t kPrime = 1099511628211ull;
			const auto* p = static_cast<const unsigned char*>(data);
			for (std::size_t i = 0; i < size; ++i)
			{
				h ^= static_cast<std::uint64_t>(p[i]);
				h *= kPrime;
			}
			return h;
		}

		std::filesystem::path Utf8FsPath(const std::string& text)
		{
#if defined(__cpp_char8_t)
			std::u8string u8;
			u8.reserve(text.size());
			for (const unsigned char c : text) u8.push_back(static_cast<char8_t>(c));
			return std::filesystem::path(u8);
#else
			return std::filesystem::path(text);
#endif
		}

		void HashFileStamp(std::uint64_t& h, const std::filesystem::path& path)
		{
			std::error_code ec;
			const auto canonical = std::filesystem::weakly_canonical(path, ec);
			const auto& effective = ec ? path : canonical;
			const auto key = effective.generic_u8string();
			h = HashBytes64(h, key.data(), key.size() * sizeof(key[0]));
			ec.clear();
			const auto size = std::filesystem::file_size(effective, ec);
			const std::uint64_t size64 = ec ? 0ull : static_cast<std::uint64_t>(size);
			h = HashBytes64(h, &size64, sizeof(size64));
			ec.clear();
			const auto wt = std::filesystem::last_write_time(effective, ec);
			const auto ticks = ec ? 0ll : static_cast<long long>(wt.time_since_epoch().count());
			h = HashBytes64(h, &ticks, sizeof(ticks));
		}

		std::vector<std::filesystem::path> GetStaticColliderDependencies(const std::filesystem::path& sourcePath)
		{
			std::vector<std::filesystem::path> bins;
			for (const auto& dep : AssetMeta::GetRecordedDependencies(sourcePath))
			{
				std::wstring ext = dep.extension().wstring();
				std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
				if (ext == L".bin") bins.push_back(dep);
			}
			if (bins.empty() && sourcePath.extension() == L".gltf")
			{
				std::error_code ec;
				if (std::filesystem::exists(sourcePath.parent_path(), ec) && !ec)
				{
					for (std::filesystem::directory_iterator it(sourcePath.parent_path(), ec), end; !ec && it != end; it.increment(ec))
					{
						std::error_code itemEc;
						if (!it->is_regular_file(itemEc) || itemEc) continue;
						std::wstring ext = it->path().extension().wstring();
						std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
						if (ext == L".bin") bins.push_back(it->path());
					}
				}
			}
			std::sort(bins.begin(), bins.end());
			if (AssetMeta::GetRecordedDependencies(sourcePath).empty())
				AssetMeta::EnsureMeta(sourcePath, AssetMeta::AssetType::Model, bins);
			return bins;
		}

		std::uint64_t BuildStaticColliderDiskKey(const ModelData& data, bool includeSkinned)
		{
			std::uint64_t h = 1469598103934665603ull;
			const std::string& src = data.GetSourcePath();
			if (src.empty()) return 0;
			h = HashBytes64(h, src.data(), src.size());
			const std::uint8_t skinned = includeSkinned ? 1u : 0u;
			h = HashBytes64(h, &skinned, sizeof(skinned));

			const std::filesystem::path sourcePath = Utf8FsPath(src);
			HashFileStamp(h, sourcePath);
			for (const auto& bin : GetStaticColliderDependencies(sourcePath)) HashFileStamp(h, bin);
			return h;
		}

		std::filesystem::path StaticColliderDiskPath(std::uint64_t key)
		{
			wchar_t name[32]{};
			std::swprintf(name, sizeof(name) / sizeof(name[0]), L"%016llx.tricache", static_cast<unsigned long long>(key));
			return std::filesystem::path(L"AssetCache") / L"StaticColliderCache" / name;
		}

		bool TryLoadStaticColliderTriangles(std::uint64_t key, std::vector<XMFLOAT3>& vertices)
		{
			vertices.clear();
			const auto path = StaticColliderDiskPath(key);
			std::ifstream in(path, std::ios::binary);
			if (!in) return false;

			StaticColliderDiskHeader header{};
			in.read(reinterpret_cast<char*>(&header), sizeof(header));
			if (!in || header.magic != kStaticColliderDiskMagic || header.version != kStaticColliderDiskVersion ||
				header.vertexCount == 0 || (header.vertexCount % 3ull) != 0ull || header.vertexCount > 300000000ull)
			{
				return false;
			}

			vertices.resize(static_cast<std::size_t>(header.vertexCount));
			in.read(reinterpret_cast<char*>(vertices.data()), static_cast<std::streamsize>(vertices.size() * sizeof(XMFLOAT3)));
			if (!in)
			{
				vertices.clear();
				return false;
			}
			return true;
		}

		void StoreStaticColliderTriangles(std::uint64_t key, const std::vector<XMFLOAT3>& vertices)
		{
			if (vertices.empty() || (vertices.size() % 3u) != 0u) return;
			const auto path = StaticColliderDiskPath(key);
			std::error_code ec;
			std::filesystem::create_directories(path.parent_path(), ec);
			if (ec) return;

			auto tmp = path;
			tmp += L".tmp";
			{
				std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
				if (!out) return;
				StaticColliderDiskHeader header{};
				header.vertexCount = static_cast<std::uint64_t>(vertices.size());
				out.write(reinterpret_cast<const char*>(&header), sizeof(header));
				out.write(reinterpret_cast<const char*>(vertices.data()), static_cast<std::streamsize>(vertices.size() * sizeof(XMFLOAT3)));
				if (!out) return;
			}
			std::filesystem::rename(tmp, path, ec);
			if (ec)
			{
				ec.clear();
				std::filesystem::remove(path, ec);
				ec.clear();
				std::filesystem::rename(tmp, path, ec);
			}
			if (ec)
			{
				ec.clear();
				std::filesystem::remove(tmp, ec);
			}
		}

		std::vector<XMFLOAT3> ExtractStaticColliderTriangles(const ModelWork& model, bool includeSkinned)
		{
			std::vector<XMFLOAT3> result;
			const auto& parts = model.GetMeshParts();
			const auto& worlds = model.GetMeshWorlds();

			std::size_t estimate = 0;
			for (const auto& part : parts)
			{
				if (!includeSkinned && part.skinned) continue;
				const auto& idx = part.mesh.GetCpuIndices();
				const auto& vtx = part.mesh.GetCpuVertices();
				estimate += idx.empty() ? (vtx.size() / 3u) * 3u : (idx.size() / 3u) * 3u;
			}
			result.reserve(estimate);

			for (std::size_t pi = 0; pi < parts.size(); ++pi)
			{
				const auto& part = parts[pi];
				if (!includeSkinned && part.skinned) continue;
				const auto& vtx = part.mesh.GetCpuVertices();
				const auto& idx = part.mesh.GetCpuIndices();
				if (vtx.size() < 3) continue;
				const XMMATRIX local = (pi < worlds.size()) ? XMLoadFloat4x4(&worlds[pi]) : XMMatrixIdentity();

				auto appendTri = [&](std::uint32_t i0, std::uint32_t i1, std::uint32_t i2)
				{
					if (i0 >= vtx.size() || i1 >= vtx.size() || i2 >= vtx.size()) return;
					const btVector3 p0 = TransformPointToBt(vtx[i0].position, local);
					const btVector3 p1 = TransformPointToBt(vtx[i1].position, local);
					const btVector3 p2 = TransformPointToBt(vtx[i2].position, local);
					if (!IsFiniteBt(p0) || !IsFiniteBt(p1) || !IsFiniteBt(p2)) return;
					if ((p1 - p0).cross(p2 - p0).length2() < 1e-12f) return;
					result.push_back({ static_cast<float>(p0.x()), static_cast<float>(p0.y()), static_cast<float>(p0.z()) });
					result.push_back({ static_cast<float>(p1.x()), static_cast<float>(p1.y()), static_cast<float>(p1.z()) });
					result.push_back({ static_cast<float>(p2.x()), static_cast<float>(p2.y()), static_cast<float>(p2.z()) });
				};

				if (!idx.empty())
				{
					for (std::size_t i = 0; i + 2 < idx.size(); i += 3) appendTri(idx[i], idx[i + 1], idx[i + 2]);
				}
				else
				{
					for (std::uint32_t i = 0; i + 2 < static_cast<std::uint32_t>(vtx.size()); i += 3) appendTri(i, i + 1, i + 2);
				}
			}
			return result;
		}

		BuiltMeshShape BuildStaticShapeFromTriangleVertices(const std::vector<XMFLOAT3>& vertices)
		{
			BuiltMeshShape out{};
			if (vertices.empty() || (vertices.size() % 3u) != 0u) return out;

			// .tricache は互換性のためtriangle-listのまま保持するが、Bulletへ戻す時は
			// 同一float座標をO(N) hashでまとめ、元の addTriangle(..., true) の
			// O(N^2) duplicate searchを使わない。頂点数/BVH入力も大幅に減る。
			struct Float3Bits
			{
				std::uint32_t x = 0, y = 0, z = 0;
				bool operator==(const Float3Bits& rhs) const noexcept
				{
					return x == rhs.x && y == rhs.y && z == rhs.z;
				}
			};
			struct Float3BitsHash
			{
				std::size_t operator()(const Float3Bits& v) const noexcept
				{
					std::size_t h = static_cast<std::size_t>(v.x) * 0x9E3779B1u;
					h ^= static_cast<std::size_t>(v.y) + 0x9E3779B9u + (h << 6) + (h >> 2);
					h ^= static_cast<std::size_t>(v.z) + 0x85EBCA6Bu + (h << 6) + (h >> 2);
					return h;
				}
			};
			auto makeBits = [](const XMFLOAT3& v)
			{
				Float3Bits key{};
				std::memcpy(&key.x, &v.x, sizeof(key.x));
				std::memcpy(&key.y, &v.y, sizeof(key.y));
				std::memcpy(&key.z, &v.z, sizeof(key.z));
				return key;
			};

			out.triangleMesh = new btTriangleMesh(true, false);
			const int indexReserve = static_cast<int>((std::min)(vertices.size(), static_cast<std::size_t>((std::numeric_limits<int>::max)())));
			out.triangleMesh->preallocateIndices(indexReserve);

			std::unordered_map<Float3Bits, int, Float3BitsHash> uniqueVertices;
			uniqueVertices.reserve((std::min)(vertices.size(), static_cast<std::size_t>(4u * 1024u * 1024u)));
			out.triangleMesh->preallocateVertices(static_cast<int>((std::min)(
				vertices.size(), static_cast<std::size_t>((std::numeric_limits<int>::max)()))));

			auto indexFor = [&](const XMFLOAT3& v) -> int
			{
				const Float3Bits key = makeBits(v);
				const auto found = uniqueVertices.find(key);
				if (found != uniqueVertices.end()) return found->second;
				const int index = out.triangleMesh->findOrAddVertex(ToBtVec3(v), false);
				uniqueVertices.emplace(key, index);
				return index;
			};

			for (std::size_t i = 0; i + 2 < vertices.size(); i += 3)
			{
				const int i0 = indexFor(vertices[i]);
				const int i1 = indexFor(vertices[i + 1]);
				const int i2 = indexFor(vertices[i + 2]);
				if (i0 == i1 || i1 == i2 || i2 == i0) continue;
				out.triangleMesh->addTriangleIndices(i0, i1, i2);
			}
			out.shape = new btBvhTriangleMeshShape(out.triangleMesh, true, true);
			out.shape->setMargin(kModelColliderMargin);
			return out;
		}
		struct CachedStaticModelCollider
		{
			std::shared_ptr<ModelData> modelData;
			btTriangleMesh* triangleMesh = nullptr;
			btBvhTriangleMeshShape* baseShape = nullptr;
		};

		struct StaticModelColliderCache
		{
			std::mutex mutex;
			std::unordered_map<std::uintptr_t, CachedStaticModelCollider> entries;
		};

		StaticModelColliderCache& GetStaticModelColliderCache()
		{
			// AssetsDX12 also intentionally keeps model assets for the process lifetime. Keeping
			// collision BVHs for the same lifetime avoids invalidating btScaledBvhTriangleMeshShape
			// wrappers that may still be owned by PhysicsWorld during shutdown/hot-reload.
			static StaticModelColliderCache* cache = new StaticModelColliderCache();
			return *cache;
		}

		std::uintptr_t MakeStaticColliderCacheKey(const ModelData* data, bool includeSkinned)
		{
			// ModelData allocations are naturally aligned, so the low bit can encode the
			// includeSkinned variant without introducing hash collisions between two pointers.
			const std::uintptr_t pointerBits = reinterpret_cast<std::uintptr_t>(data);
			return (pointerBits & ~static_cast<std::uintptr_t>(1u)) |
				(includeSkinned ? static_cast<std::uintptr_t>(1u) : static_cast<std::uintptr_t>(0u));
		}
	}

	bool IsCachedStaticTriangleMeshShapeReadyFromModelData(
		const std::shared_ptr<ModelData>& modelData,
		bool includeSkinned)
	{
		if (!modelData) return false;
		auto& cache = GetStaticModelColliderCache();
		const std::uintptr_t key = MakeStaticColliderCacheKey(modelData.get(), includeSkinned);
		std::scoped_lock lock(cache.mutex);
		const auto found = cache.entries.find(key);
		return found != cache.entries.end() &&
			found->second.modelData.get() == modelData.get() &&
			found->second.baseShape != nullptr;
	}

	btCollisionShape* TryGetCachedStaticTriangleMeshShapeFromModelData(
		const std::shared_ptr<ModelData>& modelData,
		bool includeSkinned)
	{
		if (!modelData) return nullptr;
		auto& cache = GetStaticModelColliderCache();
		const std::uintptr_t key = MakeStaticColliderCacheKey(modelData.get(), includeSkinned);
		btBvhTriangleMeshShape* baseShape = nullptr;
		{
			std::scoped_lock lock(cache.mutex);
			const auto found = cache.entries.find(key);
			if (found != cache.entries.end() && found->second.modelData.get() == modelData.get())
				baseShape = found->second.baseShape;
		}
		if (!baseShape) return nullptr;
		auto* wrapper = new btScaledBvhTriangleMeshShape(baseShape, btVector3(1.0f, 1.0f, 1.0f));
		wrapper->setMargin(kModelColliderMargin);
		return wrapper;
	}

	btCollisionShape* BuildCachedStaticTriangleMeshShapeFromModelData(
		const std::shared_ptr<ModelData>& modelData,
		bool includeSkinned)
	{
		if (!modelData) return nullptr;

		auto& cache = GetStaticModelColliderCache();
		const std::uintptr_t key = MakeStaticColliderCacheKey(modelData.get(), includeSkinned);
		btBvhTriangleMeshShape* baseShape = nullptr;
		{
			std::scoped_lock lock(cache.mutex);
			const auto found = cache.entries.find(key);
			if (found != cache.entries.end() && found->second.modelData.get() == modelData.get())
			{
				baseShape = found->second.baseShape;
			}
		}

		if (!baseShape)
		{
			const std::uint64_t diskKey = BuildStaticColliderDiskKey(*modelData, includeSkinned);
			std::vector<XMFLOAT3> cachedTriangles;
			const bool diskHit = (diskKey != 0) && TryLoadStaticColliderTriangles(diskKey, cachedTriangles);
			if (!diskHit)
			{
				ModelWork tmp(modelData);
				tmp.Update(0.0f);
				cachedTriangles = ExtractStaticColliderTriangles(tmp, includeSkinned);
				if (diskKey != 0)
				{
					StoreStaticColliderTriangles(diskKey, cachedTriangles);
					const std::filesystem::path sourcePath = Utf8FsPath(modelData->GetSourcePath());
					const auto deps = GetStaticColliderDependencies(sourcePath);
					AssetMeta::CommitExternalCache(sourcePath, AssetMeta::AssetType::Model,
						includeSkinned ? "static-collider-skinned" : "static-collider",
						kStaticColliderDiskVersion, StaticColliderDiskPath(diskKey), deps, {});
				}
			}

			BuiltMeshShape built = BuildStaticShapeFromTriangleVertices(cachedTriangles);
			auto* builtBase = static_cast<btBvhTriangleMeshShape*>(built.shape);
			if (!builtBase || !built.triangleMesh)
			{
				delete built.shape;
				delete built.triangleMesh;
				return nullptr;
			}

			std::scoped_lock lock(cache.mutex);
			auto found = cache.entries.find(key);
			if (found == cache.entries.end() || found->second.modelData.get() != modelData.get())
			{
				CachedStaticModelCollider entry{};
				entry.modelData = modelData;
				entry.triangleMesh = built.triangleMesh;
				entry.baseShape = builtBase;
				cache.entries[key] = std::move(entry);
				baseShape = builtBase;
				built.shape = nullptr;
				built.triangleMesh = nullptr;
			}
			else
			{
				baseShape = found->second.baseShape;
			}

			delete built.shape;
			delete built.triangleMesh;
		}

		if (!baseShape) return nullptr;
		auto* wrapper = new btScaledBvhTriangleMeshShape(baseShape, btVector3(1.0f, 1.0f, 1.0f));
		wrapper->setMargin(kModelColliderMargin);
		return wrapper;
	}

	BuiltMeshShape BuildStaticTriangleMeshShapeFromModelWorldBaked(
		const ModelWork& model,
		const DirectX::XMFLOAT4X4& ownerWorld,
		bool includeSkinned)
	{
		Transform unit{};
		unit.scale = { 1.0f, 1.0f, 1.0f };
		const XMMATRIX world = XMLoadFloat4x4(&ownerWorld);
		return BuildStaticTriangleMeshShapeInternal(model, unit, world, true, includeSkinned);
	}

	BuiltMeshShape BuildStaticTriangleMeshShapeFromModelDataWorldBaked(
		const std::shared_ptr<ModelData>& modelData,
		const DirectX::XMFLOAT4X4& ownerWorld,
		bool includeSkinned)
	{
		if (!modelData)
		{
			return {};
		}
		ModelWork tmp(modelData);
		tmp.Update(0.0f);
		return BuildStaticTriangleMeshShapeFromModelWorldBaked(tmp, ownerWorld, includeSkinned);
	}

	btConvexHullShape* BuildConvexHullShapeFromModel(
		const ModelWork& model,
		const Transform& ownerTransform,
		bool includeSkinned)
	{
		auto* hull = new btConvexHullShape();

		const auto& parts = model.GetMeshParts();
		const auto& worlds = model.GetMeshWorlds();

		uint32_t added = 0;

		const size_t partCount = parts.size();
		for (size_t pi = 0; pi < partCount; ++pi)
		{
			const auto& part = parts[pi];
			if (!includeSkinned && part.skinned) continue;

			const auto& vtx = part.mesh.GetCpuVertices();
			if (vtx.empty()) continue;

			const XMMATRIX local = (pi < worlds.size()) ? XMLoadFloat4x4(&worlds[pi]) : XMMatrixIdentity();

			for (size_t i = 0; i < vtx.size(); ++i)
			{
				const btVector3 p = TransformPointToBt(vtx[i].position, local);
				if (!IsFiniteBt(p)) continue;
				hull->addPoint(p, false);
				++added;
			}
		}

		if (added < 4)
		{
			delete hull;
			return nullptr;
		}

		hull->setMargin(kModelColliderMargin);
		hull->recalcLocalAabb();
		const float sx = std::fabs(ownerTransform.scale.x);
		const float sy = std::fabs(ownerTransform.scale.y);
		const float sz = std::fabs(ownerTransform.scale.z);
		const btVector3 scl(
			(sx > 1e-6f) ? sx : 1.0f,
			(sy > 1e-6f) ? sy : 1.0f,
			(sz > 1e-6f) ? sz : 1.0f);
		hull->setLocalScaling(scl);
		hull->recalcLocalAabb();
		return hull;
	}

	btConvexHullShape* BuildConvexHullShapeFromModelData(
		const std::shared_ptr<ModelData>& modelData,
		const Transform& ownerTransform,
		bool includeSkinned)
	{
		if (!modelData)
		{
			return nullptr;
		}
		ModelWork tmp(modelData);
		tmp.Update(0.0f);
		return BuildConvexHullShapeFromModel(tmp, ownerTransform, includeSkinned);
	}



	// ================= アニメーションに追従する当たり判定 =================

	// 凸包の頂点をそのまま全部入れると、1ボーンで数千点になって当たり判定が重くなる。
	// btShapeHull は42方向の支持点で近似するので、頂点数が上限付きに収まる。
	static btConvexHullShape* MakeReducedHullFromPoints(const std::vector<btVector3>& points)
	{
		if (points.size() < 4) return nullptr;

		btConvexHullShape raw(&points[0].x(), static_cast<int>(points.size()), sizeof(btVector3));
		raw.setMargin(0.0f);

		btShapeHull reducer(&raw);
		if (reducer.buildHull(0.0f) && reducer.numVertices() >= 4)
		{
			auto* hull = new btConvexHullShape(
				reinterpret_cast<const btScalar*>(reducer.getVertexPointer()),
				reducer.numVertices(),
				sizeof(btVector3));
			hull->setMargin(kModelColliderMargin);
			hull->recalcLocalAabb();
			return hull;
		}

		// 近似に失敗した時だけ、元の点をそのまま使う。判定が消えるよりは重い方がまし。
		auto* hull = new btConvexHullShape(&points[0].x(), static_cast<int>(points.size()), sizeof(btVector3));
		hull->setMargin(kModelColliderMargin);
		hull->recalcLocalAabb();
		return hull;
	}

	bool ModelCanFollowAnimationCollider(const ModelWork& model)
	{
		const auto& data = model.GetData();
		if (!data) return false;
		// スキンがあれば必ず追従できる。
		if (data->HasSkinnedMesh()) return true;
		// スキンが無くても、ノードが動くアニメーションならMeshPart単位で追える。
		return !data->GetAnimations().empty() && model.GetMeshParts().size() > 1;
	}

	BuiltAnimatedShape BuildAnimatedCompoundShapeFromModel(
		const ModelWork& model,
		int maxParts,
		float minBoneWeight)
	{
		BuiltAnimatedShape out{};

		const auto& parts = model.GetMeshParts();
		if (parts.empty()) return out;

		const auto& skinMatrices = model.GetSkinMatrices();
		maxParts = std::clamp(maxParts, 1, 256);
		minBoneWeight = std::clamp(minBoneWeight, 0.0f, 0.95f);

		// (MeshPart, ボーン) ごとに頂点を集める。
		struct Bucket
		{
			int meshPartIndex = -1;
			int jointIndex = -1;
			std::vector<btVector3> points;
		};
		std::vector<Bucket> buckets;
		std::unordered_map<std::uint64_t, std::size_t> bucketIndex;

		// まとめる単位はノード。体 / 服 / 髪のように MeshPart が分かれていても、
		// 同じノードにぶら下がっていれば meshWorld は同じ行列になる。
		// MeshPart 単位で分けると、同じボーンの凸包が MeshPart の数だけできて
		// パーツ上限をすぐ使い切ってしまう。
		auto bucketFor = [&](int nodeIndex, int meshPartIndex, int jointIndex) -> Bucket&
			{
				const std::uint64_t key =
					(static_cast<std::uint64_t>(static_cast<std::uint32_t>(nodeIndex + 1)) << 32) |
					static_cast<std::uint32_t>(jointIndex + 1);
				const auto found = bucketIndex.find(key);
				if (found != bucketIndex.end()) return buckets[found->second];
				bucketIndex.emplace(key, buckets.size());
				// 姿勢は meshWorlds[meshPartIndex] から引くので、代表の MeshPart を1つ覚える。
				buckets.push_back(Bucket{ meshPartIndex, jointIndex, {} });
				return buckets.back();
			};

		const std::size_t partCount = parts.size();
		for (std::size_t pi = 0; pi < partCount; ++pi)
		{
			const auto& part = parts[pi];
			const auto& vtx = part.mesh.GetCpuVertices();
			if (vtx.size() < 4) continue;

			const bool skinned = part.skinned && !skinMatrices.empty();
			const int nodeIndex = part.nodeIndex;

			for (const auto& v : vtx)
			{
				if (!IsFiniteFloat(v.position.x) || !IsFiniteFloat(v.position.y) || !IsFiniteFloat(v.position.z))
					continue;

				const btVector3 p = ToBtVec3(v.position);

				if (!skinned)
				{
					bucketFor(nodeIndex, static_cast<int>(pi), -1).points.push_back(p);
					continue;
				}

				const std::uint32_t idx[4] = { v.boneIndex.x, v.boneIndex.y, v.boneIndex.z, v.boneIndex.w };
				const float w[4] = { v.boneWeight.x, v.boneWeight.y, v.boneWeight.z, v.boneWeight.w };

				// しきい値を超えたボーンすべてへ入れる。関節の所で凸包同士が重なり、
				// 肘や膝に判定の隙間ができない。
				int added = 0;
				int bestSlot = 0;
				for (int k = 0; k < 4; ++k)
				{
					if (w[k] > w[bestSlot]) bestSlot = k;
					if (w[k] < minBoneWeight) continue;
					if (idx[k] >= skinMatrices.size()) continue;
					bucketFor(nodeIndex, static_cast<int>(pi), static_cast<int>(idx[k])).points.push_back(p);
					++added;
				}
				// どのボーンもしきい値に届かない頂点は、一番強いボーンへ入れて取りこぼさない。
				if (added == 0 && idx[bestSlot] < skinMatrices.size() && w[bestSlot] > 0.0f)
				{
					bucketFor(nodeIndex, static_cast<int>(pi), static_cast<int>(idx[bestSlot])).points.push_back(p);
				}
			}
		}

		if (buckets.empty()) return out;

		// 上限を超える時は、頂点が多い（＝体積が大きい）ものから残す。
		if (static_cast<int>(buckets.size()) > maxParts)
		{
			std::sort(buckets.begin(), buckets.end(),
				[](const Bucket& a, const Bucket& b) { return a.points.size() > b.points.size(); });
			out.droppedPartCount = static_cast<int>(buckets.size()) - maxParts;
			buckets.resize(static_cast<std::size_t>(maxParts));
		}

		auto* compound = new btCompoundShape(true, static_cast<int>(buckets.size()));
		const btTransform identity = btTransform::getIdentity();

		for (const auto& bucket : buckets)
		{
			btConvexHullShape* hull = MakeReducedHullFromPoints(bucket.points);
			if (!hull) continue;

			compound->addChildShape(identity, hull);

			AnimatedColliderPart entry{};
			entry.meshPartIndex = bucket.meshPartIndex;
			entry.jointIndex = bucket.jointIndex;
			entry.childIndex = compound->getNumChildShapes() - 1;
			out.parts.push_back(entry);
		}

		if (out.parts.empty())
		{
			delete compound;
			return out;
		}

		compound->setMargin(kModelColliderMargin);
		UpdateAnimatedCompoundShape(compound, out.parts, model);
		out.shape = compound;
		return out;
	}

	bool UpdateAnimatedCompoundShape(
		btCompoundShape* shape,
		const std::vector<AnimatedColliderPart>& parts,
		const ModelWork& model)
	{
		if (!shape || parts.empty()) return false;

		const auto& worlds = model.GetMeshWorlds();
		const auto& skinMatrices = model.GetSkinMatrices();
		// Entity の Scale は PhysicsWorld が compound の localScaling へ入れる。
		// 子の姿勢を作り直す側でも同じ倍率を掛けないと、Scale が抜け落ちる。
		const btVector3 compoundScale = shape->getLocalScaling();
		const int childCount = shape->getNumChildShapes();

		bool updatedAny = false;

		for (const auto& part : parts)
		{
			if (part.childIndex < 0 || part.childIndex >= childCount) continue;

			XMMATRIX m = XMMatrixIdentity();
			if (part.jointIndex >= 0 && static_cast<std::size_t>(part.jointIndex) < skinMatrices.size())
			{
				m = XMLoadFloat4x4(&skinMatrices[static_cast<std::size_t>(part.jointIndex)]);
			}
			if (part.meshPartIndex >= 0 && static_cast<std::size_t>(part.meshPartIndex) < worlds.size())
			{
				m = XMMatrixMultiply(m, XMLoadFloat4x4(&worlds[static_cast<std::size_t>(part.meshPartIndex)]));
			}

			const AnimatedChildPose pose = MakeAnimatedChildPose(m, compoundScale);
			if (!pose.valid) continue;

			if (btCollisionShape* child = shape->getChildShape(part.childIndex))
			{
				// 同じ値で setLocalScaling を呼ぶと凸包の AABB を毎フレーム作り直してしまう。
				const btVector3 current = child->getLocalScaling();
				if ((current - pose.childScale).length2() > 1.0e-10f)
				{
					child->setLocalScaling(pose.childScale);
				}
			}

			// AABB の作り直しは最後に1回だけ行う。子ごとに呼ぶと本数分の再計算になる。
			shape->updateChildTransform(part.childIndex, pose.childTransform, false);
			updatedAny = true;
		}

		if (updatedAny)
		{
			shape->recalculateLocalAabb();
		}
		return updatedAny;
	}

	BuiltMeshShape BuildDynamicTriangleMeshShapeFromModelGImpact(
		const ModelWork& model,
		const Transform& ownerTransform,
		bool includeSkinned)
	{
		BuiltMeshShape out{};
		out.triangleMesh = new btTriangleMesh(true, false);

		const auto& parts = model.GetMeshParts();
		const auto& worlds = model.GetMeshWorlds();
		if (parts.empty())
		{
			// モデル形状を作れない時に箱へ戻すと、エディタ上で「メッシュ/凸包を選んだのに箱判定」に見える。
			// 呼び出し側で生成待ち/失敗として扱えるよう、nullptr のまま返す。
			delete out.triangleMesh;
			out.triangleMesh = nullptr;
			return out;
		}

		uint32_t triCount = 0;
		const size_t partCount = parts.size();
		for (size_t pi = 0; pi < partCount; ++pi)
		{
			const auto& part = parts[pi];
			if (!includeSkinned && part.skinned) continue;

			const auto& vtx = part.mesh.GetCpuVertices();
			const auto& idx = part.mesh.GetCpuIndices();
			if (vtx.size() < 3) continue;

			const DirectX::XMMATRIX local = (pi < worlds.size()) ? DirectX::XMLoadFloat4x4(&worlds[pi]) : DirectX::XMMatrixIdentity();

			auto addTri = [&](uint32_t i0, uint32_t i1, uint32_t i2)
				{
					if (i0 >= vtx.size() || i1 >= vtx.size() || i2 >= vtx.size()) return;

					const btVector3 p0 = TransformPointToBt(vtx[i0].position, local);
					const btVector3 p1 = TransformPointToBt(vtx[i1].position, local);
					const btVector3 p2 = TransformPointToBt(vtx[i2].position, local);

					if (!IsFiniteBt(p0) || !IsFiniteBt(p1) || !IsFiniteBt(p2)) return;

					const btVector3 e0 = p1 - p0;
					const btVector3 e1 = p2 - p0;
					const btVector3 cc = e0.cross(e1);
					if (cc.length2() < 1e-12f) return;

					out.triangleMesh->addTriangle(p0, p1, p2, false);
					++triCount;
				};

			if (!idx.empty())
			{
				const size_t triN = idx.size() / 3;
				for (size_t ti = 0; ti < triN; ++ti)
				{
					const uint32_t i0 = idx[ti * 3 + 0];
					const uint32_t i1 = idx[ti * 3 + 1];
					const uint32_t i2 = idx[ti * 3 + 2];
					addTri(i0, i1, i2);
				}
			}
			else
			{
				const size_t triN = vtx.size() / 3;
				for (size_t ti = 0; ti < triN; ++ti)
				{
					const uint32_t i0 = static_cast<uint32_t>(ti * 3 + 0);
					const uint32_t i1 = static_cast<uint32_t>(ti * 3 + 1);
					const uint32_t i2 = static_cast<uint32_t>(ti * 3 + 2);
					addTri(i0, i1, i2);
				}
			}
		}

		if (triCount == 0)
		{
			delete out.triangleMesh;
			out.triangleMesh = nullptr;
			return out;
		}

		auto* gi = new btGImpactMeshShape(out.triangleMesh);
		gi->setMargin(kModelColliderMargin);
		gi->updateBound();

		const float sx = std::fabs(ownerTransform.scale.x);
		const float sy = std::fabs(ownerTransform.scale.y);
		const float sz = std::fabs(ownerTransform.scale.z);
		const btVector3 scl(
			(sx > 1e-6f) ? sx : 1.0f,
			(sy > 1e-6f) ? sy : 1.0f,
			(sz > 1e-6f) ? sz : 1.0f);
		gi->setLocalScaling(scl);
		gi->updateBound();

		out.shape = gi;
		return out;
	}

	BuiltMeshShape BuildDynamicTriangleMeshShapeFromModelDataGImpact(
		const std::shared_ptr<ModelData>& modelData,
		const Transform& ownerTransform,
		bool includeSkinned)
	{
		if (!modelData)
		{
			return {};
		}
		ModelWork tmp(modelData);
		tmp.Update(0.0f);
		return BuildDynamicTriangleMeshShapeFromModelGImpact(tmp, ownerTransform, includeSkinned);
	}


#endif
}
