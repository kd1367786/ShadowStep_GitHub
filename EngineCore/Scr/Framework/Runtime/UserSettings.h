#pragma once

#include "Framework/Core/EngineCoreAPI.h"
#include <cstdint>

// プレイヤーが設定画面で選ぶ設定（画面・グラフィック・サウンド・操作・カメラ・ゲーム）。
//
// 値はここに1か所だけ持ち、Data/Save/UserSettings.json に保存する。
// 反映は各担当が「Serial が変わったら読み直す」形で行う。
//   - Application（exe） : 画面モード・フレームレート・明るさ・グラフィック
//   - sys_SoundEmitter    : 音量・ミュート（全シーン共通の倍率として掛ける）
//   - sys_TpsCamera 等    : カメラ感度・反転・視野角
//   - GameFeelRuntime     : 画面の揺れ・フラッシュ
namespace UserSettings
{
	enum WindowMode : int
	{
		WindowMode_Window = 0,
		WindowMode_Fullscreen = 1, // ボーダーレス（モニター全体）
		WindowMode_Count
	};

	// ウィンドウの大きさの候補（実ピクセル、16:9）。モニターの作業領域に収まるものだけ。
	struct WindowSize { uint32_t width = 0; uint32_t height = 0; };

	enum FrameRateLimit : int
	{
		FrameRate_30 = 0,
		FrameRate_60 = 1,
		FrameRate_120 = 2,
		FrameRate_144 = 3,
		FrameRate_Unlimited = 4,
		FrameRate_Count
	};

	enum Upscaling : int
	{
		Upscaling_Native = 0,       // ネイティブ解像度（FSR3 は AA として使う）
		Upscaling_UltraQuality = 1, // 0.75
		Upscaling_Quality = 2,      // FSR3 品質（1/1.5）
		Upscaling_Balanced = 3,     // FSR3 バランス（1/1.7）
		Upscaling_Performance = 4,  // FSR3 パフォーマンス（1/2）
		Upscaling_Count
	};

	enum GraphicsPreset : int
	{
		Preset_Low = 0,
		Preset_Medium = 1,
		Preset_High = 2,
		Preset_Ultra = 3,
		Preset_Custom = 4,
		Preset_Count
	};

	// この実行環境で使える機能（Application が起動時に報告する）。
	enum Capability : uint32_t
	{
		Cap_FrameGeneration = 1u << 0,
		Cap_AdvancedEffects = 1u << 1, // AO・間接光（時間方向の履歴を使う重い処理）
		Cap_RayTracing = 1u << 2,
		// ボリュームフォグ。履歴を使わない 1 枚のピクセル処理なので、Release の安定優先構成でも使える。
		Cap_VolumetricFog = 1u << 3,
	};

	enum Quality3 : int
	{
		Quality_Low = 0,
		Quality_Medium = 1,
		Quality_High = 2,
		Quality_Count
	};

	struct Data
	{
		// ---- 画面 ----
		int windowMode = WindowMode_Window;
		// 0 x 0 は「自動」: 1280x720 を画面の拡大率（DPI）に合わせて大きくした、今までと同じ見た目の大きさ。
		uint32_t windowWidth = 0;
		uint32_t windowHeight = 0;
		int frameRateLimit = FrameRate_60;
		bool vsync = false;
		float brightness = 1.0f;        // 0.5 .. 1.5（最終露出への倍率）

		// ---- グラフィック ----（既定値は今までの起動時設定＝High プリセットと同じ見た目）
		int graphicsPreset = Preset_High;
		int upscaling = Upscaling_UltraQuality;
		bool frameGeneration = false;
		int shadowQuality = Quality_High;
		bool ambientOcclusion = true;
		bool indirectLighting = true;   // 画面空間の間接光（SSGI）
		bool volumetricFog = true;      // 光の筋・空気感
		bool rayTracedReflections = true;

		// ---- サウンド（0..1） ----
		// 既定は 100%（ゲームで作った音量そのまま）。
		float masterVolume = 1.0f;
		float bgmVolume = 1.0f;
		float seVolume = 1.0f;
		float ambientVolume = 1.0f;
		float systemVolume = 1.0f;      // UI・システム音
		bool mute = false;
		bool muteInBackground = true;

		// ---- 操作・カメラ ----
		float cameraSensitivity = 1.0f; // 0.2 .. 3.0（元の感度への倍率）
		bool invertX = false;
		bool invertY = false;
		float fovOffset = 0.0f;         // -10 .. +20 度（ゲーム中カメラの視野角に足す）
		float cameraShake = 1.0f;       // 0 .. 1

		// ---- ゲーム ----
		float flashIntensity = 1.0f;    // 0 .. 1
		bool showFps = false;
	};

	// 現在の設定。
	ENGINECORE_API const Data& Get() noexcept;
	// 設定を丸ごと差し替える（範囲外は丸める）。値が変わったら Serial が進む。
	ENGINECORE_API void Set(const Data& data) noexcept;
	// 何か変わるたびに増える番号。反映側はこれを覚えておき、変わったら読み直す。
	ENGINECORE_API uint64_t Serial() noexcept;

	ENGINECORE_API Data Defaults() noexcept;
	ENGINECORE_API void ResetToDefaults() noexcept;

	// 初回呼び出し時に自動で読み込む。明示的に読み直したい時だけ呼ぶ。
	ENGINECORE_API bool Load() noexcept;
	ENGINECORE_API bool Save() noexcept;
	// 前回の保存より後に変更があれば保存する。
	ENGINECORE_API bool SaveIfDirty() noexcept;

	// ---- 反映用の便利関数 ----
	// 音のカテゴリ（cmp_SoundEmitter::SoundCategory と同じ番号）ごとの倍率。ミュート中は 0。
	ENGINECORE_API float AudioCategoryScale(int category) noexcept;
	// フレームレート上限の表示名などは UI 側で持つ。ここでは数値だけ。
	ENGINECORE_API float RenderScaleForUpscaling(int upscaling) noexcept;
	// プリセットに合わせて個別のグラフィック設定を書き換える（Custom は何もしない）。
	ENGINECORE_API void ApplyGraphicsPreset(Data& data, int preset) noexcept;
	// 個別設定がどのプリセットと一致するか（どれとも違えば Preset_Custom）。
	ENGINECORE_API int DetectGraphicsPreset(const Data& data) noexcept;

	// 「自動」のウィンドウの大きさ（1280x720 × DPI を作業領域に収めたもの）。
	ENGINECORE_API WindowSize AutoWindowSize() noexcept;
	// 選べるウィンドウの大きさ（作業領域に収まる 16:9 の標準サイズ、小さい順）。
	ENGINECORE_API int GetWindowSizeCandidates(WindowSize* out, int capacity) noexcept;
	// 設定から実際に使うウィンドウの大きさ（自動・収まらない大きさを解決したもの）。
	ENGINECORE_API WindowSize ResolveWindowSize(const Data& data) noexcept;

	ENGINECORE_API void SetCapabilities(uint32_t capabilities) noexcept;
	ENGINECORE_API uint32_t GetCapabilities() noexcept;
	ENGINECORE_API bool HasCapability(Capability capability) noexcept;
}
