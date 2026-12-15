#pragma once

#include "Framework/Core/ExceptionDiagnostics.h"


#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <filesystem>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"
#include "Framework/Platform/Win32FileDialog.h"
#include "Framework/Platform/Win32PathUtils.h"

class SoundInstance;
class SoundInstance3D;

namespace ECS
{
struct cmp_SoundEmitter final : public ECS::IComponent
{
	enum SoundCategory : int
	{
		SoundCategory_UI = 0,
		SoundCategory_Environment = 1,
		SoundCategory_Effect = 2,
		SoundCategory_BGM = 3,
		SoundCategory_SE = 4,
		SoundCategory_Voice = 5,
		SoundCategory_System = 6,
		SoundCategory_Other = 7,
		// ノードの調整対象用。Cue自体のカテゴリには使わない。
		SoundCategory_Master = 8,
	};

	// Cueに設定できる実カテゴリ数。Masterは全体音量/全体ミュートの別枠。
	static constexpr int kSoundCategoryCount = 8;
	static constexpr int kSoundTargetCount = 9;

	struct CategoryControl
	{
		float volume = 1.0f;
		bool muted = false;
	};

	static bool IsMasterCategory(int category)
	{
		return category == SoundCategory_Master;
	}

	static int ClampCueCategoryIndex(int category)
	{
		if (category < 0) return SoundCategory_Other;
		if (category >= kSoundCategoryCount) return SoundCategory_Other;
		return category;
	}

	static int ClampCategoryIndex(int category)
	{
		if (category == SoundCategory_Master) return SoundCategory_Master;
		return ClampCueCategoryIndex(category);
	}

	static const char* CategoryName(int category)
	{
		switch (ClampCategoryIndex(category))
		{
		case SoundCategory_UI: return "UI";
		case SoundCategory_Environment: return "Environment";
		case SoundCategory_Effect: return "Effect";
		case SoundCategory_BGM: return "BGM";
		case SoundCategory_SE: return "SE";
		case SoundCategory_Voice: return "Voice";
		case SoundCategory_System: return "System";
		case SoundCategory_Master: return "Master";
		default: return "Other";
		}
	}

	static const char* CategoryLabel(int category)
	{
		switch (ClampCategoryIndex(category))
		{
		case SoundCategory_UI: return "UI";
		case SoundCategory_Environment: return "Environment / 環境音";
		case SoundCategory_Effect: return "Effect / エフェクト";
		case SoundCategory_BGM: return "BGM";
		case SoundCategory_SE: return "SE / 効果音";
		case SoundCategory_Voice: return "Voice / ボイス";
		case SoundCategory_System: return "System / システム";
		case SoundCategory_Master: return "Master / 全体";
		default: return "Other / その他";
		}
	}

	static bool DrawCueCategoryCombo(const char* label, int& category);


	static bool DrawCategoryCombo(const char* label, int& category);


	struct Cue
	{
		std::string name = "NewCue";
		std::string path;
		int category = SoundCategory_Effect;
		bool enabled = true;
		bool is3D = false;
		bool loop = false;
		bool allowOverlap = false;
		// 時間操作（巻き戻し・停止）の音程変化を受けない。メニュー・時間操作・ゴール演出の音に使う。
		bool timeMixExempt = false;
		float volume = 1.0f;
		float pitch = 0.0f;
		float cooldownSeconds = 0.25f;
		float distanceScale = 1.0f;

		// Runtime only. 保存しない。
		bool requestPlay = false;
		// 次の再生だけ pitch に足す音程（オクターブ）。ノードの「音程のずらし」から入る。
		float requestPitchOffset = 0.0f;
		bool requestStop = false;
		float runtimeCooldown = 0.0f;
		std::vector<std::shared_ptr<SoundInstance>> active2D;
		std::vector<std::shared_ptr<SoundInstance3D>> active3D;
	};

	bool enabled = true;
	bool muted = false;
	float volumeScale = 1.0f;
	bool muteWhenWindowInactive = true;
	bool stopWhenWindowInactive = false;
	bool muteWhenEntityUpdateStopped = false;
	bool stopWhenEntityUpdateStopped = false;
	std::array<CategoryControl, kSoundCategoryCount> categoryControls{};
	std::vector<Cue> cues;

	// Runtime only. 保存しない。
	bool requestStopAll = false;
	int requestStopCategory = -1;
	bool wasWindowInactive = false;
	bool wasEntityUpdateStopped = false;
	// 非アクティブ時の「停止」は、復帰時に途中から再開できるように内部では一時停止として扱う。
	bool runtimeInactiveStopSuspended = false;

	Cue* FindCue(std::string_view name)
	{
		for (auto& cue : cues)
		{
			if (cue.name == name) return &cue;
		}
		return nullptr;
	}

	const Cue* FindCue(std::string_view name) const
	{
		for (const auto& cue : cues)
		{
			if (cue.name == name) return &cue;
		}
		return nullptr;
	}

	std::string MakeUniqueCueName(std::string_view baseName = "NewCue") const
	{
		const std::string base = baseName.empty() ? std::string("NewCue") : std::string(baseName);
		if (!FindCue(base)) return base;

		for (int i = 2; i < 1000; ++i)
		{
			char buffer[64]{};
			std::snprintf(buffer, sizeof(buffer), "%s_%d", base.c_str(), i);
			if (!FindCue(buffer)) return buffer;
		}
		return base + "_Copy";
	}

	Cue& AddCue(std::string_view baseName = "NewCue")
	{
		Cue cue;
		cue.name = MakeUniqueCueName(baseName);
		cues.push_back(std::move(cue));
		return cues.back();
	}

	Cue& EnsureCue(std::string_view name)
	{
		const std::string resolvedName = name.empty() ? MakeUniqueCueName("NewCue") : std::string(name);
		if (Cue* cue = FindCue(resolvedName)) return *cue;

		Cue cue;
		cue.name = resolvedName;
		cues.push_back(std::move(cue));
		return cues.back();
	}

	// pitchOffsetOctaves: この再生だけ Cue の音程に足す量（オクターブ。1 = 1オクターブ上）。
	void RequestPlay(std::string_view name, float pitchOffsetOctaves = 0.0f)
	{
		if (Cue* cue = FindCue(name))
		{
			cue->requestPlay = true;
			cue->requestPitchOffset = pitchOffsetOctaves;
		}
	}

	void RequestStop(std::string_view name)
	{
		if (Cue* cue = FindCue(name)) cue->requestStop = true;
	}

	void RequestStopAll()
	{
		requestStopAll = true;
	}

	void RequestStopCategory(int category)
	{
		const int target = ClampCategoryIndex(category);
		if (IsMasterCategory(target))
		{
			RequestStopAll();
			return;
		}
		requestStopCategory = target;
	}

	void SetMuted(bool value)
	{
		muted = value;
	}

	void SetCategoryMuted(int category, bool value)
	{
		const int target = ClampCategoryIndex(category);
		if (IsMasterCategory(target))
		{
			muted = value;
			return;
		}
		categoryControls[static_cast<size_t>(target)].muted = value;
	}

	void SetCategoryVolume(int category, float value)
	{
		const float clamped = (std::max)(0.0f, value);
		const int target = ClampCategoryIndex(category);
		if (IsMasterCategory(target))
		{
			volumeScale = clamped;
			return;
		}
		categoryControls[static_cast<size_t>(target)].volume = clamped;
	}


	float GetCategoryVolume(int category) const
	{
		const int target = ClampCategoryIndex(category);
		if (IsMasterCategory(target)) return volumeScale;
		return categoryControls[static_cast<size_t>(target)].volume;
	}

	bool IsCategoryMuted(int category) const
	{
		const int target = ClampCategoryIndex(category);
		if (IsMasterCategory(target)) return muted;
		return categoryControls[static_cast<size_t>(target)].muted;
	}

	// 旧パッチ互換用。自動では呼ばない。必要なときだけサンプル名を補充する。
	void EnsureDefaultCues()
	{
		if (!FindCue("Walk")) EnsureCue("Walk");
		if (!FindCue("Jump")) EnsureCue("Jump");
		if (!FindCue("Land")) EnsureCue("Land");
	}

	void ClearRuntime()
	{
		requestStopAll = false;
		requestStopCategory = -1;
		wasWindowInactive = false;
		wasEntityUpdateStopped = false;
		runtimeInactiveStopSuspended = false;
		for (auto& cue : cues)
		{
			cue.requestPlay = false;
			cue.requestStop = false;
			cue.runtimeCooldown = 0.0f;
			cue.active2D.clear();
			cue.active3D.clear();
		}
	}

	static std::string ToLowerAscii(std::string value)
	{
		std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch)
			{
				return static_cast<char>(std::tolower(ch));
			});
		return value;
	}

	static bool IsSupportedSoundPath(const std::string& path)
	{
		if (path.empty()) return false;
		const std::string ext = ToLowerAscii(std::filesystem::path(path).extension().string());
		return ext == ".wav" || ext == ".xwb";
	}

	static bool OpenSoundAssetFileDialog(std::string& path)
	{
		return Win32FileDialog::OpenSoundFileDialog(nullptr, path);
	}

	static std::string MakeCueNameFromPath(const std::string& path)
	{
		if (path.empty()) return "NewCue";

		try
		{
			const auto fsPath = Win32PathUtils::Utf8ToFsPath(path);
			const auto stem = fsPath.stem();
			const std::string name = Win32PathUtils::FsPathToUtf8Generic(stem);
			return name.empty() ? std::string("NewCue") : name;
		}
		catch (...)
		{
			return "NewCue";
		}
	}

	void ApplySoundPathToCue(Cue& cue, std::string path)
	{
		if (path.empty()) return;

		std::string portable = Win32PathUtils::MakePortableProjectPathUtf8NoThrow(path.c_str());
		if (portable.empty()) portable = Win32PathUtils::NormalizeSlashes(std::move(path));

		cue.path = portable;
		if (cue.name.empty() || cue.name == "NewCue" || cue.name.rfind("NewCue_", 0) == 0)
		{
			cue.name = MakeUniqueCueName(MakeCueNameFromPath(cue.path));
		}
	}

	static std::vector<std::string> CollectSoundAssetPaths()
	{
		std::vector<std::string> paths;

		try
		{
			const std::wstring soundDirWide = Win32PathUtils::GetAssetSoundDirWide();
			if (soundDirWide.empty()) return paths;

			std::error_code ec;
			const std::filesystem::path soundDir(soundDirWide);
			for (const auto& entry : std::filesystem::recursive_directory_iterator(soundDir, ec))
			{
				if (ec) break;
				if (!entry.is_regular_file(ec)) continue;

				const std::string absolute = Win32PathUtils::FsPathToUtf8Generic(entry.path());
				if (!IsSupportedSoundPath(absolute)) continue;

				std::string portable = Win32PathUtils::MakePortableProjectPathUtf8NoThrow(absolute.c_str());
				if (portable.empty()) portable = Win32PathUtils::NormalizeSlashes(absolute);
				paths.push_back(std::move(portable));
			}
		}
		catch (...)
		{
			Debug::LogCaughtExceptionNoThrow("cmp_SoundEmitter", "サウンドファイル一覧の列挙（取得できた項目のみ使用）");
		}

		std::sort(paths.begin(), paths.end());
		paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
		return paths;
	}

	void DrawSoundPathEditor(Cue& cue);


	void SaveData(Json& json) const override;

	void LoadData(const Json& json) override;

	void ExposeToEditor() override;
};
} // namespace ECS

// 旧コード向けの型名。保存データ・HotReload登録キーは変更しません。
using cmp_SoundEmitter = ECS::cmp_SoundEmitter;

void Register_cmp_SoundEmitter(HotReload::HostContext& host, HotReload::SceneContext& scene);
