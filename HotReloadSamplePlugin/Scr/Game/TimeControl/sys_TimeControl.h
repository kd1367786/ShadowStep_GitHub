#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Scr/Game/Player/cmp_Player.h"
#include "Scr/Game/TimeControl/cmp_TimeController.h"
#include "Scr/Game/TimeControl/cmp_TimeRewindable.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"
#include "Framework/NodeGraph/NodeGraphSignalRegistry.h"

class Texture;
class SoundInstance;
namespace TimeControlRuntime { struct TimeDialViewport; }

namespace ECS
{
	class sys_TimeControl final : public ISystem
	{
	public:
		sys_TimeControl();
		~sys_TimeControl() override;

		bool RunsDuringTimePause() const override { return true; }
		bool RunsDuringTimeRewind() const override { return true; }
		SystemPhaseMask GetPhaseMask() const override
		{
			return PhaseBit(SystemPhase::PreUpdate)
				| PhaseBit(SystemPhase::PostUpdate)
				| PhaseBit(SystemPhase::Sprite2D)
				| PhaseBit(SystemPhase::ExportToEditor);
		}

		void PreUpdate(World& world, float dt) override;
		void PostUpdate(World& world, float dt) override;
		void DrawSprite2D(World& world) override;
		void ExportToEditor(World& world) override;

		void ClearHistory();
		bool HasRewindHistory() const;
		bool HasRewindAvailable(World& world) const;
		size_t GetRecordedSampleCount() const;

		// NodeGraphの演出境界から呼ぶ入力ゲート。Controllerが無い場合でもNode側のフローは停止しない。
		void ApplyManipulationInputGate(World& world, bool allowed, const char* reason);

	private:
		struct PlayerSnapshot
		{
			bool valid = false;
			bool grounded = false;
			bool hitWall = false;
			DirectX::XMFLOAT3 groundNormal{ 0.0f, 1.0f, 0.0f };
			DirectX::XMFLOAT3 wallNormal{ 0.0f, 0.0f, 0.0f };
			float wallContactTimer = 0.0f;
			float verticalVelocity = 0.0f;
			float lastGroundHitDistance = -1.0f;
			bool stableGroundYValid = false;
			float stableGroundY = 0.0f;
			int actionState = 0;
			int lastActionState = 0;
			bool actionStateInitialized = false;
			bool actionStateChanged = false;
			bool goal = false;
			bool shadow = true;
			float disappearanceGauge = 0.0f;
			bool gameOver = false;
			float shadowHitDistance = -1.0f;
			int shadowBlockedSamples = 0;
			int shadowTotalSamples = 0;
		};

		// ギミックのRuntime状態。
		// cmp_MovingWall: Transformだけ戻しても往復の位相が現在のままなので、
		//   通常時間へ戻った瞬間に元の位置へ飛ぶ。サイクル内経過秒も戻す。
		struct PropSnapshot
		{
			bool valid = false;
			bool movingWallValid = false;
			float movingWallCycleSeconds = 0.0f;
			float movingWallProgress01 = 0.0f;
			bool movingWallWaiting = false;
			bool movingWallFinished = false;
		};

		// ModelWorkのアニメーション再生位置。死亡・破壊モーションを逆再生するために使う。
		struct AnimationSnapshot
		{
			bool valid = false;
			int animationIndex = -1;
			float time = 0.0f;
			bool loop = true;
		};

		struct Snapshot
		{
			// このSnapshotと1つ前のSnapshotのゲーム進行時間差。
			// 描画FPS低下やFastForward中も、巻き戻し倍率を設定どおりに保つ。
			float recordedDeltaSeconds = 1.0f / 60.0f;
			bool transformValid = false;
			Math::Vector3 position{ 0.0f, 0.0f, 0.0f };
			Math::Vector3 rotation{ 0.0f, 0.0f, 0.0f };
			Math::Vector3 scale{ 1.0f, 1.0f, 1.0f };
			bool matrixMode = false;
			Math::Matrix localMatrix = Math::Matrix::Identity;
			PlayerSnapshot player{};
			bool linearVelocityValid = false;
			DirectX::XMFLOAT3 linearVelocity{ 0.0f, 0.0f, 0.0f };
			PropSnapshot prop{};
			AnimationSnapshot animation{};
		};

		struct TrackHistory
		{
			std::vector<Snapshot> samples;
			size_t capacity = 0;
			size_t writeIndex = 0;
			size_t count = 0;
			float totalRecordedSeconds = 0.0f;

			void EnsureCapacity(size_t newCapacity);
			void Push(Snapshot snapshot);
			bool PopLatest(Snapshot& out);
			bool PeekLatest(Snapshot& out) const;
			void TrimToDuration(float maxSeconds);
		};

		struct RecordOptions
		{
			bool transform = false;
			bool playerRuntime = false;
			bool rigidBodyVelocity = false;
			bool gimmickRuntime = false;
			bool animation = false;
		};

		struct PresetRewindState
		{
			Snapshot start{};
			Snapshot target{};
			float elapsedSeconds = 0.0f;
			float durationSeconds = 1.0f;
			int easeMode = 0;
			bool zeroRigidBodyVelocity = true;
			bool finished = false;
		};

		struct ActiveController
		{
			Entity entity{};
			cmp_TimeController* component = nullptr;
		};

		ActiveController FindController(World& world) const;

		// PreUpdate の段階。
		struct SessionBoundary
		{
			bool sceneContentReloaded = false;
			bool checkpointActive = false;
			bool checkpointChanged = false;
			std::string checkpointName;
		};
		SessionBoundary ObserveSessionBoundary();
		void StopForEditorMode(World& world, Entity controllerEntity, cmp_TimeController& controller);
		void SyncPlaySession(Entity controllerEntity, cmp_TimeController& controller, const SessionBoundary& boundary);
		void ApplyPendingTimeMode(World& world, Entity controllerEntity, cmp_TimeController& controller);
		bool StopForGoalIfReached(World& world, Entity controllerEntity, cmp_TimeController& controller);
		void UpdateRewindPlayback(World& world, Entity controllerEntity, cmp_TimeController& controller, float unscaledDt);
		void InitializePlayRuntime(cmp_TimeController& controller, bool preserveExistingRuntime);
		void OpenTimeDial(World& world, Entity controllerEntity, cmp_TimeController& controller);
		void CloseTimeDial(World& world, Entity controllerEntity, cmp_TimeController& controller, const char* reason, bool emitSignal = true);
		void StartAutomaticMode(World& world, Entity controllerEntity, cmp_TimeController& controller, int automaticMode);
		void StopAutomaticMode(World& world, Entity controllerEntity, cmp_TimeController& controller, const char* reason, bool emitSignal = true);
		void UpdateTimeDialInput(World& world, Entity controllerEntity, cmp_TimeController& controller);
		// UpdateTimeDialInput の段階。
		bool UpdateAutomaticCharge(World& world, Entity controllerEntity, cmp_TimeController& controller, bool rewindDown, bool fastForwardDown, float inputDt);
		static void BufferAutomaticRequests(cmp_TimeController& controller, bool rewind, bool fastForward);
		static void ClearAutomaticRequests(cmp_TimeController& controller);
		void LockTimeManipulation(World& world, Entity controllerEntity, cmp_TimeController& controller,
			const char* automaticStopStatus, const char* dialCloseStatus, const char* lockedStatus, bool alwaysApplyLockedState);
		void ToggleAutomaticMode(World& world, Entity controllerEntity, cmp_TimeController& controller, int automaticMode, const char* stopStatus);
		void UpdateRunningAutomaticMode(World& world, Entity controllerEntity, cmp_TimeController& controller,
			bool togglePressed, bool rewindPressed, bool fastForwardPressed, float inputDt);
		bool TryStartAutomaticMode(World& world, Entity controllerEntity, cmp_TimeController& controller, bool rewindPressed, bool fastForwardPressed);
		void UpdateManualDial(cmp_TimeController& controller);
		static void UpdateDialDrag(cmp_TimeController& controller, const TimeControlRuntime::TimeDialViewport& viewport);
		static void ApplyDialTimeFlow(cmp_TimeController& controller);
		void DrawTimeDialOverlay(World& world, const cmp_TimeController& controller) const;
		void DrawAutomaticModeOverlay(const cmp_TimeController& controller) const;
		void DrawStageGaugeHud(const cmp_TimeController& controller) const;
		// 時間操作の全画面演出。Textureではなくシェーダーで組み立てる。
		void UpdateTimeWarpPresentation(cmp_TimeController& controller, float unscaledDt) const;

		// 時間操作の音。全体の音程・音量・こもり（MyAudio::SetTimeMix）と、切り替えの効果音・操作中の環境音。
		// active=false の時は通常の音へなめらかに戻す。
		void UpdateTimeAudio(const cmp_TimeController* controller, float unscaledDt, bool active);
		void StopTimeAudioLoop();
		// 時間操作の効果音のイベントを、今のシーンの受信ノードへ送る（音はノードが出す）。
		void PlayTimeAudioOneShot(const ::Debug::NodeGraph::ProgramSignalHandle& event) const;
		void UpdateGaugeLowTick(cmp_TimeController& controller, float unscaledDt) const;
		float m_audioPitch = 0.0f;
		float m_audioVolume = 1.0f;
		float m_audioMuffle = 0.0f;
		float m_audioClock = 0.0f;
		int m_audioMode = 0;            // 0=通常 1=停止 2=巻き戻し 3=早送り
		int m_audioLoopMode = 0;
		float m_audioLoopFade = 0.0f;
		std::shared_ptr<::SoundInstance> m_audioLoop;
		int m_audioDialTickStep = 0;
		bool m_audioDialWasOpen = false;
		bool IsTimeWarpShaderReady() const;
		void UpdateGaugeAndMode(World& world, Entity controllerEntity, cmp_TimeController& controller, float unscaledDt);
		void EmitRuntimeSignals(World& world, Entity controllerEntity, cmp_TimeController& controller);
		void RecordTrackedEntities(World& world, const cmp_TimeController& controller, float recordedDeltaSeconds);
		Snapshot CaptureSnapshot(World& world, Entity entity, const RecordOptions& options) const;
		void BeginRewindSession(World& world, bool skipPlayerEntities);
		void EndRewindSession();
		Snapshot BuildPresetTargetSnapshot(const Snapshot& start, const cmp_TimeRewindable& rewindable) const;
		bool ApplyRewindStep(World& world, float stepSeconds);
		float ResolveNextRewindStepSeconds(float fallbackSeconds) const;
		static Snapshot InterpolatePresetSnapshot(const PresetRewindState& state, float normalizedTime);
		static float ApplyPresetEase(float t, int easeMode);
		static Math::Matrix BuildFreshWorldMatrix(World& world, Entity entity, const TransformComponent& transform, int depth = 0);
		static void ApplyPlayerSnapshot(cmp_Player& player, const PlayerSnapshot& snapshot);
		// ギミック / アニメーションの巻き戻し。Transformと同じstepで書き戻す。
		static void ApplyPropSnapshot(World& world, Entity entity, const PropSnapshot& snapshot);
		static void ApplyAnimationSnapshot(World& world, Entity entity, const AnimationSnapshot& snapshot);
		std::shared_ptr<Texture> ResolveDialUiTexture(const cmp_TimeController& controller) const;
		std::shared_ptr<Texture> ResolveAutomaticModeTexture(const cmp_TimeController& controller, bool rewind) const;
		std::shared_ptr<Texture> ResolveOptionalTexture(
			const std::string& requestedPath,
			std::shared_ptr<Texture>& texture,
			std::string& loadedPath) const;

		class WarpShaderHolder;
		std::unique_ptr<WarpShaderHolder> m_warpShader;

		std::unordered_map<Entity, TrackHistory, EntityHash> m_history;
		std::unordered_map<Entity, PresetRewindState, EntityHash> m_presetRewindStates;
		Entity m_activeControllerEntity{};
		// Snapshotを作る描画間隔と、その間に実際に進んだゲーム時間を分離する。
		// FastForward倍率を履歴へ二重に掛けないため、巻き戻し側は後者を消費する。
		float m_recordAccumulator = 0.0f;
		float m_recordedGameplayAccumulator = 0.0f;
		float m_rewindAccumulator = 0.0f;
		bool m_rewindHistoryEmptySignaled = false;
		bool m_rewindSessionActive = false;
		bool m_wasSimulationRunning = false;

		mutable std::shared_ptr<Texture> m_dialUiTexture;
		mutable std::string m_loadedDialUiTexturePath;
		mutable std::shared_ptr<Texture> m_automaticRewindTexture;
		mutable std::shared_ptr<Texture> m_automaticFastForwardTexture;
		mutable std::string m_loadedAutomaticRewindTexturePath;
		mutable std::string m_loadedAutomaticFastForwardTexturePath;
		mutable std::shared_ptr<Texture> m_stageGaugeFrameTexture;
		mutable std::shared_ptr<Texture> m_stageGaugeFillTexture;
		mutable std::shared_ptr<Texture> m_stageGaugeDepletedFillTexture;
		mutable std::shared_ptr<Texture> m_stageGaugeIconTexture;
		mutable std::shared_ptr<Texture> m_stageGaugeLockIconTexture;
		mutable std::string m_loadedStageGaugeFrameTexturePath;
		mutable std::string m_loadedStageGaugeFillTexturePath;
		mutable std::string m_loadedStageGaugeDepletedFillTexturePath;
		mutable std::string m_loadedStageGaugeIconTexturePath;
		mutable std::string m_loadedStageGaugeLockIconTexturePath;

		// 同一SceneインスタンスへのJSON ReloadでもSystem自体は生存するため、
		// Scene serialとCheckpoint revisionを監視して巻き戻し履歴の境界を作る。
		uint64_t m_observedSceneChangeSerial = 0;
		bool m_hasObservedSceneChangeSerial = false;
		uint64_t m_observedCheckpointRevision = 0;
		bool m_observedCheckpointActive = false;
		bool m_hasObservedCheckpointState = false;
	};
}

void Register_sys_TimeControl(HotReload::HostContext& host, HotReload::SceneContext& scene);
