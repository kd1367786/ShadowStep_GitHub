#include "Pch.h"
#include "Framework/Runtime/UserSettings.h"
#include "Framework/Core/ExceptionDiagnostics.h"
#include "Framework/Platform/Win32PathUtils.h"

namespace
{
	constexpr const char* kSavePath = "Data/Save/UserSettings.json";
	// 2: 画面モードに「ウィンドウ 1920x1080」を追加（フルスクリーンは 2 → 3）。
	// 3: 表示モード（ウィンドウ/フルスクリーン）とウィンドウの大きさを分けた。音量の既定を 100% にした。
	constexpr int kFormatVersion = 3;

	std::mutex g_mutex;
	UserSettings::Data g_data{};
	std::atomic<uint64_t> g_serial{ 1 };
	bool g_loaded = false;
	bool g_dirty = false;
	std::atomic<uint32_t> g_capabilities{ 0xFFFFFFFFu };

	float ClampF(float v, float lo, float hi, float fallback)
	{
		if (!std::isfinite(v)) return fallback;
		return std::clamp(v, lo, hi);
	}

	UserSettings::Data Sanitize(UserSettings::Data d)
	{
		const UserSettings::Data def{};
		d.windowMode = std::clamp(d.windowMode, 0, UserSettings::WindowMode_Count - 1);
		if (d.windowWidth < 320 || d.windowHeight < 240 || d.windowWidth > 7680 || d.windowHeight > 4320)
		{
			d.windowWidth = 0;
			d.windowHeight = 0;
		}
		d.frameRateLimit = std::clamp(d.frameRateLimit, 0, UserSettings::FrameRate_Count - 1);
		d.brightness = ClampF(d.brightness, 0.5f, 1.5f, def.brightness);
		d.graphicsPreset = std::clamp(d.graphicsPreset, 0, UserSettings::Preset_Count - 1);
		d.upscaling = std::clamp(d.upscaling, 0, UserSettings::Upscaling_Count - 1);
		d.shadowQuality = std::clamp(d.shadowQuality, 0, UserSettings::Quality_Count - 1);
		d.masterVolume = ClampF(d.masterVolume, 0.0f, 1.0f, def.masterVolume);
		d.bgmVolume = ClampF(d.bgmVolume, 0.0f, 1.0f, def.bgmVolume);
		d.seVolume = ClampF(d.seVolume, 0.0f, 1.0f, def.seVolume);
		d.ambientVolume = ClampF(d.ambientVolume, 0.0f, 1.0f, def.ambientVolume);
		d.systemVolume = ClampF(d.systemVolume, 0.0f, 1.0f, def.systemVolume);
		d.cameraSensitivity = ClampF(d.cameraSensitivity, 0.2f, 3.0f, def.cameraSensitivity);
		d.fovOffset = ClampF(d.fovOffset, -10.0f, 20.0f, def.fovOffset);
		d.cameraShake = ClampF(d.cameraShake, 0.0f, 1.0f, def.cameraShake);
		d.flashIntensity = ClampF(d.flashIntensity, 0.0f, 1.0f, def.flashIntensity);
		return d;
	}

	// 作業フォルダがずれていても（VS から x64/Debug で起動など）同じファイルを読むよう、プロジェクトのルートから辿る。
	std::filesystem::path SavePath()
	{
		try
		{
			const std::filesystem::path root = Win32PathUtils::GetProjectRootPath();
			if (!root.empty()) return root / kSavePath;
		}
		catch (...) { Debug::LogCaughtExceptionNoThrow("UserSettings", "設定ファイル保存先の解決"); }
		return std::filesystem::path(kSavePath);
	}

	bool NearlyEqual(float a, float b) { return std::fabs(a - b) <= 1.0e-5f; }

	bool SameData(const UserSettings::Data& a, const UserSettings::Data& b)
	{
		return a.windowMode == b.windowMode && a.windowWidth == b.windowWidth && a.windowHeight == b.windowHeight &&
			a.frameRateLimit == b.frameRateLimit && a.vsync == b.vsync &&
			NearlyEqual(a.brightness, b.brightness) &&
			a.graphicsPreset == b.graphicsPreset &&
			a.upscaling == b.upscaling && a.frameGeneration == b.frameGeneration && a.shadowQuality == b.shadowQuality &&
			a.ambientOcclusion == b.ambientOcclusion && a.indirectLighting == b.indirectLighting &&
			a.volumetricFog == b.volumetricFog && a.rayTracedReflections == b.rayTracedReflections &&
			NearlyEqual(a.masterVolume, b.masterVolume) && NearlyEqual(a.bgmVolume, b.bgmVolume) &&
			NearlyEqual(a.seVolume, b.seVolume) && NearlyEqual(a.ambientVolume, b.ambientVolume) &&
			NearlyEqual(a.systemVolume, b.systemVolume) && a.mute == b.mute && a.muteInBackground == b.muteInBackground &&
			NearlyEqual(a.cameraSensitivity, b.cameraSensitivity) && a.invertX == b.invertX && a.invertY == b.invertY &&
			NearlyEqual(a.fovOffset, b.fovOffset) && NearlyEqual(a.cameraShake, b.cameraShake) &&
			NearlyEqual(a.flashIntensity, b.flashIntensity) && a.showFps == b.showFps;
	}

	nlohmann::json ToJson(const UserSettings::Data& d)
	{
		nlohmann::json j;
		j["version"] = kFormatVersion;
		j["display"] = {
			{ "windowMode", d.windowMode }, { "windowWidth", d.windowWidth }, { "windowHeight", d.windowHeight },
			{ "frameRateLimit", d.frameRateLimit }, { "vsync", d.vsync }, { "brightness", d.brightness } };
		j["graphics"] = {
			{ "preset", d.graphicsPreset }, { "upscaling", d.upscaling }, { "frameGeneration", d.frameGeneration },
			{ "shadowQuality", d.shadowQuality }, { "ambientOcclusion", d.ambientOcclusion },
			{ "indirectLighting", d.indirectLighting }, { "volumetricFog", d.volumetricFog },
			{ "rayTracedReflections", d.rayTracedReflections } };
		j["sound"] = {
			{ "master", d.masterVolume }, { "bgm", d.bgmVolume }, { "se", d.seVolume }, { "ambient", d.ambientVolume },
			{ "system", d.systemVolume }, { "mute", d.mute }, { "muteInBackground", d.muteInBackground } };
		j["camera"] = {
			{ "sensitivity", d.cameraSensitivity }, { "invertX", d.invertX }, { "invertY", d.invertY },
			{ "fovOffset", d.fovOffset }, { "shake", d.cameraShake } };
		j["game"] = { { "flashIntensity", d.flashIntensity }, { "showFps", d.showFps } };
		return j;
	}

	template<class T>
	void Read(const nlohmann::json& j, const char* section, const char* key, T& out)
	{
		if (!j.contains(section) || !j[section].is_object()) return;
		const auto& s = j[section];
		if (!s.contains(key)) return;
		try { out = s[key].get<T>(); }
		catch (...) { Debug::LogCaughtExceptionNoThrow("UserSettings", "設定値の読み込み"); }
	}

	UserSettings::Data FromJson(const nlohmann::json& j)
	{
		UserSettings::Data d{};
		int version = 1;
		try { version = j.value("version", 1); }
		catch (...) { Debug::LogCaughtExceptionNoThrow("UserSettings", "設定ファイルのバージョン読み込み"); }
		if (version >= 3)
		{
			Read(j, "display", "windowMode", d.windowMode);
			Read(j, "display", "windowWidth", d.windowWidth);
			Read(j, "display", "windowHeight", d.windowHeight);
		}
		else
		{
			// 以前の「画面モード」（ウィンドウの大きさとフルスクリーンが1つの選択肢だった）を読み替える。
			int mode = 0;
			Read(j, "display", "mode", mode);
			static const UserSettings::WindowSize kOld[] = { { 1280, 720 }, { 1600, 900 }, { 1920, 1080 } };
			const int fullscreenIndex = version < 2 ? 2 : 3;
			if (mode >= fullscreenIndex) d.windowMode = UserSettings::WindowMode_Fullscreen;
			else if (mode >= 0 && mode < 3) { d.windowWidth = kOld[mode].width; d.windowHeight = kOld[mode].height; }
		}
		Read(j, "display", "frameRateLimit", d.frameRateLimit);
		Read(j, "display", "vsync", d.vsync);
		Read(j, "display", "brightness", d.brightness);
		Read(j, "graphics", "preset", d.graphicsPreset);
		Read(j, "graphics", "upscaling", d.upscaling);
		Read(j, "graphics", "frameGeneration", d.frameGeneration);
		Read(j, "graphics", "shadowQuality", d.shadowQuality);
		Read(j, "graphics", "ambientOcclusion", d.ambientOcclusion);
		Read(j, "graphics", "indirectLighting", d.indirectLighting);
		Read(j, "graphics", "volumetricFog", d.volumetricFog);
		Read(j, "graphics", "rayTracedReflections", d.rayTracedReflections);
		Read(j, "sound", "master", d.masterVolume);
		Read(j, "sound", "bgm", d.bgmVolume);
		Read(j, "sound", "se", d.seVolume);
		Read(j, "sound", "ambient", d.ambientVolume);
		Read(j, "sound", "system", d.systemVolume);
		Read(j, "sound", "mute", d.mute);
		Read(j, "sound", "muteInBackground", d.muteInBackground);
		if (version < 3)
		{
			// 以前の既定値 80% のまま触っていない音量は、新しい既定値 100% にする（80% の2乗で音が小さくなっていた）。
			for (float* v : { &d.masterVolume, &d.bgmVolume, &d.seVolume, &d.ambientVolume, &d.systemVolume })
				if (std::fabs(*v - 0.8f) < 1.0e-4f) *v = 1.0f;
		}
		Read(j, "camera", "sensitivity", d.cameraSensitivity);
		Read(j, "camera", "invertX", d.invertX);
		Read(j, "camera", "invertY", d.invertY);
		Read(j, "camera", "fovOffset", d.fovOffset);
		Read(j, "camera", "shake", d.cameraShake);
		Read(j, "game", "flashIntensity", d.flashIntensity);
		Read(j, "game", "showFps", d.showFps);
		return Sanitize(d);
	}

	bool LoadLocked()
	{
		g_loaded = true;
		std::ifstream in(SavePath(), std::ios::binary);
		if (!in) return false;
		try
		{
			nlohmann::json j;
			in >> j;
			g_data = FromJson(j);
			g_dirty = false;
			g_serial.fetch_add(1);
			return true;
		}
		catch (...)
		{
			return false;
		}
	}

	void EnsureLoadedLocked()
	{
		if (!g_loaded) LoadLocked();
	}

	bool SaveLocked()
	{
		try
		{
			const std::filesystem::path path = SavePath();
			std::error_code ec;
			std::filesystem::create_directories(path.parent_path(), ec);
			// 途中で落ちても壊れないよう、一時ファイルに書いてから置き換える。
			const std::filesystem::path temp = path.string() + ".tmp";
			{
				std::ofstream out(temp, std::ios::binary | std::ios::trunc);
				if (!out) return false;
				out << ToJson(g_data).dump(2);
				if (!out) return false;
			}
			std::filesystem::rename(temp, path, ec);
			if (ec)
			{
				std::filesystem::copy_file(temp, path, std::filesystem::copy_options::overwrite_existing, ec);
				std::filesystem::remove(temp, ec);
				if (ec) return false;
			}
			g_dirty = false;
			return true;
		}
		catch (...)
		{
			return false;
		}
	}
}

const UserSettings::Data& UserSettings::Get() noexcept
{
	std::lock_guard<std::mutex> lock(g_mutex);
	EnsureLoadedLocked();
	return g_data;
}

void UserSettings::Set(const Data& data) noexcept
{
	std::lock_guard<std::mutex> lock(g_mutex);
	EnsureLoadedLocked();
	const Data next = Sanitize(data);
	if (SameData(next, g_data)) return;
	g_data = next;
	g_dirty = true;
	g_serial.fetch_add(1);
}

uint64_t UserSettings::Serial() noexcept
{
	{
		std::lock_guard<std::mutex> lock(g_mutex);
		EnsureLoadedLocked();
	}
	return g_serial.load();
}

UserSettings::Data UserSettings::Defaults() noexcept
{
	return Data{};
}

void UserSettings::ResetToDefaults() noexcept
{
	Set(Defaults());
}

bool UserSettings::Load() noexcept
{
	std::lock_guard<std::mutex> lock(g_mutex);
	return LoadLocked();
}

bool UserSettings::Save() noexcept
{
	std::lock_guard<std::mutex> lock(g_mutex);
	EnsureLoadedLocked();
	return SaveLocked();
}

bool UserSettings::SaveIfDirty() noexcept
{
	std::lock_guard<std::mutex> lock(g_mutex);
	if (!g_dirty) return true;
	return SaveLocked();
}

float UserSettings::AudioCategoryScale(int category) noexcept
{
	const Data& d = Get();
	if (d.mute) return 0.0f;
	float scale = d.seVolume;
	switch (category)
	{
	case 0: /* UI */          scale = d.systemVolume; break;
	case 1: /* Environment */ scale = d.ambientVolume; break;
	case 3: /* BGM */         scale = d.bgmVolume; break;
	case 6: /* System */      scale = d.systemVolume; break;
	default: /* Effect / SE / Voice / Other */ scale = d.seVolume; break;
	}
	// 音量は耳の感じ方に合わせて2乗で効かせる（50% で大体半分の大きさに聞こえる）。
	const float master = d.masterVolume * d.masterVolume;
	return std::clamp(master * scale * scale, 0.0f, 1.0f);
}

float UserSettings::RenderScaleForUpscaling(int upscaling) noexcept
{
	switch (upscaling)
	{
	case Upscaling_UltraQuality: return 0.75f;
	case Upscaling_Quality: return 1.0f / 1.5f;
	case Upscaling_Balanced: return 1.0f / 1.7f;
	case Upscaling_Performance: return 0.5f;
	default: return 1.0f;
	}
}

namespace
{
	struct PresetValues
	{
		int upscaling;
		int shadowQuality;
		bool ambientOcclusion;
		bool indirectLighting;
		bool volumetricFog;
		bool rayTracedReflections;
	};

	// Application::ApplyRenderQualityPreset と同じ組み合わせ。
	constexpr PresetValues kPresets[UserSettings::Preset_Custom] = {
		{ UserSettings::Upscaling_Performance,  UserSettings::Quality_Low,    false, false, false, false }, // 低
		{ UserSettings::Upscaling_Balanced,     UserSettings::Quality_Medium, true,  false, false, false }, // 中
		{ UserSettings::Upscaling_UltraQuality, UserSettings::Quality_High,   true, true,  true,  true  }, // 高
		{ UserSettings::Upscaling_Native,       UserSettings::Quality_High,   true, true,  true,  true  }, // 最高
	};
}

void UserSettings::ApplyGraphicsPreset(Data& data, int preset) noexcept
{
	data.graphicsPreset = std::clamp(preset, 0, Preset_Count - 1);
	if (data.graphicsPreset == Preset_Custom) return;
	const PresetValues& v = kPresets[data.graphicsPreset];
	data.upscaling = v.upscaling;
	data.shadowQuality = v.shadowQuality;
	data.ambientOcclusion = v.ambientOcclusion;
	data.indirectLighting = v.indirectLighting;
	data.volumetricFog = v.volumetricFog;
	data.rayTracedReflections = v.rayTracedReflections;
}

int UserSettings::DetectGraphicsPreset(const Data& data) noexcept
{
	for (int i = 0; i < Preset_Custom; ++i)
	{
		const PresetValues& v = kPresets[i];
		if (data.upscaling == v.upscaling && data.shadowQuality == v.shadowQuality &&
			data.ambientOcclusion == v.ambientOcclusion && data.indirectLighting == v.indirectLighting &&
			data.volumetricFog == v.volumetricFog && data.rayTracedReflections == v.rayTracedReflections)
		{
			return i;
		}
	}
	return Preset_Custom;
}

void UserSettings::SetCapabilities(uint32_t capabilities) noexcept
{
	g_capabilities.store(capabilities);
}

uint32_t UserSettings::GetCapabilities() noexcept
{
	return g_capabilities.load();
}

bool UserSettings::HasCapability(Capability capability) noexcept
{
	return (g_capabilities.load() & static_cast<uint32_t>(capability)) != 0;
}

// ---------------------------------------------------------------------
// ウィンドウの大きさ
// ---------------------------------------------------------------------
namespace
{
	// ウィンドウの中身（クライアント領域）が取れる最大の大きさ。タイトルバーと枠の分を引く。
	UserSettings::WindowSize MaxClientSize()
	{
		RECT work{};
		if (!::SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0))
		{
			work = { 0, 0, 1920, 1040 };
		}
		const UINT dpi = ::GetDpiForSystem();
		RECT frame{ 0, 0, 100, 100 };
		::AdjustWindowRectExForDpi(&frame, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi ? dpi : 96);
		const LONG extraW = (frame.right - frame.left) - 100;
		const LONG extraH = (frame.bottom - frame.top) - 100;
		UserSettings::WindowSize out;
		out.width = static_cast<uint32_t>((std::max)(LONG(320), (work.right - work.left) - extraW));
		out.height = static_cast<uint32_t>((std::max)(LONG(240), (work.bottom - work.top) - extraH));
		return out;
	}

	// 16:9 を保ったまま max に収める。
	UserSettings::WindowSize Fit(UserSettings::WindowSize size, const UserSettings::WindowSize& max)
	{
		const float fit = (std::min)({ 1.0f, static_cast<float>(max.width) / static_cast<float>(size.width),
			static_cast<float>(max.height) / static_cast<float>(size.height) });
		size.width = static_cast<uint32_t>(static_cast<float>(size.width) * fit) & ~1u;
		size.height = static_cast<uint32_t>(static_cast<float>(size.height) * fit) & ~1u;
		return size;
	}
}

UserSettings::WindowSize UserSettings::AutoWindowSize() noexcept
{
	const UINT dpi = ::GetDpiForSystem();
	const float scale = dpi > 0 ? static_cast<float>(dpi) / 96.0f : 1.0f;
	WindowSize size{ static_cast<uint32_t>(1280.0f * scale), static_cast<uint32_t>(720.0f * scale) };
	// 画面いっぱいより少し小さく（作業領域の 9 割まで）。
	WindowSize max = MaxClientSize();
	max.width = static_cast<uint32_t>(max.width * 0.95f);
	max.height = static_cast<uint32_t>(max.height * 0.92f);
	return Fit(size, max);
}

int UserSettings::GetWindowSizeCandidates(WindowSize* out, int capacity) noexcept
{
	static const WindowSize kStandard[] = {
		{ 1280, 720 }, { 1600, 900 }, { 1920, 1080 }, { 2560, 1440 }, { 3200, 1800 }, { 3840, 2160 } };
	const WindowSize max = MaxClientSize();
	int count = 0;
	for (const WindowSize& s : kStandard)
	{
		if (s.width > max.width || s.height > max.height) continue;
		if (count < capacity && out) out[count] = s;
		++count;
	}
	return count;
}

UserSettings::WindowSize UserSettings::ResolveWindowSize(const Data& data) noexcept
{
	if (data.windowWidth == 0 || data.windowHeight == 0) return AutoWindowSize();
	return Fit(WindowSize{ data.windowWidth, data.windowHeight }, MaxClientSize());
}
