#pragma once

#include <memory>
#include <vector>
#include <string>
#include <deque>
#include <cstdint>
#include <cstddef>
#include <utility>
#include <array>
#include <unordered_map>

#include "Framework/Core/EngineCoreAPI.h"
#include "Framework/Scene/SceneId.h"

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSObject.h"

class GameObject;
struct SceneRuntimeCache;
struct SceneRuntimeEntity;

class ENGINECORE_API BaseScene
{
public:
	using ExternalDestroyFn = void(*)(BaseScene*);
	using SceneJsonSaveHook = void(*)(Json& root, void* userData);
	using SceneJsonLoadHook = void(*)(const Json& root, void* userData);

	// Application など、Scene 本体の外側で管理している状態を Scene JSON に同梱するためのフック。
	// 例: Weather / Time of Day / AutoTime など。PlayMode の一時退避にも同じ JSON 経路を使える。
	static void SetSceneJsonHooks(SceneJsonSaveHook saveHook, SceneJsonLoadHook loadHook, void* userData);
	static void ClearSceneJsonHooks();

	// 非同期ロード中のSceneはまだ共有描画状態の所有者ではないため、
	// JSON外部状態(Environmentなど)を現在Sceneへ即時反映しない。
	// SceneManagerがそのSceneをcurrentへ昇格した直後にこの関数で公開する。
	void PublishPendingSceneJsonExternalState();

	// SceneManager の非同期ロードで先読みした JSON を、次の LoadJson() で消費する。
	// GPUリソースやECS生成は従来通りメインスレッド側で行う。
	static void SetPreloadedJsonFile(const std::string& filename, const Json& json);
	static void SetPreloadedJsonFile(const std::string& filename, Json&& json);
	static void SetPreloadedJsonFileShared(const std::string& filename, std::shared_ptr<const Json> json);
	static void ClearPreloadedJsonFile(const std::string& filename);
	// エディタの Play 中だけ使う「F5 した時のScene」。Play 中にこのSceneを読み直す時（リトライなど）は、
	// 保存済みファイルではなくこれを使う。保存していない変更（木の時間・開始時刻など）を含めて、
	// F5 した時とリトライで同じ状態から始まる。Stop で消す。
	static void SetPlaySessionSceneSnapshot(const std::string& filename, std::shared_ptr<const Json> json);
	static void ClearPlaySessionSceneSnapshot();

	// 次に呼ばれる通常の LoadJson() だけ、Scene側の既定JSONではなく指定JSONから読む。
	// 同じSceneへ入りつつ、読み込むJSONを差し替える用途。
	// LoadJsonFile(filename) のような明示ロードは対象外にして、PlayMode一時退避の復元を壊さない。
	static void SetNextSceneJsonLoadFile(const std::string& filename);
	static void ClearNextSceneJsonLoadFile();

	// SceneManager visual transition path: build a compiled .scene.bin scene over several
	// main-thread frames instead of performing every ECS/GPU component load inside one Init().
	// The flag only affects the next normal LoadJson() on this thread.
	static void SetIncrementalSceneLoadRequested(bool enabled);
	static bool IsIncrementalSceneLoadRequested();
	bool IsIncrementalRuntimeLoadActive() const;
	bool StepIncrementalRuntimeLoad(double budgetMs = 4.0);
	float GetIncrementalRuntimeLoadProgress() const;
	uint64_t GetIncrementalRuntimeLoadUploadFence() const;
	void CancelIncrementalRuntimeLoad();

	// Scene transition must not reveal the new Scene while runtime-created objects,
	// upload fences, or HotReload component restoration are still pending.
	// PreDraw-count alone is not enough for large Scene JSONs.
	bool IsTransitionVisualContentReady() const;
	// Used by transition worlds to avoid running an empty 3D Scene through PreDraw(),
	// which would otherwise replace the destination camera with the fallback camera.
	bool Has3DRenderableContent();

	BaseScene();

	// 仮想デストラクタ。GameObject 派生を安全に破棄できるようにする。
	virtual ~BaseScene();

	// 初期化・イベント処理。
	virtual bool Init() { return true; }
	virtual void Event() {}

	// シーン終了処理。GameObject / ECS の解放前に必要な後始末を行う。
	virtual void Term();

	// 更新処理。
	virtual void PreUpdate();
	virtual void Update();
	virtual void PostUpdate();
	virtual void EditorPreview();

	// 描画処理。
	virtual void PreDraw();
	virtual void Draw();
	virtual void DrawMotionVectors();
	virtual void PostDraw();
	virtual void DrawSprite();

	void AddObject(const std::shared_ptr<GameObject>& obj) { m_gameObjects.push_back(obj); }

	// Init() 中ではなく、次の更新タイミングで追加したい場合に使う。
	void AddObjectDeferred(const std::shared_ptr<GameObject>& obj);
	bool IsPendingObject(const GameObject* obj) const;

	// 生成直後に Init() まで実行してシーンへ追加する。
	template<class T, class... Args>
	std::shared_ptr<T> AddObject(Args&&... args)
	{
		static_assert(std::is_base_of_v<GameObject, T>, "T は GameObject を継承している必要があります。");

		auto obj = std::make_shared<T>(std::forward<Args>(args)...);
		obj->Init();
		m_gameObjects.push_back(obj);
		return obj;
	}

	// 生成だけ行い、Init() は後続の安全なタイミングで実行する。
	template<class T, class... Args>
	std::shared_ptr<T> AddObjectDeferred(Args&&... args)
	{
		static_assert(std::is_base_of_v<GameObject, T>, "T は GameObject を継承している必要があります。");

		auto obj = std::make_shared<T>(std::forward<Args>(args)...);
		m_pendingInit.push_back(obj);
		return obj;
	}

	std::vector<std::shared_ptr<GameObject>>& GetGameObjects() { return m_gameObjects; }

	// Scene内のObject / ECS EntityをPreUpdate・Update・PostUpdate単位で停止/再開する。
	// 個別フェーズをプログラムから指定する場合は、次の定数を使う。
	static constexpr ECS::SystemPhaseMask kPreUpdatePhaseMask = ECS::PhaseBit(ECS::SystemPhase::PreUpdate);
	static constexpr ECS::SystemPhaseMask kUpdatePhaseMask = ECS::PhaseBit(ECS::SystemPhase::Update);
	static constexpr ECS::SystemPhaseMask kPostUpdatePhaseMask = ECS::PhaseBit(ECS::SystemPhase::PostUpdate);
	static constexpr ECS::SystemPhaseMask kGameUpdatePhaseMask =
		kPreUpdatePhaseMask |
		kUpdatePhaseMask |
		kPostUpdatePhaseMask;

	// Scene全体の一括停止は個別マスクを変更しない。停止解除後も個別停止状態を保持できる。
	void StopAllGameUpdates(ECS::SystemPhaseMask phases = kGameUpdatePhaseMask);
	// Scene全体の停止を解除し、対象フェーズを全Entity / Objectで有効にする「一括動作」。
	void ResumeAllGameUpdates(ECS::SystemPhaseMask phases = kGameUpdatePhaseMask);
	// Scene全体の停止だけを解除し、個別マスクは変更しない。
	void RestorePreviousGameUpdates(ECS::SystemPhaseMask phases = kGameUpdatePhaseMask);
	// NodeGraphなど、Play中だけ有効なUpdate Control。保存対象の個別マスクは変更しない。
	void RuntimeStopAllGameUpdates(ECS::SystemPhaseMask phases = kGameUpdatePhaseMask);
	void RuntimeRestorePreviousGameUpdates(ECS::SystemPhaseMask phases = kGameUpdatePhaseMask);
	void RuntimeResumeAllGameUpdates(ECS::SystemPhaseMask phases = kGameUpdatePhaseMask);
	void RuntimeRunOnlyEntity(ECS::Entity entity, ECS::SystemPhaseMask phases = kGameUpdatePhaseMask);
	void RuntimeRunOnlyGameObject(GameObject* obj, ECS::SystemPhaseMask phases = kGameUpdatePhaseMask);
	void RuntimeAllowEntityDuringGlobalStop(ECS::Entity entity, ECS::SystemPhaseMask phases = kGameUpdatePhaseMask);
	void RuntimeAllowGameObjectDuringGlobalStop(GameObject* obj, ECS::SystemPhaseMask phases = kGameUpdatePhaseMask);
	void RuntimeStopGameObject(GameObject* obj, ECS::SystemPhaseMask phases = kGameUpdatePhaseMask);
	void RuntimeResumeGameObject(GameObject* obj, ECS::SystemPhaseMask phases = kGameUpdatePhaseMask);
	void RuntimeStopEntity(ECS::Entity e, ECS::SystemPhaseMask phases = kGameUpdatePhaseMask);
	void RuntimeResumeEntity(ECS::Entity e, ECS::SystemPhaseMask phases = kGameUpdatePhaseMask);
	void ResetRuntimeUpdateControl();

	// Scene内を一括停止し、指定対象だけを一時的に動作させる。
	// 個別の保存設定は変更しないため、RestorePreviousGameUpdates後は元の状態へ戻る。
	void RunOnlyEntity(ECS::Entity entity, ECS::SystemPhaseMask phases = kGameUpdatePhaseMask);
	void RunOnlyGameObject(GameObject* obj, ECS::SystemPhaseMask phases = kGameUpdatePhaseMask);
	void AllowEntityDuringGlobalStop(ECS::Entity entity, ECS::SystemPhaseMask phases = kGameUpdatePhaseMask);
	void AllowGameObjectDuringGlobalStop(GameObject* obj, ECS::SystemPhaseMask phases = kGameUpdatePhaseMask);
	void StopGameObject(GameObject* obj, ECS::SystemPhaseMask phases = kGameUpdatePhaseMask);
	void ResumeGameObject(GameObject* obj, ECS::SystemPhaseMask phases = kGameUpdatePhaseMask);
	void StopEntity(ECS::Entity e, ECS::SystemPhaseMask phases = kGameUpdatePhaseMask);
	void ResumeEntity(ECS::Entity e, ECS::SystemPhaseMask phases = kGameUpdatePhaseMask);

	ECS::SystemPhaseMask GetGloballyStoppedUpdatePhases() const { return m_globallyStoppedUpdatePhases; }
	bool IsGameUpdatePhaseGloballyStopped(ECS::SystemPhase phase) const
	{
		return (m_globallyStoppedUpdatePhases & ECS::PhaseBit(phase)) != 0;
	}
	bool IsGameplaySimulationStopped() const
	{
		return IsGameUpdatePhaseGloballyStopped(ECS::SystemPhase::Update);
	}

	// ECS ワールド。Entity / Component の生成や更新を管理する。
	ECS::World& GetECS() { return m_ecs; }
	const ECS::World& GetECS() const { return m_ecs; }

	// Scene読込直後やPlay開始直前に、保存済みLocal Transformと親子関係から
	// 全Entityのworld行列を即時確定する。Physics/Cameraが最初のフレームで
	// Identity（原点）を参照することを防ぐ。
	void RefreshECSWorldTransformsForRuntime();

	// ECSObject を作成し、GameObject を介さず Entity を直接扱うための入口。
	ECS::ECSObject& CreateECSGameObject(const std::string& name = {});
	ECS::ECSObject& AddECSGameObject(ECS::ECSObject obj, const std::string& name = {});
	std::vector<ECS::ECSObject>& GetECSGameObjects() { return m_ecsGameObjects; }

	// ECSオブジェクト単位の保存・復元・複製。エディタとゲーム側ツールで使う。
	Json SaveECSObjectJson(ECS::Entity root, bool includeChildren = true);
	ECS::ECSObject* RestoreECSObjectJson(const Json& json, ECS::Entity* outRoot = nullptr);
	ECS::ECSObject* DuplicateECSObject(ECS::Entity root, bool includeChildren = true);
	bool SaveECSObjectJsonFile(ECS::Entity root, const std::string& filename, bool includeChildren = true);
	ECS::ECSObject* LoadECSObjectJsonFile(const std::string& filename, ECS::Entity* outRoot = nullptr);

	// DLL側ECSコンポーネントが未登録の状態でLoadJsonされた場合、
	// JSONを一時保持して、HotReload DLL読込後に復元する。
	void ResolvePendingECSComponents();
	size_t GetPendingECSComponentLoadCount() const { return m_pendingECSComponentLoads.size(); }

	virtual void SaveData(Json& json) { void(); }	// シーン固有データの保存。
	virtual void LoadData(Json& json) { void(); }	// シーン固有データの読み込み。

	// SceneFactoryから設定される実行時メタ情報。
	// DLL由来Sceneかどうか、SceneSwitch表示名、アンロード時の安全判定に使う。
	void SetSceneRegistrationInfo(SceneId id, uint64_t ownerId, std::string key, std::string label, std::string category)
	{
		m_sceneRuntimeId = id;
		m_sceneOwnerId = ownerId;
		m_sceneKey = std::move(key);
		m_sceneLabel = std::move(label);
		m_sceneCategory = std::move(category);
	}
	SceneId GetSceneRuntimeId() const { return m_sceneRuntimeId; }
	uint64_t GetSceneOwnerId() const { return m_sceneOwnerId; }
	const std::string& GetSceneKey() const { return m_sceneKey; }
	const std::string& GetSceneLabel() const { return m_sceneLabel; }
	const std::string& GetSceneCategory() const { return m_sceneCategory; }

	// HotReload DLL側で new されたSceneを、同じDLL側の destroy 関数で解放するためのフック。
	// std::unique_ptr<BaseScene> の default_delete で消すと、Debug/Release差やDLL境界で
	// STLデバッグイテレータ/CRTヒープが壊れて、ビルド反映時に _Pnext == 0xFFFFFFFFFFFFFFFF で落ちることがある。
	void SetExternalDestroyFn(ExternalDestroyFn fn) noexcept { m_externalDestroyFn = fn; }
	ExternalDestroyFn TakeExternalDestroyFn() noexcept
	{
		ExternalDestroyFn fn = m_externalDestroyFn;
		m_externalDestroyFn = nullptr;
		return fn;
	}

	void SaveJson();	// Jsonへ保存する。
	void LoadJson();	// Jsonから読み込む。
	bool SaveJsonFile(const std::string& filename);	// 指定ファイルへ保存する。PlayMode一時退避などで使う。
	bool LoadJsonFile(const std::string& filename);	// 指定ファイルから読み込む。PlayMode停止時の復元などで使う。

	// Editor Undo / Redo 用。Data/Scene/*.jsonへ書き出さず、現在Sceneをメモリ上のJSONとして退避・復元する。
	// Scene全体版はPlayMode復元や手動保存に近い重い経路なので、通常のUndoでは下の対象単位版を使う。
	Json CaptureEditorJsonSnapshot();
	bool RestoreEditorJsonSnapshot(const Json& json, bool clearGlobalPhysics = true);

	// F5 Play開始時の高速経路。Scene/Entity/GPUリソースを破棄せず、
	// 編集時Snapshotと同じ構造であることを確認してRuntime状態とPhysicsだけを初期化する。
	// 構造が一致しない場合はfalseを返し、呼び出し側が従来のScene再生成へフォールバックする。
	bool PreparePlayModeFromEditorSnapshot(const Json& json, bool warmRestart = false);
	// Play停止専用。構造を維持し、重いComponentは値が変わった物だけ復元する。
	// 次のF5でTerrain/GPU/Bullet Runtimeをそのまま再利用できる状態を保つ。
	bool RestorePlayModeEditorSnapshot(const Json& json, bool heavyEditorDataUnchanged = false);
	// Play停止時・同一Scene再読込用。構造が同じなら既存Entity/描画リソースを再利用して復元する。
	bool RestoreEditorJsonSnapshotInPlace(const Json& json, bool clearGlobalPhysics = true);

	// 軽量Undo/Redo用。現在選択中の1 GameObject / 1 ECS Entityだけを退避・復元する。
	// 大量のObject/ECSがあるSceneでも、クリックやDragのたびにScene全体をJSON化しないため固まりにくい。
	Json CaptureEditorGameObjectSnapshot(GameObject* obj);
	bool RestoreEditorGameObjectSnapshot(GameObject* obj, const Json& json);
	Json CaptureEditorECSObjectSnapshot(ECS::Entity entity);
	bool RestoreEditorECSObjectSnapshot(ECS::Entity entity, const Json& json);

	// Undo/Redo の構造変更用。値変更は上の対象単位Snapshot、生成/削除/複製は下のCommand系で扱う。
	GameObject* CreateEditorGameObject(const std::string& typeKey);
	GameObject* RestoreEditorGameObjectSnapshotAsNew(const Json& json);
	bool DeleteEditorGameObject(GameObject* obj, Json* outSnapshot = nullptr);
	ECS::ECSObject* RestoreEditorECSObjectSetSnapshot(const Json& json, ECS::Entity* outRoot = nullptr);
	bool DeleteEditorECSObject(ECS::Entity root, bool includeChildren, Json* outSnapshot = nullptr);

	// エディタ用。通常Save/Loadが参照するScene JSONの現在値。
	const std::string& GetSceneJsonFilename() const { return m_saveLoad.GetFilename(); }
	void SetSceneJsonFilename(const std::string& filename) { m_saveLoad.SetFilename(filename); }

	// SceneManagerの遷移演出用。通常Sceneとは別Worldとして読むため、PhysicsWorldをクリアしない設定を指定できる。
	bool LoadJsonFile(const std::string& filename, bool clearGlobalPhysics);

protected:
	SaveLoad m_saveLoad;

	struct PendingUpload
	{
		std::shared_ptr<GameObject> obj;
		uint64_t uploadFence = 0; // Dx12Device::EndUploadBatch() が通知したアップロードフェンス値。
	};

	struct PendingECSComponentLoad
	{
		ECS::Entity entity{};
		std::string type;
		Json data = Json::object();
	};

	std::vector<std::shared_ptr<GameObject>> m_gameObjects;
	std::deque<std::shared_ptr<GameObject>> m_pendingInit;
	std::deque<PendingUpload> m_pendingUpload;
	std::vector<ECS::ECSObject> m_ecsGameObjects;
	std::vector<PendingECSComponentLoad> m_pendingECSComponentLoads;

	ECS::World m_ecs;
	ECS::SystemPhaseMask m_globallyStoppedUpdatePhases = ECS::SystemPhaseMask_None;
	std::array<uint32_t, static_cast<size_t>(ECS::SystemPhase::Count)> m_globalUpdateStopRefCounts{};

	SceneId m_sceneRuntimeId = kDefaultSceneId;
	uint64_t m_sceneOwnerId = 0;
	std::string m_sceneKey;
	std::string m_sceneLabel;
	std::string m_sceneCategory;

	ExternalDestroyFn m_externalDestroyFn = nullptr;

private:
	struct IncrementalRuntimeLoadState;
	std::unique_ptr<IncrementalRuntimeLoadState> m_incrementalRuntimeLoad;
	bool BeginIncrementalRuntimeLoad(std::shared_ptr<const SceneRuntimeCache> cache, bool clearGlobalPhysics, bool runInitializationPass);
	bool StepIncrementalRuntimeLoadStage(IncrementalRuntimeLoadState& s);
	void QueueIncrementalEntityComponents(IncrementalRuntimeLoadState& s, const SceneRuntimeEntity& saved, ECS::Entity e);

	Json m_pendingSceneJsonExternalState = Json::object();
	bool m_hasPendingSceneJsonExternalState = true;
	ECS::SystemPhaseMask AddGlobalUpdateStopRefs(ECS::SystemPhaseMask phases);
	ECS::SystemPhaseMask ReleaseGlobalUpdateStopRefs(ECS::SystemPhaseMask phases);
	void ForceClearGlobalUpdateStopRefs(ECS::SystemPhaseMask phases);

	// Scene復元・ECS Object生成後のdt=0更新。ゲームイベントや停止ノードを発火させない。
	void RunECSInitializationPass();
	Json BuildSceneJsonSnapshot();
	bool CanApplySceneJsonSnapshotInPlace(const Json& json);
	// ApplySceneJsonSnapshotInPlace の段階。
	std::unordered_map<uint64_t, ECS::Entity> RestoreEcsObjectsInPlace(const Json& ecsArray,
		const std::vector<ECS::ECSObject*>& liveObjects, bool skipHeavyStaticComponents, bool skipUnchangedHeavyComponents);
	void RemapInPlaceEcsParents(const std::vector<ECS::ECSObject*>& liveObjects,
		const std::unordered_map<uint64_t, ECS::Entity>& entityRemap);
	bool ApplySceneJsonSnapshotInPlace(
		const Json& json,
		bool clearGlobalPhysics,
		bool resetEditorHistory,
		bool skipHeavyStaticComponents,
		bool runInitializationPass = true,
		bool skipUnchangedHeavyComponents = false);
	bool ApplySceneJsonSnapshot(const Json& json, bool clearGlobalPhysics = true, bool runInitializationPass = true);
	// ApplySceneJsonSnapshot の段階。EcsLoadPlan は BaseScene.cpp 内で定義する読み込み作業データ。
	struct EcsLoadPlan;
	void PrepareForFullSceneLoad(const Json& json, bool clearGlobalPhysics);
	void ResetSceneContentForLoad();
	void LoadCompiledEcsEntities(const SceneRuntimeCache& cache);
	void StagePendingSceneJsonExternalState(const Json& json);
	void LoadSceneTopLevelData(const Json& json, const char* logTag);
	void LoadLegacyGameObjects(const Json& json);
	void LoadEcsObjects(const Json& ecsArray);
	void CreateEcsEntitiesForLoad(const Json& ecsArray, EcsLoadPlan& plan);
	void LoadEcsComponentGroups(EcsLoadPlan& plan, bool logSlowGroups);
	void RemapLoadedEcsParents(const EcsLoadPlan& plan);
	bool ApplyCompiledSceneRuntimeCache(const SceneRuntimeCache& cache, bool clearGlobalPhysics = true, bool runInitializationPass = true);
	bool SaveJsonImpl(SaveLoad& io, const std::string* filename);
	bool LoadJsonImpl(SaveLoad& io, const std::string* filename, bool clearGlobalPhysics = true);
};
