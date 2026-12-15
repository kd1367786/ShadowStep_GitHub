#pragma once

#include "Framework/Core/ExceptionDiagnostics.h"


#include <algorithm>
#include <cctype>
#include <cstddef>
#include <filesystem>
#include <cstdio>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"
#include "Framework/Effekseer/EffekseerManagerDX12.h"
#include "Framework/Platform/Win32FileDialog.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Core/Transform.h"

namespace ECS
{
struct cmp_EffectEmitter final : public ECS::IComponent
{
	enum class EffectShaderMode : int
	{
		Default = 0,
		Monochrome,
		Cartoon,
		Posterize,
		Invert,
		Silhouette,
		Count
	};

	enum class FlipbookRenderSpace : int
	{
		World3D = 0,
		Screen2D,
		Count
	};

	static constexpr int kFlipbookRenderSpaceCount = static_cast<int>(FlipbookRenderSpace::Count);

	static constexpr int kEffectShaderModeCount = static_cast<int>(EffectShaderMode::Count);

	static const char* GetEffectShaderModeName(int mode)
	{
		static constexpr const char* kNames[kEffectShaderModeCount] =
		{
			"Default",
			"Monochrome",
			"Cartoon",
			"Posterize",
			"Invert",
			"Silhouette"
		};

		const int clampedMode = (std::clamp)(mode, 0, kEffectShaderModeCount - 1);
		return kNames[clampedMode];
	}

	struct Cue
	{
		struct FlipbookInstance
		{
			float elapsedSeconds = 0.0f;
			Math::Vector3 spawnPosition{ 0.0f, 0.0f, 0.0f };
		};

		std::string name = "NewCue";
		std::string path;
		bool enabled = true;
		bool loop = false;
		bool allowOverlap = false;
		bool followEntity = true;
		float scale = 1.0f;
		float speed = 1.0f;
		float cooldownSeconds = 0.10f;
		Math::Vector3 offset{ 0.0f, 0.0f, 0.0f };
		Math::Vector3 rotationRad{ 0.0f, 0.0f, 0.0f };

		// PNG/TGA Sprite Sheet Flipbook。0 はファイル名末尾（例: _8x8 / _20x4）や画像内容から自動判定。
		int flipbookRenderSpace = static_cast<int>(FlipbookRenderSpace::World3D);
		int flipbookColumns = 0;
		int flipbookRows = 0;
		int flipbookFrameCount = 0;
		float flipbookFps = 30.0f;
		bool flipbookBillboard = true;
		bool flipbookBillboardYAxisOnly = false;
		bool flipbookPreserveAspect = true;
		bool flipbookReverse = false;
		// 0: Auto(texture alpha/TGA pixel depth), 1: Texture Alpha, 2: RGB Luminance
		int flipbookAlphaMode = 0;
		// Flipbook本体へ掛ける色/Alpha。EffectShaderColorとは分離し、
		// Default ShaderでもフェードやTintが正しく効くようにする。
		Math::Vector4 flipbookColor{ 1.0f, 1.0f, 1.0f, 1.0f };

		// Cue単位のEffect Shader。3D FlipbookはUnlit PS、2D FlipbookはSprite PSで直接処理し、
		// Effekseerは専用Effect RTへ個別描画して同じモードをエンジン側で自動適用する。
		int effectShaderMode = static_cast<int>(EffectShaderMode::Default);
		float effectShaderStrength = 1.0f;
		float effectShaderParam0 = 3.0f;
		float effectShaderParam1 = 1.0f;
		Math::Vector4 effectShaderColor{ 1.0f, 1.0f, 1.0f, 1.0f };

		// Runtime only. 保存しない。
		bool requestPlay = false;
		bool requestStop = false;
		bool activeLoop = false;
		float runtimeCooldown = 0.0f;
		std::vector<int> activeHandles;
		std::vector<FlipbookInstance> activeFlipbooks;
	};

	bool enabled = true;
	float scaleMultiplier = 1.0f;
	std::vector<Cue> cues;

	// Runtime only. 保存しない。
	bool requestStopAll = false;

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

	void RequestPlay(std::string_view name)
	{
		if (Cue* cue = FindCue(name)) cue->requestPlay = true;
	}

	void RequestStop(std::string_view name)
	{
		if (Cue* cue = FindCue(name)) cue->requestStop = true;
	}

	void RequestStopAll()
	{
		requestStopAll = true;
	}

	void StopRuntimeCue(Cue& cue)
	{
		auto& manager = EffekseerManagerDX12::Instance();
		for (const int handle : cue.activeHandles)
		{
			manager.Stop(static_cast<Effekseer::Handle>(handle));
		}
		cue.activeHandles.clear();
		cue.activeFlipbooks.clear();
		cue.requestPlay = false;
		cue.requestStop = false;
		cue.activeLoop = false;
	}

	void StopAllRuntime()
	{
		for (auto& cue : cues)
		{
			StopRuntimeCue(cue);
		}
		requestStopAll = false;
	}

	void ClearRuntime()
	{
		requestStopAll = false;
		for (auto& cue : cues)
		{
			cue.requestPlay = false;
			cue.requestStop = false;
			cue.activeLoop = false;
			cue.runtimeCooldown = 0.0f;
			cue.activeHandles.clear();
			cue.activeFlipbooks.clear();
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

	static bool IsEffekseerEffectPath(const std::string& path)
	{
		if (path.empty()) return false;
		const std::string ext = ToLowerAscii(std::filesystem::path(path).extension().string());
		return ext == ".efkefc" || ext == ".efk" || ext == ".efkproj";
	}

	static bool IsFlipbookEffectPath(const std::string& path)
	{
		if (path.empty()) return false;
		const std::string ext = ToLowerAscii(std::filesystem::path(path).extension().string());
		return ext == ".tga" || ext == ".png";
	}

	static FlipbookRenderSpace ResolveFlipbookRenderSpace(const Cue& cue)
	{
		const int clamped = (std::clamp)(cue.flipbookRenderSpace, 0, kFlipbookRenderSpaceCount - 1);
		return static_cast<FlipbookRenderSpace>(clamped);
	}

	// 実行時にそのまま再生できるEffekseer / PNG/TGA Flipbookファイル。
	// .efkpkg は複数ファイルをまとめた移動・配布用パッケージなので、
	// Effekseerツールで読み込み、.efkefc と必要なTextureなどを展開してから使う。
	static bool IsSupportedEffectPath(const std::string& path)
	{
		return IsEffekseerEffectPath(path) || IsFlipbookEffectPath(path);
	}

	static bool IsEffekseerPackagePath(const std::string& path)
	{
		if (path.empty()) return false;
		const std::string ext = ToLowerAscii(std::filesystem::path(path).extension().string());
		return ext == ".efkpkg";
	}

	static bool IsKnownEffectAssetPath(const std::string& path)
	{
		return IsSupportedEffectPath(path) || IsEffekseerPackagePath(path);
	}

	static bool TryParseFlipbookGridFromPath(const std::string& path, int& outColumns, int& outRows)
	{
		outColumns = 0;
		outRows = 0;
		if (path.empty()) return false;

		std::string stem;
		try
		{
			stem = ToLowerAscii(std::filesystem::path(path).stem().string());
		}
		catch (...)
		{
			return false;
		}

		const size_t separator = stem.find_last_of('_');
		const size_t xPos = stem.find_last_of('x');
		if (xPos == std::string::npos || xPos == 0 || xPos + 1 >= stem.size()) return false;
		if (separator != std::string::npos && xPos <= separator + 1) return false;

		const size_t columnBegin = (separator == std::string::npos) ? 0 : separator + 1;
		const std::string columnsText = stem.substr(columnBegin, xPos - columnBegin);
		const std::string rowsText = stem.substr(xPos + 1);
		if (columnsText.empty() || rowsText.empty()) return false;

		auto isDigits = [](const std::string& value)
			{
				return std::all_of(value.begin(), value.end(), [](unsigned char ch)
					{
						return std::isdigit(ch) != 0;
					});
			};
		if (!isDigits(columnsText) || !isDigits(rowsText)) return false;

		try
		{
			outColumns = std::stoi(columnsText);
			outRows = std::stoi(rowsText);
		}
		catch (...)
		{
			outColumns = 0;
			outRows = 0;
			return false;
		}

		if (outColumns < 1 || outColumns > 256 || outRows < 1 || outRows > 256)
		{
			outColumns = 0;
			outRows = 0;
			return false;
		}
		return true;
	}

	static void ResolveFlipbookGrid(const Cue& cue, int& outColumns, int& outRows, int& outFrameCount)
	{
		int autoColumns = 0;
		int autoRows = 0;
		TryParseFlipbookGridFromPath(cue.path, autoColumns, autoRows);

		outColumns = cue.flipbookColumns > 0 ? cue.flipbookColumns : autoColumns;
		outRows = cue.flipbookRows > 0 ? cue.flipbookRows : autoRows;
		outColumns = (std::clamp)(outColumns, 1, 256);
		outRows = (std::clamp)(outRows, 1, 256);

		const int maxFrames = outColumns * outRows;
		outFrameCount = cue.flipbookFrameCount > 0 ? cue.flipbookFrameCount : maxFrames;
		outFrameCount = (std::clamp)(outFrameCount, 1, maxFrames);
	}

	static bool IsEffectFileAvailable(const std::string& path)
	{
		if (path.empty()) return false;
		if (Win32PathUtils::ProjectFileExistsUtf8NoThrow(path.c_str())) return true;

		if (path.find('/') == std::string::npos && path.find('\\') == std::string::npos)
		{
			const std::string effectPath = std::string("Asset/Effect/") + path;
			if (Win32PathUtils::ProjectFileExistsUtf8NoThrow(effectPath.c_str())) return true;

			const std::string legacyPath = std::string("Asset/Data/Effect/") + path;
			if (Win32PathUtils::ProjectFileExistsUtf8NoThrow(legacyPath.c_str())) return true;
		}

		return false;
	}

	static bool OpenEffectAssetFileDialog(std::string& path)
	{
		try
		{
			std::error_code ec;
			const std::filesystem::path projectRoot = Win32PathUtils::GetProjectRootPath();
			if (!projectRoot.empty())
			{
				std::filesystem::create_directories(projectRoot / "Asset" / "Effect", ec);
				std::filesystem::create_directories(projectRoot / "Asset" / "Data" / "Effect", ec);
			}
		}
		catch (...)
		{
			Debug::LogCaughtExceptionNoThrow("cmp_EffectEmitter", "プロジェクト基準フォルダーの探索");
		}

		const bool selected = Win32FileDialog::OpenSingleFileDialog(
			nullptr,
			path,
			std::filesystem::path("Asset") / "Effect",
			L"Effect / Sprite Sheet (*.efkefc;*.efk;*.efkproj;*.tga;*.png)\0*.efkefc;*.efk;*.efkproj;*.tga;*.png\0Effekseer Package (*.efkpkg)\0*.efkpkg\0All Files (*.*)\0*.*\0",
			L"efkefc",
			L"エフェクト / PNG・TGA Sprite Sheetを選択");

		if (!selected) return false;

		const std::string portable = Win32PathUtils::MakePortableProjectPathUtf8NoThrow(path.c_str());
		if (!portable.empty()) path = portable;
		else path = Win32PathUtils::NormalizeSlashes(path);
		return true;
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

	void ApplyEffectPathToCue(Cue& cue, std::string path)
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

	static std::vector<std::string> CollectEffectAssetPaths()
	{
		std::vector<std::string> paths;

		auto collectFrom = [&paths](const std::filesystem::path& dir)
			{
				std::error_code ec;
				if (dir.empty() || !std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec)) return;

				for (const auto& entry : std::filesystem::recursive_directory_iterator(dir, ec))
				{
					if (ec) break;
					if (!entry.is_regular_file(ec)) continue;

					const std::string fileName = Win32PathUtils::FsPathToUtf8Generic(entry.path().filename());
					if (fileName.rfind("._", 0) == 0) continue;

					const std::string absolute = Win32PathUtils::FsPathToUtf8Generic(entry.path());
					if (!IsKnownEffectAssetPath(absolute)) continue;

					std::string portable = Win32PathUtils::MakePortableProjectPathUtf8NoThrow(absolute.c_str());
					if (portable.empty()) portable = Win32PathUtils::NormalizeSlashes(absolute);
					paths.push_back(std::move(portable));
				}
			};

		try
		{
			const std::filesystem::path projectRoot = Win32PathUtils::GetProjectRootPath();
			if (!projectRoot.empty())
			{
				collectFrom(projectRoot / "Asset" / "Data" / "Effect");
				collectFrom(projectRoot / "Asset" / "Effect");
			}
		}
		catch (...)
		{
			Debug::LogCaughtExceptionNoThrow("cmp_EffectEmitter", "プロジェクト基準フォルダーの探索");
		}

		std::sort(paths.begin(), paths.end());
		paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
		return paths;
	}

	void DrawEffectPathEditor(Cue& cue);


	void SaveData(Json& json) const override;

	void LoadData(const Json& json) override;

	void ExposeToEditor() override;
	// ExposeToEditor の区画。
	bool EditorEffect_Cue(Cue& cue);
	void EditorEffect_CueShader(Cue& cue);
	void EditorEffect_CueFlipbook(Cue& cue);
};
} // namespace ECS

// 旧コード向けの型名。保存データ・HotReload登録キーは変更しません。
using cmp_EffectEmitter = ECS::cmp_EffectEmitter;

void Register_cmp_EffectEmitter(HotReload::HostContext& host, HotReload::SceneContext& scene);
