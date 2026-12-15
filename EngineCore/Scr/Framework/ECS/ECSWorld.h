#pragma once

#include <cstdint>
#include <cstddef>
#include <vector>
#include <deque>
#include <unordered_map>
#include <unordered_set>
#include <typeindex>
#include <memory>
#include <utility>
#include <algorithm>
#include <tuple>
#include <functional>
#include <array>
#include <type_traits>
#include <string>
#include <string_view>
#include <json.hpp>

#ifndef ENGINECORE_JSON_ALIAS_DEFINED
#define ENGINECORE_JSON_ALIAS_DEFINED
using Json = nlohmann::json;
#endif

#include "Framework/ECS/ECSAutoRegistry.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Framework/Debug/CpuScopeProfiler.h"
#include "Framework/Shader/ShaderPhase.h"

namespace ECS
{
	// 64bit環境向けのエンティティハンドル（index + generation）。
	struct Entity
	{
		uint32_t index = UINT32_MAX;
		uint32_t generation = 0;

		constexpr bool IsValid() const { return index != UINT32_MAX; }
		friend constexpr bool operator==(const Entity& a, const Entity& b)
		{
			return a.index == b.index && a.generation == b.generation;
		}
		friend constexpr bool operator!=(const Entity& a, const Entity& b)
		{
			return !(a == b);
		}
	};

	struct EntityHash
	{
		size_t operator()(const Entity& e) const noexcept
		{
			return (static_cast<size_t>(e.generation) << 32) ^ static_cast<size_t>(e.index);
		}
	};

	class World;

	// ------------------------------
	// システム実行フェーズ（更新 / 描画パス）
	// ------------------------------
	enum class SystemPhase : uint8_t
	{
		PreUpdate = 0,
		Update = 1,
		PostUpdate = 2,
		PreDraw = 3,
		Draw = 4,
		PostDraw = 5,
		Sprite2D = 6,
		ExportToEditor = 7,
		EditorPreview = 8,
		Count
	};

	using SystemPhaseMask = uint32_t;
	static constexpr SystemPhaseMask SystemPhaseMask_Auto = 0u;
	static constexpr SystemPhaseMask SystemPhaseMask_None = 0u;
	static constexpr SystemPhaseMask SystemPhaseMask_All = (1u << static_cast<uint32_t>(SystemPhase::Count)) - 1u;

	static constexpr SystemPhaseMask PhaseBit(SystemPhase p)
	{
		return (1u << static_cast<uint32_t>(p));
	}

	class ISystem
	{
	public:
		virtual ~ISystem() = default;

		// このシステムが参加するフェーズ。SystemPhaseMask_Auto または 0 を返すと全フェーズが既定になる。
		virtual SystemPhaseMask GetPhaseMask() const { return SystemPhaseMask_Auto; }

		// 時間停止/巻き戻し中にも入力監視や時間制御自身を動かすSystemだけoverrideする。
		// 通常Systemは停止中にdt=0で呼ぶのではなく、Updateフェーズ自体をスキップするため、
		// dtを使わず状態を書き換えるSystemも確実に止められる。
		virtual bool RunsDuringTimePause() const { return false; }
		virtual bool RunsDuringTimeRewind() const { return false; }

		// フェーズ分配。switch ベースでまとめて実装したい場合はこれを override する。
		virtual void Run(World& world, SystemPhase phase, float dt)
		{
			switch (phase)
			{
			case SystemPhase::PreUpdate:  PreUpdate(world, dt); break;
			case SystemPhase::Update:     Update(world, dt); break;
			case SystemPhase::PostUpdate: PostUpdate(world, dt); break;
			case SystemPhase::PreDraw:    PreDraw(world); break;
			case SystemPhase::Draw:       Draw(world);    break;
			case SystemPhase::PostDraw:   PostDraw(world);  break;
			case SystemPhase::Sprite2D:   DrawSprite2D(world); break;
			case SystemPhase::ExportToEditor: ExportToEditor(world); break;
			case SystemPhase::EditorPreview: EditorPreview(world, dt); break;
			default: break;
			}
		}

		// ロジック更新フェーズ（World::{PreUpdateSystems,UpdateSystems,PostUpdateSystems} から呼ばれる）
		virtual void PreUpdate(World& world, float dt) { (void)world; (void)dt; }
		virtual void Update(World& world, float dt) { (void)world; (void)dt; }
		virtual void PostUpdate(World& world, float dt) { (void)world; (void)dt; }

		// 描画パス（World::Draw* から呼ばれる）
		virtual void PreDraw(World& world) { (void)world; }
		virtual void Draw(World& world) { (void)world; }
		virtual void PostDraw(World& world) { (void)world; }

		// 3D描画Systemがこのフレームに実際に持つ描画Phase。
		// NoneのままならBaseSceneは空のECS Drawパスを丸ごと省略できる。
		virtual DrawPhase3D CollectActiveDrawPhases(World& world)
		{
			(void)world;
			return DrawPhase3D::None;
		}

		// 2D オーバーレイ / スプライトパス
		virtual void DrawSprite2D(World& world) { (void)world; }

		// エディターモード中でも見た目の確認だけ進めたい処理。
		// ゲームロジックや物理は進めず、モデルモーションのプレビューなどに限定して使う。
		virtual void EditorPreview(World& world, float dt) { (void)world; (void)dt; }

		virtual void ExportToEditor(World& world) { (void)world; }

	};


	//コンポーネント用
	class IComponent
	{
	public:
		virtual ~IComponent() = default;
		virtual void ExposeToEditor() {}
		// デフォルトの空実装では引数を使用しない。派生クラスのoverride名は維持する。
		virtual void SaveData(Json&) const {}
		virtual void LoadData(const Json&) {}

		// Entity単体削除の直前に呼ぶ軽量なライフサイクルフック。
		// GPU/大容量CPUキャッシュを持つComponentは、ここでフレーム遅延解放へ移し、
		// Storageのswap-deleteがその場で重い破棄を行わないようにできる。
		virtual void OnBeforeDestroy(World& world, Entity entity)
		{
			(void)world;
			(void)entity;
		}
	};


	// ------------------------------
	// Sparse-set 形式のコンポーネント格納領域
	// ------------------------------
	class IStorage
	{
	public:
		virtual ~IStorage() = default;
		virtual void RemoveIfPresent(World& world, Entity e) = 0;
		virtual bool Has(Entity e) const = 0;
		// Scene bulk-load用。Entity/Component数が分かっている時点で先に確保し、
		// sparse/dense/data vectorの段階的な再確保を避ける。
		virtual void Reserve(size_t entityCapacity, size_t denseCount) = 0;
	};

	// コンポーネントの実体は std::deque に置く。
	// 以前は std::vector で、Entity を作って Emplace した瞬間に容量が足りないと配列ごと引っ越し、
	// それより前に Get / View で取ったポインターや参照（同じ型の全部）が解放済みのメモリを指していた。
	// （ゴール演出で、プレイヤーの TransformComponent を持ったまま光の欠片を作って落ちていた。）
	// シーン読み込みでは読み込んだ数ぴったりに reserve するので、実行中に最初に作った Entity でほぼ必ず引っ越していた。
	// deque は末尾への追加・末尾の削除で他の要素を動かさないので、追加では既存のポインターが無効にならない。
	// 注意: 削除は末尾との入れ替えなので、削除した Entity と「末尾にいた Entity」のポインターだけは変わる。
	template<class T>
	class Storage final : public IStorage
	{
	public:
		T* Add(Entity e)
		{
			if (T* existing = Get(e))
				return existing;

			EnsureSparse(e.index);
			m_dense.push_back(e);
			m_data.emplace_back();
			m_sparse[e.index] = static_cast<uint32_t>(m_dense.size()); // 1始まりのインデックス
			return &m_data.back();
		}

		template<class... Args>
		T* Emplace(Entity e, Args&&... args)
		{
			if (T* existing = Get(e))
				return existing;

			EnsureSparse(e.index);
			m_dense.push_back(e);
			m_data.emplace_back(std::forward<Args>(args)...);
			m_sparse[e.index] = static_cast<uint32_t>(m_dense.size()); // 1始まりのインデックス
			return &m_data.back();
		}

		T* Get(Entity e)
		{
			const uint32_t pos1 = (e.index < m_sparse.size()) ? m_sparse[e.index] : 0;
			if (pos1 == 0) return nullptr;
			const uint32_t pos = pos1 - 1;
			if (pos >= m_dense.size()) return nullptr;
			if (m_dense[pos].generation != e.generation) return nullptr;
			return &m_data[pos];
		}

		const T* Get(Entity e) const
		{
			const uint32_t pos1 = (e.index < m_sparse.size()) ? m_sparse[e.index] : 0;
			if (pos1 == 0) return nullptr;
			const uint32_t pos = pos1 - 1;
			if (pos >= m_dense.size()) return nullptr;
			if (m_dense[pos].generation != e.generation) return nullptr;
			return &m_data[pos];
		}

		void RemoveIfPresent(World& world, Entity e) override
		{
			const uint32_t pos1 = (e.index < m_sparse.size()) ? m_sparse[e.index] : 0;
			if (pos1 == 0) return;
			const uint32_t pos = pos1 - 1;
			if (pos >= m_dense.size()) return;
			if (m_dense[pos].generation != e.generation) return;

			if constexpr (std::is_base_of_v<IComponent, T>)
			{
				// swap-deleteのmove assignment前に、削除対象だけが保持する重い
				// ランタイム資源を安全な遅延解放へ移す。
				m_data[pos].OnBeforeDestroy(world, e);
			}

			// 末尾との入れ替え削除
			const uint32_t last = static_cast<uint32_t>(m_dense.size() - 1);
			if (pos != last)
			{
				m_dense[pos] = m_dense[last];
				m_data[pos] = std::move(m_data[last]);
				m_sparse[m_dense[pos].index] = pos + 1;
			}
			m_dense.pop_back();
			m_data.pop_back();
			m_sparse[e.index] = 0;
		}

		bool Has(Entity e) const override
		{
			return Get(e) != nullptr;
		}

		void Reserve(size_t entityCapacity, size_t denseCount) override
		{
			// sparseはsizeまで先に伸ばす。capacityだけ確保してもAdd()ごとにresize/zero-fillが走るため、
			// 大量Entityロード時はここで一度に初期化した方が速い。
			if (m_sparse.size() < entityCapacity) m_sparse.resize(entityCapacity, 0);
			if (m_dense.capacity() < denseCount) m_dense.reserve(denseCount);
			// m_data は deque なので先に確保する必要がない（追加しても既存の要素は動かない）。
		}

		const std::vector<Entity>& Dense() const { return m_dense; }
		std::deque<T>& Data() { return m_data; }
		const std::deque<T>& Data() const { return m_data; }

	private:
		void EnsureSparse(uint32_t idx)
		{
			if (m_sparse.size() <= idx)
				m_sparse.resize(static_cast<size_t>(idx) + 1, 0);
		}

		std::vector<uint32_t> m_sparse;
		std::vector<Entity> m_dense;
		std::deque<T> m_data;
	};

	// ------------------------------
	// ------------------------------
	class World
	{
	public:
		World() = default;
		~World() = default;

		World(const World&) = delete;
		World& operator=(const World&) = delete;
		World(World&&) noexcept = default;
		World& operator=(World&&) noexcept = default;

		// ------------------------------
		// ------------------------------
		//
		template<class TModule, class... Args>
		void UseModule(Args&&... args)
		{
			const auto& key = TypeKey<TModule>();
			if (m_installedModules.find(key) != m_installedModules.end())
				return;

			TModule module(std::forward<Args>(args)...);
			module.Install(*this);
			m_installedModules.insert(key);
		}

		template<class TModule>
		bool HasModule() const
		{
			return m_installedModules.find(TypeKey<TModule>()) != m_installedModules.end();
		}

		void ResetEntities()
		{
			m_storages.clear();

			m_generation.clear();
			m_alive.clear();
			m_free.clear();
			m_pendingDestroys.clear();
			m_entityUpdateMasks.clear();
			m_entityRuntimeStopMasks.clear();
			m_entityGlobalRunMasks.clear();
			m_globallyStoppedUpdatePhases = SystemPhaseMask_None;
			m_initializationPassDepth = 0;
		}

		// Scene JSON復元やECS Object生成後に行う、dt=0の初期化更新を示す。
		// 初期化更新中はゲームイベントやUpdate Controlを発火させず、
		// 停止中のEntityも含めてランタイム資源（Collider等）を再構築できるようにする。
		void BeginInitializationPass() noexcept { ++m_initializationPassDepth; }
		void EndInitializationPass() noexcept
		{
			if (m_initializationPassDepth > 0) --m_initializationPassDepth;
		}
		bool IsInitializationPass() const noexcept { return m_initializationPassDepth > 0; }

		// StandardShader のライト等、アプリ全体で共有される描画状態を書き込めるWorldか。
		// 通常の現在Sceneだけをtrueにし、遷移用Worldや切替待機中Sceneからの上書きを防ぐ。
		void SetGlobalRenderStatePublishingEnabled(bool enabled) noexcept { m_globalRenderStatePublishingEnabled = enabled; }
		bool IsGlobalRenderStatePublishingEnabled() const noexcept { return m_globalRenderStatePublishingEnabled; }

		// ------------------------------
		// ------------------------------
		//
		void InstallAuto(std::string_view group = "Default", bool force = false)
		{
			const std::string key(group);
			if (!force && m_installedAutoGroups.find(key) != m_installedAutoGroups.end())
				return;

			AutoRegistry::SortOnce();
			for (const auto& it : AutoRegistry::Installers())
			{
				if (it.group == group && it.fn)
					it.fn(*this);
			}

			m_installedAutoGroups.insert(key);
		}

		void InstallAllAuto()
		{
			AutoRegistry::SortOnce();
			for (const auto& it : AutoRegistry::Installers())
			{
				if (!it.fn) continue;
				InstallAuto(it.group);
			}
		}


		//
		void ClearPipeline()
		{
			// System本体を先に破棄する。DLL由来Systemの仮想デストラクタを
			// FreeLibrary前に確実に呼ぶため、キー類より先にunique_ptrを解放する。
			m_systems.clear();
			m_systemSlot.clear();
			for (auto& slots : m_systemSlotsByPhase) slots.clear();

			m_installedModules.clear();
			m_installedAutoGroups.clear();


		}

		// Scene JSONのEntity数が既知なら、Create()を大量に呼ぶ前に一括確保する。
		// Debug STLではvector再確保のコストが目立つため、大量Entity Sceneほど効果が大きい。
		size_t EntityCapacity() const noexcept { return m_generation.size(); }

		void ReserveEntities(size_t count)
		{
			const size_t target = m_generation.size() + count;
			if (m_generation.capacity() < target) m_generation.reserve(target);
			if (m_alive.capacity() < target) m_alive.reserve(target);
			if (m_free.capacity() < target) m_free.reserve(target);
			if (m_entityUpdateMasks.capacity() < target) m_entityUpdateMasks.reserve(target);
			if (m_entityRuntimeStopMasks.capacity() < target) m_entityRuntimeStopMasks.reserve(target);
			if (m_entityGlobalRunMasks.capacity() < target) m_entityGlobalRunMasks.reserve(target);
		}

		template<class T>
		void ReserveStorage(size_t entityCapacity, size_t denseCount)
		{
			StorageOf<T>().Reserve(entityCapacity, denseCount);
		}

		Entity Create()
		{
			uint32_t idx;
			if (!m_free.empty())
			{
				idx = m_free.back();
				m_free.pop_back();
				m_alive[idx] = true;
			}
			else
			{
				idx = static_cast<uint32_t>(m_generation.size());
				m_generation.push_back(0);
				m_alive.push_back(true);
			}
			EnsureEntityUpdateMask(idx);
			EnsureEntityRuntimeStopMask(idx);
			EnsureEntityGlobalRunMask(idx);
			m_entityUpdateMasks[idx] = SystemPhaseMask_All;
			m_entityRuntimeStopMasks[idx] = SystemPhaseMask_None;
			m_entityGlobalRunMasks[idx] = SystemPhaseMask_None;
			return Entity{ idx, m_generation[idx] };
		}

		// System の実行中（RunSystemPhase の中）に消された Entity は、その場では「死んだ」印だけを付け、
		// コンポーネントの実体はフェーズの終わりにまとめて取り除く。
		// 取り除きは末尾との入れ替えなので、その場で行うと「末尾にいた別の Entity」のコンポーネントが動き、
		// View の途中や、NodeGraph のノード（オブジェクト削除など）を呼んだ側が持っているポインターが
		// 解放済みのメモリを指してしまう。IsAlive / Get / Has / View はすぐに「消えた」として扱う。
		// System の外（Editor の削除操作・シーンの片付け）では今まで通りすぐに取り除く。
		void Destroy(Entity e)
		{
			if (!IsAlive(e)) return;

			if (m_structuralChangeDeferDepth > 0)
			{
				m_alive[e.index] = false;
				m_pendingDestroys.push_back(e);
				return;
			}

			for (auto& kv : m_storages)
			{
				kv.second->RemoveIfPresent(*this, e);
			}

			m_alive[e.index] = false;
			++m_generation[e.index];
			m_free.push_back(e.index);
		}

		// 先送りした Entity の削除を今行う。普段は RunSystemPhase の終わりに自動で呼ばれる。
		void FlushPendingDestroys()
		{
			// 取り除く途中（OnBeforeDestroy など）でさらに Destroy されても取りこぼさないよう、空になるまで回す。
			while (!m_pendingDestroys.empty())
			{
				std::vector<Entity> pending;
				pending.swap(m_pendingDestroys);
				for (const Entity e : pending)
				{
					if (e.index >= m_generation.size() || m_generation[e.index] != e.generation) continue;
					for (auto& kv : m_storages)
					{
						kv.second->RemoveIfPresent(*this, e);
					}
					++m_generation[e.index];
					// 番号の使い回しは取り除いた後にする（先に使い回すと、新しい Entity と古いコンポーネントが混ざる）。
					m_free.push_back(e.index);
				}
			}
		}

		bool IsAlive(Entity e) const
		{
			if (!e.IsValid()) return false;
			if (e.index >= m_alive.size()) return false;
			if (!m_alive[e.index]) return false;
			return m_generation[e.index] == e.generation;
		}

		// Entity単位の更新制御。
		// m_entityUpdateMasks は保存対象の編集設定。
		// m_entityRuntimeStopMasks / m_globallyStoppedUpdatePhases / m_entityGlobalRunMasks は
		// NodeGraphなどがPlay中だけ使う一時的な停止状態で、シーンJSONへ保存しない。
		// 実行時停止で編集設定を書き換えないため、次回Playでは必ず元の状態へ戻せる。
		void SetEntityUpdateMask(Entity e, SystemPhaseMask mask)
		{
			if (IsInitializationPass() || !IsAlive(e)) return;
			EnsureEntityUpdateMask(e.index);
			m_entityUpdateMasks[e.index] = mask;
		}

		void StopEntityPhases(Entity e, SystemPhaseMask phases)
		{
			if (IsInitializationPass() || !IsAlive(e)) return;
			EnsureEntityUpdateMask(e.index);
			EnsureEntityGlobalRunMask(e.index);
			m_entityUpdateMasks[e.index] &= ~phases;
			m_entityGlobalRunMasks[e.index] &= ~phases;
		}

		void ResumeEntityPhases(Entity e, SystemPhaseMask phases)
		{
			if (IsInitializationPass() || !IsAlive(e)) return;
			EnsureEntityUpdateMask(e.index);
			EnsureEntityGlobalRunMask(e.index);
			m_entityUpdateMasks[e.index] |= phases;
			// 一括停止中の個別再開は、そのEntityだけを動かす例外として扱う。
			m_entityGlobalRunMasks[e.index] |= (phases & m_globallyStoppedUpdatePhases);
		}

		SystemPhaseMask GetEntityUpdateMask(Entity e) const
		{
			if (!IsAlive(e)) return SystemPhaseMask_None;
			if (e.index >= m_entityUpdateMasks.size()) return SystemPhaseMask_All;
			return m_entityUpdateMasks[e.index];
		}

		// Play中だけ有効な個別停止。保存対象のm_entityUpdateMasksは変更しない。
		void RuntimeStopEntityPhases(Entity e, SystemPhaseMask phases)
		{
			if (IsInitializationPass() || !IsAlive(e) || phases == SystemPhaseMask_None) return;
			EnsureEntityRuntimeStopMask(e.index);
			EnsureEntityGlobalRunMask(e.index);
			m_entityRuntimeStopMasks[e.index] |= phases;
			m_entityGlobalRunMasks[e.index] &= ~phases;
		}

		void RuntimeResumeEntityPhases(Entity e, SystemPhaseMask phases)
		{
			if (IsInitializationPass() || !IsAlive(e) || phases == SystemPhaseMask_None) return;
			EnsureEntityRuntimeStopMask(e.index);
			EnsureEntityGlobalRunMask(e.index);
			m_entityRuntimeStopMasks[e.index] &= ~phases;
			// 一括停止中の個別再開は、そのEntityだけを動かす例外として扱う。
			m_entityGlobalRunMasks[e.index] |= (phases & m_globallyStoppedUpdatePhases);
		}

		SystemPhaseMask GetEntityRuntimeStopMask(Entity e) const
		{
			if (!IsAlive(e)) return SystemPhaseMask_None;
			if (e.index >= m_entityRuntimeStopMasks.size()) return SystemPhaseMask_None;
			return m_entityRuntimeStopMasks[e.index];
		}

		void ClearRuntimeEntityStops(SystemPhaseMask phases)
		{
			if (IsInitializationPass() || phases == SystemPhaseMask_None) return;
			EnsureAllEntityRuntimeStopMasks();
			for (auto& mask : m_entityRuntimeStopMasks)
			{
				mask &= ~phases;
			}
		}

		void ResetRuntimeUpdateControl()
		{
			m_globallyStoppedUpdatePhases = SystemPhaseMask_None;
			m_globalStopRefCounts.fill(0);
			EnsureAllEntityRuntimeStopMasks();
			EnsureAllEntityGlobalRunMasks();
			std::fill(m_entityRuntimeStopMasks.begin(), m_entityRuntimeStopMasks.end(), SystemPhaseMask_None);
			std::fill(m_entityGlobalRunMasks.begin(), m_entityGlobalRunMasks.end(), SystemPhaseMask_None);
		}

		SystemPhaseMask GetEntityGlobalRunMask(Entity e) const
		{
			if (!IsAlive(e)) return SystemPhaseMask_None;
			if (e.index >= m_entityGlobalRunMasks.size()) return SystemPhaseMask_None;
			return m_entityGlobalRunMasks[e.index];
		}

		SystemPhaseMask GetGloballyStoppedUpdatePhases() const
		{
			return m_globallyStoppedUpdatePhases;
		}

		void StopAllEntityUpdatesGlobally(SystemPhaseMask phases)
		{
			if (IsInitializationPass() || phases == SystemPhaseMask_None) return;
			const SystemPhaseMask newlyStopped = AddGlobalStopRefs(phases);
			// すでに一括停止中のフェーズでは、既存のRunOnly例外を残す。
			// これにより、アイリス演出とプレイヤー開始モーションなど複数のRunOnlyが重なっても上書きされない。
			if (newlyStopped != SystemPhaseMask_None)
			{
				ClearAllEntityGlobalRunMasks(newlyStopped);
			}
		}

		void ClearGlobalEntityUpdateStop(SystemPhaseMask phases)
		{
			if (IsInitializationPass() || phases == SystemPhaseMask_None) return;
			const SystemPhaseMask released = ReleaseGlobalStopRefs(phases);
			if (released != SystemPhaseMask_None)
			{
				ClearAllEntityGlobalRunMasks(released);
			}
		}

		void ForceClearGlobalEntityUpdateStop(SystemPhaseMask phases)
		{
			if (IsInitializationPass() || phases == SystemPhaseMask_None) return;
			SystemPhaseMask released = SystemPhaseMask_None;
			for (uint32_t i = 0; i < static_cast<uint32_t>(SystemPhase::Count); ++i)
			{
				const SystemPhaseMask bit = (1u << i);
				if ((phases & bit) == 0) continue;
				m_globalStopRefCounts[i] = 0;
				if ((m_globallyStoppedUpdatePhases & bit) != 0) released |= bit;
			}
			m_globallyStoppedUpdatePhases &= ~released;
			// Resume All系は、過去のRunOnly例外が残らないよう指定フェーズの例外を必ず消す。
			ClearAllEntityGlobalRunMasks(phases);
		}

		void AllowEntityDuringGlobalStop(Entity e, SystemPhaseMask phases)
		{
			if (IsInitializationPass() || !IsAlive(e)) return;
			EnsureEntityGlobalRunMask(e.index);
			m_entityGlobalRunMasks[e.index] |= (phases & m_globallyStoppedUpdatePhases);
		}

		void DisallowEntityDuringGlobalStop(Entity e, SystemPhaseMask phases)
		{
			if (IsInitializationPass() || !IsAlive(e)) return;
			EnsureEntityGlobalRunMask(e.index);
			m_entityGlobalRunMasks[e.index] &= ~phases;
		}

		// PreUpdate / Update / PostUpdate中のWorld::View()は、この判定を自動で通す。
		// SystemがEntity IDや独自runtime mapを直接走査する場合は、同じフェーズでこの関数を明示的に呼ぶこと。
		bool ShouldRunEntity(Entity e, SystemPhase phase) const
		{
			if (!IsAlive(e)) return false;
			// 初期化更新はゲーム進行ではない。停止マスクに関係なく全Entityを通し、
			// Colliderやモーション等のランタイム状態を確実に再構築する。
			if (IsInitializationPass()) return true;
			const SystemPhaseMask bit = PhaseBit(phase);
			// 一括停止中は一時的な実行例外を優先する。
			// RunOnlyで個別の保存設定(m_entityUpdateMasks)を書き換えずに対象だけを動かせる。
			if ((m_globallyStoppedUpdatePhases & bit) != 0)
			{
				return (GetEntityGlobalRunMask(e) & bit) != 0;
			}
			return (GetEntityUpdateMask(e) & bit) != 0
				&& (GetEntityRuntimeStopMask(e) & bit) == 0;
		}

		// 個別マスクを全Entityへ適用する明示的な操作。
		// Sceneの一括停止ゲートとは別物なので、必要な場合だけ使用する。
		void StopAllEntities(SystemPhaseMask phases)
		{
			if (IsInitializationPass()) return;
			EnsureAllEntityUpdateMasks();
			EnsureAllEntityGlobalRunMasks();
			for (uint32_t i = 0; i < m_alive.size(); ++i)
			{
				if (!m_alive[i]) continue;
				m_entityUpdateMasks[i] &= ~phases;
				m_entityGlobalRunMasks[i] &= ~phases;
			}
		}

		void ResumeAllEntities(SystemPhaseMask phases)
		{
			if (IsInitializationPass()) return;
			EnsureAllEntityUpdateMasks();
			EnsureAllEntityGlobalRunMasks();
			for (uint32_t i = 0; i < m_alive.size(); ++i)
			{
				if (!m_alive[i]) continue;
				m_entityUpdateMasks[i] |= phases;
				m_entityGlobalRunMasks[i] |= (phases & m_globallyStoppedUpdatePhases);
			}
		}

		template<class T>
		T* Add(Entity e)
		{
			if (!IsAlive(e)) return nullptr;
			return StorageOf<T>().Add(e);
		}

		template<class T, class... Args>
		T* Emplace(Entity e, Args&&... args)
		{
			if (!IsAlive(e)) return nullptr;
			return StorageOf<T>().Emplace(e, std::forward<Args>(args)...);
		}

		template<class T>
		T* Get(Entity e)
		{
			if (!IsAlive(e)) return nullptr;
			return StorageOf<T>().Get(e);
		}

		template<class T>
		const T* Get(Entity e) const
		{
			if (!IsAlive(e)) return nullptr;
			return StorageOf<T>().Get(e);
		}

		template<class T>
		bool Has(Entity e) const
		{
			if (!IsAlive(e)) return false;
			return StorageOf<T>().Has(e);
		}

		template<class T>
		void Remove(Entity e)
		{
			if (!IsAlive(e)) return;
			StorageOf<T>().RemoveIfPresent(*this, e);
		}

		// ------------------------------
// ------------------------------
		struct SystemPhases
		{
			SystemPhaseMask mask = SystemPhaseMask_Auto;
		};

		struct SystemEntry
		{
			// HotReload DLL由来の type_info / std::type_index をWorld内に保持しない。
			// DLLを差し替えた後に std::type_index のunordered_map/setをclearすると、
			// Debug STLの内部リストが破損して _Pnext=0xFFFFFFFFFFFFFFFF で落ちることがあるため、
			// World内のキーは文字列化した型名だけにする。
			std::string typeKey;
			std::unique_ptr<ISystem> ptr;
			SystemPhaseMask phaseMask = SystemPhaseMask_All;
			bool enabled = true;
		};

		template<class TSystem, class... Args>
		TSystem& AddSystem(Args&&... args)
		{
			return AddSystem<TSystem>(SystemPhases{ SystemPhaseMask_Auto }, std::forward<Args>(args)...);
		}

		template<class TSystem, class... Args>
		TSystem& AddSystem(SystemPhases phases, Args&&... args)
		{
			if (auto* existing = GetSystem<TSystem>())
				return *existing;

			SystemEntry e;
			e.typeKey = TypeKey<TSystem>();
			e.ptr = std::make_unique<TSystem>(std::forward<Args>(args)...);
			e.enabled = true;
			e.phaseMask = (phases.mask != SystemPhaseMask_Auto) ? phases.mask : e.ptr->GetPhaseMask();
			if (e.phaseMask == SystemPhaseMask_Auto) e.phaseMask = SystemPhaseMask_All;

			const uint32_t slot = static_cast<uint32_t>(m_systems.size());
			TSystem* raw = static_cast<TSystem*>(e.ptr.get());
			m_systemSlot[e.typeKey] = slot;
			m_systems.push_back(std::move(e));
			const SystemPhaseMask registeredMask = m_systems.back().phaseMask;
			for (uint32_t i = 0; i < static_cast<uint32_t>(SystemPhase::Count); ++i)
			{
				if ((registeredMask & (1u << i)) != 0)
					m_systemSlotsByPhase[i].push_back(slot);
			}
			return *raw;
		}

		template<class TSystem>
		TSystem* GetSystem()
		{
			auto it = m_systemSlot.find(TypeKey<TSystem>());
			if (it == m_systemSlot.end()) return nullptr;
			return static_cast<TSystem*>(m_systems[it->second].ptr.get());
		}

		template<class TSystem>
		const TSystem* GetSystem() const
		{
			auto it = m_systemSlot.find(TypeKey<TSystem>());
			if (it == m_systemSlot.end()) return nullptr;
			return static_cast<const TSystem*>(m_systems.at(it->second).ptr.get());
		}

		template<class TSystem>
		void EnableSystem(bool enabled)
		{
			auto it = m_systemSlot.find(TypeKey<TSystem>());
			if (it == m_systemSlot.end()) return;
			m_systems[it->second].enabled = enabled;
		}

		template<class TSystem>
		bool IsSystemEnabled() const
		{
			auto it = m_systemSlot.find(TypeKey<TSystem>());
			if (it == m_systemSlot.end()) return false;
			return m_systems.at(it->second).enabled;
		}

		void RunSystemPhase(SystemPhase phase, float dt)
		{
			const SystemPhase previousPhase = m_currentSystemPhase;
			const bool previousFilter = m_filterEntityUpdates;
			const size_t phaseIndex = static_cast<size_t>(phase);
			const bool filterEntities = IsEntityUpdateControlledPhase(phase);
			// System の中での Entity の削除はフェーズの終わりまで先送りする（Destroy の説明を参照）。
			// 入れ子のフェーズ（System の中から別フェーズを実行）では、一番外側の終わりでまとめて行う。
			struct DeferScope
			{
				World& world;
				explicit DeferScope(World& w) : world(w) { ++world.m_structuralChangeDeferDepth; }
				~DeferScope()
				{
					if (--world.m_structuralChangeDeferDepth == 0) world.FlushPendingDestroys();
				}
			} deferScope(*this);
			// System が実行中に別の System を足しても壊れないよう、番号で回して毎回いまの長さで確かめる。
			const auto& phaseSlots = m_systemSlotsByPhase[phaseIndex];
			for (size_t slotIndex = 0; slotIndex < phaseSlots.size(); ++slotIndex)
			{
				const uint32_t slot = phaseSlots[slotIndex];
				if (slot >= m_systems.size()) continue;
				auto& sys = m_systems[slot];
				if (!sys.enabled || !sys.ptr) continue;

				// 時間制御System（RunsDuringTimePause）は最初のPreUpdateで予約モードを反映する。
				// その直後から残りSystemの停止判定とdt倍率へ反映できるよう、Systemごとに再取得する。
				const GamePauseState::TimeFlowMode timeMode = GamePauseState::GetTimeFlowMode();
				const bool timePaused = GamePauseState::IsStopPaused() || timeMode == GamePauseState::TimeFlowMode::Paused;
				if (filterEntities)
				{
					// F3のEditor Play Pauseはゲーム内時間停止より強い停止。
					// RunsDuringTimePause対象（時間制御System/NodeGraph等）も含め、
					// ImGui以外のゲーム更新を完全に固定する。
					if (GamePauseState::IsEditorPlayPaused()) continue;
					if (timePaused && !sys.ptr->RunsDuringTimePause()) continue;
					if (timeMode == GamePauseState::TimeFlowMode::Rewind && !sys.ptr->RunsDuringTimeRewind()) continue;
				}

				// View() の更新マスク判定は、System の PreUpdate / Update / PostUpdate 実行中だけ有効にする。
				// Inspector・保存処理・描画処理など、System 外から View() を使う処理まで止めないため。
				// System内で別フェーズを入れ子実行しても、外側のフェーズ判定へ戻せるよう毎回設定する。
				m_currentSystemPhase = phase;
				m_filterEntityUpdates = filterEntities;
				const float systemDt = filterEntities ? GamePauseState::ScaleGameplayDelta(dt) : dt;
				{
					static constexpr const char* kPhaseNames[] = {
						"PreUpdate", "Update", "PostUpdate", "PreDraw", "Draw", "PostDraw", "Sprite2D", "ExportToEditor", "EditorPreview" };
					Debug::CpuScope systemScope(sys.typeKey.c_str(), phaseIndex < std::size(kPhaseNames) ? kPhaseNames[phaseIndex] : "?");
					sys.ptr->Run(*this, phase, systemDt);
				}
			}
			m_currentSystemPhase = previousPhase;
			m_filterEntityUpdates = previousFilter;
		}

		void PreUpdateSystems(float dt)
		{
			RunSystemPhase(SystemPhase::PreUpdate, dt);
		}

		void UpdateSystems(float dt)
		{
			RunSystemPhase(SystemPhase::Update, dt);
		}

		void PostUpdateSystems(float dt)
		{
			RunSystemPhase(SystemPhase::PostUpdate, dt);
		}

		void EditorPreviewSystems(float dt)
		{
			RunSystemPhase(SystemPhase::EditorPreview, dt);
		}

		// ------------------------------
		// 描画パス（Systems と同じリストを使う）
		// ------------------------------

		void PreDraw()
		{
			RunSystemPhase(SystemPhase::PreDraw, 0.0f);
		}
		void Draw()
		{
			RunSystemPhase(SystemPhase::Draw, 0.0f);
		}
		void PostDraw()
		{
			RunSystemPhase(SystemPhase::PostDraw, 0.0f);
		}

		void DrawSprite2D()
		{
			RunSystemPhase(SystemPhase::Sprite2D, 0.0f);
		}

		// View: 指定された全コンポーネントを持つエンティティを走査する。
		// 走査の基準には最初のコンポーネント型の dense set を使う。
		template<class T0, class... Ts, class Fn>
		void View(Fn&& fn)
		{
			auto& s0 = StorageOf<T0>();

			if constexpr (sizeof...(Ts) == 0)
			{
				const auto& dense = s0.Dense();
				auto& data = s0.Data();
				// fn の中で Entity を作る・消すと配列の長さが変わる。毎回いまの長さで確かめる
				// （以前は最初の長さで回していたので、消した後に範囲外を読んでいた）。
				// 走査の途中で増えた Entity は、このフレームでは呼ばない。
				const size_t initialCount = (std::min)(dense.size(), data.size());
				for (size_t i = 0; i < initialCount && i < dense.size() && i < data.size(); ++i)
				{
					const Entity e = dense[i];
					if (!IsAlive(e)) continue;
					if (!ShouldRunEntityInCurrentPhase(e)) continue;
					fn(e, data[i]);
				}
				return;
			}

			// 最小の dense set を走査基準にする（一般的な ECS 最適化）。
			// 追加StorageはView呼び出しごとに一度だけ解決する。Entityごとの型名生成/map検索を避ける。
			auto extraStorages = std::tuple<Storage<Ts>*...>{ &StorageOf<Ts>()... };
			std::array<size_t, 1 + sizeof...(Ts)> sizes = { s0.Dense().size(), StorageOf<Ts>().Dense().size()... };
			std::array<const std::vector<Entity>*, 1 + sizeof...(Ts)> densePtrs = { &s0.Dense(), &StorageOf<Ts>().Dense()... };

			size_t baseIdx = 0;
			for (size_t i = 1; i < sizes.size(); ++i)
			{
				if (sizes[i] < sizes[baseIdx])
					baseIdx = i;
			}

			// 範囲 for で回すと、fn の中で同じ型のコンポーネントを足した時に Dense の vector が引っ越して
			// イテレーターが壊れる（未定義動作）。番号で回し、毎回いまの長さで確かめる。
			const auto& baseDense = *densePtrs[baseIdx];
			const size_t initialCount = baseDense.size();
			for (size_t i = 0; i < initialCount && i < baseDense.size(); ++i)
			{
				const Entity e = baseDense[i];
				if (!IsAlive(e)) continue;
				if (!ShouldRunEntityInCurrentPhase(e)) continue;

				T0* c0 = s0.Get(e);
				if (!c0) continue;

				auto t = GetComponentPointers(extraStorages, e, std::index_sequence_for<Ts...>{});
				if (!AllNonNull(t)) continue;

				CallWithComponents(std::forward<Fn>(fn), e, *c0, t, std::index_sequence_for<Ts...>{});
			}
		}


		// ViewAll: NodeGraph/Editor utilityなど、実行停止マスクに影響されずに全Entityを走査したい時だけ使う。
		// 通常のUpdate Systemでは View() を使うこと。
		template<class T0, class... Ts, class Fn>
		void ViewAll(Fn&& fn)
		{
			auto& s0 = StorageOf<T0>();

			if constexpr (sizeof...(Ts) == 0)
			{
				const auto& dense = s0.Dense();
				auto& data = s0.Data();
				const size_t initialCount = (std::min)(dense.size(), data.size());
				for (size_t i = 0; i < initialCount && i < dense.size() && i < data.size(); ++i)
				{
					const Entity e = dense[i];
					if (!IsAlive(e)) continue;
					fn(e, data[i]);
				}
				return;
			}

			auto extraStorages = std::tuple<Storage<Ts>*...>{ &StorageOf<Ts>()... };
			std::array<size_t, 1 + sizeof...(Ts)> sizes = { s0.Dense().size(), StorageOf<Ts>().Dense().size()... };
			std::array<const std::vector<Entity>*, 1 + sizeof...(Ts)> densePtrs = { &s0.Dense(), &StorageOf<Ts>().Dense()... };

			size_t baseIdx = 0;
			for (size_t i = 1; i < sizes.size(); ++i)
			{
				if (sizes[i] < sizes[baseIdx])
					baseIdx = i;
			}

			// 範囲 for で回すと、fn の中で同じ型のコンポーネントを足した時に Dense の vector が引っ越して
			// イテレーターが壊れる（未定義動作）。番号で回し、毎回いまの長さで確かめる。
			const auto& baseDense = *densePtrs[baseIdx];
			const size_t initialCount = baseDense.size();
			for (size_t i = 0; i < initialCount && i < baseDense.size(); ++i)
			{
				const Entity e = baseDense[i];
				if (!IsAlive(e)) continue;

				T0* c0 = s0.Get(e);
				if (!c0) continue;

				auto t = GetComponentPointers(extraStorages, e, std::index_sequence_for<Ts...>{});
				if (!AllNonNull(t)) continue;

				CallWithComponents(std::forward<Fn>(fn), e, *c0, t, std::index_sequence_for<Ts...>{});
			}
		}

		DrawPhase3D GetCurrentDrawPass() const { return m_currentDrawPass; }
		void SetCurrentDrawPass(DrawPhase3D pass) { m_currentDrawPass = pass; }

		DrawPhase3D CollectActiveDrawPhases()
		{
			DrawPhase3D phases = DrawPhase3D::None;
			const auto& drawSlots = m_systemSlotsByPhase[static_cast<size_t>(SystemPhase::Draw)];
			for (const uint32_t slot : drawSlots)
			{
				if (slot >= m_systems.size()) continue;
				auto& sys = m_systems[slot];
				if (!sys.enabled || !sys.ptr) continue;
				phases |= sys.ptr->CollectActiveDrawPhases(*this);
			}
			return phases;
		}

	private:

		template<class T>
		static const std::string& TypeKey()
		{
			// DLL由来のtype_info自体は保持せず、文字列だけを型ごとに一度生成する。
			static const std::string key = []
			{
				const char* name = typeid(T).name();
				return name ? std::string(name) : std::string();
			}();
			return key;
		}

		template<class Tuple, size_t... I>
		static auto GetComponentPointers(Tuple& storages, Entity e, std::index_sequence<I...>)
		{
			return std::tuple{ std::get<I>(storages)->Get(e)... };
		}

		template<class... Ptrs>
		static bool AllNonNull(const std::tuple<Ptrs...>& t)
		{
			bool ok = true;
			std::apply([&](auto*... p) { ok = ((p != nullptr) && ...); }, t);
			return ok;
		}

		template<class Fn, class T0, class Tuple, size_t... I>
		static void CallWithComponents(Fn&& fn, Entity e, T0& c0, Tuple& t, std::index_sequence<I...>)
		{
			fn(e, c0, *std::get<I>(t)...);
		}

		void EnsureEntityUpdateMask(uint32_t idx)
		{
			if (m_entityUpdateMasks.size() <= idx)
				m_entityUpdateMasks.resize(static_cast<size_t>(idx) + 1, SystemPhaseMask_All);
		}

		void EnsureEntityRuntimeStopMask(uint32_t idx)
		{
			if (m_entityRuntimeStopMasks.size() <= idx)
				m_entityRuntimeStopMasks.resize(static_cast<size_t>(idx) + 1, SystemPhaseMask_None);
		}

		void EnsureEntityGlobalRunMask(uint32_t idx)
		{
			if (m_entityGlobalRunMasks.size() <= idx)
				m_entityGlobalRunMasks.resize(static_cast<size_t>(idx) + 1, SystemPhaseMask_None);
		}

		void EnsureAllEntityUpdateMasks()
		{
			if (m_entityUpdateMasks.size() < m_alive.size())
				m_entityUpdateMasks.resize(m_alive.size(), SystemPhaseMask_All);
		}

		void EnsureAllEntityRuntimeStopMasks()
		{
			if (m_entityRuntimeStopMasks.size() < m_alive.size())
				m_entityRuntimeStopMasks.resize(m_alive.size(), SystemPhaseMask_None);
		}

		void EnsureAllEntityGlobalRunMasks()
		{
			if (m_entityGlobalRunMasks.size() < m_alive.size())
				m_entityGlobalRunMasks.resize(m_alive.size(), SystemPhaseMask_None);
		}

		void ClearAllEntityGlobalRunMasks(SystemPhaseMask phases)
		{
			EnsureAllEntityGlobalRunMasks();
			for (auto& mask : m_entityGlobalRunMasks)
			{
				mask &= ~phases;
			}
		}

		SystemPhaseMask AddGlobalStopRefs(SystemPhaseMask phases)
		{
			SystemPhaseMask newlyStopped = SystemPhaseMask_None;
			for (uint32_t i = 0; i < static_cast<uint32_t>(SystemPhase::Count); ++i)
			{
				const SystemPhaseMask bit = (1u << i);
				if ((phases & bit) == 0) continue;
				if (m_globalStopRefCounts[i] == 0) newlyStopped |= bit;
				++m_globalStopRefCounts[i];
			}
			m_globallyStoppedUpdatePhases |= phases;
			return newlyStopped;
		}

		SystemPhaseMask ReleaseGlobalStopRefs(SystemPhaseMask phases)
		{
			SystemPhaseMask released = SystemPhaseMask_None;
			for (uint32_t i = 0; i < static_cast<uint32_t>(SystemPhase::Count); ++i)
			{
				const SystemPhaseMask bit = (1u << i);
				if ((phases & bit) == 0) continue;
				if (m_globalStopRefCounts[i] > 0)
				{
					--m_globalStopRefCounts[i];
					if (m_globalStopRefCounts[i] == 0) released |= bit;
				}
				else if ((m_globallyStoppedUpdatePhases & bit) != 0)
				{
					released |= bit;
				}
			}
			m_globallyStoppedUpdatePhases &= ~released;
			return released;
		}

		static bool IsEntityUpdateControlledPhase(SystemPhase phase)
		{
			return phase == SystemPhase::PreUpdate
				|| phase == SystemPhase::Update
				|| phase == SystemPhase::PostUpdate;
		}

		bool ShouldRunEntityInCurrentPhase(Entity e) const
		{
			if (!m_filterEntityUpdates) return true;
			return ShouldRunEntity(e, m_currentSystemPhase);
		}

		template<class T>
		Storage<T>& StorageOf() const
		{
			const auto& key = TypeKey<T>();
			auto it = m_storages.find(key);
			if (it == m_storages.end())
			{
				auto ptr = std::make_unique<Storage<T>>();
				Storage<T>* raw = ptr.get();
				it = m_storages.emplace(key, std::move(ptr)).first;
				return *raw;
			}
			return *static_cast<Storage<T>*>(it->second.get());
		}

		mutable std::unordered_map<std::string, std::unique_ptr<IStorage>> m_storages;
		std::unordered_set<std::string> m_installedModules;
		std::unordered_set<std::string> m_installedAutoGroups;
		std::unordered_map<std::string, uint32_t> m_systemSlot;
		std::vector<SystemEntry> m_systems;
		std::array<std::vector<uint32_t>, static_cast<size_t>(SystemPhase::Count)> m_systemSlotsByPhase;


		std::vector<uint32_t> m_generation;
		std::vector<bool> m_alive;
		std::vector<uint32_t> m_free;
		// System の実行中に消された Entity（フェーズの終わりにコンポーネントを取り除く）。
		std::vector<Entity> m_pendingDestroys;
		uint32_t m_structuralChangeDeferDepth = 0;
		std::vector<SystemPhaseMask> m_entityUpdateMasks;
		std::vector<SystemPhaseMask> m_entityRuntimeStopMasks;
		std::vector<SystemPhaseMask> m_entityGlobalRunMasks;
		SystemPhaseMask m_globallyStoppedUpdatePhases = SystemPhaseMask_None;
		std::array<uint32_t, static_cast<size_t>(SystemPhase::Count)> m_globalStopRefCounts{};
		uint32_t m_initializationPassDepth = 0;
		bool m_globalRenderStatePublishingEnabled = true;
		SystemPhase m_currentSystemPhase = SystemPhase::Update;
		bool m_filterEntityUpdates = false;
		DrawPhase3D m_currentDrawPass = DrawPhase3D::None;

	};
}
