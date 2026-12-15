#include "Pch.h"
#include "Scr/Game/Ui/sys_SettingsMenu.h"
#include "Framework/Core/ExceptionDiagnostics.h"
#include "Framework/Core/AppMath.h"
#include "Framework/Core/Easing.h"

#include <Xinput.h>
#include <imgui_internal.h>

#include "Framework/Runtime/UserSettings.h"
#include "Framework/Runtime/RuntimeDisplaySettings.h"
#include "Framework/Runtime/RuntimeFontManager.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Scr/Common/Render/cmp_StringRender.h"
#include "Scr/Game/Ui/cmp_SettingsMenu.h"
#include "Scr/Game/Ui/PadGlyphs.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/Core/Logger.h"
#include "Scr/Common/Node/cmp_NodeGraph.h"
#include "Scr/Game/Ui/GameMenuShared.h"
#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"

namespace
{
	using UserSettings::Data;
	using Color = DirectX::XMFLOAT4;
	constexpr float kPi = kAppPi;

	// ---------------------------------------------------------------
	// 補間
	// ---------------------------------------------------------------
	float Sat(float v) { return EngineMath::Clamp01Finite(v); }
	float Lerp(float a, float b, float t) { return a + (b - a) * t; }
	float EaseOutCubic(float t) { return EngineMath::EaseOutCubic01Finite(t); }
	float EaseOutBack(float t)
	{
		return EngineMath::EaseOutBack01Finite(t);
	}
	float Approach(float current, float target, float dt, float speed)
	{
		return current + (target - current) * (1.0f - std::exp(-(std::max)(dt, 0.0f) * speed));
	}
	Color Mul(const Color& c, float a) { return { c.x, c.y, c.z, c.w * a }; }
	// 色 × 透明度（アルファだけを掛ける）
	Color operator*(const Color& c, float a) { return Mul(c, a); }
	Color WithAlpha(const Color& c, float a) { return { c.x, c.y, c.z, a }; }
	Color Mix(const Color& a, const Color& b, float t)
	{
		return { Lerp(a.x, b.x, t), Lerp(a.y, b.y, t), Lerp(a.z, b.z, t), Lerp(a.w, b.w, t) };
	}
	// 2D パスは線形の色空間に描くので、ここで決めた（見た目どおりの sRGB の）色を線形に直してから渡す。
	float SrgbToLinear(float c)
	{
		c = Sat(c);
		return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
	}
	Color ToLinear(const Color& c) { return { SrgbToLinear(c.x), SrgbToLinear(c.y), SrgbToLinear(c.z), c.w }; }
	const Color kWhite{ 1.0f, 1.0f, 1.0f, 1.0f };
	const Color kBlack{ 0.0f, 0.0f, 0.0f, 1.0f };

	// ---------------------------------------------------------------
	// 項目の定義
	// ---------------------------------------------------------------
	enum class Kind { Slider, Toggle, Choice, Button, Section };

	enum class Id
	{
		WindowMode, WindowSize, FrameRate, VSync, Brightness,
		Preset, Upscaling, FrameGen, Shadow, AmbientOcclusion, IndirectLighting, VolumetricFog, RayTracing,
		Master, Bgm, Se, Ambient, System, Mute, BackgroundMute,
		Sensitivity, InvertY, InvertX,
		Fov, Shake, Flash, ShowFps, ResetAll,
	};

	struct Item
	{
		Id id;
		Kind kind;
		const char* label;
		const char* description;
		std::vector<const char*> choices; // Choice の選択肢
		float minValue = 0.0f;            // Slider
		float maxValue = 1.0f;
		float step = 0.05f;
	};

	struct Tab
	{
		const char* label;
		const char* english;
		const char* icon;
		std::vector<Item> items;
	};

	bool IsUnsupported(Id id);

	// すべての項目（この環境で使えるかどうかに関わらず）。画面には Tabs() を使う。
	const std::vector<Tab>& AllTabs()
	{
		static const std::vector<Tab> tabs = {
			{ "画面", "DISPLAY", "icon_display.png", {
				{ Id::WindowMode, Kind::Choice, "表示モード",
					"ウィンドウで表示するか、モニター全体（フルスクリーン）に表示するかを選びます。",
					{ "ウィンドウ", "フルスクリーン" } },
				{ Id::WindowSize, Kind::Choice, "ウィンドウサイズ",
					"ウィンドウの大きさです。「自動」は画面の拡大率に合わせた、ちょうどよい大きさです。お使いのモニターに収まる大きさだけを選べます。",
					{} },
				{ Id::FrameRate, Kind::Choice, "フレームレート上限",
					"1秒間に描く画面の枚数の上限です。高いほど動きがなめらかになりますが、パソコンへの負荷が上がります。",
					{ "30 FPS", "60 FPS", "120 FPS", "144 FPS", "上限なし" } },
				{ Id::VSync, Kind::Toggle, "垂直同期",
					"モニターの更新に合わせて描画し、画面のずれ（ティアリング）を防ぎます。オンの間はフレームレート上限より優先されます。" },
				{ Id::Brightness, Kind::Slider, "明るさ",
					"画面全体の明るさを調整します。暗い場所が見えにくい時は上げてください。", {}, 0.5f, 1.5f, 0.05f },
			} },
			{ "グラフィック", "GRAPHICS", "icon_graphics.png", {
				{ Id::Preset, Kind::Choice, "描画品質",
					"影・光・反射の表現と、それぞれの細かさ（計算の回数や解像度）をまとめて切り替えます。低いほど動作が軽くなります。明るい屋外では見た目の差は控えめで、影の縁・物の陰・奥行きの空気感・水面や床の映り込みに差が出ます。下の項目を個別に変えると「カスタム」になります。",
					{ "低", "中", "高", "最高", "カスタム" } },
				{ Id::Upscaling, Kind::Choice, "アップスケーリング",
					"低い解像度で描いてから AMD FSR 3 で高画質に引き伸ばします。右の選択肢ほど動作が軽くなります。",
					{ "ネイティブ", "最高品質", "品質", "バランス", "パフォーマンス" } },
				{ Id::FrameGen, Kind::Toggle, "フレーム生成",
					"AMD FSR 3 のフレーム生成で、描いた画面の間に中間の画面を作り、よりなめらかに見せます。画面に出る枚数は増えますが、生成の処理のぶん実際に描く枚数は少し減り、操作の遅れもわずかに増えます（FPS 表示は画面に出る枚数と、描いている枚数を並べて出します）。エディタの画面を出している間は働きません。" },
				{ Id::Shadow, Kind::Choice, "影の品質",
					"影が描かれる距離と、影のふちのなめらかさを決めます。",
					{ "低", "中", "高" } },
				{ Id::AmbientOcclusion, Kind::Toggle, "環境光の遮蔽",
					"物のすき間や地面との接地面にできる、やわらかい陰を描きます。" },
				{ Id::IndirectLighting, Kind::Toggle, "間接光",
					"光がまわりに跳ね返って、色がほんのりにじむ様子を描きます。負荷は高めです。" },
				{ Id::VolumetricFog, Kind::Toggle, "ボリュームフォグ",
					"空気中の霧や、木もれ日のような光の筋を描きます。" },
				{ Id::RayTracing, Kind::Toggle, "レイトレーシング反射",
					"水面や床への映り込みをレイトレーシングで描きます。対応した GPU が必要です。" },
			} },
			{ "サウンド", "SOUND", "icon_sound.png", {
				{ Id::Master, Kind::Slider, "全体の音量", "すべての音の大きさです。", {}, 0.0f, 1.0f, 0.05f },
				{ Id::Bgm, Kind::Slider, "BGM", "音楽の大きさです。", {}, 0.0f, 1.0f, 0.05f },
				{ Id::Se, Kind::Slider, "効果音", "足音やアクションなど、ゲーム中の音の大きさです。", {}, 0.0f, 1.0f, 0.05f },
				{ Id::Ambient, Kind::Slider, "環境音", "風や水など、まわりの音の大きさです。", {}, 0.0f, 1.0f, 0.05f },
				{ Id::System, Kind::Slider, "システム音", "メニューの操作音など、システムの音の大きさです。", {}, 0.0f, 1.0f, 0.05f },
				{ Id::Mute, Kind::Toggle, "すべての音を消す", "一時的にすべての音を消します。音量の設定はそのまま残ります。" },
				{ Id::BackgroundMute, Kind::Toggle, "裏にある時は消音", "ほかのウィンドウを使っている間、ゲームの音を消します。" },
			} },
			{ "カメラ", "CAMERA", "icon_camera.png", {
				{ Id::Sensitivity, Kind::Slider, "カメラ感度", "マウスでカメラを回す速さです。", {}, 0.2f, 3.0f, 0.1f },
				{ Id::InvertY, Kind::Toggle, "上下反転", "マウスを上に動かした時に、カメラが下を向くようにします。" },
				{ Id::InvertX, Kind::Toggle, "左右反転", "マウスを右に動かした時に、カメラが左を向くようにします。" },
				{ Id::Fov, Kind::Slider, "視野角",
					"ゲーム中のカメラに映る範囲を広げたり狭めたりします。広いほどまわりが見やすくなります。", {}, -10.0f, 20.0f, 1.0f },
				{ Id::Shake, Kind::Slider, "画面の揺れ",
					"着地や衝撃で画面が揺れる強さです。画面酔いしやすい方は下げてください。", {}, 0.0f, 1.0f, 0.05f },
			} },
			{ "ゲーム", "GAMEPLAY", "icon_game.png", {
				{ Id::Flash, Kind::Slider, "画面のフラッシュ",
					"画面が白く光る演出の強さです。光の点滅が苦手な方は下げてください。", {}, 0.0f, 1.0f, 0.05f },
				{ Id::ShowFps, Kind::Toggle, "FPS 表示", "画面の右上に、今のフレームレートを表示します。" },
				{ Id::ResetAll, Kind::Button, "設定を初期化", "すべての設定を最初の状態に戻します。" },
			} },
		};
		return tabs;
	}

	// 画面に出す項目。この環境では使えない項目（GPU が対応していない等）は、行ごと出さない。
	// 対応状況は起動後に分かるので、毎回確かめて変わった時だけ作り直す。
	const std::vector<Tab>& Tabs()
	{
		static std::vector<Tab> filtered;
		static std::string lastMask;
		std::string mask;
		for (const Tab& tab : AllTabs())
			for (const Item& item : tab.items) mask += IsUnsupported(item.id) ? '0' : '1';
		if (mask != lastMask || filtered.empty())
		{
			lastMask = mask;
			filtered.clear();
			for (const Tab& tab : AllTabs())
			{
				Tab t = tab;
				t.items.clear();
				for (const Item& item : tab.items)
					if (!IsUnsupported(item.id)) t.items.push_back(item);
				filtered.push_back(std::move(t));
			}
		}
		return filtered;
	}

	// ---------------------------------------------------------------
	// 値の読み書き
	// ---------------------------------------------------------------
	// 今は変えられない項目なら、その理由（行の中に出す短い文）を返す。変えられるなら nullptr。
	const char* LockReason(Id id)
	{
		const Data& d = UserSettings::Get();
		switch (id)
		{
		case Id::WindowSize:
			return d.windowMode == UserSettings::WindowMode_Fullscreen ? "フルスクリーン中は画面全体" : nullptr;
		case Id::FrameRate:
			return d.vsync ? "垂直同期に合わせています" : nullptr;
		case Id::FrameGen:
			return UserSettings::HasCapability(UserSettings::Cap_FrameGeneration) ? nullptr : "この環境では使用できません";
		case Id::AmbientOcclusion:
		case Id::IndirectLighting:
			return UserSettings::HasCapability(UserSettings::Cap_AdvancedEffects) ? nullptr : "この環境では使用できません";
		case Id::VolumetricFog:
			return UserSettings::HasCapability(UserSettings::Cap_VolumetricFog) ? nullptr : "この環境では使用できません";
		case Id::RayTracing:
			return UserSettings::HasCapability(UserSettings::Cap_RayTracing) ? nullptr : "この環境では使用できません";
		default:
			return nullptr;
		}
	}
	bool IsLocked(Id id) { return LockReason(id) != nullptr; }
	// 環境のせいで使えない（設定を変えても使えるようにならない）か。
	bool IsUnsupported(Id id)
	{
		const char* r = LockReason(id);
		return r && std::string(r) == "この環境では使用できません";
	}

	// ウィンドウサイズの選択肢: 0 は「自動」、1.. はモニターに収まる標準サイズ。
	std::vector<UserSettings::WindowSize> WindowSizeCandidates()
	{
		UserSettings::WindowSize buf[16];
		const int n = (std::min)(UserSettings::GetWindowSizeCandidates(buf, 16), 16);
		return std::vector<UserSettings::WindowSize>(buf, buf + n);
	}

	std::string SizeLabel(const UserSettings::WindowSize& s)
	{
		char buf[48];
		std::snprintf(buf, sizeof(buf), "%u × %u", s.width, s.height);
		return buf;
	}

	std::vector<std::string> ChoiceLabels(const Item& item)
	{
		if (item.id == Id::WindowSize)
		{
			std::vector<std::string> labels;
			labels.push_back("自動（" + SizeLabel(UserSettings::AutoWindowSize()) + "）");
			for (const auto& c : WindowSizeCandidates()) labels.push_back(SizeLabel(c));
			return labels;
		}
		return std::vector<std::string>(item.choices.begin(), item.choices.end());
	}

	float GetSlider(const Data& d, Id id)
	{
		switch (id)
		{
		case Id::Brightness: return d.brightness;
		case Id::Master: return d.masterVolume;
		case Id::Bgm: return d.bgmVolume;
		case Id::Se: return d.seVolume;
		case Id::Ambient: return d.ambientVolume;
		case Id::System: return d.systemVolume;
		case Id::Sensitivity: return d.cameraSensitivity;
		case Id::Fov: return d.fovOffset;
		case Id::Shake: return d.cameraShake;
		case Id::Flash: return d.flashIntensity;
		default: return 0.0f;
		}
	}

	void SetSlider(Data& d, Id id, float v)
	{
		switch (id)
		{
		case Id::Brightness: d.brightness = v; break;
		case Id::Master: d.masterVolume = v; break;
		case Id::Bgm: d.bgmVolume = v; break;
		case Id::Se: d.seVolume = v; break;
		case Id::Ambient: d.ambientVolume = v; break;
		case Id::System: d.systemVolume = v; break;
		case Id::Sensitivity: d.cameraSensitivity = v; break;
		case Id::Fov: d.fovOffset = v; break;
		case Id::Shake: d.cameraShake = v; break;
		case Id::Flash: d.flashIntensity = v; break;
		default: break;
		}
	}

	std::string FormatSlider(Id id, float v)
	{
		char buf[32];
		switch (id)
		{
		case Id::Sensitivity: std::snprintf(buf, sizeof(buf), "%.1f", v); break;
		case Id::Fov:
			if (std::fabs(v) < 0.5f) std::snprintf(buf, sizeof(buf), "標準");
			else std::snprintf(buf, sizeof(buf), "%+d°", static_cast<int>(std::lround(v)));
			break;
		default: std::snprintf(buf, sizeof(buf), "%d", static_cast<int>(std::lround(v * 100.0f))); break;
		}
		return buf;
	}

	bool GetToggle(const Data& d, Id id)
	{
		switch (id)
		{
		case Id::VSync: return d.vsync;
		case Id::FrameGen: return d.frameGeneration;
		case Id::AmbientOcclusion: return d.ambientOcclusion;
		case Id::IndirectLighting: return d.indirectLighting;
		case Id::VolumetricFog: return d.volumetricFog;
		case Id::RayTracing: return d.rayTracedReflections;
		case Id::Mute: return d.mute;
		case Id::BackgroundMute: return d.muteInBackground;
		case Id::InvertY: return d.invertY;
		case Id::InvertX: return d.invertX;
		case Id::ShowFps: return d.showFps;
		default: return false;
		}
	}

	void SetToggle(Data& d, Id id, bool v)
	{
		switch (id)
		{
		case Id::VSync: d.vsync = v; break;
		case Id::FrameGen: d.frameGeneration = v; break;
		case Id::AmbientOcclusion: d.ambientOcclusion = v; break;
		case Id::IndirectLighting: d.indirectLighting = v; break;
		case Id::VolumetricFog: d.volumetricFog = v; break;
		case Id::RayTracing: d.rayTracedReflections = v; break;
		case Id::Mute: d.mute = v; break;
		case Id::BackgroundMute: d.muteInBackground = v; break;
		case Id::InvertY: d.invertY = v; break;
		case Id::InvertX: d.invertX = v; break;
		case Id::ShowFps: d.showFps = v; break;
		default: break;
		}
	}

	int GetChoice(const Data& d, Id id)
	{
		switch (id)
		{
		case Id::WindowMode: return d.windowMode;
		case Id::WindowSize:
		{
			if (d.windowWidth == 0 || d.windowHeight == 0) return 0;
			const auto candidates = WindowSizeCandidates();
			for (size_t i = 0; i < candidates.size(); ++i)
				if (candidates[i].width == d.windowWidth && candidates[i].height == d.windowHeight) return static_cast<int>(i) + 1;
			return 0;
		}
		case Id::FrameRate: return d.frameRateLimit;
		case Id::Preset: return d.graphicsPreset;
		case Id::Upscaling: return d.upscaling;
		case Id::Shadow: return d.shadowQuality;
		default: return 0;
		}
	}

	// 選べる数（描画品質の「カスタム」は選んで入るものではないので回さない）。
	int ChoiceCycleCount(const Item& item)
	{
		if (item.id == Id::Preset) return UserSettings::Preset_Custom;
		return static_cast<int>(ChoiceLabels(item).size());
	}

	void SetChoice(Data& d, Id id, int v)
	{
		switch (id)
		{
		case Id::WindowMode: d.windowMode = v; break;
		case Id::WindowSize:
		{
			const auto candidates = WindowSizeCandidates();
			if (v <= 0 || v > static_cast<int>(candidates.size())) { d.windowWidth = 0; d.windowHeight = 0; }
			else { d.windowWidth = candidates[static_cast<size_t>(v - 1)].width; d.windowHeight = candidates[static_cast<size_t>(v - 1)].height; }
			break;
		}
		case Id::FrameRate: d.frameRateLimit = v; break;
		case Id::Preset: UserSettings::ApplyGraphicsPreset(d, v); break;
		case Id::Upscaling: d.upscaling = v; break;
		case Id::Shadow: d.shadowQuality = v; break;
		default: break;
		}
	}

	bool IsGraphicsDetail(Id id)
	{
		return id == Id::Upscaling || id == Id::Shadow || id == Id::AmbientOcclusion ||
			id == Id::IndirectLighting || id == Id::VolumetricFog || id == Id::RayTracing;
	}

	// グラフィック項目の負荷（0..5）。説明欄にメーターとして出す。
	int PerformanceImpact(const Data& d, Id id)
	{
		switch (id)
		{
		case Id::Preset: { static const int k[] = { 1, 2, 4, 5, 3 }; return k[std::clamp(d.graphicsPreset, 0, 4)]; }
		case Id::Upscaling: { static const int k[] = { 5, 4, 3, 2, 1 }; return k[std::clamp(d.upscaling, 0, 4)]; }
		case Id::FrameGen: return d.frameGeneration ? 1 : 0;
		case Id::Shadow: return d.shadowQuality + 1;
		case Id::AmbientOcclusion: return d.ambientOcclusion ? 2 : 0;
		case Id::IndirectLighting: return d.indirectLighting ? 4 : 0;
		case Id::VolumetricFog: return d.volumetricFog ? 3 : 0;
		case Id::RayTracing: return d.rayTracedReflections ? 5 : 0;
		default: return -1;
		}
	}

	// ---------------------------------------------------------------
	// 画像
	// ---------------------------------------------------------------
	enum Tex
	{
		T_White, T_Panel, T_PanelBorder, T_Pill, T_PillBorder, T_SoftGlow, T_GradientH, T_GradientV, T_LineFade,
		T_Vignette, T_Circle, T_CircleGlow, T_Chevron, T_Diamond, T_Ornament, T_Divider, T_Keycap,
		T_IconDisplay, T_IconGraphics, T_IconSound, T_IconCamera, T_IconGame,
		T_BgSky, T_BgClouds, T_BgHills,
		// Xbox コントローラーのボタンの絵（PadGlyphs::kGlyphs と同じ並び）。
		T_PadA, T_PadLast = T_PadA + PadGlyphs::kCount - 1,
		T_Count
	};

	struct TexInfo { const char* file; float corner; }; // corner: 9-slice の角の大きさ（画像のピクセル）。0 は引き伸ばし。
	constexpr TexInfo kTexInfo[T_Count] = {
		{ "", 0.0f }, { "panel.png", 32.0f }, { "panel_border.png", 32.0f }, { "pill.png", 64.0f }, { "pill_border.png", 64.0f },
		{ "soft_glow.png", 100.0f }, { "gradient_h.png", 0.0f }, { "gradient_v.png", 0.0f }, { "line_fade.png", 0.0f },
		{ "vignette.png", 0.0f }, { "circle.png", 0.0f }, { "circle_glow.png", 0.0f }, { "chevron.png", 0.0f },
		{ "diamond.png", 0.0f }, { "ornament_corner.png", 0.0f }, { "divider.png", 0.0f }, { "keycap.png", 26.0f },
		{ "icon_display.png", 0.0f }, { "icon_graphics.png", 0.0f }, { "icon_sound.png", 0.0f },
		{ "icon_camera.png", 0.0f }, { "icon_game.png", 0.0f },
		{ "bg_world.png", 0.0f }, { "bg_clouds.png", 0.0f }, { "bg_hills.png", 0.0f },
		// パッドのボタンの絵。"Asset/" で始まるものはプロジェクト直下からのパス。
		{ PadGlyphs::kGlyphs[0].file, 0.0f }, { PadGlyphs::kGlyphs[1].file, 0.0f }, { PadGlyphs::kGlyphs[2].file, 0.0f },
		{ PadGlyphs::kGlyphs[3].file, 0.0f }, { PadGlyphs::kGlyphs[4].file, 0.0f }, { PadGlyphs::kGlyphs[5].file, 0.0f },
		{ PadGlyphs::kGlyphs[6].file, 0.0f }, { PadGlyphs::kGlyphs[7].file, 0.0f }, { PadGlyphs::kGlyphs[8].file, 0.0f },
		{ PadGlyphs::kGlyphs[9].file, 0.0f }, { PadGlyphs::kGlyphs[10].file, 0.0f }, { PadGlyphs::kGlyphs[11].file, 0.0f },
		{ PadGlyphs::kGlyphs[12].file, 0.0f }, { PadGlyphs::kGlyphs[13].file, 0.0f }, { PadGlyphs::kGlyphs[14].file, 0.0f },
	};
	static_assert(PadGlyphs::kCount == 15, "kTexInfo のパッドの絵の数をそろえる");

	Tex IconTex(int tab) { return static_cast<Tex>(T_IconDisplay + std::clamp(tab, 0, 4)); }

	// 仮想画面（1920×1080、中心が原点、上が +Y）上の1枚の絵。
	struct Quad
	{
		Tex tex = T_White;
		float x = 0, y = 0, w = 0, h = 0;
		Color color{ 1, 1, 1, 1 };
		float rotation = 0.0f;
		float corner = -1.0f; // 9-slice の角（仮想ピクセル）。負ならテクスチャの既定値、0 なら引き伸ばし。
		bool flipX = false;
	};

	// ---------------------------------------------------------------
	// 文字（cmp_StringRender の Entity を使い回す）
	// ---------------------------------------------------------------
	struct TextSlot
	{
		ECS::Entity entity{};
		bool used = false;
	};

	struct TextStyle
	{
		float size = 28.0f;
		Color color{ 1, 1, 1, 1 };
		float pivotX = 0.0f, pivotY = 0.5f;
		bool title = false; // 見出し用の太いフォント
		bool shadow = false;
		float wrap = 0.0f;
		int layerOffset = 0;
	};

	// ---------------------------------------------------------------
	// 状態
	// ---------------------------------------------------------------
	struct Hit
	{
		enum Type { None, TabButton, PrevTab, NextTab, Row, SliderTrack, ToggleOff, ToggleOn, ChoicePrev, ChoiceNext, ActionButton, Back, DialogYes, DialogNo };
		Type type = None;
		int index = 0;
		float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
		bool Contains(float x, float y) const { return x >= x0 && x <= x1 && y >= y0 && y <= y1; }
	};

	struct ItemAnim
	{
		float slider = -1.0f;   // 表示中のつまみ位置（0..1）
		float toggle = -1.0f;   // 0=オフ, 1=オン
		float choiceSlide = 0.0f;
		float pulse = 0.0f;     // 値が変わった時に光る
	};

	struct Runtime
	{
		ECS::World* world = nullptr;
		uint64_t sceneSerial = 0;
		bool initialized = false;

		float time = 0.0f;
		int tab = 0;
		int prevTab = 0;
		float tabChangeTime = -10.0f;
		int tabDirection = 1;
		std::array<int, 5> selected{ 0, 0, 0, 0, 0 };
		float highlightY = 0.0f;
		bool highlightSnap = true;

		bool dialogOpen = false;
		float dialogTime = 0.0f;
		int dialogChoice = 1; // 0: はい, 1: いいえ

		bool leaving = false;
		int dragItem = -1;
		float lastMouseX = FLT_MAX, lastMouseY = FLT_MAX;
		POINT lastCursor{ LONG_MIN, LONG_MIN };
		int hoveredHit = -1;

		// キーの長押しで値を連続で変える。
		float repeatTimer = 0.0f;
		int repeatDir = 0;
		float stickCooldown = 0.0f;

		float saveTimer = -1.0f;
		float savedToastTime = -10.0f;
		float lastCursorSoundTime = -10.0f;

		std::unordered_map<int, ItemAnim> anims;
		std::vector<Quad> quads;
		std::vector<Hit> hits;
		std::unordered_map<std::string, TextSlot> texts;

		std::shared_ptr<Texture> textures[T_Count];
		bool texturesLoaded = false;

		ImFont* titleFont = nullptr;
		ImFont* bodyFont = nullptr;

		// 画面の粒（ゆっくり昇る光）
		struct Mote { float x, y, speed, size, phase, alpha; };
		std::vector<Mote> motes;
	};

	Runtime& State()
	{
		static Runtime runtime;
		return runtime;
	}

	int ItemKey(int tab, int index) { return tab * 100 + index; }

	// ---------------------------------------------------------------
	// 画面の大きさ（仮想 1920×1080 をはみ出さないよう縮める）
	// ---------------------------------------------------------------
	struct Screen { float width, height, scale; };
	Screen CurrentScreen()
	{
		Screen s{};
		s.width = Sprite2DCanvas::Width();
		s.height = Sprite2DCanvas::Height();
		s.scale = (std::min)(s.width / 1920.0f, s.height / 1080.0f);
		return s;
	}

	// マウスの位置を仮想画面の座標で返す。
	bool MouseVirtual(float& outX, float& outY)
	{
		if (!ImGui::GetCurrentContext()) return false;
		float vx = 0.0f, vy = 0.0f, vw = 0.0f, vh = 0.0f;
		if (EditorRuntimeState::IsEditorUiVisible())
		{
			const EditorRuntimeState::GameViewport gameViewport = EditorRuntimeState::GetGameViewport();
			if (!gameViewport.IsValid()) return false;
			const auto& vp = gameViewport;
			vx = vp.x; vy = vp.y; vw = vp.width; vh = vp.height;
		}
		else
		{
			ImGuiViewport* main = ImGui::GetMainViewport();
			vx = main ? main->Pos.x : 0.0f;
			vy = main ? main->Pos.y : 0.0f;
			vw = main ? main->Size.x : ImGui::GetIO().DisplaySize.x;
			vh = main ? main->Size.y : ImGui::GetIO().DisplaySize.y;
		}
		const ImVec2 mouse = ImGui::GetIO().MousePos;
		if (vw < 2.0f || vh < 2.0f || !std::isfinite(mouse.x) || !std::isfinite(mouse.y)) return false;
		if (mouse.x < vx || mouse.y < vy || mouse.x > vx + vw || mouse.y > vy + vh) return false;
		const Screen s = CurrentScreen();
		const float gx = ((mouse.x - vx) / vw) * s.width - s.width * 0.5f;
		const float gy = s.height * 0.5f - ((mouse.y - vy) / vh) * s.height;
		outX = gx / s.scale;
		outY = gy / s.scale;
		return true;
	}

	// ---------------------------------------------------------------
	// 描画の組み立て（Update で並べ、Sprite2D で描く）
	// ---------------------------------------------------------------
	class Builder
	{
	public:
		Builder(Runtime& s, ECS::World& world, const ECS::cmp_SettingsMenu& menu) : m_s(s), m_world(world), m_menu(menu)
		{
			m_s.quads.clear();
			m_s.hits.clear();
			for (auto& [key, slot] : m_s.texts) slot.used = false;
		}

		void Quad(Tex tex, float x, float y, float w, float h, const Color& color, float corner = -1.0f, float rotation = 0.0f, bool flipX = false)
		{
			if (color.w <= 0.002f || w <= 0.0f || h <= 0.0f) return;
			::Quad q;
			q.tex = tex; q.x = x; q.y = y; q.w = w; q.h = h; q.color = color; q.corner = corner; q.rotation = rotation; q.flipX = flipX;
			m_s.quads.push_back(q);
		}

		// 左上・右下で指定する板。
		void Rect(Tex tex, float x0, float y0, float x1, float y1, const Color& color, float corner = -1.0f)
		{
			Quad(tex, (x0 + x1) * 0.5f, (y0 + y1) * 0.5f, std::fabs(x1 - x0), std::fabs(y1 - y0), color, corner);
		}

		void AddHit(Hit::Type type, int index, float x0, float y0, float x1, float y1)
		{
			Hit h;
			h.type = type; h.index = index;
			h.x0 = (std::min)(x0, x1); h.x1 = (std::max)(x0, x1);
			h.y0 = (std::min)(y0, y1); h.y1 = (std::max)(y0, y1);
			m_s.hits.push_back(h);
		}

		void Text(const std::string& key, const std::string& text, float x, float y, const TextStyle& style, float alpha)
		{
			if (alpha <= 0.002f || text.empty()) return;
			TextSlot& slot = m_s.texts[key];
			ECS::cmp_StringRender* sr = nullptr;
			if (slot.entity.IsValid() && m_world.IsAlive(slot.entity)) sr = m_world.Get<ECS::cmp_StringRender>(slot.entity);
			if (!sr)
			{
				slot.entity = m_world.Create();
				sr = m_world.Emplace<ECS::cmp_StringRender>(slot.entity);
				if (!sr)
				{
					m_world.Destroy(slot.entity);
					slot.entity = {};
					return;
				}
				sr->useFixedScreenPosition = true;
				sr->highQualityLargeText = true;
				// 表示サイズの 1.5 倍で Bake する（小さい文字は小さい Bake を使うので縮めすぎず、くっきり出る）。
				sr->fontBakeScale = 1.5f;
				sr->maxFontBakeSize = 256.0f;
			}
			// ポーズ中（Scene 全体の Update 停止中）に重ねて開いても、文字の更新を止めない。
			m_world.AllowEntityDuringGlobalStop(slot.entity, BaseScene::kGameUpdatePhaseMask);
			slot.used = true;
			const Screen screen = CurrentScreen();
			const std::string& font = style.title ? m_menu.titleFontPath : m_menu.bodyFontPath;
			if (sr->text != text) sr->text = text;
			if (sr->fontPath != font) sr->fontPath = font;
			sr->enabled = true;
			sr->fixedScreenPosition = { x * screen.scale, y * screen.scale };
			sr->pivot = { style.pivotX, style.pivotY };
			sr->fontSize = (std::max)(style.size * screen.scale, 1.0f);
			sr->color = ToLinear(style.color);
			sr->displayAlpha = Sat(alpha * style.color.w);
			sr->color.w = 1.0f;
			sr->layer = m_menu.textLayer + style.layerOffset;
			sr->wrapWidth = style.wrap > 0.0f ? style.wrap * screen.scale : 0.0f;
			sr->shadow = style.shadow;
			sr->shadowOffset = { 2.0f * screen.scale, 3.0f * screen.scale };
			sr->shadowColor = { 0.0f, 0.0f, 0.0f, 0.55f };
		}

		void Finish()
		{
			for (auto& [key, slot] : m_s.texts)
			{
				if (slot.used) continue;
				if (auto* sr = (slot.entity.IsValid() && m_world.IsAlive(slot.entity)) ? m_world.Get<ECS::cmp_StringRender>(slot.entity) : nullptr)
				{
					sr->displayAlpha = 0.0f;
					sr->enabled = false;
				}
			}
		}

	private:
		Runtime& m_s;
		ECS::World& m_world;
		const ECS::cmp_SettingsMenu& m_menu;
	};

	// 文字の幅（仮想ピクセル）。フォントは CPU 側の情報だけで測る。
	float MeasureText(ImFont* font, const std::string& text, float size)
	{
		if (!font || text.empty()) return 0.0f;
		constexpr float kBake = 128.0f;
		ImFontBaked* baked = font->GetFontBaked(kBake);
		if (!baked) return size * 0.6f * static_cast<float>(text.size());
		float width = 0.0f;
		const char* c = text.c_str();
		const char* end = c + text.size();
		while (c < end)
		{
			unsigned int cp = 0;
			const int len = ImTextCharFromUtf8(&cp, c, end);
			if (len <= 0) break;
			c += len;
			if (const ImFontGlyph* g = baked->FindGlyph(static_cast<ImWchar>(cp))) width += g->AdvanceX;
		}
		return width * size / kBake;
	}

	ImFont* RequestFont(const std::string& path)
	{
		if (path.empty() || !ImGui::GetCurrentContext()) return nullptr;
		bool failed = false;
		ImFont* font = RuntimeFontManager::Instance().RequestFont(path, RuntimeFontManager::GetRuntimeBakeSize(128.0f), &failed);
		if (!failed && RuntimeFontManager::Instance().GetPendingFontCount() > 0)
		{
			RuntimeFontManager::Instance().ProcessPendingBeforeNewFrame();
			font = RuntimeFontManager::Instance().RequestFont(path, RuntimeFontManager::GetRuntimeBakeSize(128.0f), &failed);
		}
		return failed ? nullptr : font;
	}

	// ---------------------------------------------------------------
	// 音
	// ---------------------------------------------------------------
	void PlaySe(const ECS::cmp_SettingsMenu& menu, const std::string& path, float volumeScale = 1.0f)
	{
		if (path.empty()) return;
		try
		{
			if (auto instance = MyAudio::Instance().Play(path, false))
			{
				// メニューの音はシステム音として、設定の音量に合わせる。時間操作で音程は変えない。
				instance->SetTimeMixExempt(true);
				instance->SetVolume(menu.seVolume * volumeScale * UserSettings::AudioCategoryScale(6));
			}
		}
		catch (...)
		{
			static std::atomic_flag s_exceptionReported = ATOMIC_FLAG_INIT;
			Debug::LogCaughtExceptionOnceNoThrow(s_exceptionReported, "sys_SettingsMenu", "効果音の読み込み・再生（失敗時はスキップ）");
		}
	}


	void PlayCursor(Runtime& s, const ECS::cmp_SettingsMenu& menu)
	{
		if (s.time - s.lastCursorSoundTime < 0.045f) return;
		s.lastCursorSoundTime = s.time;
		GameMenuUi::PlaySe(GameMenuUi::UiSignals::Cursor);
	}

	// ---------------------------------------------------------------
	// 値を変える
	// ---------------------------------------------------------------
	void Commit(Runtime& s, Data& d, Id changed)
	{
		if (IsGraphicsDetail(changed)) d.graphicsPreset = UserSettings::DetectGraphicsPreset(d);
		UserSettings::Set(d);
		s.saveTimer = 0.6f;
	}

	// 左右で値を変える。dir は -1 / +1。戻り値は変わったか。
	bool Adjust(Runtime& s, const Item& item, int itemKey, int dir, bool fromRepeat)
	{
		if (IsLocked(item.id)) return false;
		Data d = UserSettings::Get();
		ItemAnim& anim = s.anims[itemKey];
		switch (item.kind)
		{
		case Kind::Slider:
		{
			const float before = GetSlider(d, item.id);
			float v = before + item.step * static_cast<float>(dir) * (fromRepeat ? 1.0f : 1.0f);
			v = std::round(v / item.step) * item.step;
			v = std::clamp(v, item.minValue, item.maxValue);
			if (std::fabs(v - before) < 1.0e-4f) return false;
			SetSlider(d, item.id, v);
			Commit(s, d, item.id);
			anim.pulse = 1.0f;
			return true;
		}
		case Kind::Toggle:
		{
			const bool before = GetToggle(d, item.id);
			const bool v = dir > 0;
			if (v == before) return false;
			SetToggle(d, item.id, v);
			Commit(s, d, item.id);
			anim.pulse = 1.0f;
			return true;
		}
		case Kind::Choice:
		{
			const int count = ChoiceCycleCount(item);
			if (count <= 1) return false;
			int current = GetChoice(d, item.id);
			if (item.id == Id::Preset && current >= count) current = dir > 0 ? -1 : count; // カスタムから回す
			const int next = ((current + dir) % count + count) % count;
			SetChoice(d, item.id, next);
			Commit(s, d, item.id);
			anim.choiceSlide = static_cast<float>(dir);
			anim.pulse = 1.0f;
			return true;
		}
		default:
			return false;
		}
	}

	// ---------------------------------------------------------------
	// 戻る
	// ---------------------------------------------------------------
	void Leave(Runtime& s, ECS::cmp_SettingsMenu& menu)
	{
		if (s.leaving) return;
		s.leaving = true;
		UserSettings::SaveIfDirty();
		GameMenuUi::PlaySe(GameMenuUi::UiSignals::Decide);

		// ポーズメニューから重ねて開いている時は、シーンを変えずに閉じるだけ。
		if (menu.overlay)
		{
			menu.closed = true;
			return;
		}

		SceneId id{};
		if (menu.returnSceneKey.empty() || !SceneFactory::Instance().TryFindIdByKey(menu.returnSceneKey, id))
		{
			Debug::Logger::Instance().Warn("SettingsMenu", "Return scene '%s' is not registered.", menu.returnSceneKey.c_str());
			s.leaving = false;
			return;
		}
		SceneTransitionDesc desc;
		desc.flowSceneJsonPath = menu.returnFlowJsonPath;
		desc.drawStandardFadeOverlay = menu.returnFlowJsonPath.empty();
		desc.type = SceneTransitionType::FadeBlack;
		desc.fadeOutSeconds = 0.35f;
		desc.minLoadingSeconds = 0.05f;
		desc.fadeInSeconds = 0.35f;
		desc.asyncCpuLoad = true;
		desc.pauseSimulation = true;
		desc.showLoadingBar = false;
		desc.transitionSceneDraw3D = false;
		desc.transitionSceneDraw2D = true;
		desc.keepLoadingSceneThroughFadeIn = true;
		const bool flow = !menu.returnFlowJsonPath.empty();
		desc.waitForFadeOutSignal = flow;
		desc.waitForLoadingSignal = flow;
		desc.waitForFinishSignal = flow;
		desc.isolateTransitionScene = false;
		SceneManager::Instance().RequestChangeSceneWithJson(id, "", desc);
	}

	// ---------------------------------------------------------------
	// 画面を組み立てる
	// ---------------------------------------------------------------
	constexpr float kListLeft = -880.0f, kListRight = 250.0f, kListTop = 282.0f, kListBottom = -398.0f;
	constexpr float kDescLeft = 290.0f, kDescRight = 880.0f;
	constexpr float kRowStride = 76.0f, kRowHeight = 66.0f;
	constexpr float kRowLeft = -862.0f, kRowRight = 232.0f;
	constexpr float kControlLeft = -225.0f, kControlRight = 210.0f;

	float RowY(int index) { return kListTop - 26.0f - kRowHeight * 0.5f - kRowStride * static_cast<float>(index); }

	bool Selectable(const Item& item) { return item.kind != Kind::Section; }

	int FirstSelectable(const Tab& tab)
	{
		for (int i = 0; i < static_cast<int>(tab.items.size()); ++i)
			if (Selectable(tab.items[i])) return i;
		return 0;
	}

	void DrawKeycaps(Builder& b, Runtime& s, const std::vector<const char*>& keys, float rightX, float y, float alpha,
		const std::string& keyPrefix, float height = 42.0f, float textSize = 22.0f)
	{
		// 右端から左へ並べる。
		float x = rightX;
		for (int i = static_cast<int>(keys.size()) - 1; i >= 0; --i)
		{
			// パッドのボタン: 色つきの絵をそのまま貼る。
			const int glyph = PadGlyphs::Find(keys[static_cast<size_t>(i)]);
			if (glyph >= 0)
			{
				const float gh = height * PadGlyphs::kHeightScale;
				const float gw = gh * PadGlyphs::kGlyphs[glyph].aspect;
				b.Quad(static_cast<Tex>(T_PadA + glyph), x - gw * 0.5f, y, gw, gh, Color{ 1.0f, 1.0f, 1.0f, alpha }, 0.0f);
				x -= gw + 8.0f;
				continue;
			}
			const std::string label = keys[static_cast<size_t>(i)];
			const bool isArrow = label == "→" || label == "↑" || label == "←" || label == "↓";
			const float textW = isArrow ? 0.0f : MeasureText(s.titleFont, label, textSize);
			const float w = (std::max)(height, textW + 26.0f);
			const float cx = x - w * 0.5f;
			// 暗いキーに明るい文字（細い字でも読める）。
			b.Quad(T_Keycap, cx, y, w, height, Color{ 0.30f, 0.25f, 0.48f, 0.95f * alpha }, 14.0f);
			b.Quad(T_PanelBorder, cx, y + 2.0f, w - 2.0f, height - 6.0f, Color{ 0.80f, 0.72f, 1.0f, 0.35f * alpha }, 12.0f);
			const Color ink{ 0.96f, 0.94f, 1.0f, 1.0f };
			// 矢印はフォントに無いので、山形の画像を回して描く。
			float arrow = 0.0f;
			if (label == "↑") arrow = kPi * 0.5f;
			else if (label == "←") arrow = kPi;
			else if (label == "↓") arrow = -kPi * 0.5f;
			if (isArrow)
			{
				b.Quad(T_Chevron, cx, y + 2.0f, height * 0.42f, height * 0.42f, Mul(ink, alpha), 0.0f, arrow);
			}
			else
			{
				TextStyle ts; ts.size = textSize; ts.color = ink; ts.pivotX = 0.5f; ts.title = true; ts.layerOffset = 2;
				b.Text(keyPrefix + std::to_string(i), label, cx, y + 3.0f, ts, alpha);
			}
			x -= w + 8.0f;
		}
	}

	float KeycapsWidth(Runtime& s, const std::vector<const char*>& keys, float height = 42.0f, float textSize = 22.0f)
	{
		float total = 0.0f;
		for (const char* k : keys)
		{
			const int glyph = PadGlyphs::Find(k);
			if (glyph >= 0) total += height * PadGlyphs::kHeightScale * PadGlyphs::kGlyphs[glyph].aspect + 8.0f;
			else total += (std::max)(height, MeasureText(s.titleFont, k, textSize) + 26.0f) + 8.0f;
		}
		return (std::max)(total - 8.0f, 0.0f);
	}

	void BuildBackground(Builder& b, Runtime& s, const ECS::cmp_SettingsMenu& menu, float open)
	{
		const Screen screen = CurrentScreen();
		const float vw = screen.width / screen.scale + 4.0f;
		const float vh = screen.height / screen.scale + 4.0f;
		if (menu.overlay)
		{
			// ポーズ中に重ねて開いた時は、止まったゲーム画面を暗くして背景にする。
			b.Quad(T_White, 0, 0, vw, vh, Color{ 0.02f, 0.015f, 0.06f, 0.78f * open });
			b.Quad(T_Vignette, 0, 0, vw, vh, Color{ 0.0f, 0.0f, 0.0f, 0.6f * open });
			return;
		}
		// 背景の絵: このゲームの世界（星空に浮かぶ島と塔、漂う岩）をそのまま撮った1枚（bg_world.png）。
		// 以前の「月夜の墓地の丘」はゲームの宇宙の景色と合っていなかった。光の粒や雲は重ねず、
		// ごくゆっくり寄って動かすだけにする（止まった絵に見せない）。
		const float cover = (std::max)(vw / 1920.0f, vh / 1080.0f) * 1.04f;
		const float zoom = 1.0f + 0.015f * (0.5f + 0.5f * std::sin(s.time * 0.06f));
		const float driftX = std::sin(s.time * 0.035f) * 14.0f;
		b.Quad(T_BgSky, driftX, 0.0f, 1920.0f * cover * zoom, 1080.0f * cover * zoom, Color{ 1, 1, 1, 1 });
		b.Quad(T_White, 0, 0, vw, vh, Color{ 0.02f, 0.02f, 0.05f, menu.backgroundDim * open });
		b.Quad(T_Vignette, 0, 0, vw, vh, Color{ 0.0f, 0.0f, 0.0f, 0.45f * open });
	}

	void BuildHeader(Builder& b, Runtime& s, const ECS::cmp_SettingsMenu& menu, float a, float dy)
	{
		const Color accent = menu.accentColor;
		b.Quad(T_Diamond, -884.0f, 446.0f + dy, 26.0f, 26.0f, Mul(accent, a));
		TextStyle title; title.size = 62.0f; title.title = true; title.shadow = true;
		b.Text("hdr_title", "設定", -858.0f, 446.0f + dy, title, a);
		const float titleW = MeasureText(s.titleFont, "設定", 62.0f);
		TextStyle sub; sub.size = 26.0f; sub.color = WithAlpha(menu.highlightColor, 0.75f); sub.title = true;
		b.Text("hdr_sub", "S E T T I N G S", -858.0f + titleW + 26.0f, 440.0f + dy, sub, a);

		// 右上: 自動保存の案内と、保存した時の表示。
		const float toast = Sat(1.0f - (s.time - s.savedToastTime - 1.2f) / 0.5f) * Sat((s.time - s.savedToastTime) / 0.15f);
		TextStyle note; note.size = 23.0f; note.pivotX = 1.0f; note.color = { 0.80f, 0.78f, 0.92f, 0.6f };
		// 「保存しました」を出している間は案内を消す（同じ場所で重ならないように）。
		b.Text("hdr_note", "設定は自動で保存されます", 880.0f, 446.0f + dy, note, toast > 0.001f ? 0.0f : a);
		TextStyle saved = note; saved.color = { 0.78f, 1.0f, 0.86f, 1.0f };
		b.Text("hdr_saved", "保存しました", 880.0f, 446.0f + dy, saved, a * toast);
		const float savedW = MeasureText(s.bodyFont, "保存しました", 23.0f);
		b.Quad(T_Diamond, 880.0f - savedW - 18.0f, 446.0f + dy, 16.0f, 16.0f, Color{ 0.78f, 1.0f, 0.86f, a * toast });

		b.Quad(T_LineFade, 0.0f, 400.0f + dy, 1840.0f, 2.0f, Color{ accent.x, accent.y, accent.z, 0.55f * a });
	}

	void BuildTabs(Builder& b, Runtime& s, const ECS::cmp_SettingsMenu& menu, float a, float dy, float mouseX, float mouseY, bool hasMouse)
	{
		const auto& tabs = Tabs();
		const int count = static_cast<int>(tabs.size());
		constexpr float kTabW = 300.0f, kTabH = 68.0f, kGap = 14.0f;
		const float total = kTabW * count + kGap * (count - 1);
		const float y = 330.0f + dy;
		const Color accent = menu.accentColor;

		for (int i = 0; i < count; ++i)
		{
			const float x0 = -total * 0.5f + (kTabW + kGap) * i;
			const float cx = x0 + kTabW * 0.5f;
			const bool active = i == s.tab;
			const bool hover = hasMouse && mouseX >= x0 && mouseX <= x0 + kTabW && std::fabs(mouseY - y) <= kTabH * 0.5f;
			if (active)
			{
				b.Quad(T_SoftGlow, cx, y, kTabW + 70.0f, kTabH + 70.0f, WithAlpha(accent, 0.35f * a), 60.0f);
				b.Quad(T_Panel, cx, y, kTabW, kTabH, Color{ accent.x * 0.55f, accent.y * 0.45f, accent.z * 0.85f, 0.95f * a }, 18.0f);
				b.Quad(T_GradientV, cx, y + kTabH * 0.25f, kTabW - 12.0f, kTabH * 0.5f, Color{ 1, 1, 1, 0.10f * a });
				b.Quad(T_PanelBorder, cx, y, kTabW, kTabH, WithAlpha(menu.highlightColor, 0.85f * a), 18.0f);
				b.Quad(T_LineFade, cx, y - kTabH * 0.5f - 7.0f, kTabW * 0.9f, 3.0f, WithAlpha(menu.highlightColor, a));
			}
			else
			{
				b.Quad(T_Panel, cx, y, kTabW, kTabH, Color{ 0.10f, 0.08f, 0.20f, (hover ? 0.78f : 0.58f) * a }, 18.0f);
				b.Quad(T_PanelBorder, cx, y, kTabW, kTabH, WithAlpha(accent, (hover ? 0.55f : 0.22f) * a), 18.0f);
			}
			const Color fg = active ? kWhite : (hover ? Color{ 0.95f, 0.92f, 1.0f, 1.0f } : Color{ 0.76f, 0.72f, 0.90f, 1.0f });
			const std::string label = tabs[static_cast<size_t>(i)].label;
			const float labelW = MeasureText(s.titleFont, label, 30.0f);
			const float iconSize = 34.0f;
			const float groupW = iconSize + 14.0f + labelW;
			const float gx = cx - groupW * 0.5f;
			b.Quad(IconTex(i), gx + iconSize * 0.5f, y, iconSize, iconSize, Mul(fg, a));
			TextStyle ts; ts.size = 30.0f; ts.title = true; ts.color = fg;
			b.Text("tab_" + std::to_string(i), label, gx + iconSize + 14.0f, y + 2.0f, ts, a);
			b.AddHit(Hit::TabButton, i, x0, y - kTabH * 0.5f, x0 + kTabW, y + kTabH * 0.5f);
		}

		// 左右の切り替えキー
		const float kx = total * 0.5f + 44.0f;
		const bool hoverQ = hasMouse && std::fabs(mouseX + kx) < 26.0f && std::fabs(mouseY - y) < 26.0f;
		const bool hoverE = hasMouse && std::fabs(mouseX - kx) < 26.0f && std::fabs(mouseY - y) < 26.0f;
		if (PadGlyphs::IsPadUi())
		{
			// 肩ボタンの絵は横に長いので、キーキャップと同じ中心に置く（右端 = 中心 + 半分の幅）。
			const float half = 42.0f * PadGlyphs::kHeightScale * PadGlyphs::kGlyphs[PadGlyphs::Find("@LB")].aspect * 0.5f;
			DrawKeycaps(b, s, { "@LB" }, -kx + half, y, a * (hoverQ ? 1.0f : 0.85f), "tabkey_q");
			DrawKeycaps(b, s, { "@RB" }, kx + half, y, a * (hoverE ? 1.0f : 0.85f), "tabkey_e");
		}
		else
		{
			DrawKeycaps(b, s, { "Q" }, -kx + 22.0f, y, a * (hoverQ ? 1.0f : 0.75f), "tabkey_q");
			DrawKeycaps(b, s, { "E" }, kx + 22.0f, y, a * (hoverE ? 1.0f : 0.75f), "tabkey_e");
		}
		b.AddHit(Hit::PrevTab, 0, -kx - 28.0f, y - 28.0f, -kx + 28.0f, y + 28.0f);
		b.AddHit(Hit::NextTab, 0, kx - 28.0f, y - 28.0f, kx + 28.0f, y + 28.0f);
	}

	void BuildPanelFrame(Builder& b, const ECS::cmp_SettingsMenu& menu, float x0, float y0, float x1, float y1, float a)
	{
		const Color accent = menu.accentColor;
		b.Rect(T_Panel, x0, y0, x1, y1, Mul(menu.panelColor, a), 26.0f);
		b.Quad(T_GradientV, (x0 + x1) * 0.5f, y0 - 60.0f, std::fabs(x1 - x0) - 20.0f, 120.0f, Color{ accent.x, accent.y, accent.z, 0.06f * a });
		b.Rect(T_PanelBorder, x0, y0, x1, y1, WithAlpha(accent, 0.30f * a), 26.0f);
		// タイトル画面のボタン枠と同じ、四角く巻いた飾りの角。
		const float o = 40.0f, inset = 12.0f;
		const Color deco = WithAlpha(menu.highlightColor, 0.75f * a);
		b.Quad(T_Ornament, x0 + inset + o * 0.5f, y0 - inset - o * 0.5f, o, o, deco, 0.0f, 0.0f);
		b.Quad(T_Ornament, x1 - inset - o * 0.5f, y0 - inset - o * 0.5f, o, o, deco, 0.0f, -kPi * 0.5f);
		b.Quad(T_Ornament, x1 - inset - o * 0.5f, y1 + inset + o * 0.5f, o, o, deco, 0.0f, kPi);
		b.Quad(T_Ornament, x0 + inset + o * 0.5f, y1 + inset + o * 0.5f, o, o, deco, 0.0f, kPi * 0.5f);
	}

	// 1行分の操作部品（右側）を組み立てる。
	void BuildControl(Builder& b, Runtime& s, const ECS::cmp_SettingsMenu& menu, const Item& item, int itemKey,
		float y, float a, bool selected, float mouseX, float mouseY, bool hasMouse, float dt)
	{
		const Data& d = UserSettings::Get();
		const Color accent = menu.accentColor;
		ItemAnim& anim = s.anims[itemKey];
		anim.pulse = Approach(anim.pulse, 0.0f, dt, 6.0f);
		const std::string key = "ctl_" + std::to_string(itemKey);
		const bool locked = IsLocked(item.id);
		auto hovered = [&](float x0, float y0, float x1, float y1)
		{
			return hasMouse && mouseX >= x0 && mouseX <= x1 && mouseY >= y0 && mouseY <= y1;
		};

		if (locked)
		{
			TextStyle ts; ts.size = 25.0f; ts.pivotX = 0.5f; ts.color = { 0.62f, 0.58f, 0.72f, 1.0f };
			b.Text(key + "_lock", LockReason(item.id), (kControlLeft + kControlRight) * 0.5f, y, ts, a);
			return;
		}

		switch (item.kind)
		{
		case Kind::Slider:
		{
			const float value = GetSlider(d, item.id);
			const float norm = Sat((value - item.minValue) / (std::max)(item.maxValue - item.minValue, 1.0e-4f));
			anim.slider = anim.slider < 0.0f ? norm : Approach(anim.slider, norm, dt, 22.0f);
			const float t0 = kControlLeft + 10.0f, t1 = kControlRight - 96.0f;
			const float knobX = Lerp(t0, t1, anim.slider);
			const bool hoverTrack = hovered(t0 - 16.0f, y - 22.0f, t1 + 16.0f, y + 22.0f) || s.dragItem == itemKey;
			b.Quad(T_Pill, (t0 + t1) * 0.5f, y, t1 - t0 + 12.0f, 12.0f, Color{ 0.02f, 0.02f, 0.06f, 0.75f * a }, 6.0f);
			if (knobX - t0 > 1.0f)
			{
				b.Quad(T_Pill, (t0 + knobX) * 0.5f, y, knobX - t0 + 12.0f, 12.0f,
					Mix(Color{ accent.x * 0.7f, accent.y * 0.6f, accent.z, 1.0f }, menu.highlightColor, 0.25f * anim.slider + 0.4f * anim.pulse) * a, 6.0f);
			}
			// 目盛り（25% ごと）
			for (int i = 1; i < 4; ++i)
			{
				const float tx = Lerp(t0, t1, i * 0.25f);
				b.Quad(T_White, tx, y, 2.0f, 6.0f, Color{ 1, 1, 1, 0.18f * a });
			}
			const float knob = (selected ? 30.0f : 26.0f) + (hoverTrack ? 4.0f : 0.0f);
			if (selected) b.Quad(T_CircleGlow, knobX, y, knob * 2.6f, knob * 2.6f, WithAlpha(accent, (0.55f + 0.4f * anim.pulse) * a));
			b.Quad(T_Circle, knobX, y - 2.0f, knob, knob, Color{ 0.0f, 0.0f, 0.0f, 0.35f * a });
			b.Quad(T_Circle, knobX, y, knob, knob, Color{ 1.0f, 1.0f, 1.0f, a });
			b.Quad(T_Circle, knobX, y, knob * 0.42f, knob * 0.42f, WithAlpha(accent, a));
			TextStyle ts; ts.size = 30.0f; ts.pivotX = 1.0f; ts.title = true;
			ts.color = Mix(Color{ 0.92f, 0.90f, 1.0f, 1.0f }, menu.highlightColor, anim.pulse);
			b.Text(key + "_val", FormatSlider(item.id, value), kControlRight, y + 2.0f, ts, a);
			b.AddHit(Hit::SliderTrack, itemKey, t0 - 20.0f, y - 26.0f, t1 + 20.0f, y + 26.0f);
			break;
		}
		case Kind::Toggle:
		{
			const bool on = GetToggle(d, item.id);
			anim.toggle = anim.toggle < 0.0f ? (on ? 1.0f : 0.0f) : Approach(anim.toggle, on ? 1.0f : 0.0f, dt, 18.0f);
			constexpr float kSegW = 200.0f, kSegH = 46.0f, kGap = 10.0f;
			const float offX = kControlRight - kSegW * 2.0f - kGap + kSegW * 0.5f;
			const float onX = kControlRight - kSegW * 0.5f;
			b.Quad(T_Pill, (offX + onX) * 0.5f, y, kSegW * 2.0f + kGap + 8.0f, kSegH + 8.0f, Color{ 0.02f, 0.02f, 0.06f, 0.6f * a }, 27.0f);
			// 選ばれている側へ滑る明るい板
			const float hx = Lerp(offX, onX, anim.toggle);
			const Color on1{ accent.x * 0.75f, accent.y * 0.62f, accent.z, 1.0f };
			const Color off1{ 0.34f, 0.32f, 0.44f, 1.0f };
			b.Quad(T_Pill, hx, y, kSegW, kSegH, Mix(off1, on1, anim.toggle) * a, 23.0f);
			b.Quad(T_PillBorder, hx, y, kSegW, kSegH, WithAlpha(menu.highlightColor, (0.35f + 0.5f * anim.pulse) * a), 23.0f);
			const bool hoverOff = hovered(offX - kSegW * 0.5f, y - kSegH * 0.5f, offX + kSegW * 0.5f, y + kSegH * 0.5f);
			const bool hoverOn = hovered(onX - kSegW * 0.5f, y - kSegH * 0.5f, onX + kSegW * 0.5f, y + kSegH * 0.5f);
			TextStyle ts; ts.size = 27.0f; ts.pivotX = 0.5f; ts.title = true;
			ts.color = Mix(Color{ 0.62f, 0.58f, 0.74f, 1.0f }, kWhite, (1.0f - anim.toggle) * 0.9f + (hoverOff ? 0.3f : 0.0f));
			b.Text(key + "_off", "オフ", offX, y + 2.0f, ts, a);
			ts.color = Mix(Color{ 0.62f, 0.58f, 0.74f, 1.0f }, kWhite, anim.toggle * 0.9f + (hoverOn ? 0.3f : 0.0f));
			b.Text(key + "_on", "オン", onX, y + 2.0f, ts, a);
			b.AddHit(Hit::ToggleOff, itemKey, offX - kSegW * 0.5f, y - kSegH * 0.5f, offX + kSegW * 0.5f, y + kSegH * 0.5f);
			b.AddHit(Hit::ToggleOn, itemKey, onX - kSegW * 0.5f, y - kSegH * 0.5f, onX + kSegW * 0.5f, y + kSegH * 0.5f);
			break;
		}
		case Kind::Choice:
		{
			const std::vector<std::string> labels = ChoiceLabels(item);
			const int count = static_cast<int>(labels.size());
			const int current = std::clamp(GetChoice(d, item.id), 0, (std::max)(count - 1, 0));
			anim.choiceSlide = Approach(anim.choiceSlide, 0.0f, dt, 14.0f);
			const float cx = (kControlLeft + kControlRight) * 0.5f;
			const float leftX = kControlLeft + 24.0f, rightX = kControlRight - 24.0f;
			const bool hoverL = hovered(leftX - 30.0f, y - 30.0f, leftX + 30.0f, y + 30.0f);
			const bool hoverR = hovered(rightX - 30.0f, y - 30.0f, rightX + 30.0f, y + 30.0f);
			const float arrowA = selected ? 1.0f : 0.55f;
			const float bumpL = anim.choiceSlide < 0.0f ? -anim.choiceSlide * 8.0f : 0.0f;
			const float bumpR = anim.choiceSlide > 0.0f ? anim.choiceSlide * 8.0f : 0.0f;
			if (hoverL) b.Quad(T_CircleGlow, leftX, y, 80.0f, 80.0f, WithAlpha(accent, 0.45f * a));
			if (hoverR) b.Quad(T_CircleGlow, rightX, y, 80.0f, 80.0f, WithAlpha(accent, 0.45f * a));
			b.Quad(T_Chevron, leftX - bumpL, y, 34.0f, 34.0f, Mix(menu.highlightColor, kWhite, hoverL ? 1.0f : 0.0f) * (a * arrowA), 0.0f, 0.0f, true);
			b.Quad(T_Chevron, rightX + bumpR, y, 34.0f, 34.0f, Mix(menu.highlightColor, kWhite, hoverR ? 1.0f : 0.0f) * (a * arrowA));
			TextStyle ts; ts.size = 29.0f; ts.pivotX = 0.5f; ts.title = true;
			ts.color = Mix(kWhite, menu.highlightColor, anim.pulse * 0.6f);
			const float slide = anim.choiceSlide * 26.0f;
			b.Text(key + "_val", count > 0 ? labels[static_cast<size_t>(current)] : std::string(), cx + slide, y + 6.0f, ts, a * (1.0f - std::fabs(anim.choiceSlide) * 0.6f));
			// どこを選んでいるかの点
			const int pips = item.id == Id::Preset ? UserSettings::Preset_Custom : count;
			const float pipGap = 16.0f;
			for (int i = 0; i < pips; ++i)
			{
				const float px = cx + (i - (pips - 1) * 0.5f) * pipGap;
				const bool on = i == current;
				b.Quad(T_Circle, px, y - 22.0f, on ? 9.0f : 6.0f, on ? 9.0f : 6.0f,
					on ? WithAlpha(menu.highlightColor, a) : Color{ 1, 1, 1, 0.25f * a });
			}
			b.AddHit(Hit::ChoicePrev, itemKey, leftX - 34.0f, y - 30.0f, leftX + 34.0f, y + 30.0f);
			b.AddHit(Hit::ChoiceNext, itemKey, rightX - 34.0f, y - 30.0f, rightX + 34.0f, y + 30.0f);
			break;
		}
		case Kind::Button:
		{
			const float cx = (kControlLeft + kControlRight) * 0.5f;
			constexpr float kW = 300.0f, kH = 48.0f;
			const bool hover = hovered(cx - kW * 0.5f, y - kH * 0.5f, cx + kW * 0.5f, y + kH * 0.5f);
			b.Quad(T_Pill, cx, y, kW, kH, Color{ 0.55f, 0.18f, 0.30f, (hover || selected ? 0.85f : 0.55f) * a }, 24.0f);
			b.Quad(T_PillBorder, cx, y, kW, kH, Color{ 1.0f, 0.70f, 0.78f, (hover ? 0.9f : 0.45f) * a }, 24.0f);
			TextStyle ts; ts.size = 27.0f; ts.pivotX = 0.5f; ts.title = true;
			b.Text(key + "_btn", "初期化する", cx, y + 2.0f, ts, a);
			b.AddHit(Hit::ActionButton, itemKey, cx - kW * 0.5f, y - kH * 0.5f, cx + kW * 0.5f, y + kH * 0.5f);
			break;
		}
		default:
			break;
		}
	}

	void BuildList(Builder& b, Runtime& s, const ECS::cmp_SettingsMenu& menu, float a, float dy, float mouseX, float mouseY, bool hasMouse, float dt)
	{
		const Tab& tab = Tabs()[static_cast<size_t>(s.tab)];
		BuildPanelFrame(b, menu, kListLeft, kListTop + dy, kListRight, kListBottom + dy, a);

		// タブを切り替えた直後は、項目が少しずつ右から入ってくる。
		const float since = s.time - s.tabChangeTime;
		const int sel = s.selected[static_cast<size_t>(s.tab)];

		// 選択中の行の光（行の間を滑って移動する）
		const float targetY = RowY(sel);
		if (s.highlightSnap) { s.highlightY = targetY; s.highlightSnap = false; }
		s.highlightY = Approach(s.highlightY, targetY, dt, 20.0f);
		const float hy = s.highlightY + dy;
		const Color accent = menu.accentColor;
		const float hlA = a * Sat(since / 0.15f);
		b.Quad(T_SoftGlow, (kRowLeft + kRowRight) * 0.5f, hy, kRowRight - kRowLeft + 60.0f, kRowHeight + 60.0f, WithAlpha(accent, 0.22f * hlA), 60.0f);
		b.Quad(T_Panel, (kRowLeft + kRowRight) * 0.5f, hy, kRowRight - kRowLeft, kRowHeight, Color{ accent.x * 0.35f, accent.y * 0.28f, accent.z * 0.6f, 0.55f * hlA }, 14.0f);
		b.Quad(T_GradientH, kRowLeft + 330.0f, hy, 660.0f, kRowHeight - 6.0f, WithAlpha(accent, 0.45f * hlA));
		b.Quad(T_PanelBorder, (kRowLeft + kRowRight) * 0.5f, hy, kRowRight - kRowLeft, kRowHeight, WithAlpha(menu.highlightColor, 0.55f * hlA), 14.0f);
		b.Quad(T_Pill, kRowLeft + 7.0f, hy, 6.0f, kRowHeight - 18.0f, WithAlpha(menu.highlightColor, hlA), 3.0f);

		for (int i = 0; i < static_cast<int>(tab.items.size()); ++i)
		{
			const Item& item = tab.items[static_cast<size_t>(i)];
			const int itemKey = ItemKey(s.tab, i);
			const float appear = EaseOutCubic((since - 0.03f * i) / 0.28f);
			const float ra = a * appear;
			const float ox = (1.0f - appear) * 40.0f * static_cast<float>(s.tabDirection);
			const float y = RowY(i) + dy;
			const bool selected = i == sel;

			// 行の地（交互にごく薄く）
			if (!selected && (i % 2) == 0)
				b.Quad(T_Panel, (kRowLeft + kRowRight) * 0.5f + ox, y, kRowRight - kRowLeft, kRowHeight, Color{ 1, 1, 1, 0.025f * ra }, 14.0f);

			const bool locked = IsLocked(item.id);
			TextStyle ls; ls.size = 30.0f; ls.title = true;
			ls.color = locked ? Color{ 0.55f, 0.52f, 0.64f, 1.0f } : (selected ? kWhite : Color{ 0.84f, 0.81f, 0.94f, 1.0f });
			b.Text("row_" + std::to_string(itemKey), item.label, kRowLeft + 40.0f + ox, y + 2.0f, ls, ra);

			// 行の当たりを先に置く（部品の当たりが後なので、重なった所では部品が優先される）。
			b.AddHit(Hit::Row, i, kRowLeft, y - kRowHeight * 0.5f, kRowRight, y + kRowHeight * 0.5f);
			BuildControl(b, s, menu, item, itemKey, y, ra, selected, mouseX - ox, mouseY, hasMouse, dt);
		}
	}

	void BuildDescription(Builder& b, Runtime& s, const ECS::cmp_SettingsMenu& menu, float a, float dy)
	{
		const Tab& tab = Tabs()[static_cast<size_t>(s.tab)];
		BuildPanelFrame(b, menu, kDescLeft, kListTop + dy, kDescRight, kListBottom + dy, a);
		const int sel = std::clamp(s.selected[static_cast<size_t>(s.tab)], 0, static_cast<int>(tab.items.size()) - 1);
		const Item& item = tab.items[static_cast<size_t>(sel)];
		const Color accent = menu.accentColor;

		// 大きく薄いアイコンを背景に。
		b.Quad(IconTex(s.tab), kDescRight - 150.0f, kListBottom + 150.0f + dy, 240.0f, 240.0f, WithAlpha(menu.highlightColor, 0.06f * a));

		// 選んだ項目が変わるたびに、少し下から浮かび上がる。
		static int s_lastKey = -1;
		static float s_changeTime = 0.0f;
		const int key = ItemKey(s.tab, sel);
		if (key != s_lastKey) { s_lastKey = key; s_changeTime = s.time; }
		const float t = EaseOutCubic((s.time - s_changeTime) / 0.25f);
		const float da = a * t, ody = (1.0f - t) * -14.0f;

		const float x = kDescLeft + 36.0f;
		TextStyle cat; cat.size = 23.0f; cat.title = true; cat.color = WithAlpha(accent, 1.0f);
		b.Text("desc_cat", std::string(tab.english) + "  /  " + tab.label, x, kListTop - 40.0f + dy, cat, a);
		TextStyle title; title.size = 40.0f; title.title = true; title.shadow = true;
		b.Text("desc_title", item.label, x, kListTop - 96.0f + dy + ody, title, da);
		b.Quad(T_Divider, (kDescLeft + kDescRight) * 0.5f, kListTop - 142.0f + dy, kDescRight - kDescLeft - 60.0f, 20.0f, WithAlpha(menu.highlightColor, 0.55f * a));

		std::string body = item.description;
		TextStyle bs; bs.size = 27.0f; bs.pivotY = 0.0f; bs.wrap = kDescRight - kDescLeft - 72.0f; bs.color = { 0.88f, 0.86f, 0.97f, 1.0f };
		b.Text("desc_body", body, x, kListTop - 176.0f + dy + ody, bs, da);

		// グラフィックは負荷の目安を出す。
		const int impact = PerformanceImpact(UserSettings::Get(), item.id);
		float footerY = kListBottom + 70.0f + dy;
		if (IsUnsupported(item.id))
		{
			TextStyle ws; ws.size = 24.0f; ws.color = { 1.0f, 0.74f, 0.62f, 1.0f };
			b.Text("desc_lock", "この環境（ビルド構成・GPU）では使用できません。", x, footerY, ws, da);
		}
		else if (item.id == Id::WindowMode || item.id == Id::WindowSize)
		{
			// 今のゲーム画面の大きさ（実ピクセル）。
			char buf[96];
			std::snprintf(buf, sizeof(buf), "今の画面: %u × %u", Dx12Device::Instance().GetWidth(), Dx12Device::Instance().GetHeight());
			TextStyle ns; ns.size = 23.0f; ns.color = { 0.75f, 0.73f, 0.86f, 1.0f };
			b.Text("desc_note", buf, x, footerY, ns, da);
		}
		else if (item.id == Id::FrameRate && UserSettings::Get().vsync)
		{
			TextStyle ns; ns.size = 23.0f; ns.color = { 0.75f, 0.73f, 0.86f, 1.0f };
			b.Text("desc_note", "垂直同期がオンの間は、モニターの更新に合わせます。", x, footerY, ns, da);
		}
		else if (impact >= 0)
		{
			TextStyle ls; ls.size = 24.0f; ls.title = true; ls.color = { 0.80f, 0.78f, 0.92f, 1.0f };
			b.Text("desc_impact", "動作の重さ", x, footerY, ls, da);
			const float bx = x + 150.0f;
			for (int i = 0; i < 5; ++i)
			{
				const bool on = i < impact;
				const Color c = on ? Mix(Color{ 0.55f, 0.85f, 0.70f, 1.0f }, Color{ 1.0f, 0.55f, 0.45f, 1.0f }, i / 4.0f) : Color{ 1, 1, 1, 0.14f };
				b.Quad(T_Pill, bx + i * 46.0f, footerY, 38.0f, 12.0f, Mul(c, da), 6.0f);
			}
		}
		else if (item.id == Id::FrameRate || item.id == Id::VSync)
		{
			TextStyle ns; ns.size = 23.0f; ns.color = { 0.75f, 0.73f, 0.86f, 1.0f };
			b.Text("desc_note", "変更はすぐに反映されます。", x, footerY, ns, da);
		}
	}

	void BuildFooter(Builder& b, Runtime& s, const ECS::cmp_SettingsMenu& menu, float a, float dy, float mouseX, float mouseY, bool hasMouse)
	{
		const float y = -458.0f + dy;
		// 左: 戻る（クリックできる）
		const float bx0 = -884.0f, bx1 = -700.0f;
		const bool hover = hasMouse && mouseX >= bx0 && mouseX <= bx1 && std::fabs(mouseY - y) < 30.0f;
		b.Quad(T_Pill, (bx0 + bx1) * 0.5f, y, bx1 - bx0, 54.0f, Color{ 0.10f, 0.08f, 0.20f, (hover ? 0.9f : 0.6f) * a }, 27.0f);
		b.Quad(T_PillBorder, (bx0 + bx1) * 0.5f, y, bx1 - bx0, 54.0f, WithAlpha(menu.accentColor, (hover ? 0.9f : 0.35f) * a), 27.0f);
		if (PadGlyphs::IsPadUi()) DrawKeycaps(b, s, { "@B" }, bx0 + 72.0f, y, a, "ft_back_key", 38.0f, 19.0f);
		else DrawKeycaps(b, s, { "Esc" }, bx0 + 84.0f, y, a, "ft_back_key", 38.0f, 19.0f);
		TextStyle ts; ts.size = 27.0f; ts.title = true; ts.color = hover ? kWhite : Color{ 0.88f, 0.86f, 0.98f, 1.0f };
		b.Text("ft_back", "戻る", bx0 + 100.0f, y + 2.0f, ts, a);
		b.AddHit(Hit::Back, 0, bx0, y - 28.0f, bx1, y + 28.0f);

		// 右: 操作の案内（右から左へ並べる）
		struct Hint { std::vector<const char*> keys; const char* label; };
		static const std::vector<Hint> kKeyboardHints = {
			{ { "Enter" }, "決定" },
			{ { "←", "→" }, "変更" },
			{ { "↑", "↓" }, "選択" },
			{ { "Q", "E" }, "タブ" },
		};
		static const std::vector<Hint> kPadHints = {
			{ { "@A" }, "決定" },
			{ { "@DPAD_LR" }, "変更" },
			{ { "@DPAD_UD" }, "選択" },
			{ { "@LB", "@RB" }, "タブ" },
		};
		const std::vector<Hint>& hints = PadGlyphs::Pick(kKeyboardHints, kPadHints);
		float x = 884.0f;
		TextStyle hs; hs.size = 24.0f; hs.pivotX = 1.0f; hs.color = { 0.84f, 0.82f, 0.95f, 1.0f };
		int n = 0;
		for (const Hint& h : hints)
		{
			b.Text("ft_hint_" + std::to_string(n), h.label, x, y + 2.0f, hs, a);
			x -= MeasureText(s.bodyFont, h.label, 24.0f) + 12.0f;
			DrawKeycaps(b, s, h.keys, x, y, a * 0.9f, "ft_hint_key_" + std::to_string(n) + "_", 36.0f, 18.0f);
			x -= KeycapsWidth(s, h.keys, 36.0f, 18.0f) + 34.0f;
			++n;
		}
	}

	void BuildDialog(Builder& b, Runtime& s, const ECS::cmp_SettingsMenu& menu, float mouseX, float mouseY, bool hasMouse)
	{
		const float t = EaseOutCubic((s.time - s.dialogTime) / 0.22f);
		const float pop = EaseOutBack((s.time - s.dialogTime) / 0.30f);
		const Screen screen = CurrentScreen();
		b.Quad(T_White, 0, 0, screen.width / screen.scale + 4.0f, screen.height / screen.scale + 4.0f, Color{ 0.01f, 0.0f, 0.04f, 0.72f * t });
		const float w = 820.0f * (0.92f + 0.08f * pop), h = 330.0f * (0.92f + 0.08f * pop);
		b.Quad(T_SoftGlow, 0, 0, w + 120.0f, h + 120.0f, WithAlpha(menu.accentColor, 0.35f * t), 80.0f);
		BuildPanelFrame(b, menu, -w * 0.5f, h * 0.5f, w * 0.5f, -h * 0.5f, t);
		b.Quad(T_Panel, 0, 0, w - 8.0f, h - 8.0f, Color{ 0.07f, 0.05f, 0.14f, 0.96f * t }, 24.0f);

		TextStyle title; title.size = 38.0f; title.title = true; title.pivotX = 0.5f; title.layerOffset = 10;
		b.Text("dlg_title", "設定を初期化しますか？", 0.0f, 92.0f, title, t);
		TextStyle body; body.size = 26.0f; body.pivotX = 0.5f; body.color = { 0.86f, 0.84f, 0.96f, 1.0f }; body.layerOffset = 10;
		b.Text("dlg_body", "すべての項目が最初の状態に戻ります。", 0.0f, 36.0f, body, t);

		const char* labels[2] = { "はい", "いいえ" };
		for (int i = 0; i < 2; ++i)
		{
			const float cx = i == 0 ? -150.0f : 150.0f, cy = -72.0f;
			constexpr float kW = 240.0f, kH = 60.0f;
			const bool hover = hasMouse && std::fabs(mouseX - cx) <= kW * 0.5f && std::fabs(mouseY - cy) <= kH * 0.5f;
			const bool active = s.dialogChoice == i;
			const Color fill = active ? (i == 0 ? Color{ 0.62f, 0.22f, 0.34f, 1.0f } : Color{ menu.accentColor.x * 0.7f, menu.accentColor.y * 0.6f, menu.accentColor.z, 1.0f })
				: Color{ 0.16f, 0.13f, 0.28f, 1.0f };
			if (active) b.Quad(T_SoftGlow, cx, cy, kW + 60.0f, kH + 60.0f, WithAlpha(fill, 0.5f * t), 50.0f);
			b.Quad(T_Pill, cx, cy, kW, kH, Mul(fill, t * (hover || active ? 1.0f : 0.8f)), 30.0f);
			b.Quad(T_PillBorder, cx, cy, kW, kH, WithAlpha(menu.highlightColor, (active ? 0.9f : 0.3f) * t), 30.0f);
			TextStyle ts; ts.size = 29.0f; ts.title = true; ts.pivotX = 0.5f; ts.layerOffset = 10;
			b.Text(std::string("dlg_btn") + std::to_string(i), labels[i], cx, cy + 2.0f, ts, t);
			b.AddHit(i == 0 ? Hit::DialogYes : Hit::DialogNo, 0, cx - kW * 0.5f, cy - kH * 0.5f, cx + kW * 0.5f, cy + kH * 0.5f);
		}
	}

	// ---------------------------------------------------------------
	// 入力
	// ---------------------------------------------------------------
	struct Input
	{
		bool up = false, down = false, left = false, right = false;
		bool leftHeld = false, rightHeld = false;
		bool confirm = false, back = false, prevTab = false, nextTab = false;
	};

	Input ReadInput(Runtime& s, float dt)
	{
		Input in{};
		const auto& key = KEY;
		in.up = key.ButtonOne(VK_UP) || key.ButtonOne('W') || key.ControllerButtonOne(XINPUT_GAMEPAD_DPAD_UP);
		in.down = key.ButtonOne(VK_DOWN) || key.ButtonOne('S') || key.ControllerButtonOne(XINPUT_GAMEPAD_DPAD_DOWN);
		in.left = key.ButtonOne(VK_LEFT) || key.ButtonOne('A') || key.ControllerButtonOne(XINPUT_GAMEPAD_DPAD_LEFT);
		in.right = key.ButtonOne(VK_RIGHT) || key.ButtonOne('D') || key.ControllerButtonOne(XINPUT_GAMEPAD_DPAD_RIGHT);
		in.leftHeld = key.ButtonPush(VK_LEFT) || key.ButtonPush('A') || key.ControllerButtonPush(XINPUT_GAMEPAD_DPAD_LEFT);
		in.rightHeld = key.ButtonPush(VK_RIGHT) || key.ButtonPush('D') || key.ControllerButtonPush(XINPUT_GAMEPAD_DPAD_RIGHT);
		in.confirm = key.ButtonOne(VK_RETURN) || key.ButtonOne(VK_SPACE) || key.ControllerButtonOne(XINPUT_GAMEPAD_A);
		in.back = key.ButtonOne(VK_ESCAPE) || key.ButtonOne(VK_BACK) || key.ControllerButtonOne(XINPUT_GAMEPAD_B);
		in.prevTab = key.ButtonOne('Q') || key.ControllerButtonOne(XINPUT_GAMEPAD_LEFT_SHOULDER);
		in.nextTab = key.ButtonOne('E') || key.ControllerButtonOne(XINPUT_GAMEPAD_RIGHT_SHOULDER);

		// 左スティック（倒した瞬間と、倒し続けた時の繰り返し）
		const float sx = static_cast<float>(key.GetLeftStickX()) / 32767.0f;
		const float sy = static_cast<float>(key.GetLeftStickY()) / 32767.0f;
		s.stickCooldown -= dt;
		if (std::fabs(sx) < 0.5f && std::fabs(sy) < 0.5f) s.stickCooldown = 0.0f;
		else if (s.stickCooldown <= 0.0f)
		{
			if (std::fabs(sy) >= std::fabs(sx)) { (sy > 0.0f ? in.up : in.down) = true; }
			else { (sx > 0.0f ? in.right : in.left) = true; }
			s.stickCooldown = 0.22f;
		}
		return in;
	}

	void SelectTab(Runtime& s, const ECS::cmp_SettingsMenu& menu, int tab)
	{
		const int count = static_cast<int>(Tabs().size());
		tab = ((tab % count) + count) % count;
		if (tab == s.tab) return;
		s.tabDirection = tab > s.tab ? 1 : -1;
		s.prevTab = s.tab;
		s.tab = tab;
		s.tabChangeTime = s.time;
		s.highlightSnap = true;
		s.dragItem = -1;
		GameMenuUi::PlaySe(GameMenuUi::UiSignals::Cursor);
	}

	void MoveSelection(Runtime& s, const ECS::cmp_SettingsMenu& menu, int dir)
	{
		const Tab& tab = Tabs()[static_cast<size_t>(s.tab)];
		const int count = static_cast<int>(tab.items.size());
		int sel = s.selected[static_cast<size_t>(s.tab)];
		for (int i = 0; i < count; ++i)
		{
			sel = ((sel + dir) % count + count) % count;
			if (Selectable(tab.items[static_cast<size_t>(sel)])) break;
		}
		if (sel != s.selected[static_cast<size_t>(s.tab)])
		{
			s.selected[static_cast<size_t>(s.tab)] = sel;
			PlayCursor(s, menu);
		}
	}

	void Activate(Runtime& s, const ECS::cmp_SettingsMenu& menu, const Item& item, int itemKey)
	{
		if (IsLocked(item.id)) return;
		switch (item.kind)
		{
		case Kind::Toggle:
			if (Adjust(s, item, itemKey, GetToggle(UserSettings::Get(), item.id) ? -1 : 1, false)) GameMenuUi::PlaySe(GameMenuUi::UiSignals::Decide);
			break;
		case Kind::Choice:
			if (Adjust(s, item, itemKey, 1, false)) GameMenuUi::PlaySe(GameMenuUi::UiSignals::Decide);
			break;
		case Kind::Button:
			if (item.id == Id::ResetAll)
			{
				s.dialogOpen = true;
				s.dialogTime = s.time;
				s.dialogChoice = 1;
				GameMenuUi::PlaySe(GameMenuUi::UiSignals::Decide);
			}
			break;
		default:
			break;
		}
	}

	void CloseDialog(Runtime& s, const ECS::cmp_SettingsMenu& menu, bool accept)
	{
		s.dialogOpen = false;
		GameMenuUi::PlaySe(GameMenuUi::UiSignals::Decide);
		if (accept)
		{
			UserSettings::ResetToDefaults();
			s.saveTimer = 0.05f;
			s.anims.clear();
		}
	}

	// このフレームのマウスの状態。
	struct MouseFrame
	{
		bool has = false;
		float x = 0.0f;
		float y = 0.0f;
		bool clicked = false;
		bool down = false;
		bool moved = false;
	};

	// 「動いた」は OS 上のカーソルが実際に動いた時だけ。ウィンドウ ⇔ フルスクリーンや大きさの変更では、
	// マウスが止まっていても画面の中での位置が変わるので、それで行が勝手に選ばれないようにする。
	MouseFrame ReadMouseFrame(Runtime& s, bool hasMouse, float mouseX, float mouseY)
	{
		MouseFrame m;
		m.has = hasMouse;
		m.x = mouseX;
		m.y = mouseY;
		m.clicked = ImGui::GetCurrentContext() && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
		m.down = ImGui::GetCurrentContext() && ImGui::IsMouseDown(ImGuiMouseButton_Left);
		POINT cursor{};
		const bool cursorOk = ::GetCursorPos(&cursor) != FALSE;
		m.moved = hasMouse && cursorOk && s.lastCursor.x != LONG_MIN && (cursor.x != s.lastCursor.x || cursor.y != s.lastCursor.y);
		if (cursorOk) s.lastCursor = cursor;
		if (hasMouse) { s.lastMouseX = mouseX; s.lastMouseY = mouseY; }
		return m;
	}

	// 後から足したもの（手前の部品）を優先する。
	const Hit* FindTopHit(const Runtime& s, float x, float y)
	{
		for (auto it = s.hits.rbegin(); it != s.hits.rend(); ++it)
		{
			if (it->Contains(x, y)) return &*it;
		}
		return nullptr;
	}

	// 「初期設定に戻す」の確認ダイアログ。0=はい、1=いいえ。
	void HandleDialogInput(Runtime& s, const ECS::cmp_SettingsMenu& menu, const Input& in, const MouseFrame& mouse)
	{
		if (in.left || in.right) { s.dialogChoice = 1 - s.dialogChoice; PlayCursor(s, menu); }
		if (in.back) { CloseDialog(s, menu, false); return; }
		if (in.confirm) { CloseDialog(s, menu, s.dialogChoice == 0); return; }
		if (!mouse.has) return;
		const Hit* hit = FindTopHit(s, mouse.x, mouse.y);
		if (!hit || (hit->type != Hit::DialogYes && hit->type != Hit::DialogNo)) return;
		const int choice = hit->type == Hit::DialogYes ? 0 : 1;
		if (mouse.moved && choice != s.dialogChoice) { s.dialogChoice = choice; PlayCursor(s, menu); }
		if (mouse.clicked) CloseDialog(s, menu, choice == 0);
	}

	// 左右キーで値を変える（スライダーと選択肢は長押しで繰り返し）。
	void HandleKeyAdjust(Runtime& s, const ECS::cmp_SettingsMenu& menu, const Input& in, float dt, const Item& item, int itemKey)
	{
		int dir = in.left ? -1 : (in.right ? 1 : 0);
		bool repeat = false;
		if (dir != 0)
		{
			s.repeatDir = dir;
			s.repeatTimer = 0.38f;
		}
		else if ((s.repeatDir < 0 && in.leftHeld) || (s.repeatDir > 0 && in.rightHeld))
		{
			s.repeatTimer -= dt;
			if (s.repeatTimer <= 0.0f && (item.kind == Kind::Slider || item.kind == Kind::Choice))
			{
				dir = s.repeatDir;
				repeat = true;
				s.repeatTimer = item.kind == Kind::Slider ? 0.055f : 0.2f;
			}
		}
		else
		{
			s.repeatDir = 0;
		}
		if (dir == 0 || item.kind == Kind::Button) return;
		if (!Adjust(s, item, itemKey, dir, repeat)) return;
		if (item.kind == Kind::Slider) PlayCursor(s, menu);
		else GameMenuUi::PlaySe(GameMenuUi::UiSignals::Decide);
	}

	// スライダーのつまみをドラッグ中。マウス位置の値 (step 刻み) へ合わせる。
	void HandleSliderDrag(Runtime& s, const ECS::cmp_SettingsMenu& menu, const MouseFrame& mouse, const Tab& current)
	{
		if (!mouse.down)
		{
			s.dragItem = -1;
			return;
		}
		const int dragTab = s.dragItem / 100;
		const int dragIndex = s.dragItem % 100;
		if (!mouse.has || dragTab != s.tab) return;
		const Item& dragItem = current.items[static_cast<size_t>(dragIndex)];
		for (const Hit& h : s.hits)
		{
			if (h.type != Hit::SliderTrack || h.index != s.dragItem) continue;
			const float t0 = h.x0 + 20.0f, t1 = h.x1 - 20.0f;
			const float norm = Sat((mouse.x - t0) / (std::max)(t1 - t0, 1.0f));
			float v = Lerp(dragItem.minValue, dragItem.maxValue, norm);
			v = std::clamp(std::round(v / dragItem.step) * dragItem.step, dragItem.minValue, dragItem.maxValue);
			Data d = UserSettings::Get();
			if (std::fabs(GetSlider(d, dragItem.id) - v) > 1.0e-4f)
			{
				SetSlider(d, dragItem.id, v);
				Commit(s, d, dragItem.id);
				PlayCursor(s, menu);
			}
			break;
		}
	}

	// マウスで乗った行を選び、クリックした部品を操作する。
	void HandleMousePointer(Runtime& s, ECS::cmp_SettingsMenu& menu, const MouseFrame& mouse, const Tab& current)
	{
		if (!mouse.has) return;
		// 行に乗ったら、その行を選ぶ（マウスが動いた時だけ。キー操作を邪魔しない）。
		if (mouse.moved)
		{
			for (const Hit& h : s.hits)
			{
				if (h.type == Hit::Row && h.Contains(mouse.x, mouse.y) && h.index != s.selected[static_cast<size_t>(s.tab)])
				{
					s.selected[static_cast<size_t>(s.tab)] = h.index;
					PlayCursor(s, menu);
					break;
				}
			}
		}
		const Hit* hit = FindTopHit(s, mouse.x, mouse.y);
		if (!mouse.clicked || !hit) return;

		const auto itemOf = [](int key) -> const Item& { return Tabs()[static_cast<size_t>(key / 100)].items[static_cast<size_t>(key % 100)]; };
		switch (hit->type)
		{
		case Hit::TabButton: SelectTab(s, menu, hit->index); break;
		case Hit::PrevTab: SelectTab(s, menu, s.tab - 1); break;
		case Hit::NextTab: SelectTab(s, menu, s.tab + 1); break;
		case Hit::Back: Leave(s, menu); break;
		case Hit::SliderTrack: s.dragItem = hit->index; break;
		case Hit::ToggleOff:
		case Hit::ToggleOn:
			if (Adjust(s, itemOf(hit->index), hit->index, hit->type == Hit::ToggleOn ? 1 : -1, false)) GameMenuUi::PlaySe(GameMenuUi::UiSignals::Decide);
			break;
		case Hit::ChoicePrev:
		case Hit::ChoiceNext:
			if (Adjust(s, itemOf(hit->index), hit->index, hit->type == Hit::ChoiceNext ? 1 : -1, false)) GameMenuUi::PlaySe(GameMenuUi::UiSignals::Decide);
			break;
		case Hit::ActionButton: Activate(s, menu, itemOf(hit->index), hit->index); break;
		case Hit::Row:
		{
			// 行のどこかを押した時: オン・オフと選択肢は切り替える。
			const Item& rowItem = current.items[static_cast<size_t>(hit->index)];
			if (rowItem.kind == Kind::Toggle || rowItem.kind == Kind::Choice) Activate(s, menu, rowItem, ItemKey(s.tab, hit->index));
			break;
		}
		default: break;
		}
	}

	void HandleInput(Runtime& s, ECS::cmp_SettingsMenu& menu, float dt, bool hasMouse, float mouseX, float mouseY)
	{
		const Input in = ReadInput(s, dt);
		const MouseFrame mouse = ReadMouseFrame(s, hasMouse, mouseX, mouseY);
		if (s.dialogOpen)
		{
			HandleDialogInput(s, menu, in, mouse);
			return;
		}

		{
			const Tab& tab = Tabs()[static_cast<size_t>(s.tab)];
			int& sel = s.selected[static_cast<size_t>(s.tab)];
			if (!Selectable(tab.items[static_cast<size_t>(sel)])) sel = FirstSelectable(tab);
		}
		if (in.back) { Leave(s, menu); return; }
		if (in.prevTab) SelectTab(s, menu, s.tab - 1);
		if (in.nextTab) SelectTab(s, menu, s.tab + 1);
		if (in.up) MoveSelection(s, menu, -1);
		if (in.down) MoveSelection(s, menu, 1);

		const Tab& current = Tabs()[static_cast<size_t>(s.tab)];
		const int selIndex = s.selected[static_cast<size_t>(s.tab)];
		const Item& item = current.items[static_cast<size_t>(selIndex)];
		const int itemKey = ItemKey(s.tab, selIndex);
		HandleKeyAdjust(s, menu, in, dt, item, itemKey);
		if (in.confirm) Activate(s, menu, item, itemKey);

		if (s.dragItem >= 0) HandleSliderDrag(s, menu, mouse, current);
		else HandleMousePointer(s, menu, mouse, current);
	}

	void EnsureResources(Runtime& s, const ECS::cmp_SettingsMenu& menu)
	{
		if (!s.texturesLoaded)
		{
			s.texturesLoaded = true;
			for (int i = 0; i < T_Count; ++i)
			{
				const std::string file = kTexInfo[i].file;
				const std::string path = i == T_White ? std::string("Asset/Texture/white.png")
					: (file.rfind("Asset/", 0) == 0 ? file : menu.textureFolder + "/" + file);
				try { s.textures[i] = AssetsDX12::Instance().LoadTexture(Win32PathUtils::Utf8ToFsPath(path)); }
				catch (...) { s.textures[i].reset(); }
				if (!s.textures[i]) Debug::Logger::Instance().Warn("SettingsMenu", "Texture not found: %s", path.c_str());
			}
		}
		if (!s.titleFont) s.titleFont = RequestFont(menu.titleFontPath);
		if (!s.bodyFont) s.bodyFont = RequestFont(menu.bodyFontPath);
		if (s.motes.empty())
		{
			uint32_t seed = 12345u;
			auto rnd = [&]() { seed = seed * 1664525u + 1013904223u; return static_cast<float>((seed >> 8) & 0xFFFF) / 65535.0f; };
			for (int i = 0; i < 34; ++i)
				s.motes.push_back({ Lerp(-980.0f, 980.0f, rnd()), Lerp(-600.0f, 600.0f, rnd()), Lerp(12.0f, 34.0f, rnd()),
					Lerp(10.0f, 34.0f, rnd()), rnd() * 6.28f, Lerp(0.10f, 0.32f, rnd()) });
		}
	}

	void DestroyTexts(ECS::World& world, Runtime& s)
	{
		for (auto& [key, slot] : s.texts)
			if (slot.entity.IsValid() && world.IsAlive(slot.entity)) world.Destroy(slot.entity);
		s.texts.clear();
	}

	// ---------------------------------------------------------------
	// 9-slice / 1枚の絵を描く
	// ---------------------------------------------------------------
	void DrawTexRegion(SpriteShader& sprite, const Texture& tex, float cx, float cy, float w, float h,
		float u0, float v0, float u1, float v1, const Color& color, const DirectX::XMMATRIX& parent)
	{
		if (w <= 0.01f || h <= 0.01f) return;
		const DirectX::XMFLOAT4 rect(0.0f, 0.0f, w, h);
		const DirectX::XMFLOAT4 uv(u0, v0, u1, v1);
		const DirectX::XMMATRIX world = DirectX::XMMatrixTranslation(cx, cy, 0.0f) * parent;
		sprite.DrawRegionVfx(tex, &rect, &uv, &color, world, false);
	}

	void DrawQuad(SpriteShader& sprite, const Runtime& s, const Quad& q, float scale)
	{
		const Texture* tex = s.textures[q.tex].get();
		if (!tex) return;
		const float w = q.w * scale, h = q.h * scale;
		const DirectX::XMMATRIX parent = DirectX::XMMatrixRotationZ(q.rotation) * DirectX::XMMatrixTranslation(q.x * scale, q.y * scale, 0.0f);
		const float texCorner = kTexInfo[q.tex].corner;
		const float corner = (q.corner < 0.0f ? texCorner : q.corner) * scale;
		if (texCorner <= 0.0f || corner <= 0.0f)
		{
			DrawTexRegion(sprite, *tex, 0.0f, 0.0f, w, h, q.flipX ? 1.0f : 0.0f, 0.0f, q.flipX ? 0.0f : 1.0f, 1.0f, ToLinear(q.color), parent);
			return;
		}
		uint32_t tw = 1, th = 1;
		tex->GetSize(tw, th);
		const float cu = texCorner / static_cast<float>((std::max)(tw, 1u));
		const float cv = texCorner / static_cast<float>((std::max)(th, 1u));
		// 板が角より小さい時は角を縮める。
		const float cx = (std::min)(corner, w * 0.5f);
		const float cy = (std::min)(corner, h * 0.5f);
		const float xs[4] = { -w * 0.5f, -w * 0.5f + cx, w * 0.5f - cx, w * 0.5f };
		const float ys[4] = { h * 0.5f, h * 0.5f - cy, -h * 0.5f + cy, -h * 0.5f };
		const float us[4] = { 0.0f, cu, 1.0f - cu, 1.0f };
		const float vs[4] = { 0.0f, cv, 1.0f - cv, 1.0f };
		sprite.SetNineSliceSampling(true);
		for (int j = 0; j < 3; ++j)
		{
			for (int i = 0; i < 3; ++i)
			{
				const float x0 = xs[i], x1 = xs[i + 1], y0 = ys[j], y1 = ys[j + 1];
				DrawTexRegion(sprite, *tex, (x0 + x1) * 0.5f, (y0 + y1) * 0.5f, x1 - x0, y0 - y1, us[i], vs[j], us[i + 1], vs[j + 1], ToLinear(q.color), parent);
			}
		}
		sprite.SetNineSliceSampling(false);
	}
}

// =====================================================================
// 先読み用: 設定画面に出る文字をすべて返す（sys_AssetWarmup が起動時にフォントへ焼いておく）
// =====================================================================
std::string SettingsMenuWarmupCharacters(bool headingsOnly)
{
	std::string out;
	for (const Tab& tab : Tabs())
	{
		out += tab.label;
		for (const Item& item : tab.items)
		{
			out += item.label;
			if (headingsOnly) continue;
			out += item.description;
			for (const std::string& choice : ChoiceLabels(item)) out += choice;
		}
		if (!headingsOnly) out += tab.english;
	}
	if (!headingsOnly)
	{
		// 見出し・案内・ダイアログ・操作説明・数値など、項目の外に出る文字。
		out += "設定SETTINGS設定は自動で保存されます保存しました今の画面自動（）×戻る閉じるタブ変更選択決定はいいえ"
			   "設定を初期化しますか？すべての項目が最初の状態に戻ります。この環境では使用できません"
			   "フルスクリーン中は画面全体垂直同期に合わせています負荷標準オンオフ"
			   "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 .,:;%+-°/()[]!?'";
	}
	return out;
}

// =====================================================================
// sys_SettingsMenu
// =====================================================================
void ECS::sys_SettingsMenu::Update(ECS::World& world, float dt)
{
	Runtime& s = State();

	ECS::Entity menuEntity{};
	ECS::cmp_SettingsMenu* menu = nullptr;
	world.View<ECS::cmp_SettingsMenu>([&](ECS::Entity e, ECS::cmp_SettingsMenu& m)
		{
			if (!menu && m.enabled) { menu = &m; menuEntity = e; }
		});

	const uint64_t serial = SceneManager::Instance().GetSceneChangeSerial();
	if (s.world != &world || s.sceneSerial != serial || !menu)
	{
		// 別のシーンになった: 前の文字 Entity はその World と一緒に消えている。
		if (s.world == &world && !menu && !s.texts.empty()) DestroyTexts(world, s);
		if (!menu)
		{
			if (s.world == &world) s = Runtime{};
			return;
		}
		std::shared_ptr<Texture> keep[T_Count];
		for (int i = 0; i < T_Count; ++i) keep[i] = s.textures[i];
		const bool loaded = s.texturesLoaded;
		s = Runtime{};
		for (int i = 0; i < T_Count; ++i) s.textures[i] = keep[i];
		s.texturesLoaded = loaded;
		s.world = &world;
		s.sceneSerial = serial;
	}

	if (world.IsInitializationPass()) return;
	EnsureResources(s, *menu);

	// UI のアニメーションは実時間で進める（ゲーム時間の停止や、重いフレームで遅れないように）。
	(void)dt;
	static auto s_last = std::chrono::steady_clock::now();
	const auto now = std::chrono::steady_clock::now();
	float step = std::chrono::duration<float>(now - s_last).count();
	s_last = now;
	if (!std::isfinite(step) || step < 0.0f) step = 0.0f;
	step = (std::min)(step, 0.25f);

	if (!s.initialized)
	{
		s.initialized = true;
		s.tab = std::clamp(menu->initialTab, 0, static_cast<int>(Tabs().size()) - 1);
		s.tabChangeTime = 0.1f;
		for (size_t i = 0; i < Tabs().size(); ++i) s.selected[i] = FirstSelectable(Tabs()[i]);
	}
	s.time += step;

	float mouseX = 0.0f, mouseY = 0.0f;
	const bool hasMouse = MouseVirtual(mouseX, mouseY) && !s.leaving;

	if (!s.leaving) HandleInput(s, *menu, step, hasMouse, mouseX, mouseY);

	// 保存（少し間をおいてまとめて）
	if (s.saveTimer > 0.0f)
	{
		s.saveTimer -= step;
		if (s.saveTimer <= 0.0f)
		{
			s.saveTimer = -1.0f;
			if (UserSettings::SaveIfDirty()) s.savedToastTime = s.time;
		}
	}

	// ---- 組み立て ----
	Builder b(s, world, *menu);
	const float open = EaseOutCubic((s.time - 0.05f) / 0.45f);
	const float leave = s.leaving ? 0.0f : 1.0f;
	const float a = open * leave;
	const float dy = (1.0f - open) * -24.0f;
	BuildBackground(b, s, *menu, open);
	const float uiA = s.dialogOpen ? a * 0.999f : a;
	BuildHeader(b, s, *menu, uiA, dy);
	BuildTabs(b, s, *menu, uiA, dy, mouseX, mouseY, hasMouse && !s.dialogOpen);
	// ダイアログ中は奥の文字が手前に出ないよう、一覧と説明を描かない。
	if (!s.dialogOpen)
	{
		BuildList(b, s, *menu, a, dy, mouseX, mouseY, hasMouse, step);
		BuildDescription(b, s, *menu, a, dy);
	}
	else
	{
		BuildPanelFrame(b, *menu, kListLeft, kListTop + dy, kListRight, kListBottom + dy, a * 0.6f);
		BuildPanelFrame(b, *menu, kDescLeft, kListTop + dy, kDescRight, kListBottom + dy, a * 0.6f);
	}
	BuildFooter(b, s, *menu, uiA, dy, mouseX, mouseY, hasMouse && !s.dialogOpen);
	if (s.dialogOpen) BuildDialog(b, s, *menu, mouseX, mouseY, hasMouse);
	b.Finish();
	(void)menuEntity;
}

void ECS::sys_SettingsMenu::DrawSprite2D(ECS::World& world)
{
	Runtime& s = State();
	if (s.world != &world || s.quads.empty()) return;
	if (s.sceneSerial != SceneManager::Instance().GetSceneChangeSerial()) return;
	SpriteShader& sprite = ShaderManager::Instance().Sprite2D();
	const float scale = CurrentScreen().scale;
	for (const Quad& q : s.quads) DrawQuad(sprite, s, q, scale);
}

// =====================================================================
// sys_FpsOverlay
// =====================================================================
namespace
{
	struct FpsOverlayState
	{
		ECS::World* world = nullptr;
		uint64_t sceneSerial = 0;
		ECS::Entity entity{};
		float timer = 0.0f;
	};
	FpsOverlayState& FpsState()
	{
		static FpsOverlayState state;
		return state;
	}
}

void ECS::sys_FpsOverlay::Update(ECS::World& world, float dt)
{
	(void)dt;
	FpsOverlayState& s = FpsState();
	// 表示中のシーンの World だけで動かす。画面遷移の演出用など、別の World からも同じフレームに呼ばれるので、
	// それぞれで状態を作り直すと、呼ばれるたびに文字の Entity が増えて値の違う FPS が何枚も重なって描かれていた。
	{
		BaseScene* current = SceneManager::Instance().GetCurrentScene();
		if (!current || &current->GetECS() != &world) return;
	}
	const uint64_t serial = SceneManager::Instance().GetSceneChangeSerial();
	if (s.world != &world || s.sceneSerial != serial)
	{
		// シーンが変わると前の Entity は World ごと消えている。
		s = FpsOverlayState{};
		s.world = &world;
		s.sceneSerial = serial;
	}
	if (world.IsInitializationPass()) return;

	const bool show = UserSettings::Get().showFps;
	auto* sr = (s.entity.IsValid() && world.IsAlive(s.entity)) ? world.Get<ECS::cmp_StringRender>(s.entity) : nullptr;
	if (!show)
	{
		if (sr) { world.Destroy(s.entity); s.entity = {}; }
		return;
	}
	if (!sr)
	{
		s.entity = world.Create();
		sr = world.Emplace<ECS::cmp_StringRender>(s.entity);
		if (!sr) { world.Destroy(s.entity); s.entity = {}; return; }
		sr->useFixedScreenPosition = true;
		sr->pivot = { 1.0f, 0.0f };
		sr->fontPath = "Asset/Font/Kaisei_Opti/KaiseiOpti-Bold.ttf";
		sr->color = { 0.85f, 1.0f, 0.88f, 1.0f };
		sr->shadow = true;
		sr->layer = 2000;
		s.timer = 0.0f;
	}
	// 全体の Update 停止（演出の Run Only）中も更新を止めない。
	const ECS::SystemPhaseMask phases = ECS::PhaseBit(ECS::SystemPhase::PreUpdate) |
		ECS::PhaseBit(ECS::SystemPhase::Update) | ECS::PhaseBit(ECS::SystemPhase::PostUpdate);
	world.AllowEntityDuringGlobalStop(s.entity, phases);

	const Screen screen = CurrentScreen();
	sr->fixedScreenPosition = { screen.width * 0.5f - 20.0f * screen.scale, screen.height * 0.5f - 14.0f * screen.scale };
	sr->fontSize = 26.0f * screen.scale;
	sr->shadowOffset = { 2.0f * screen.scale, 2.0f * screen.scale };

	float step = 0.016f;
	try { step = static_cast<float>(FpsCounter::Instance().GetRawDeltaSeconds()); }
	catch (...)
	{
		static std::atomic_flag s_exceptionReported = ATOMIC_FLAG_INIT;
		Debug::LogCaughtExceptionOnceNoThrow(s_exceptionReported, "sys_SettingsMenu", "フレーム計測値の取得（既定値を使用）");
	}
	s.timer -= step;
	if (s.timer <= 0.0f)
	{
		s.timer = 0.25f;
		double fps = 0.0;
		try { fps = FpsCounter::Instance().GetSmoothFps(); }
		catch (...)
		{
			static std::atomic_flag s_exceptionReported = ATOMIC_FLAG_INIT;
			Debug::LogCaughtExceptionOnceNoThrow(s_exceptionReported, "sys_SettingsMenu", "フレーム計測値の取得（既定値を使用）");
		}
		char buf[64];
		if (RuntimeDisplaySettings::IsFrameGenerationActive())
		{
			// フレーム生成中は、描いた1枚ごとに中間フレームが1枚足されて画面に出る。
			// 画面に出ている枚数を大きく出し、実際に描いている枚数を添える。
			std::snprintf(buf, sizeof(buf), "%d FPS  (描画 %d)", static_cast<int>(std::lround(fps * 2.0)), static_cast<int>(std::lround(fps)));
		}
		else
		{
			std::snprintf(buf, sizeof(buf), "%d FPS", static_cast<int>(std::lround(fps)));
		}
		sr->text = buf;
	}
}

// =====================================================================
// 登録
// =====================================================================
namespace HRGen_sys_SettingsMenu
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_SettingsMenu);

	static void InstallFeature(ECS::World& world) { world.AddSystem<sys_SettingsMenu>(); }
	static void InstallFpsOverlay(ECS::World& world) { world.AddSystem<sys_FpsOverlay>(); }

	static void Cmd_Rebuild(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		if (host.RebuildScenePipelines) host.RebuildScenePipelines(scene);
		if (host.Log)
		{
			const std::string message = HotReload::MakeCommandLabel(kTypeKey, ": rebuild requested");
			host.Log(message.c_str());
		}
	}
}

void Register_sys_SettingsMenu(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		// 板は文字（sys_RenderString2D = 509）より先に描く。Update も文字の準備より先に動かす。
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_SettingsMenu, 507, &HRGen_sys_SettingsMenu::InstallFeature);
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_FpsOverlay, 508, &HRGen_sys_SettingsMenu::InstallFpsOverlay) && registered;
	}

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_SettingsMenu, &HRGen_sys_SettingsMenu::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_SettingsMenu::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_SettingsMenu::kTypeKey);
		host.Log(message.c_str());
	}
}
