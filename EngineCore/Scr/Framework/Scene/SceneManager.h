#pragma once
#include <memory>
#include <cstdint>
#include <vector>
#include <utility>
#include <future>
#include <atomic>
#include <string>

#include "Framework/Core/EngineCoreAPI.h"

#include "SceneId.h"
#include "BaseScene.h"
#include "SceneFactory.h"
#include "SceneTransitionRuntimeState.h"

class Dx12Device;
class StandardShader;
class ModelData;

enum class SceneTransitionType
{
	Cut = 0,
	FadeBlack = 1,
	FadeWhite = 2,
};

struct ENGINECORE_API SceneTransitionDesc
{
	SceneTransitionType type = SceneTransitionType::FadeBlack;
	float fadeOutSeconds = 0.35f;
	float minLoadingSeconds = 0.05f;
	float fadeInSeconds = 0.35f;
	bool asyncCpuLoad = true;
	bool pauseSimulation = true;
	bool showLoadingBar = true;
	std::string loadingText = "Loading...";

	// true の場合だけ SceneManager 標準の黒/白フェードを ImGui 最前面に重ねる。
	// flw/tra/lod などのカスタム遷移演出とは別扱い。
	// false にしても flowSceneJsonPath / transitionSceneJsonPath / loadingSceneJsonPath は更新・描画される。
	bool drawStandardFadeOverlay = true;

	// 遷移全体を1つのScene JSONで作る専用Scene。
	// Data/SceneTransition/Flow/flw_*.json を指定すると、FadeOut / Loading / Switching / FadeIn の
	// 全フェーズで同じWorldを更新・描画し続ける。
	// 「遷移 + ロード」を1つの演出として作りたい場合はこれを使う。
	std::string flowSceneJsonPath;

	// 遷移演出用の専用Scene JSON。
	// Data/SceneTransition/Transition/tra_*.json を指定すると、主にFadeOut側の演出として使う。
	std::string transitionSceneJsonPath;
	// ロード中演出用の専用Scene JSON。
	// Data/SceneTransition/Loading/lod_*.json を指定すると、Loading/Switching側の演出として使う。
	std::string loadingSceneJsonPath;
	bool transitionSceneDraw3D = true;
	bool transitionSceneDraw2D = true;

	// true の場合、LoadingWorldをFadeIn中も描画する。
	// これにより「Scene -> Loading」は作れるが「Loading -> Scene」の抜け演出が作れない問題を避ける。
	bool keepLoadingSceneThroughFadeIn = true;

	// true の場合、該当フェーズの規定時間が終わっても自動進行せず、
	// SceneTransition.FadeOutAdvance / SceneTransition.LoadingAdvance が呼ばれるまで待つ。
	// waitForFadeOutSignal: FadeOut完了後にLoadingへ進むタイミングを演出側が決める。
	// waitForLoadingSignal: ロード完了後に本編Sceneへ切り替えるタイミングを演出側が決める。
	bool waitForFadeOutSignal = false;
	bool waitForLoadingSignal = false;

	// true の場合、FadeIn時間が終わっても tra/lod/flw World を即破棄せず、
	// SceneTransition.Finish ノード / SignalTransitionFinish() が呼ばれるまで描画・更新を続ける。
	// 1枚絵スライドのように「新Scene表示後も演出を最後まで流したい」場合に使う。
	bool waitForFinishSignal = false;

	// true の場合、tra/lod/flw を「独立した遷移ステージ」として扱い、
	// 本編Sceneを背面に描かない。黒背景だけのLoading画面向け。
	// アイリスのように現在/次のSceneを背面に見せる演出では false にする。
	bool isolateTransitionScene = false;

	// isolateTransitionScene=true の時、背景は描画RTのクリア色(黒)になる。
};

class ENGINECORE_API SceneManager
{
public:
	SceneManager() = default;

	// シーン管理を初期化する。
	bool Init();
	void Term();

	// 起動時に最初に読み込むSceneId。Application::Init()で Init() を呼ぶ前に設定する。
	void SetStartupSceneId(SceneId id) { m_startupSceneId = id; }
	SceneId GetStartupSceneId() const { return m_startupSceneId; }

	// Reuse the previous process' most recently loaded Scene asset list. This only performs
	// read-only OS file-cache warmup on a worker thread and is safe before SceneManager::Init().
	void StartColdStartupAssetWarmup();

	// Queue immutable ModelData collider BVH preparation on the low-priority worker.
	// Safe to call repeatedly; duplicate ModelData is de-duplicated by the queue.
	void RequestStaticColliderWarmup(const std::shared_ptr<ModelData>& modelData, bool highPriority = true);

	// 現在のシーンを更新する。
	void Update();
	void Draw();

	void DrawMotionVectors();

	void PreDraw();

	void DrawSprite();

	// SceneTransition専用Worldの描画。
	// DrawTransitionScene3DはApplicationのStandardShader Begin/End内で呼ぶ。
	// DrawTransitionSceneSpriteはSprite2D Begin/End内で呼ぶ。
	void DrawTransitionScene3D();
	void DrawTransitionSceneSprite();
	// SceneTransition専用WorldのExportToEditor描画。
	// Irisなど、Sprite2DではなくGameScreen上のImGuiオーバーレイで描く演出用。
	void ExportTransitionSceneToEditor();

	// 現在フレームで本編Sceneを描くべきか。
	// Loading/Switching中は旧Sceneを必ず隠し、FadeInへ入って新Sceneの差し替えが
	// 完了してから本編描画を再開する。Isolated TransitionWorldのFadeOutも本編を隠す。
	bool ShouldDrawMainSceneLayer() const;
	bool IsTransitionVisualSceneRequested() const;
	bool IsTransitionVisualSceneActive() const;

	// ImGui最終描画前に呼ぶ。F1非表示中でも暗転/ロードバーだけは出す。
	void DrawTransitionOverlayImGui();

	// 生成済みシーンへ即時変更する。
	void ChangeScene(ScenePtr newScene);
	void ChangeScene(std::unique_ptr<BaseScene> newScene);

	// SceneId を指定して即時変更する。DLL由来Sceneをアンロード前に退避するときにも使う。
	bool ChangeSceneImmediate(SceneId id);
	// 同じSceneIdを使い、読み込むScene JSONだけを差し替えて即時変更する。
	bool ChangeSceneImmediateWithJson(SceneId id, const std::string& sceneJsonPath);

	// DLLアンロード前に、そのDLLが所有するSceneインスタンスをすべて破棄する。
	bool ReleaseScenesOwnedBy(uint64_t ownerId, SceneId fallbackId = kDefaultSceneId, bool createFallbackScene = true);
	// HotReload DLLをFreeLibraryする前に、遅延破棄中のSceneや切替待ちSceneを
	// その場で破棄する。pending側にDLL由来のGameObject/ECSが残ると、
	// 後フレームの破棄時にアンロード済みDLLのデストラクタへ飛ぶため。
	void PreparePendingScenesForHotReloadUnload();


	// SceneId を指定してシーンを変更する。
	void ChangeScene(SceneId id);
	// 同じSceneIdを使い、読み込むScene JSONだけを差し替えてシーンを変更する。
	void ChangeSceneWithJson(SceneId id, const std::string& sceneJsonPath);

	// 次フレーム以降にシーン変更を予約
	void RequestChangeScene(SceneId id);
	void RequestChangeScene(SceneId id, const SceneTransitionDesc& desc);
	void RequestChangeSceneWithJson(SceneId id, const std::string& sceneJsonPath);
	void RequestChangeSceneWithJson(SceneId id, const std::string& sceneJsonPath, const SceneTransitionDesc& desc);
	void RequestChangeSceneCut(SceneId id);
	void RequestChangeSceneCutWithJson(SceneId id, const std::string& sceneJsonPath);

	// 遷移演出用World / NodeGraphから呼ぶ進行シグナル。
	// waitForFadeOutSignal=true のFadeOut待機中ならLoadingへ、
	// LoadingAdvanceはFadeOut中の先行通知もラッチし、Loading準備完了後にScene切替へ進ませる。
	void SignalTransitionFadeOutAdvance();
	void SignalTransitionLoadingAdvance();
	bool IsTransitionWaitingForSignal() const;
	bool IsTransitionWaitingForFadeOutSignal() const;
	bool IsTransitionWaitingForLoadingSignal() const;

	// FadeIn後に遷移演出Worldを破棄してよいことを通知する。
	// waitForFinishSignal=true の場合、これが来るまで flw/tra/lod の更新・描画を継続する。
	void SignalTransitionFinish();
	bool IsTransitionWaitingForFinishSignal() const;
	// Custom transition worlds wait for the new Scene to complete covered PreDraw passes.
	bool IsTransitionFadeInVisualReady() const;
	// Renderer側でTerrainなどScene固有GPUリソースが「実際に描画可能」になったことを通知する。
	// FadeInはこの通知がReadyになるまで完全に閉じたまま維持する。
	void ReportCurrentSceneVisualResourcesReady(const ECS::World* world, bool ready);
	// StageStartなど、画面に見せる演出を開始してよい状態か。Terrain/Camera/Fog等が
	// 揃う前に開始Signalを流して見渡し演出だけ先行するのを防ぐ。
	bool IsCurrentScenePresentationReady(const ECS::World* world) const;
	// 草の配置など、Scene固有で「見せる前に済ませたい準備」が続いている間、毎フレーム呼ぶ。
	// 呼ばれてから holdSeconds の間（呼び続ければ延長）、FadeIn と開始演出（IsCurrentScenePresentationReady）を待たせる。
	// 初回起動でキャッシュを作る間もロード画面のまま待ち、開始演出が途中で止まったり、草が後から生えたりしないようにする。
	// 壊れた準備で永久に閉じ込めないよう、Sceneごとに最初の要求から kPresentationHoldMaxSeconds で打ち切る。
	void HoldCurrentScenePresentation(const ECS::World* world, float holdSeconds);
	// progress01 に準備の進み具合（0..1）を渡すと、待っている間のロードバーをそれに合わせて進める。
	void HoldCurrentScenePresentation(const ECS::World* world, float holdSeconds, float progress01);
	bool IsCurrentScenePresentationHeld() const;
	// FadeIn に入ったが本編をまだ見せられず、ロード画面のまま待っているか（遷移演出がロード表示を続けるのに使う）。
	bool IsTransitionFadeInHolding() const;
	// WorldTravelのような複合演出が、最初のIrisOut後だけ元Worldを隠すための一時制御。
	// Loading/Switching/FadeInの通常制御はSceneManager側を優先する。
	void SetTransitionMainSceneSuppressed(bool suppressed);

	SceneId GetCurrentSceneId() const { return m_currentSceneId; }
	const std::string& GetCurrentSceneJsonPath() const { return m_currentSceneJsonPath; }
	// 現在Sceneの中身をLoadJsonFileで別JSONへ差し替えた時、そのJSONをF5/Save/NodeGraphでも
	// 継続して使う正式なsource pathとして採用する。Scene再生成は行わない。
	bool AdoptCurrentSceneJsonPath(const BaseScene* scene, const std::string& sceneJsonPath);
	std::string GetDefaultSceneJsonPath(SceneId id) const;
	bool IsSwitching() const { return m_switchState != AsyncSwitchState::None || m_transitionPhase != TransitionPhase::None; }
	// 計測・デバッグ表示用。0=None, 1=FadeOut, 2=Loading, 3=Switching, 4=FadeIn。
	// 1 と 4 は幕が動いている（画面に見えている）間、2 と 3 は完全に覆われている間。
	int GetTransitionPhaseIndex() const { return static_cast<int>(m_transitionPhase); }
	// Scene切替/即時ロード/旧Scene遅延破棄など、D3D12リソースの生成・破棄が重なりやすい期間。
	// ImGui 1.92+ の動的FontAtlas Texture更新は内部で別CommandListを即時実行するため、
	// この期間だけImGui側のTexture作成/更新を延期し、シーン側のUpload/破棄と衝突させない。
	bool IsSceneResourceMutationInProgress() const;
	// 遷移演出がまだ本編入力を受け付けるべきでない間、現在Scene側のMouse/Collision2D入力だけを止める。
	bool ShouldBlockInputForWorld(const ECS::World* world) const;
	uint64_t GetSceneChangeSerial() const { return m_sceneChangeSerial; }
	// 現在SceneのJSON内容を同じSceneインスタンス内で読み直した時も、
	// NodeGraphのSceneStage開始判定から見ると新しい実行開始点として扱う。
	void NotifyCurrentSceneContentReloaded(const BaseScene* scene);
	// 表示用のロードバーの値（読み込み 0..60%、見せる前の準備 60..100%、戻らない）。
	float GetSceneLoadingProgress() const;
	// 内部の節目の値そのまま（FadeOut 0..0.2、読み込み 0.2..0.86、構築 0.86..0.95、アップロード 0.95..1）。
	float GetRawSceneLoadingProgress() const;

	struct CpuProfile
	{
		double totalUpdateMs = 0.0;
		double preUpdateMs = 0.0;
		double updateMs = 0.0;
		double postUpdateMs = 0.0;
		double physicsStepMs = 0.0;
	};
	const CpuProfile& GetLastCpuProfile() const { return m_lastCpuProfile; }

	// Update Control API。現在Sceneの更新を直接制御する。
	void StopAllGameUpdates(ECS::SystemPhaseMask phases = BaseScene::kGameUpdatePhaseMask) { if (m_currentScene) m_currentScene->StopAllGameUpdates(phases); }
	void ResumeAllGameUpdates(ECS::SystemPhaseMask phases = BaseScene::kGameUpdatePhaseMask) { if (m_currentScene) m_currentScene->ResumeAllGameUpdates(phases); }
	void RestorePreviousGameUpdates(ECS::SystemPhaseMask phases = BaseScene::kGameUpdatePhaseMask) { if (m_currentScene) m_currentScene->RestorePreviousGameUpdates(phases); }
	void RunOnlyEntity(ECS::Entity e, ECS::SystemPhaseMask phases = BaseScene::kGameUpdatePhaseMask) { if (m_currentScene) m_currentScene->RunOnlyEntity(e, phases); }
	void RunOnlyGameObject(GameObject* obj, ECS::SystemPhaseMask phases = BaseScene::kGameUpdatePhaseMask) { if (m_currentScene) m_currentScene->RunOnlyGameObject(obj, phases); }
	void AllowEntityDuringGlobalStop(ECS::Entity e, ECS::SystemPhaseMask phases = BaseScene::kGameUpdatePhaseMask) { if (m_currentScene) m_currentScene->AllowEntityDuringGlobalStop(e, phases); }
	void AllowGameObjectDuringGlobalStop(GameObject* obj, ECS::SystemPhaseMask phases = BaseScene::kGameUpdatePhaseMask) { if (m_currentScene) m_currentScene->AllowGameObjectDuringGlobalStop(obj, phases); }
	void StopEntity(ECS::Entity e, ECS::SystemPhaseMask phases = BaseScene::kGameUpdatePhaseMask) { if (m_currentScene) m_currentScene->StopEntity(e, phases); }
	void ResumeEntity(ECS::Entity e, ECS::SystemPhaseMask phases = BaseScene::kGameUpdatePhaseMask) { if (m_currentScene) m_currentScene->ResumeEntity(e, phases); }
	void StopGameObject(GameObject* obj, ECS::SystemPhaseMask phases = BaseScene::kGameUpdatePhaseMask) { if (m_currentScene) m_currentScene->StopGameObject(obj, phases); }
	void ResumeGameObject(GameObject* obj, ECS::SystemPhaseMask phases = BaseScene::kGameUpdatePhaseMask) { if (m_currentScene) m_currentScene->ResumeGameObject(obj, phases); }

	// NodeGraphなど、Play中だけ有効なUpdate Control。シーン保存用のupdateMaskは変更しない。
	void RuntimeStopAllGameUpdates(ECS::SystemPhaseMask phases = BaseScene::kGameUpdatePhaseMask) { if (m_currentScene) m_currentScene->RuntimeStopAllGameUpdates(phases); }
	void RuntimeRestorePreviousGameUpdates(ECS::SystemPhaseMask phases = BaseScene::kGameUpdatePhaseMask) { if (m_currentScene) m_currentScene->RuntimeRestorePreviousGameUpdates(phases); }
	void RuntimeResumeAllGameUpdates(ECS::SystemPhaseMask phases = BaseScene::kGameUpdatePhaseMask) { if (m_currentScene) m_currentScene->RuntimeResumeAllGameUpdates(phases); }
	void RuntimeRunOnlyEntity(ECS::Entity e, ECS::SystemPhaseMask phases = BaseScene::kGameUpdatePhaseMask) { if (m_currentScene) m_currentScene->RuntimeRunOnlyEntity(e, phases); }
	void RuntimeRunOnlyGameObject(GameObject* obj, ECS::SystemPhaseMask phases = BaseScene::kGameUpdatePhaseMask) { if (m_currentScene) m_currentScene->RuntimeRunOnlyGameObject(obj, phases); }
	void RuntimeAllowEntityDuringGlobalStop(ECS::Entity e, ECS::SystemPhaseMask phases = BaseScene::kGameUpdatePhaseMask) { if (m_currentScene) m_currentScene->RuntimeAllowEntityDuringGlobalStop(e, phases); }
	void RuntimeAllowGameObjectDuringGlobalStop(GameObject* obj, ECS::SystemPhaseMask phases = BaseScene::kGameUpdatePhaseMask) { if (m_currentScene) m_currentScene->RuntimeAllowGameObjectDuringGlobalStop(obj, phases); }
	void RuntimeStopEntity(ECS::Entity e, ECS::SystemPhaseMask phases = BaseScene::kGameUpdatePhaseMask) { if (m_currentScene) m_currentScene->RuntimeStopEntity(e, phases); }
	void RuntimeResumeEntity(ECS::Entity e, ECS::SystemPhaseMask phases = BaseScene::kGameUpdatePhaseMask) { if (m_currentScene) m_currentScene->RuntimeResumeEntity(e, phases); }
	void RuntimeStopGameObject(GameObject* obj, ECS::SystemPhaseMask phases = BaseScene::kGameUpdatePhaseMask) { if (m_currentScene) m_currentScene->RuntimeStopGameObject(obj, phases); }
	void RuntimeResumeGameObject(GameObject* obj, ECS::SystemPhaseMask phases = BaseScene::kGameUpdatePhaseMask) { if (m_currentScene) m_currentScene->RuntimeResumeGameObject(obj, phases); }
	void ResetRuntimeUpdateControl() { if (m_currentScene) m_currentScene->ResetRuntimeUpdateControl(); }
	bool AreGameUpdatesStopped() const { return m_currentScene && m_currentScene->IsGameplaySimulationStopped(); }


	std::vector<std::shared_ptr<GameObject>>& GetGameObjects()
	{
		static std::vector<std::shared_ptr<GameObject>> empty;
		return m_currentScene ? m_currentScene->GetGameObjects() : empty;
	}

	// エディター用の現在シーン取得。
	BaseScene* GetCurrentScene() { return m_currentScene.get(); }
	const BaseScene* GetCurrentScene() const { return m_currentScene.get(); }

	// エディター用の ECS オブジェクト一覧取得。
	std::vector<ECS::ECSObject>& GetECSGameObjects()
	{
		static std::vector<ECS::ECSObject> empty;
		return m_currentScene ? m_currentScene->GetECSGameObjects() : empty;
	}


private:
	// Scene切替・Scene内容の読み直しをまとめて記録する。
	// フレームをまたいで保持しているRuntime判定のうち、
	// 前Sceneの座標や描画結果に依存するものはここで無効化する。
	void BumpSceneChangeSerial();
	void ProcessPendingDestroys();
	void ProcessColdStartupGpuWarmup();
	void ApplySceneRequest();
	// ApplySceneRequest の段階 (Scene 切替の状態機械)。Step* は次の段階へ進んだら true。
	bool StepSwitchWaitGpuSafe();
	bool InitPendingScene(ScenePtr next);
	bool StepSwitchBuildScene();
	bool IsPendingUploadComplete();
	void StepSwitchWaitUpload();
	bool IsReadyToStartSceneSwitch();
	void StartFadeOut();
	void StartSceneSwitch();
	void BeginSwitchWaitUpload();
	void ResetSwitchWaitTracking();
	void RestorePhysicsDebugAfterSwitch();
	void EnterFadeInAfterSwitch();
	void AbortSceneSwitch();
	// 現在の Scene を差し替え、共有の描画状態とシリアルを新 Scene 用に更新する。
	void PublishCurrentScene(ScenePtr scene, SceneId id, const std::string& sceneJsonPath);
	void UpdateTransition(float dt);
	// UpdateTransition の各段。
	void UpdateTransitionFadeOut(float dt);
	bool UpdateTransitionLoading(float dt);
	void UpdateTransitionFadeIn(float dt);
	void FinishTransition();
	void StartAsyncSceneLoad(SceneId id, const std::string& sceneJsonPath);
	void FinishAsyncSceneLoadIfNeeded();
	void CancelAsyncSceneLoad(bool waitForFinish);
	void LoadTransitionRuntimeScenes();
	void ReleaseTransitionRuntimeScenes();
	void UpdateTransitionRuntimeScene(float dt);
	BaseScene* GetActiveTransitionRuntimeScene();
	const BaseScene* GetActiveTransitionRuntimeScene() const;
	bool LoadRuntimeSceneJson(ScenePtr& outScene, const std::string& jsonPath, const char* logTag);
	void PublishTransitionRuntimeState() const;
	void CancelStuckSceneSwitch(const char* reason);
	std::string MakeSceneJsonPath(SceneId id, const std::string& sceneJsonPath = std::string()) const;
	SceneId ResolveAvailableSceneId(SceneId preferred) const;
	bool ChangeSceneImmediateImpl(SceneId id, const std::string& sceneJsonPath);

private:
	struct PendingDestroy
	{
		ScenePtr scene;
		UINT64 fenceValue = 0;
	};

	ScenePtr    m_currentScene;
	std::vector<PendingDestroy> m_pendingDestroys;
	// Scene Init中のUploadQueue fenceで待つ破棄。通常のFrame fenceとは別管理する。
	std::vector<PendingDestroy> m_pendingUploadDestroys;

	enum class AsyncSwitchState
	{
		None,
		WaitGpuSafe,
		BuildScene,
		WaitUpload
	};
	AsyncSwitchState m_switchState = AsyncSwitchState::None;

	enum class TransitionPhase
	{
		None,
		FadeOut,
		Loading,
		Switching,
		FadeIn
	};
	TransitionPhase m_transitionPhase = TransitionPhase::None;
	SceneTransitionDesc m_transitionDesc{};
	ScenePtr m_flowRuntimeScene;
	ScenePtr m_transitionRuntimeScene;
	ScenePtr m_loadingRuntimeScene;
	bool m_transitionRuntimeScenesLoaded = false;
	bool m_fadeOutAdvanceSignaled = false;
	bool m_loadingAdvanceSignaled = false;
	bool m_finishSignaled = false;
	uint64_t m_finishWaitStartTick = 0;
	bool m_finishWaitWarned = false;
	float m_transitionTimer = 0.0f;
	float m_transitionAlpha = 0.0f;
	float m_loadingProgress = 0.0f;
	uint32_t m_inputSuppressFrames = 0;
	// 新SceneのTransform/Fog/Light/NodeGraphが最初の描画へ揃うまでFadeInを完全遮蔽する。
	uint32_t m_fadeInVisualWarmupFrames = 0;
	// Number of actual Current Scene PreDraw passes completed since entering FadeIn.
	uint32_t m_fadeInPreparedDrawFrames = 0;
	// Terrain Direct Atlas/Weight Map等、BaseSceneのpending queueだけでは判定できない
	// Renderer固有リソースの準備状態。Scene差し替えごとに必ずリセットする。
	bool m_currentSceneVisualResourcesReported = false;
	bool m_currentSceneVisualResourcesReady = false;
	// HoldCurrentScenePresentation の状態（GetTickCount64 の ms）。Scene差し替えごとにリセットする。
	uint64_t m_presentationHoldUntilTick = 0;
	uint64_t m_presentationHoldStartTick = 0;
	// FadeIn でロード画面のまま待っている時間（長く待つ時だけ「NOW LOADING」を出すため）。
	float m_fadeInHoldSeconds = 0.0f;
	// HoldCurrentScenePresentation で最後に報告された準備の進み具合（-1 は報告なし）。
	float m_presentationHoldProgress = -1.0f;
	// 表示用ロードバーが戻らないようにする下限。遷移の外（None）と FadeOut 開始でリセットする。
	mutable float m_loadingBarFloor = 0.0f;
	// Custom transition flow may hide the outgoing main scene only after its first cover closes.
	bool m_transitionMainSceneSuppressed = false;

	struct AsyncLoadResult
	{
		bool success = false;
		SceneId sceneId = kDefaultSceneId;
		std::string jsonPath;
		std::shared_ptr<const Json> json;
		std::string errorMessage;
	};
	std::future<AsyncLoadResult> m_asyncLoadFuture;
	// Cancel 後もバックグラウンドジョブが安全に進捗を書けるよう、SceneManager本体から寿命を分離する。
	std::shared_ptr<std::atomic<float>> m_asyncLoadProgress = std::make_shared<std::atomic<float>>(0.0f);
	bool m_asyncLoadStarted = false;
	bool m_asyncLoadConsumed = false;
	// Cut/Editor loads do not enter TransitionPhase::Loading, so keep an independent
	// wall-clock start time to prevent an I/O worker from leaving the editor stuck forever.
	uint64_t m_asyncLoadStartTick = 0;

	UINT64 m_switchSafeFence = 0;
	uint64_t m_switchWaitGpuSafeStartTick = 0;
	uint64_t m_switchWaitUploadStartTick = 0;
	bool m_switchWaitGpuSafeWarned = false;
	bool m_switchWaitUploadWarned = false;
	ScenePtr m_pendingScene;
	UINT64 m_pendingUploadFence = 0;
	// Play中のScene切替では、旧Sceneをまだ更新している間にPhysicsWorldをClearすると
	// 旧Colliderが再構築される。実際のScene swap直前までClearを遅延する。
	bool m_deferredPhysicsResetForPendingScene = false;
	SceneId m_pendingSceneId = kDefaultSceneId;
	SceneId m_currentSceneId = kDefaultSceneId;
	SceneId m_startupSceneId = kDefaultSceneId;
	uint64_t m_sceneChangeSerial = 0;
	std::string m_pendingSceneJsonPath;
	std::string m_currentSceneJsonPath;


	SceneId m_nextSceneId = kDefaultSceneId;
	std::string m_nextSceneJsonPath;
	bool    m_hasSceneRequest = false;
	bool    m_prevPhysicsDebug = false;
	bool    m_forcePhysicsDebugOff = false;
	CpuProfile m_lastCpuProfile{};
	uint32_t m_coldGpuWarmupDelayFrames = 12u;



public:
	static SceneManager& Instance();

};
