#pragma once

#include "Framework/ECS/ECSWorld.h"

#include <DirectXMath.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cmath>
#include <random>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <imgui.h>

namespace ECS
{
	// Entityを大量生成せず、1コンポーネント内の配置配列だけで大量描画するための配置データ。
	// Grid / RandomArea / Circle はパラメータからキャッシュを作り、個別編集・削除だけ疎な差分で保存する。
	struct ModelBatchPlacement
	{
		enum class Mode : int
		{
			Grid = 0,
			Manual = 1,
			RandomArea = 2,
			Circle = 3,
			Path = 4,
		};

		struct Instance
		{
			DirectX::XMFLOAT3 position{ 0.0f, 0.0f, 0.0f };
			DirectX::XMFLOAT3 rotationDeg{ 0.0f, 0.0f, 0.0f };
			DirectX::XMFLOAT3 scale{ 1.0f, 1.0f, 1.0f };
		};

		struct Chunk
		{
			uint32_t start = 0;
			uint32_t count = 0;
			DirectX::XMFLOAT3 center{ 0.0f, 0.0f, 0.0f };
			float radius = 0.0f;
		};

		struct GeneratedInstanceOverride
		{
			uint32_t sourceIndex = 0;
			Instance instance{};
		};

		Mode  mode = Mode::Grid;

		// Grid
		int   countX = 50;
		int   countZ = 50;
		float spacingX = 2.0f;
		float spacingZ = 2.0f;
		float offsetY = 0.0f;
		bool  centerPlacement = true;
		float gridScatter = 0.0f;          // 0=完全な格子、1=セル半分まで散らす
		float gridHeightJitter = 0.0f;
		float gridScaleJitter = 0.0f;     // 0.2なら 0.8～1.2倍
		float gridYawJitterDeg = 0.0f;
		uint32_t gridSeed = 1u;

		// RandomArea
		int   randomCount = 1000;
		bool  randomUseDensity = false;
		float randomDensity = 0.15f;      // 1平方単位あたりの数
		float randomSizeX = 80.0f;
		float randomSizeZ = 80.0f;
		bool  randomizeScale = false;       // OFFなら全Instanceは等倍。Global Instance Scaleだけを使う。
		float randomMinScale = 0.85f;
		float randomMaxScale = 1.2f;
		bool  randomizeRotation = false;    // OFFなら回転0。ONの時だけYaw範囲を使う。
		float randomYawMinDeg = 0.0f;
		float randomYawMaxDeg = 360.0f;
		uint32_t randomSeed = 1u;

		// Circle / Ring
		int   circleCount = 1000;
		bool  circleUseDensity = false;
		float circleDensity = 0.20f;      // 1平方単位あたりの数
		float circleRadius = 40.0f;
		float circleInnerRadius = 0.0f;   // 0なら円、0より大きいとドーナッツ状
		bool  circleRandomFill = false;   // OFFは黄金角で自然に散る、ONは完全ランダム
		float circleScatter = 0.35f;      // OFF時の乱れ量。0=規則寄り、1=かなり散らす
		float circleHeightJitter = 0.0f;
		float circleMinScale = 0.85f;
		float circleMaxScale = 1.20f;
		float circleYawMinDeg = 0.0f;
		float circleYawMaxDeg = 360.0f;
		uint32_t circleSeed = 1u;

		// Path / Fence / Wall
		// 制御点を結ぶ折れ線に沿って、モデルを接線方向へ自動回転して配置する。
		// ClosedをONにすると最後の点から最初の点も結び、囲いを作れる。
		std::vector<DirectX::XMFLOAT3> pathPoints{
			DirectX::XMFLOAT3(-10.0f, 0.0f, -10.0f),
			DirectX::XMFLOAT3( 10.0f, 0.0f, -10.0f),
			DirectX::XMFLOAT3( 10.0f, 0.0f,  10.0f),
			DirectX::XMFLOAT3(-10.0f, 0.0f,  10.0f)
		};
		bool  pathClosed = true;
		float pathSpacing = 3.0f;          // モデル1個の実長に近い値。少し小さくすると継ぎ目を重ねられる。
		float pathYawOffsetDeg = 90.0f;    // モデルの長手軸補正。長手が+Xなら90、+Zなら0が目安。
		DirectX::XMFLOAT3 pathInstanceScale{ 1.0f, 1.0f, 1.0f };
		bool  pathFitToSegment = false;    // 各区間で端までぴったり収めるため長手方向Scaleを微調整。
		bool  pathLongAxisIsX = true;
		float pathOverlap = 0.05f;         // Fit時の継ぎ目重なり率。

		// Common
		float instanceScale = 1.0f;
		bool  drawInEditor = true;
		int   chunkSize = 128;
		bool  enableChunkCulling = true;
		bool  enableDistanceCulling = true;
		float maxDrawDistance = 0.0f;       // 0=モデルサイズから自動決定。正数ならInstance単位の最大描画距離。
		bool  autoChunkSizeForLargeBatch = true;
		int   largeBatchMinChunkSize = 256;

		// Runtime / editor performance guard.
		// 全体の描画数は基本的に減らさず、重いパスと1回のDraw提出だけ安全側へ寄せる。
		// Max Instances / Frame は0が無制限。大量描画を見せたい場合は0のまま使う。
		bool  runtimeFreezeGuard = true;
		int   runtimeMaxInstancesPerFrame = 0;
		int   runtimeMaxInstancesPerDraw = 512;

		// 大量描画ECS共通の重さ対策。
		// 影/Velocityを大量インスタンスだけ自動で抜くと、見た目の本描画を残しつつ急激な処理落ちを避けやすい。
		int   heavyBatchThreshold = 800;
		bool  skipShadowPassWhenHeavy = true;
		bool  skipVelocityPassWhenHeavy = true;
		bool  editorPreviewLimitEnabled = true;
		int   editorMaxInstancesPerFrame = 4096;

		// Manual placement. Manual modeでは全instanceを保存する。
		std::vector<Instance> manualInstances;

		// Grid / RandomArea / Circle の個別編集差分。
		// 生成modeそのものをManualへ変換せず、触ったinstanceだけ保存する。
		std::vector<GeneratedInstanceOverride> generatedInstanceOverrides;
		std::vector<uint32_t> deletedGeneratedInstanceIndices;

		// Runtime/editor cache. 保存しない。
		bool m_batchDirty = true;
		int  m_editorSelected = -1;
		std::vector<DirectX::XMFLOAT4X4> m_localWorlds;
		std::vector<Instance> m_cachedInstances; // Grid/Randomの生成結果と個別override適用後の値。
		std::vector<uint32_t> m_cachedSourceIndices;
		std::vector<Chunk> m_chunks;
		float m_cachedMaxInstanceScale = 1.0f;
		uint64_t m_runtimeRevision = 1u;

		static float DegToRad(float v)
		{
			if (!std::isfinite(v)) v = 0.0f;
			v = std::fmod(v, 360.0f);
			return v * 3.14159265358979323846f / 180.0f;
		}

		static float SafeFloat(float v, float fallback, float minValue, float maxValue)
		{
			if (!std::isfinite(v)) v = fallback;
			return std::clamp(v, minValue, maxValue);
		}

		static DirectX::XMFLOAT3 SafeFloat3(const DirectX::XMFLOAT3& v, const DirectX::XMFLOAT3& fallback, float minValue, float maxValue)
		{
			return DirectX::XMFLOAT3(
				SafeFloat(v.x, fallback.x, minValue, maxValue),
				SafeFloat(v.y, fallback.y, minValue, maxValue),
				SafeFloat(v.z, fallback.z, minValue, maxValue));
		}

		static float UnitRandom(std::mt19937& rng)
		{
			return std::uniform_real_distribution<float>(0.0f, 1.0f)(rng);
		}

		static float RangeRandom(std::mt19937& rng, float minValue, float maxValue)
		{
			const float lo = std::min(minValue, maxValue);
			const float hi = std::max(minValue, maxValue);
			return std::uniform_real_distribution<float>(lo, hi)(rng);
		}

		static float SafeUniformScale(float scale)
		{
			if (!std::isfinite(scale)) scale = 1.0f;
			return std::clamp(scale, 0.0001f, 10000.0f);
		}

		static uint32_t AdvanceEditorSeed(uint32_t seed)
		{
			// ImGui側ではsigned intで編集しているため、正のint範囲内で循環させる。
			return (seed >= 2147483646u) ? 1u : (seed + 1u);
		}

		static uint32_t CountFromDensity(float area, float density)
		{
			area = SafeFloat(area, 0.0f, 0.0f, 1000000000.0f);
			density = SafeFloat(density, 0.0f, 0.0f, 100000.0f);
			const double count = static_cast<double>(area) * static_cast<double>(density);
			if (count <= 0.0) return 0u;
			if (count >= 200000.0) return 200000u;
			return static_cast<uint32_t>(std::max(1.0, std::round(count)));
		}

		uint32_t ResolveRandomAreaCount() const
		{
			if (!randomUseDensity)
			{
				return static_cast<uint32_t>(std::clamp(randomCount, 0, 200000));
			}
			const float sx = SafeFloat(randomSizeX, 0.0f, 0.0f, 1000000.0f);
			const float sz = SafeFloat(randomSizeZ, 0.0f, 0.0f, 1000000.0f);
			return CountFromDensity(sx * sz, randomDensity);
		}

		uint32_t ResolveCircleCount() const
		{
			if (!circleUseDensity)
			{
				return static_cast<uint32_t>(std::clamp(circleCount, 0, 200000));
			}

			const float outer = SafeFloat(circleRadius, 0.0f, 0.0f, 1000000.0f);
			const float inner = std::clamp(SafeFloat(circleInnerRadius, 0.0f, 0.0f, 1000000.0f), 0.0f, outer);
			const float area = 3.14159265358979323846f * std::max(0.0f, outer * outer - inner * inner);
			return CountFromDensity(area, circleDensity);
		}

		static Instance SanitizeInstance(const Instance& src)
		{
			Instance out = src;
			out.position = SafeFloat3(out.position, DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f), -1000000.0f, 1000000.0f);
			out.rotationDeg = SafeFloat3(out.rotationDeg, DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f), -360000.0f, 360000.0f);
			out.scale = SafeFloat3(out.scale, DirectX::XMFLOAT3(1.0f, 1.0f, 1.0f), -10000.0f, 10000.0f);
			auto fixScale = [](float v) -> float
			{
				if (!std::isfinite(v)) return 1.0f;
				if (std::fabs(v) < 0.0001f) return (v < 0.0f) ? -0.0001f : 0.0001f;
				return std::clamp(v, -10000.0f, 10000.0f);
			};
			out.scale.x = fixScale(out.scale.x);
			out.scale.y = fixScale(out.scale.y);
			out.scale.z = fixScale(out.scale.z);
			return out;
		}

		static bool IsFiniteMatrix(const DirectX::XMFLOAT4X4& m)
		{
			const float* v = &m._11;
			for (int i = 0; i < 16; ++i)
			{
				if (!std::isfinite(v[i])) return false;
			}
			return true;
		}

		static float MaxAbsScaleComponent(const Instance& inst, float globalScale)
		{
			const float gs = std::max(0.0001f, std::fabs(globalScale));
			const float sx = std::max(0.0001f, std::fabs(inst.scale.x) * gs);
			const float sy = std::max(0.0001f, std::fabs(inst.scale.y) * gs);
			const float sz = std::max(0.0001f, std::fabs(inst.scale.z) * gs);
			return std::max(sx, std::max(sy, sz));
		}

		static DirectX::XMMATRIX MakeLocalMatrix(const Instance& inst, float globalScale)
		{
			using namespace DirectX;
			const Instance safe = SanitizeInstance(inst);
			const float gs = SafeFloat(globalScale, 1.0f, 0.0001f, 10000.0f);
			const XMMATRIX s = XMMatrixScaling(
				std::max(0.0001f, safe.scale.x * gs),
				std::max(0.0001f, safe.scale.y * gs),
				std::max(0.0001f, safe.scale.z * gs));
			const XMMATRIX r = XMMatrixRotationRollPitchYaw(
				DegToRad(safe.rotationDeg.x),
				DegToRad(safe.rotationDeg.y),
				DegToRad(safe.rotationDeg.z));
			const XMMATRIX t = XMMatrixTranslation(safe.position.x, safe.position.y, safe.position.z);
			return s * r * t;
		}

		void MarkBatchDirty()
		{
			m_batchDirty = true;
			++m_runtimeRevision;
			if (m_runtimeRevision == 0u) m_runtimeRevision = 1u;
		}

		uint64_t GetRuntimeRevision() const
		{
			return m_runtimeRevision;
		}

		float GetCachedMaxInstanceScale() const
		{
			return std::max(0.0001f, m_cachedMaxInstanceScale);
		}

		uint32_t ResolveEffectiveChunkSize(uint32_t total) const
		{
			uint32_t safeChunk = static_cast<uint32_t>(std::clamp(chunkSize, 16, 8192));

			// 旧版は大量配置時にチャンクを2048以上へ広げていた。
			// これはDrawCallは減るが、視界端に1本入っただけで2048本ぶんを描画しやすく、
			// GameScene実行中に特定の向きでGPUが詰まる原因になる。
			// 大量配置では「総数は減らさず、視界判定の粒度だけ細かくする」方が安全。
			if (total >= 1024u)
			{
				safeChunk = std::min<uint32_t>(safeChunk, 512u);
			}

			if (autoChunkSizeForLargeBatch && total >= 2048u)
			{
				uint32_t requested = static_cast<uint32_t>(std::clamp(largeBatchMinChunkSize, 64, 8192));
				// 以前の保存データに残った2048/4096等は、実行時フリーズ対策として安全値に丸める。
				if (requested >= 1024u) requested = 256u;
				safeChunk = std::min<uint32_t>(safeChunk, requested);
			}

			return std::max<uint32_t>(safeChunk, 16u);
		}

		const std::vector<Instance>& GetCachedInstances() const
		{
			return m_cachedInstances;
		}

		void AddInstance(const DirectX::XMFLOAT3& position,
			const DirectX::XMFLOAT3& rotationDeg = DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f),
			const DirectX::XMFLOAT3& scale = DirectX::XMFLOAT3(1.0f, 1.0f, 1.0f))
		{
			mode = Mode::Manual;
			manualInstances.push_back(Instance{ position, rotationDeg, scale });
			m_editorSelected = static_cast<int>(manualInstances.size()) - 1;
			MarkBatchDirty();
		}

		bool SetInstance(uint32_t index, const Instance& inst)
		{
			if (index >= manualInstances.size()) return false;
			manualInstances[index] = inst;
			MarkBatchDirty();
			return true;
		}

		bool RemoveInstance(uint32_t index)
		{
			if (index >= manualInstances.size()) return false;
			manualInstances.erase(manualInstances.begin() + static_cast<std::ptrdiff_t>(index));
			if (m_editorSelected >= static_cast<int>(manualInstances.size()))
				m_editorSelected = static_cast<int>(manualInstances.size()) - 1;
			MarkBatchDirty();
			return true;
		}

		void ClearManualInstances()
		{
			manualInstances.clear();
			m_editorSelected = -1;
			MarkBatchDirty();
		}

		uint32_t ResolvePathCount() const
		{
			if (pathPoints.size() < 2) return 0u;
			const float spacing = std::max(0.01f, std::fabs(pathSpacing));
			const size_t segmentCount = pathClosed ? pathPoints.size() : (pathPoints.size() - 1u);
			uint64_t total = 0u;
			for (size_t i = 0; i < segmentCount; ++i)
			{
				const auto& a = pathPoints[i];
				const auto& b = pathPoints[(i + 1u) % pathPoints.size()];
				const float dx = b.x - a.x;
				const float dy = b.y - a.y;
				const float dz = b.z - a.z;
				const float length = std::sqrt(dx * dx + dy * dy + dz * dz);
				if (length <= 0.0001f) continue;
				total += static_cast<uint64_t>(std::max(1.0f, std::round(length / spacing)));
				if (total >= 200000u) return 200000u;
			}
			return static_cast<uint32_t>(total);
		}

		uint32_t GetInstanceCount() const
		{
			if (mode == Mode::Manual)
			{
				return static_cast<uint32_t>(std::min<size_t>(manualInstances.size(), 200000u));
			}
			if (mode == Mode::RandomArea)
			{
				return ResolveRandomAreaCount();
			}
			if (mode == Mode::Circle)
			{
				return ResolveCircleCount();
			}
			if (mode == Mode::Path)
			{
				return ResolvePathCount();
			}

			const int sx = std::clamp(countX, 0, 100000);
			const int sz = std::clamp(countZ, 0, 100000);
			const uint64_t count = static_cast<uint64_t>(sx) * static_cast<uint64_t>(sz);
			return count > 200000ull ? 200000u : static_cast<uint32_t>(count);
		}

		DirectX::XMFLOAT3 GetLocalBatchCenter() const
		{
			if (mode == Mode::Manual)
			{
				if (manualInstances.empty()) return DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f);
				DirectX::XMFLOAT3 c{};
				const size_t n = std::min<size_t>(manualInstances.size(), 200000u);
				for (size_t i = 0; i < n; ++i)
				{
					c.x += manualInstances[i].position.x;
					c.y += manualInstances[i].position.y;
					c.z += manualInstances[i].position.z;
				}
				const float inv = 1.0f / static_cast<float>(std::max<size_t>(1u, n));
				c.x *= inv; c.y *= inv; c.z *= inv;
				return c;
			}
			if (mode == Mode::RandomArea || mode == Mode::Circle)
			{
				return DirectX::XMFLOAT3(0.0f, offsetY, 0.0f);
			}
			if (mode == Mode::Path)
			{
				if (pathPoints.empty()) return DirectX::XMFLOAT3(0.0f, offsetY, 0.0f);
				DirectX::XMFLOAT3 c{};
				for (const auto& p : pathPoints) { c.x += p.x; c.y += p.y; c.z += p.z; }
				const float inv = 1.0f / static_cast<float>(pathPoints.size());
				c.x *= inv; c.y = c.y * inv + offsetY; c.z *= inv;
				return c;
			}

			const int sx = std::max(0, countX);
			const int sz = std::max(0, countZ);
			if (sx <= 0 || sz <= 0) return DirectX::XMFLOAT3(0.0f, offsetY, 0.0f);
			if (centerPlacement) return DirectX::XMFLOAT3(0.0f, offsetY, 0.0f);
			return DirectX::XMFLOAT3(
				0.5f * static_cast<float>(sx - 1) * spacingX,
				offsetY,
				0.5f * static_cast<float>(sz - 1) * spacingZ);
		}

		void PushCachedInstance(const Instance& inst, uint32_t sourceIndex)
		{
			const Instance safe = SanitizeInstance(inst);
			DirectX::XMFLOAT4X4 stored{};
			DirectX::XMStoreFloat4x4(&stored, MakeLocalMatrix(safe, instanceScale));
			if (!IsFiniteMatrix(stored)) return;
			m_localWorlds.push_back(stored);
			m_cachedInstances.push_back(safe);
			m_cachedSourceIndices.push_back(sourceIndex);
			m_cachedMaxInstanceScale = std::max(m_cachedMaxInstanceScale, MaxAbsScaleComponent(safe, instanceScale));
		}


		static uint32_t SpreadMortonBits16(uint32_t value)
		{
			value &= 0x0000ffffu;
			value = (value | (value << 8u)) & 0x00ff00ffu;
			value = (value | (value << 4u)) & 0x0f0f0f0fu;
			value = (value | (value << 2u)) & 0x33333333u;
			value = (value | (value << 1u)) & 0x55555555u;
			return value;
		}

		void SortCachedInstancesForChunkCulling()
		{
			const size_t total = m_localWorlds.size();
			if (!enableChunkCulling) return;

			// 以前は512未満を空間ソートしなかったため、GameSceneの300～400Instance級Batchでは
			// RandomAreaの生成順がそのままChunkへ入り、1Chunkのsphereが配置範囲全体まで広がりやすかった。
			// Chunk cullingを使うなら、少なくとも2Chunk以上になる規模からMorton順へ並べる。
			const size_t effectiveChunk = static_cast<size_t>(ResolveEffectiveChunkSize(
				static_cast<uint32_t>((std::min)(total, static_cast<size_t>((std::numeric_limits<uint32_t>::max)())))));
			const size_t sortThreshold = (std::max)(static_cast<size_t>(64u), effectiveChunk * 2u);
			if (total < sortThreshold) return;
			if (m_cachedInstances.size() != total || m_cachedSourceIndices.size() != total) return;

			float minX = m_localWorlds[0]._41;
			float maxX = minX;
			float minZ = m_localWorlds[0]._43;
			float maxZ = minZ;
			for (size_t i = 1; i < total; ++i)
			{
				const auto& m = m_localWorlds[i];
				minX = std::min(minX, m._41);
				maxX = std::max(maxX, m._41);
				minZ = std::min(minZ, m._43);
				maxZ = std::max(maxZ, m._43);
			}

			const float extentX = maxX - minX;
			const float extentZ = maxZ - minZ;
			if (!std::isfinite(extentX) || !std::isfinite(extentZ)) return;
			if (extentX < 1.0e-5f && extentZ < 1.0e-5f) return;

			struct SpatialIndex
			{
				uint32_t key = 0;
				uint32_t index = 0;
			};

			std::vector<SpatialIndex> order(total);
			const float invX = extentX > 1.0e-5f ? (65535.0f / extentX) : 0.0f;
			const float invZ = extentZ > 1.0e-5f ? (65535.0f / extentZ) : 0.0f;
			for (size_t i = 0; i < total; ++i)
			{
				const auto& m = m_localWorlds[i];
				const uint32_t qx = static_cast<uint32_t>(std::clamp((m._41 - minX) * invX, 0.0f, 65535.0f));
				const uint32_t qz = static_cast<uint32_t>(std::clamp((m._43 - minZ) * invZ, 0.0f, 65535.0f));
				order[i].key = SpreadMortonBits16(qx) | (SpreadMortonBits16(qz) << 1u);
				order[i].index = static_cast<uint32_t>(i);
			}

			std::sort(order.begin(), order.end(),
				[](const SpatialIndex& a, const SpatialIndex& b)
				{
					if (a.key != b.key) return a.key < b.key;
					return a.index < b.index;
				});

			bool alreadySorted = true;
			for (size_t i = 0; i < total; ++i)
			{
				if (order[i].index != i)
				{
					alreadySorted = false;
					break;
				}
			}
			if (alreadySorted) return;

			std::vector<DirectX::XMFLOAT4X4> sortedWorlds(total);
			std::vector<Instance> sortedInstances(total);
			std::vector<uint32_t> sortedSourceIndices(total);
			for (size_t i = 0; i < total; ++i)
			{
				const size_t source = order[i].index;
				sortedWorlds[i] = m_localWorlds[source];
				sortedInstances[i] = m_cachedInstances[source];
				sortedSourceIndices[i] = m_cachedSourceIndices[source];
			}

			m_localWorlds.swap(sortedWorlds);
			m_cachedInstances.swap(sortedInstances);
			m_cachedSourceIndices.swap(sortedSourceIndices);
		}

		bool SetCachedInstance(uint32_t cacheIndex, const Instance& inst)
		{
			EnsureLocalWorlds();
			if (cacheIndex >= m_cachedSourceIndices.size()) return false;

			const uint32_t sourceIndex = m_cachedSourceIndices[cacheIndex];
			if (mode == Mode::Manual)
			{
				return SetInstance(sourceIndex, inst);
			}

			const Instance safe = SanitizeInstance(inst);
			auto it = std::find_if(generatedInstanceOverrides.begin(), generatedInstanceOverrides.end(),
				[&](const GeneratedInstanceOverride& edit) { return edit.sourceIndex == sourceIndex; });
			if (it != generatedInstanceOverrides.end())
				it->instance = safe;
			else
				generatedInstanceOverrides.push_back(GeneratedInstanceOverride{ sourceIndex, safe });

			deletedGeneratedInstanceIndices.erase(
				std::remove(deletedGeneratedInstanceIndices.begin(), deletedGeneratedInstanceIndices.end(), sourceIndex),
				deletedGeneratedInstanceIndices.end());
			MarkBatchDirty();
			return true;
		}

		bool RemoveCachedInstance(uint32_t cacheIndex)
		{
			EnsureLocalWorlds();
			if (cacheIndex >= m_cachedSourceIndices.size()) return false;

			const uint32_t sourceIndex = m_cachedSourceIndices[cacheIndex];
			if (mode == Mode::Manual)
			{
				return RemoveInstance(sourceIndex);
			}

			if (std::find(deletedGeneratedInstanceIndices.begin(), deletedGeneratedInstanceIndices.end(), sourceIndex) ==
				deletedGeneratedInstanceIndices.end())
			{
				deletedGeneratedInstanceIndices.push_back(sourceIndex);
			}
			generatedInstanceOverrides.erase(
				std::remove_if(generatedInstanceOverrides.begin(), generatedInstanceOverrides.end(),
					[&](const GeneratedInstanceOverride& edit) { return edit.sourceIndex == sourceIndex; }),
				generatedInstanceOverrides.end());
			m_editorSelected = -1;
			MarkBatchDirty();
			return true;
		}

		void ClearGeneratedInstanceEdits()
		{
			generatedInstanceOverrides.clear();
			deletedGeneratedInstanceIndices.clear();
			m_editorSelected = -1;
			MarkBatchDirty();
		}

		void BuildChunks()
		{
			m_chunks.clear();
			if (m_localWorlds.empty()) return;

			const uint32_t total = static_cast<uint32_t>(m_localWorlds.size());
			const uint32_t safeChunk = ResolveEffectiveChunkSize(total);
			m_chunks.reserve((total + safeChunk - 1u) / safeChunk);

			for (uint32_t start = 0; start < total; start += safeChunk)
			{
				const uint32_t end = std::min<uint32_t>(total, start + safeChunk);
				DirectX::XMFLOAT3 center{};
				for (uint32_t i = start; i < end; ++i)
				{
					const auto& m = m_localWorlds[i];
					center.x += m._41;
					center.y += m._42;
					center.z += m._43;
				}
				const float inv = 1.0f / static_cast<float>(std::max<uint32_t>(1u, end - start));
				center.x *= inv; center.y *= inv; center.z *= inv;

				float radiusSq = 0.0f;
				for (uint32_t i = start; i < end; ++i)
				{
					const auto& m = m_localWorlds[i];
					const float dx = m._41 - center.x;
					const float dy = m._42 - center.y;
					const float dz = m._43 - center.z;
					radiusSq = std::max(radiusSq, dx * dx + dy * dy + dz * dz);
				}

				Chunk ch{};
				ch.start = start;
				ch.count = end - start;
				ch.center = center;
				ch.radius = std::sqrt(radiusSq);
				m_chunks.push_back(ch);
			}
		}

		const std::vector<DirectX::XMFLOAT4X4>& EnsureLocalWorlds()
		{
			if (!m_batchDirty) return m_localWorlds;

			m_localWorlds.clear();
			m_cachedInstances.clear();
			m_cachedSourceIndices.clear();
			m_chunks.clear();
			m_cachedMaxInstanceScale = 1.0f;

			const uint32_t desired = GetInstanceCount();
			m_localWorlds.reserve(desired);
			m_cachedInstances.reserve(desired);
			m_cachedSourceIndices.reserve(desired);

			if (mode == Mode::Manual)
			{
				const size_t n = std::min<size_t>(manualInstances.size(), 200000u);
				for (size_t i = 0; i < n; ++i) PushCachedInstance(manualInstances[i], static_cast<uint32_t>(i));
			}
			else
			{
				// 生成配置へ、Editor で個別に動かした値と削除を重ねる。
				std::unordered_map<uint32_t, Instance> overrideBySource;
				overrideBySource.reserve(generatedInstanceOverrides.size());
				for (const auto& edit : generatedInstanceOverrides)
				{
					if (edit.sourceIndex < desired) overrideBySource[edit.sourceIndex] = SanitizeInstance(edit.instance);
				}
				std::unordered_set<uint32_t> deletedSources;
				deletedSources.reserve(deletedGeneratedInstanceIndices.size());
				for (uint32_t sourceIndex : deletedGeneratedInstanceIndices)
				{
					if (sourceIndex < desired) deletedSources.insert(sourceIndex);
				}
				const auto pushGenerated = [&](uint32_t sourceIndex, const Instance& generated)
				{
					if (deletedSources.find(sourceIndex) != deletedSources.end()) return;
					const auto edit = overrideBySource.find(sourceIndex);
					PushCachedInstance(edit != overrideBySource.end() ? edit->second : generated, sourceIndex);
				};

				switch (mode)
				{
				case Mode::RandomArea: GenerateRandomAreaInstances(desired, pushGenerated); break;
				case Mode::Circle: GenerateCircleInstances(desired, pushGenerated); break;
				case Mode::Path: GeneratePathInstances(desired, pushGenerated); break;
				default: GenerateGridInstances(desired, pushGenerated); break;
				}
			}

			// Random/Circle/Manual は生成順が空間順とは限らない。
			// Morton順に並べてからChunkを作ることで、視界外Chunkが本当に局所範囲になり、
			// カメラ方向によって大量Instanceを巻き込むケースを減らす。
			SortCachedInstancesForChunkCulling();
			BuildChunks();
			m_batchDirty = false;
			return m_localWorlds;
		}

		template <class PushFn>
		void GenerateRandomAreaInstances(uint32_t desired, PushFn&& push)
		{
			// 位置・回転・Scaleで乱数列を分ける。
			// Randomize Scale/RotationのON/OFFだけで配置位置まで変わるのを防ぐ。
			std::mt19937 positionRng(randomSeed);
			std::mt19937 rotationRng(randomSeed ^ 0x9E3779B9u);
			std::mt19937 scaleRng(randomSeed ^ 0x85EBCA6Bu);
			const float sx = SafeFloat(randomSizeX, 80.0f, 0.0f, 1000000.0f);
			const float sz = SafeFloat(randomSizeZ, 80.0f, 0.0f, 1000000.0f);
			for (uint32_t i = 0; i < desired; ++i)
			{
				Instance inst{};
				inst.position = DirectX::XMFLOAT3(
					RangeRandom(positionRng, -0.5f * sx, 0.5f * sx),
					offsetY,
					RangeRandom(positionRng, -0.5f * sz, 0.5f * sz));
				if (randomizeRotation)
					inst.rotationDeg = DirectX::XMFLOAT3(0.0f, RangeRandom(rotationRng, randomYawMinDeg, randomYawMaxDeg), 0.0f);
				if (randomizeScale)
				{
					const float scale = SafeUniformScale(RangeRandom(scaleRng, randomMinScale, randomMaxScale));
					inst.scale = DirectX::XMFLOAT3(scale, scale, scale);
				}
				push(i, inst);
			}
		}

		// 円 (ドーナツ) の中へ。Random Fill なら一様乱数、OFF なら黄金角で均等に並べて少し散らす。
		template <class PushFn>
		void GenerateCircleInstances(uint32_t desired, PushFn&& push)
		{
			std::mt19937 rng(circleSeed);
			const float outer = SafeFloat(circleRadius, 40.0f, 0.0f, 1000000.0f);
			const float inner = std::clamp(SafeFloat(circleInnerRadius, 0.0f, 0.0f, 1000000.0f), 0.0f, outer);
			const float innerSq = inner * inner;
			const float outerSq = outer * outer;
			const float golden = 2.39996322972865332f;
			const float safeDesired = static_cast<float>(std::max<uint32_t>(1u, desired));
			for (uint32_t i = 0; i < desired; ++i)
			{
				float radius = inner;
				float angle = 0.0f;
				if (circleRandomFill)
				{
					const float u = UnitRandom(rng);
					radius = std::sqrt(innerSq + (outerSq - innerSq) * u);
					angle = RangeRandom(rng, 0.0f, 6.28318530717958647692f);
				}
				else
				{
					const float t = (static_cast<float>(i) + 0.5f) / safeDesired;
					radius = std::sqrt(innerSq + (outerSq - innerSq) * t);
					angle = static_cast<float>(i) * golden;
					const float scatter = std::clamp(circleScatter, 0.0f, 1.0f);
					const float avgStep = std::sqrt(std::max(0.0001f, (outerSq - innerSq) * 3.14159265358979323846f / safeDesired));
					radius += RangeRandom(rng, -avgStep, avgStep) * scatter;
					angle += RangeRandom(rng, -0.75f, 0.75f) * scatter;
					radius = std::clamp(radius, inner, outer);
				}

				Instance inst{};
				inst.position = DirectX::XMFLOAT3(
					std::cos(angle) * radius,
					offsetY + RangeRandom(rng, -circleHeightJitter, circleHeightJitter),
					std::sin(angle) * radius);
				inst.rotationDeg = DirectX::XMFLOAT3(0.0f, RangeRandom(rng, circleYawMinDeg, circleYawMaxDeg), 0.0f);
				const float scale = SafeUniformScale(RangeRandom(rng, circleMinScale, circleMaxScale));
				inst.scale = DirectX::XMFLOAT3(scale, scale, scale);
				push(i, inst);
			}
		}

		// 折れ線に沿って等間隔に。Fit To Segment なら区間の長さに合わせて長手方向へ伸ばす。
		template <class PushFn>
		void GeneratePathInstances(uint32_t desired, PushFn&& push)
		{
			const float spacing = std::max(0.01f, std::fabs(pathSpacing));
			const size_t segmentCount = pathPoints.size() >= 2u ? (pathClosed ? pathPoints.size() : pathPoints.size() - 1u) : 0u;
			uint32_t sourceIndex = 0u;
			for (size_t segment = 0; segment < segmentCount && sourceIndex < desired; ++segment)
			{
				const auto a = SafeFloat3(pathPoints[segment], DirectX::XMFLOAT3(), -1000000.0f, 1000000.0f);
				const auto b = SafeFloat3(pathPoints[(segment + 1u) % pathPoints.size()], DirectX::XMFLOAT3(), -1000000.0f, 1000000.0f);
				const float dx = b.x - a.x;
				const float dy = b.y - a.y;
				const float dz = b.z - a.z;
				const float horizontalLength = std::sqrt(dx * dx + dz * dz);
				const float length = std::sqrt(dx * dx + dy * dy + dz * dz);
				if (length <= 0.0001f) continue;

				const uint32_t segmentInstances = static_cast<uint32_t>(std::max(1.0f, std::round(length / spacing)));
				const float fittedLength = length / static_cast<float>(segmentInstances);
				const float yaw = std::atan2(dx, dz) * 180.0f / 3.14159265358979323846f + pathYawOffsetDeg;
				const float pitch = horizontalLength > 0.0001f ? -std::atan2(dy, horizontalLength) * 180.0f / 3.14159265358979323846f : 0.0f;
				const float longScale = std::max(0.0001f, (fittedLength / spacing) * (1.0f + std::clamp(pathOverlap, 0.0f, 0.5f)));
				for (uint32_t i = 0u; i < segmentInstances && sourceIndex < desired; ++i, ++sourceIndex)
				{
					const float t = (static_cast<float>(i) + 0.5f) / static_cast<float>(segmentInstances);
					Instance inst{};
					inst.position = DirectX::XMFLOAT3(a.x + dx * t, a.y + dy * t + offsetY, a.z + dz * t);
					inst.rotationDeg = DirectX::XMFLOAT3(pathLongAxisIsX ? 0.0f : pitch, yaw, pathLongAxisIsX ? pitch : 0.0f);
					inst.scale = pathInstanceScale;
					if (pathFitToSegment)
					{
						if (pathLongAxisIsX) inst.scale.x *= longScale;
						else inst.scale.z *= longScale;
					}
					push(sourceIndex, inst);
				}
			}
		}

		// 格子状に。Scatter / 高さ・向き・大きさの揺らぎは Grid Seed の乱数で付ける。
		template <class PushFn>
		void GenerateGridInstances(uint32_t desired, PushFn&& push)
		{
			const int sx = std::clamp(countX, 0, 100000);
			const int sz = std::clamp(countZ, 0, 100000);
			const float startX = centerPlacement ? -0.5f * static_cast<float>(std::max(0, sx - 1)) * spacingX : 0.0f;
			const float startZ = centerPlacement ? -0.5f * static_cast<float>(std::max(0, sz - 1)) * spacingZ : 0.0f;
			const float jitterX = std::fabs(spacingX) * 0.5f * std::clamp(gridScatter, 0.0f, 1.0f);
			const float jitterZ = std::fabs(spacingZ) * 0.5f * std::clamp(gridScatter, 0.0f, 1.0f);
			std::mt19937 rng(gridSeed);
			uint32_t sourceIndex = 0;
			for (int z = 0; z < sz && sourceIndex < desired; ++z)
			{
				for (int x = 0; x < sx && sourceIndex < desired; ++x, ++sourceIndex)
				{
					Instance inst{};
					inst.position = DirectX::XMFLOAT3(
						startX + static_cast<float>(x) * spacingX + RangeRandom(rng, -jitterX, jitterX),
						offsetY + RangeRandom(rng, -gridHeightJitter, gridHeightJitter),
						startZ + static_cast<float>(z) * spacingZ + RangeRandom(rng, -jitterZ, jitterZ));
					inst.rotationDeg = DirectX::XMFLOAT3(0.0f, RangeRandom(rng, -gridYawJitterDeg, gridYawJitterDeg), 0.0f);
					const float scale = SafeUniformScale(1.0f + RangeRandom(rng, -gridScaleJitter, gridScaleJitter));
					inst.scale = DirectX::XMFLOAT3(scale, scale, scale);
					push(sourceIndex, inst);
				}
			}
		}

		const std::vector<Chunk>& EnsureChunks()
		{
			EnsureLocalWorlds();
			return m_chunks;
		}

		void SaveData(Json& json) const;

		void LoadData(const Json& json);

		void BakeCurrentToManual()
		{
			EnsureLocalWorlds();
			manualInstances = m_cachedInstances;
			generatedInstanceOverrides.clear();
			deletedGeneratedInstanceIndices.clear();
			mode = Mode::Manual;
			m_editorSelected = manualInstances.empty() ? -1 : 0;
			MarkBatchDirty();
		}

		void ExposeToEditor();
		// ExposeToEditor の区画 (配置モードごと)。dirty は配置の作り直しが要るかを表す。
		void EditorPlacement_Common(bool& dirty);
		void EditorPlacement_PerformanceGuard(bool& dirty);
		void EditorPlacement_Grid(bool& dirty);
		void EditorPlacement_RandomArea(bool& dirty);
		void EditorPlacement_Circle(bool& dirty);
		void EditorPlacement_Path(bool& dirty);
		void EditorPlacement_Manual(bool& dirty);
		void EditorPlacement_GeneratedEdits(bool& dirty);
		void DrawBakeToManualButton(const char* label, bool& dirty);
		static bool DragSeed(const char* label, uint32_t& seed);
		// 読み込んだ値・エディタで編集した値を安全な範囲へ収める。
		void SanitizeSettings();
		// LoadData の区画。
		void LoadGeneratorSettings(const Json& json);
		void LoadPerformanceSettings(const Json& json);
		void LoadInstanceEdits(const Json& json);
	};
}
