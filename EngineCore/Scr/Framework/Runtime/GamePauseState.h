#pragma once

#include "Framework/Core/EngineCoreAPI.h"
#include <cstdint>

namespace GamePauseState
{
	// ゲーム進行時間の状態。Editor Play/StopやSceneTransitionの時間とは分離する。
	enum class TimeFlowMode : int
	{
		Normal = 0,
		Paused = 1,
		FastForward = 2,
		Rewind = 3,
	};

	// Stopなど、ゲーム側ECSからApplication / SceneManagerへ渡す一時停止状態。
	// EditorのPlay/Stopとは別扱いにし、Play中だけ時間・Update・物理を止める。
	ENGINECORE_API void SetStopPaused(bool paused) noexcept;
	ENGINECORE_API bool IsStopPaused() noexcept;

	// Editor Play中のF3一時停止。ゲーム内のStop/時間制御とは独立させ、
	// ImGui・Scene遷移・描画は継続しながら、ゲーム更新と物理だけを完全停止する。
	ENGINECORE_API void SetEditorPlayPaused(bool paused) noexcept;
	ENGINECORE_API bool IsEditorPlayPaused() noexcept;

	// Editor Play中のF4「時間だけ流れる」モード。ゲーム更新と物理はF3同様に完全停止するが、
	// EnvironmentのAutoTimeによるTime of Day（太陽・昼夜）だけを進め続ける。
	// F3の完全停止とは排他とし、もう一度押すと通常状態へ戻す。
	ENGINECORE_API void SetEditorTimeOnly(bool enabled) noexcept;
	ENGINECORE_API bool IsEditorTimeOnly() noexcept;

	ENGINECORE_API void SetTimeFlowMode(TimeFlowMode mode) noexcept;
	ENGINECORE_API TimeFlowMode GetTimeFlowMode() noexcept;
	ENGINECORE_API void SetFastForwardScale(float scale) noexcept;
	ENGINECORE_API float GetFastForwardScale() noexcept;

	// 時刻(Time of Day)を外部から制御している間 true（例: ゲーム側の時刻操作UI）。
	// 速度は SetTimeOfDayManipulationRate で渡す（時間 / 実秒。正数=未来、負数=過去、0=停止）。
	// false にすると速度も 0 に戻る。
	ENGINECORE_API void SetTimeOfDayOverrideActive(bool active) noexcept;
	ENGINECORE_API bool IsTimeOfDayOverrideActive() noexcept;

	// ゲーム側のUIなどがゲームプレイ入力（カメラ・カーソル・移動）を専有しているか。
	ENGINECORE_API void SetGameplayInputCaptured(bool captured) noexcept;
	ENGINECORE_API bool IsGameplayInputCaptured() noexcept;
	// IsGameplayInputCaptured と同じ（汎用カメラ/カーソルなどが参照する）。
	ENGINECORE_API bool IsAnyGameplayInputCaptured() noexcept;

	// デバッグ用の太陽時刻停止。ゲーム進行や物理は止めず、Environmentの
	// AutoTimeと外部の時刻制御によるTime of Day更新だけを現在時刻で固定する。
	ENGINECORE_API void SetDebugSunTimePaused(bool paused) noexcept;
	ENGINECORE_API bool IsDebugSunTimePaused() noexcept;

	// 時間制御（時刻の外部制御・TimeFlowMode の切替）の「入力」を許可するゲート。
	// 全体Update停止とは分離し、演出フローを止めずに入力だけを遮断する。
	// false にすると、時刻の外部制御を止め、TimeFlowMode を Normal へ戻す。
	ENGINECORE_API void SetTimeControlInputAllowed(bool allowed) noexcept;
	ENGINECORE_API bool IsTimeControlInputAllowed() noexcept;

	ENGINECORE_API void SetTimeOfDayManipulationRate(float hoursPerSecond) noexcept;
	ENGINECORE_API float GetTimeOfDayManipulationRate() noexcept;

	// 通常時のEnvironment AutoTime速度。自動加速/巻き戻しはこの基準速度へ
	// 設定倍率を1回だけ掛け、太陽とゲーム進行の体感速度を一致させる。
	ENGINECORE_API void SetTimeOfDayBaseAutoRate(float hoursPerSecond) noexcept;
	ENGINECORE_API float GetTimeOfDayBaseAutoRate() noexcept;

	// Applicationが保持する現在時刻（0.0以上24.0未満）をECSへ公開する。
	// 外部の時刻制御・AutoTime・Scene Environmentの変更後に毎フレーム更新される。
	ENGINECORE_API void SetTimeOfDayHour(float hour) noexcept;
	ENGINECORE_API float GetTimeOfDayHour() noexcept;

	// 時刻が「流れた」量だけを足していく累計（時間）。AutoTime と外部の時刻制御（加速・巻き戻し）で進み、
	// 巻き戻しでは減る。Sceneの読み込み・Environment の時刻設定・エディタでの変更のような
	// 「時刻の付け替え」では変わらない。0時をまたいでも折り返さない。
	// 時刻の差分から経過時間を求めると、こうした付け替えを経過時間と取り違えるため、
	// 「経過した時間」が要る処理はこちらを使う。
	ENGINECORE_API void AddTimeOfDayElapsedHours(double hours) noexcept;
	ENGINECORE_API double GetTimeOfDayElapsedHours() noexcept;

	// シーンの時計の起点。Scene の Environment を読んで時刻を開始時刻へ合わせた瞬間に記録する
	// （初回・リトライ・エディタのPlay開始で毎回）。
	// 「Play開始から何時間」が要る処理は、この起点から測る。初期化が遅れても、
	// その間に流れた時間を取りこぼさない。
	ENGINECORE_API void SetSceneClockOrigin(float startHour) noexcept;
	// 起点から流れた時間（時間）。outValid が false なら起点が無い（Environment の無い Scene）。
	// 流れた量の累計に加えて、エディタで時刻を直接動かした分（今の時刻と、起点から流れた量で
	// 求めた時刻の差）も ±12時間の範囲で足す。
	ENGINECORE_API double GetHoursSinceSceneClockOrigin(bool* outValid = nullptr) noexcept;

	// 時刻まわりの記録（AssetCache/TimeOfDayLog.txt）。起動ごとに作り直す。
	// 初回とリトライで時刻が食い違う時に、どこで違ったかを後から読めるようにする。
	ENGINECORE_API void AppendTimeLog(const char* line) noexcept;

	// Applicationが計算したTime of Dayの値を、描画シェーダーを経由せずゲーム側へ公開する。
	// NightFactor: 0=昼、1=完全な夜。SunHeight: 太陽方向Y（-1～1、0=地平線）。
	// Environment -> Core runtime state -> ECS/Node Signal の一方向データ境界。
	ENGINECORE_API void SetTimeOfDayNightFactor(float factor) noexcept;
	ENGINECORE_API float GetTimeOfDayNightFactor() noexcept;
	ENGINECORE_API void SetTimeOfDaySunHeight(float sunHeight) noexcept;
	ENGINECORE_API float GetTimeOfDaySunHeight() noexcept;

	// 夜の影フェード。ゲーム側が「夜の段階の開始高度・夜の段階に入ったか・影の可視率」を公開し、
	// 環境（Environment Look）と描画が影の強さに反映する。valid=false なら通常の時刻依存だけで描く。
	ENGINECORE_API void SetNightShadowTransition(
		bool valid, float fadeStartSunHeight, bool nightPhaseActive, float shadowVisibility) noexcept;
	ENGINECORE_API void ClearNightShadowTransition() noexcept;
	ENGINECORE_API bool HasNightShadowTransition() noexcept;
	ENGINECORE_API float GetNightShadowFadeStartSunHeight() noexcept;
	ENGINECORE_API bool IsNightShadowPhaseActive() noexcept;
	ENGINECORE_API float GetNightShadowVisibility() noexcept;

	// ECS / Physicsへ渡すゲーム用dt。Pause/Rewindは0、FastForwardは倍率を掛ける。
	// SceneTransition / Editor / FPS計測はこの関数を通さず、従来のDELTA_TIMEを使う。
	ENGINECORE_API float ScaleGameplayDelta(float unscaledDeltaSeconds) noexcept;

	ENGINECORE_API bool IsTimePaused() noexcept;
	ENGINECORE_API bool IsTimeFastForwarding() noexcept;
	ENGINECORE_API bool IsTimeRewinding() noexcept;
	ENGINECORE_API bool IsGameplayStopped() noexcept;
	ENGINECORE_API void ClearAllStops() noexcept;
}
