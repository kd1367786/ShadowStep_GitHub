#include "HotReload.h"

// HotReloadエディタウィンドウ（UI）。
// ビルド・DLL操作・ソース生成・Visual Studio連携などの実処理は Editor/HotReload/ 以下の各モジュールにある。

#include "Editor/HotReload/HotReloadEditorCommon.h"
#include "Editor/HotReload/HotReloadEditorSettings.h"
#include "Editor/HotReload/HotReloadOperationQueue.h"
#include "Editor/HotReload/Build/PluginBuildRunner.h"
#include "Editor/HotReload/Generator/GeneratorPaths.h"
#include "Editor/HotReload/Generator/ManagedSources.h"
#include "Editor/HotReload/Generator/SourceGenerator.h"
#include "Editor/HotReload/VisualStudio/VsDteAutomation.h"
#include "Editor/HotReload/VisualStudio/VsProjectFile.h"
#include "Editor/HotReload/ShellOpen.h"

using namespace HotReloadTools;

void HotReloadEditor::Init()
{
}

void HotReloadEditor::RuntimeUpdate(BaseScene* scene, float dt)
{
	PollPluginBuildTaskAndMaybeReload(scene);

	// DrawUI中にScene破棄/DLL unload/loadを行うと、そのフレームで既に記録済みのGPUコマンドが
	// 解放済みリソースを参照して nvwgf2umx.dll 側のアクセス違反になりやすい。
	// ここ（BeginFrame前の安全タイミング）だけで反映処理を実行する。
	if (ProcessPendingHotReloadUiOperation(scene))
	{
		// 反映処理を実行したフレームは、古いDLL由来のTickを呼ばない。
		return;
	}

	const bool buildRunning = PluginBuildTask().running.load(std::memory_order_relaxed);
	if (buildRunning || HasPendingHotReloadUiOperation())
		return;

	if (HotReloadAutoFlag())
	{
		const float safeDt = std::isfinite(dt) && dt > 0.0f ? dt : (1.0f / 60.0f);
		auto& acc = HotReloadRuntimeCheckAccumulatorSecondsRef();
		const float interval = std::clamp(HotReloadRuntimeCheckIntervalSecondsRef(), 0.2f, 1.0f);
		HotReloadRuntimeCheckIntervalSecondsRef() = interval;
		acc += safeDt;

		if (acc >= interval)
		{
			acc = 0.0f;
			std::string waitReason;
			if (IsHotReloadGpuIdleForSceneMutation(waitReason))
			{
				if (HotReloadMgr().ReloadIfChanged(scene))
				{
					return;
				}
			}
		}
	}
	else
	{
		HotReloadRuntimeCheckAccumulatorSecondsRef() = 0.0f;
	}

	HotReloadMgr().Tick(scene, dt);
}

void HotReloadEditor::SetAutoReloadEnabled(bool enabled)
{
	HotReloadAutoFlag() = enabled;
	if (!enabled)
	{
		HotReloadRuntimeCheckAccumulatorSecondsRef() = 0.0f;
	}
}

bool HotReloadEditor::GetAutoReloadEnabled()
{
	return HotReloadAutoFlag();
}

void HotReloadEditor::SetRuntimeCheckIntervalSeconds(float seconds)
{
	HotReloadRuntimeCheckIntervalSecondsRef() = std::clamp(seconds, 0.2f, 1.0f);
}

float HotReloadEditor::GetRuntimeCheckIntervalSeconds()
{
	return std::clamp(HotReloadRuntimeCheckIntervalSecondsRef(), 0.2f, 1.0f);
}


void HotReloadEditor::DrawUI()
{
	ImGui::Begin(HR_U8("ホットリロード / Hot Reload"));
	auto* scene = SceneManager::Instance().GetCurrentScene();
	auto& hr = HotReloadMgr();

	ImGui::TextDisabled(HR_U8("手順: テンプレート作成 → Visual Studioで編集 → ゲームプラグイン.dll をビルド → 再読込"));

	DrawBuildSection(scene);
	DrawLoadSection(scene);
	DrawPluginCommandSection(scene);
	DrawTemplateSection(scene);
	DrawGeneratedSourcesSection(scene);

	if (!hr.GetLastError().empty())
	{
		ImGui::Separator();
		ImGui::TextWrapped(HR_U8("エラー: %s"), hr.GetLastError().c_str());
	}

	ImGui::End();
}

void HotReloadEditor::DrawBuildSection(BaseScene* scene)
{
	auto& hr = HotReloadMgr();
	auto& s_dllPath = HotReloadPathBuffer();
	auto& status = HotReloadGeneratorStatus();
	if (ImGui::CollapsingHeader(HR_U8("0) DLLビルド / ログ"), ImGuiTreeNodeFlags_DefaultOpen))
	{
		auto& task = PluginBuildTask();

		const char* cfgItems[] = { "Debug", "Release" };
		if (ImGui::Combo(HR_U8("構成"), &HotReloadBuildConfigIndex(), cfgItems, IM_ARRAYSIZE(cfgItems)))
		{
			// 既定パスのまま使っている場合は、構成変更に合わせてDLLパスも追従させる。
			// 手入力で別パスを指定している場合は勝手に上書きしない。
			if (IsDefaultHotReloadDllPath(s_dllPath.data()))
			{
				const std::string newDllPath = MakeHotReloadDllPathForConfigIndex(HotReloadBuildConfigIndex());
				std::fill(s_dllPath.begin(), s_dllPath.end(), '\0');
				std::memcpy(s_dllPath.data(), newDllPath.c_str(), (std::min)(newDllPath.size(), s_dllPath.size() - 1));
			}
		}

		// ビルド前アンロードは固まりやすいため、UIからは実行しない。
		// DLLはコピーを読み込む設計なので、通常ビルドに事前アンロードは不要。
		ImGui::TextDisabled(HR_U8("ビルド前アンロード: 無効（DLLコピー読み込みのため不要）"));
		ImGui::Checkbox(HR_U8("成功後にDLLを自動再読込（重い場合OFF推奨）"), &HotReloadBuildReloadAfterFlag());
		ImGui::SameLine();
		ImGui::Checkbox(HR_U8("ビルド前にログクリア"), &HotReloadBuildClearLogBeforeFlag());
		ImGui::Checkbox(HR_U8(".sln 経由でビルド (必要な時だけ)"), &HotReloadBuildUseSolutionFlag());
		ImGui::Checkbox(HR_U8("ビルド前同期（VS登録/filtersを実フォルダ構成へ合わせる）"), &HotReloadBuildSyncBeforeFlag());
		ImGui::SameLine();
		ImGui::Checkbox(HR_U8("MSBuildを低優先度で実行"), &HotReloadBuildLowPriorityFlag());
		ImGui::Checkbox(HR_U8("実行中ビルド用にPDBを分離（LNK1201対策）"), &HotReloadBuildSeparatePdbFlag());

		const bool running = task.running.load(std::memory_order_relaxed);
		const bool uiOperationPending = HasPendingHotReloadUiOperation();
		if (running)
		{
			ImGui::TextDisabled(HR_U8("ビルド中..."));
		}
		if (uiOperationPending)
		{
			ImGui::TextDisabled(HR_U8("DLL反映処理を安全タイミングで待機中..."));
		}

		if (running || uiOperationPending) ImGui::BeginDisabled();
		if (ImGui::Button(HR_U8("DLLビルド")))
		{
			StartPluginBuildTask(scene, false);
		}
		ImGui::SameLine();
		if (ImGui::Button(HR_U8("リビルド")))
		{
			StartPluginBuildTask(scene, true);
		}
		if (running || uiOperationPending) ImGui::EndDisabled();

		ImGui::SameLine();
		if (running || uiOperationPending) ImGui::BeginDisabled();
		if (ImGui::Button(HR_U8("ビルド結果を反映")))
		{
			const std::wstring reloadDllPath = Utf8ToWide(s_dllPath.data());
			if (!reloadDllPath.empty())
			{
				RequestHotReloadUiOperation(HotReloadUiOperation::ApplyBuildResult, reloadDllPath);
			}
		}
		if (running || uiOperationPending) ImGui::EndDisabled();

		static bool s_autoScroll = true;
		ImGui::SameLine();
		ImGui::Checkbox(HR_U8("自動スクロール"), &s_autoScroll);

		if (ImGui::Button(HR_U8("ログをコピー")))
		{
			const std::string log = hr.GetLogTextCopy();
			ImGui::SetClipboardText(log.c_str());
			status = HR_U8("ログをクリップボードにコピーしました。");
		}
		ImGui::SameLine();
		if (ImGui::Button(HR_U8("ログクリア")))
		{
			hr.ClearLog();
		}

		const uint64_t ver = hr.GetLogVersion();
		static uint64_t s_lastVer = 0;
		static std::string s_logCache;
		const bool newLog = (ver != s_lastVer);
		if (newLog || s_logCache.empty())
		{
			s_logCache = hr.GetLogTextCopy();
		}

		ImGui::BeginChild("##hr_build_log", ImVec2(0.0f, 180.0f), true, ImGuiWindowFlags_HorizontalScrollbar);
		ImGui::TextUnformatted(s_logCache.c_str());
		if (s_autoScroll && newLog)
		{
			ImGui::SetScrollHereY(1.0f);
		}
		ImGui::EndChild();

		s_lastVer = ver;
	}
}

void HotReloadEditor::DrawLoadSection(BaseScene* scene)
{
	auto& hr = HotReloadMgr();
	auto& s_dllPath = HotReloadPathBuffer();
	auto& s_hotReloadAuto = HotReloadAutoFlag();
	auto& status = HotReloadGeneratorStatus();
	if (ImGui::CollapsingHeader(HR_U8("1) DLLの読み込み / 再読込"), ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::InputText(HR_U8("DLLパス (UTF-8)"), s_dllPath.data(), s_dllPath.size());
		ImGui::Checkbox(HR_U8("DLLの自動リロード"), &s_hotReloadAuto);
		float checkInterval = HotReloadEditor::GetRuntimeCheckIntervalSeconds();
		if (ImGui::SliderFloat(HR_U8("DLL更新チェック間隔"), &checkInterval, 0.2f, 1.0f, "%.2f sec"))
		{
			HotReloadEditor::SetRuntimeCheckIntervalSeconds(checkInterval);
		}
		ImGui::TextDisabled(HR_U8("FPS測定時は自動リロードOFF、0.5秒以上がおすすめです。"));

		bool preserveSceneSnapshot = hr.GetPreserveSceneSnapshotOnReload();
		if (ImGui::Checkbox(HR_U8("シーンをスナップショットで保存/復元 (Save/Load)"), &preserveSceneSnapshot))
		{
			hr.SetPreserveSceneSnapshotOnReload(preserveSceneSnapshot);
		}

		const bool uiOperationPending = HasPendingHotReloadUiOperation();
		const bool buildRunning = PluginBuildTask().running.load(std::memory_order_relaxed);
		if (uiOperationPending || buildRunning) ImGui::BeginDisabled();
		if (ImGui::Button(HR_U8("DLLを読み込み")))
		{
			RequestHotReloadUiOperation(HotReloadUiOperation::Load, Utf8ToWide(s_dllPath.data()));
		}
		ImGui::SameLine();
		if (ImGui::Button(HR_U8("再読込")))
		{
			RequestHotReloadUiOperation(HotReloadUiOperation::Reload);
		}
		ImGui::SameLine();
		if (ImGui::Button(HR_U8("アンロード")))
		{
			RequestHotReloadUiOperation(HotReloadUiOperation::Unload);
		}
		if (uiOperationPending || buildRunning) ImGui::EndDisabled();
		ImGui::SameLine();
		if (ImGui::Button(HR_U8("DLLフォルダを開く")))
		{
			std::string tmp;
			ShellOpenFolderForPath(Utf8ToWide(s_dllPath.data()), tmp);
			status = tmp;
		}

		ImGui::Text(HR_U8("状態: %s"), hr.IsLoaded() ? HR_U8("読み込み済み") : HR_U8("未読み込み"));
		ImGui::Text("所有ID: %llu", static_cast<unsigned long long>(hr.GetOwnerId()));
		ImGui::TextWrapped(HR_U8("プラグイン名: %s"), hr.GetPluginName());
	}
}

void HotReloadEditor::DrawPluginCommandSection(BaseScene* scene)
{
	auto& hr = HotReloadMgr();
	if (ImGui::CollapsingHeader(HR_U8("2) プラグインコマンド"), ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::Text(HR_U8("Tickコールバック数: %llu"), static_cast<unsigned long long>(hr.GetTickCallbackCount()));
		const size_t hrCommandCount = hr.GetCommandCount();
		ImGui::Text(HR_U8("コマンド数: %llu"), static_cast<unsigned long long>(hrCommandCount));

		if (hrCommandCount == 0)
		{
			ImGui::TextDisabled(HR_U8("コマンドがありません。DLLを読み込み/再読込してください。"));
		}
		else
		{
			for (size_t i = 0; i < hrCommandCount; ++i)
			{
				std::string label = hr.GetCommandLabel(i);
				if (label.empty()) label = "PluginCommand";
				std::string buttonLabel = label + "##hrcmd_" + std::to_string(i);
				if (ImGui::Button(buttonLabel.c_str(), ImVec2(-1.0f, 0.0f)))
				{
					hr.RunCommand(i, scene);
				}
			}
		}
	}
}

namespace
{
	// ファイル/フォルダを開き、結果をテンプレート作成のステータスへ出す。
	void OpenAndReport(const std::filesystem::path& path, bool openContainingFolder)
	{
		std::string result;
		if (openContainingFolder) ShellOpenFolderForPath(path, result);
		else ShellOpenPath(path, result);
		HotReloadGeneratorStatus() = result;
	}

	// 「フォルダを選択...」で選んだ参照を捨て、生成先を種類別ルート直下へ戻す。
	void ResetTemplateOutputSelection(bool refreshSubdirList)
	{
		auto& pickedPathState = HotReloadGeneratorPickedPathState();
		auto& subdir = HotReloadGeneratorSubdirBuffer();
		pickedPathState.selectedPath.clear();
		pickedPathState.selectedIsFolder = false;
		std::fill(subdir.begin(), subdir.end(), '\0');
		HotReloadGeneratedSubdirCache().selectedIndex = 0;
		if (refreshSubdirList)
		{
			RefreshGeneratedSubdirCache(Utf8ToWide(HotReloadPathBuffer().data()), HotReloadGeneratorKindIndex());
		}
	}

	void DrawTemplateKindAndName()
	{
		auto& kind = HotReloadGeneratorKindIndex();
		auto& newObjName = HotReloadNewObjectNameBuffer();
		const char* kinds[] = {
			HR_U8("obj_* クラス(GameObject + factory/editor登録)"),
			HR_U8("obj_* コマンド / Tick(軽量)"),
			HR_U8("ecs_* インストーラ"),
			HR_U8("cmp_* コンポーネント(factory/editor登録)"),
			HR_U8("sys_* システム(自動インストール)"),
			HR_U8("scn_* Scene(DLL登録 + SceneSwitch表示)"),
			HR_U8("tra_* 遷移演出Scene(JSON / Entity・ECS・Node)"),
			HR_U8("lod_* ロード演出Scene(JSON / Entity・ECS・Node)")
		};
		const int prevKind = kind;
		if (ImGui::Combo(HR_U8("テンプレート種別"), &kind, kinds, IM_ARRAYSIZE(kinds)))
		{
			UpdateGeneratedNameBufferForKindChange(newObjName, prevKind, kind);
			// 種別ごとに既定ルートが違うため、前の種別で選んだフォルダ/サブフォルダは引き継がない。
			// 例: obj_* で Scr/GameObject/Sub を選んだまま cmp_* に切り替えると、
			//     cmp_* が GameObject 配下へ生成されてしまう。ここで必ず種類別ルートへ戻す。
			ResetTemplateOutputSelection(true);
			HotReloadGeneratorStatus() = HR_U8("テンプレート種別を変更したため、生成先を種類別ルートへ戻しました。");
		}
		ImGui::InputText(HR_U8("クラス名 / ファイル名"), newObjName.data(), newObjName.size());
		ImGui::SameLine();
		if (ImGui::SmallButton(HR_U8("既定名")))
		{
			const std::string defName = GetGeneratedDefaultNameByKindIndex(kind);
			std::snprintf(newObjName.data(), newObjName.size(), "%s", defName.c_str());
		}
		ImGui::TextDisabled(HR_U8("※ 種別に応じて obj_ / cmp_ / sys_ / ecs_ / scn_ / tra_ / lod_ を自動補完します"));
	}

	// 種類別ルート内のフォルダをダイアログで選ぶ。ルートの外を選んだら拒否する。
	void PickTemplateOutputFolder(const std::filesystem::path& typeRoot, const std::filesystem::path& currentDir)
	{
		auto& pickedPathState = HotReloadGeneratorPickedPathState();
		auto& subdir = HotReloadGeneratorSubdirBuffer();
		auto& status = HotReloadGeneratorStatus();

		std::error_code createRootEc;
		std::filesystem::create_directories(typeRoot, createRootEc);
		std::filesystem::path initial = (pickedPathState.selectedIsFolder && !pickedPathState.selectedPath.empty())
			? pickedPathState.selectedPath
			: currentDir;
		if (initial.empty()) initial = typeRoot;

		std::filesystem::path picked;
		std::string msg;
		if (!PickPathWithWindowsDialog(true, initial, picked, msg))
		{
			status = msg;
			return;
		}
		std::filesystem::path relToTypeRoot;
		if (!TryGetRelativePathIfUnderRoot(picked, typeRoot, relToTypeRoot))
		{
			pickedPathState.selectedPath.clear();
			pickedPathState.selectedIsFolder = false;
			status = std::string(HR_U8("選択できるのは現在の種類別ルート配下だけです。root=")) + WideToUtf8(typeRoot.wstring());
			return;
		}
		const std::string nextSubdir = (relToTypeRoot.empty() || relToTypeRoot == ".")
			? std::string()
			: SanitizeGeneratedRelativeSubdir(relToTypeRoot.generic_string().c_str()).generic_string();
		std::snprintf(subdir.data(), subdir.size(), "%s", nextSubdir.c_str());
		pickedPathState.selectedPath = typeRoot / SanitizeGeneratedRelativeSubdir(subdir.data());
		pickedPathState.selectedIsFolder = true;
		RefreshGeneratedSubdirCache(Utf8ToWide(HotReloadPathBuffer().data()), HotReloadGeneratorKindIndex());
		status = std::string(HR_U8("種類別ルート内フォルダを選択しました: ")) + WideToUtf8(pickedPathState.selectedPath.wstring());
	}

	void DrawTemplateOutputFolder()
	{
		const std::wstring dllPathW = Utf8ToWide(HotReloadPathBuffer().data());
		const int kind = HotReloadGeneratorKindIndex();
		const auto& subdir = HotReloadGeneratorSubdirBuffer();
		const auto& pickedPathState = HotReloadGeneratorPickedPathState();
		const auto generatedRoot = GetHotReloadGeneratedRootDir(dllPathW);
		const auto typeRoot = GetHotReloadTemplateBaseRootDir(dllPathW, kind);
		const auto outputDir = typeRoot / SanitizeGeneratedRelativeSubdir(subdir.data());

		ImGui::Separator();
		ImGui::TextDisabled(HR_U8("出力先は種類別ルート配下に固定します。tra/lod は Data/SceneTransition 配下に JSON として作成します。"));
		ImGui::TextDisabled(HR_U8("既定ルート: %s"), GetHotReloadTemplateBaseRootLabel(kind));
		if (ImGui::Button(HR_U8("種類別ルート内フォルダを選択..."))) PickTemplateOutputFolder(typeRoot, outputDir);
		ImGui::SameLine();
		if (ImGui::Button(HR_U8("選択解除")))
		{
			ResetTemplateOutputSelection(false);
			HotReloadGeneratorStatus() = HR_U8("参照を解除し、生成先を種類別ルートへ戻しました。");
		}
		ImGui::SameLine();
		if (ImGui::Button(HR_U8("種類別ルートに戻す")))
		{
			ResetTemplateOutputSelection(true);
			HotReloadGeneratorStatus() = HR_U8("生成先を現在の種別のルートへ戻しました。");
		}

		if (!pickedPathState.selectedPath.empty())
		{
			ImGui::TextWrapped(HR_U8("参照先: %s"), WideToUtf8(pickedPathState.selectedPath.wstring()).c_str());
			ImGui::TextDisabled("(%s)", pickedPathState.selectedIsFolder ? HR_U8("フォルダ") : HR_U8("ファイル"));
		}
		else
		{
			ImGui::TextDisabled(HR_U8("参照先: なし"));
		}

		// 生成時も subdir から種類別ルート配下へ再計算する (参照先をそのまま使わない)。
		ImGui::TextWrapped(HR_U8("現在の生成先(サブ): %s"), (subdir[0] != '\0') ? subdir.data() : HR_U8("(種類別ルート直下)"));
		ImGui::TextWrapped(HR_U8("現在の生成先(フル): %s"), outputDir.empty() ? HR_U8("(未選択)") : WideToUtf8(outputDir.wstring()).c_str());
		if (ImGui::Button(HR_U8("出力フォルダを開く"))) OpenAndReport(outputDir.empty() ? typeRoot : outputDir, true);
		ImGui::SameLine();
		if (ImGui::Button(HR_U8("種類別ルートを開く"))) OpenAndReport(typeRoot, true);
		ImGui::SameLine();
		if (ImGui::Button(HR_U8("Generated メタ情報を開く"))) OpenAndReport(generatedRoot, true);
	}

	void DrawTemplateAdvancedSettings()
	{
		if (!ImGui::TreeNode(HR_U8("詳細設定(サブルート / VS登録 / 登録先一覧)"))) return;

		const std::wstring dllPathW = Utf8ToWide(HotReloadPathBuffer().data());
		const int kind = HotReloadGeneratorKindIndex();
		auto& subdir = HotReloadGeneratorSubdirBuffer();
		auto& pickedPathState = HotReloadGeneratorPickedPathState();
		auto& subdirCache = HotReloadGeneratedSubdirCache();
		auto& category = HotReloadGeneratorCategoryBuffer();
		const char* typeRootLabel = GetHotReloadTemplateBaseRootLabel(kind);

		if (ImGui::InputText(HR_U8("種類別サブルート"), subdir.data(), subdir.size()))
		{
			// 手入力したサブフォルダが、以前の「フォルダを選択...」より優先されるようにする。
			// これをしないと、表示上はサブフォルダを変えたように見えても pickedPathState が勝って別フォルダへ生成される。
			pickedPathState.selectedPath.clear();
			pickedPathState.selectedIsFolder = false;
		}
		if (ImGui::Button(HR_U8("種類別サブルート一覧を更新")))
		{
			RefreshGeneratedSubdirCache(dllPathW, kind);
			HotReloadGeneratorStatus() = std::string(HR_U8("種類別サブルート一覧を更新しました。 root=")) + typeRootLabel;
		}
		const auto typeRoot = GetHotReloadTemplateBaseRootDir(dllPathW, kind);
		if (subdirCache.items.empty() || subdirCache.lastDllPath != dllPathW ||
			NormalizePathForCompare(subdirCache.lastBaseDir) != NormalizePathForCompare(typeRoot))
		{
			RefreshGeneratedSubdirCache(dllPathW, kind);
		}
		if (ImGui::Combo(HR_U8("登録先サブルート"), &subdirCache.selectedIndex, &GeneratedSubdirComboGetter, &subdirCache.items, static_cast<int>(subdirCache.items.size())))
		{
			const std::string picked = (subdirCache.selectedIndex <= 0 || subdirCache.selectedIndex >= static_cast<int>(subdirCache.items.size()))
				? std::string()
				: subdirCache.items[static_cast<size_t>(subdirCache.selectedIndex)];
			std::snprintf(subdir.data(), subdir.size(), "%s", picked.c_str());
			pickedPathState.selectedPath.clear();
			pickedPathState.selectedIsFolder = false;
		}

		// 種別ごとの追加設定と説明。
		static const char* const kKindNotes[] = {
			nullptr,
			nullptr,
			HR_U8("ECSインストーラ用: RegisterEcsInstaller + Rebuild コマンドを生成します。"),
			HR_U8("ECSコンポーネント用: Inspector の Add Component と Save/Load 用 factory に自動登録します。"),
			HR_U8("ECSシステム用: Default グループへ自動登録し、再読込時に現在シーンへ即反映します。"),
			HR_U8("Scene用: DLL側SceneFactoryへ登録し、Scene Switch から選択できるようにします。"),
			HR_U8("遷移演出用: Data/SceneTransition/Transition/tra_*.json を作成します。Entity/ECS/Nodeを配置したScene JSONとして使います。"),
			HR_U8("ロード演出用: Data/SceneTransition/Loading/lod_*.json を作成します。Entity/ECS/Nodeを配置したScene JSONとして使います。"),
		};
		if (kind <= 1)
		{
			auto& factoryKey = HotReloadGeneratorFactoryKeyBuffer();
			ImGui::Separator();
			ImGui::TextDisabled(HR_U8("GameObject テンプレート設定(factory/editor登録)"));
			ImGui::InputText(HR_U8("Factory Key(=クラス名)"), factoryKey.data(), factoryKey.size());
			ImGui::InputText(HR_U8("エディターカテゴリ"), category.data(), category.size());
			ImGui::Checkbox(HR_U8("Spawn <key> コマンドを作成し、再読込後に1回だけ自動Spawn"), &HotReloadGeneratorAutoSpawnFlag());
		}
		else if (kind < static_cast<int>(IM_ARRAYSIZE(kKindNotes)))
		{
			ImGui::TextDisabled("%s", kKindNotes[kind]);
			if (kind == 5) ImGui::InputText(HR_U8("Sceneカテゴリ"), category.data(), category.size());
		}

		ImGui::Checkbox(HR_U8("ゲームプラグイン.vcxproj に追加 (Solution Explorer 表示用)"), &HotReloadGeneratorAddToVsProjectFlag());
		ImGui::TextDisabled(HR_U8("※ 既定では %s 配下に自動生成します。Scene は Scr/Scene 配下固定です。"), typeRootLabel);
		ImGui::TextDisabled(HR_U8("※ .cpp は GeneratedObjectsCompileUnit.cpp に集約せず、vcxproj 側で個別コンパイルします。"));
		ImGui::TreePop();
	}

	// テンプレート作成と、Generated 一覧の再構築。どちらも読み込み中の Plugin のソースに対して行う。
	void DrawTemplateActions()
	{
		auto& status = HotReloadGeneratorStatus();
		ImGui::Separator();
		std::wstring activeDllPathW;
		std::string activeDllMsg;
		const bool canUseTemplateTools = TryGetLoadedHotReloadSourcePath(activeDllPathW, activeDllMsg);
		if (!canUseTemplateTools)
		{
			ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.25f, 1.0f), "%s", activeDllMsg.c_str());
		}
		auto reportResult = [&](bool ok, const std::string& msg)
			{
				status = (ok ? std::string(HR_U8("成功: ")) : std::string(HR_U8("失敗: "))) + msg;
			};

		if (ImGui::Button(HR_U8("テンプレート作成")))
		{
			if (!canUseTemplateTools)
			{
				reportResult(false, activeDllMsg);
			}
			else
			{
				std::string msg;
				const bool ok = CreateGeneratedHotReloadPluginFiles(
					activeDllPathW,
					HotReloadNewObjectNameBuffer().data(),
					HotReloadGeneratorSubdirBuffer().data(),
					nullptr,
					HotReloadGeneratorKindIndex(),
					HotReloadGeneratorFactoryKeyBuffer().data(),
					HotReloadGeneratorCategoryBuffer().data(),
					HotReloadGeneratorAutoSpawnFlag(),
					HotReloadGeneratorAddToVsProjectFlag(),
					msg);
				reportResult(ok, msg);
				if (ok)
				{
					std::string refreshMsg;
					RefreshHotReloadManagedSourceList(activeDllPathW, refreshMsg);
					HotReloadManagedSources().status = refreshMsg;
				}
			}
		}
		ImGui::SameLine();
		if (ImGui::Button(HR_U8("Generated Include/Register 一覧を再構築")))
		{
			if (!canUseTemplateTools)
			{
				reportResult(false, activeDllMsg);
			}
			else
			{
				std::string msg;
				const bool ok = RebuildGeneratedHotReloadLists(GetHotReloadGeneratedRootDir(activeDllPathW), msg);
				reportResult(ok, msg);
			}
		}
	}

	void DrawLastGeneratedFiles()
	{
		const auto& lastGen = LastGeneratedPaths();
		if (lastGen.name.empty()) return;
		ImGui::Separator();
		ImGui::Text(HR_U8("最後に生成した名前: %s"), lastGen.name.c_str());
		ImGui::TextWrapped(".h   %s", WideToUtf8(lastGen.hPath.wstring()).c_str());
		ImGui::TextWrapped(".cpp %s", WideToUtf8(lastGen.cppPath.wstring()).c_str());
		if (ImGui::Button(HR_U8("最後の .h を開く"))) OpenAndReport(lastGen.hPath, false);
		ImGui::SameLine();
		if (ImGui::Button(HR_U8("最後の .cpp を開く"))) OpenAndReport(lastGen.cppPath, false);
		ImGui::SameLine();
		if (ImGui::Button(HR_U8("最後の出力フォルダを開く"))) OpenAndReport(lastGen.generatedDir, true);
		ImGui::SameLine();
		if (ImGui::Button(HR_U8("Generated ルートを開く"))) OpenAndReport(lastGen.generatedRootDir, true);
	}
}

void HotReloadEditor::DrawTemplateSection(BaseScene* scene)
{
	(void)scene;
	if (!ImGui::CollapsingHeader(HR_U8("3) テンプレート作成 (.h/.cpp)"), ImGuiTreeNodeFlags_DefaultOpen)) return;

	DrawTemplateKindAndName();
	DrawTemplateOutputFolder();
	DrawTemplateAdvancedSettings();
	DrawTemplateActions();
	DrawLastGeneratedFiles();

	ImGui::Separator();
	ImGui::TextWrapped("%s", HotReloadGeneratorStatus().c_str());
	ImGui::BulletText(HR_U8("注意: 作成後の編集は Visual Studio（または外部エディタ）で行ってください。"));
	ImGui::BulletText(HR_U8("GameObjectテンプレートは RegisterGameObjectType で host の factory に登録します。"));
	ImGui::BulletText(HR_U8("Sceneテンプレートは RegisterSceneType で DLL所有Sceneとして登録し、アンロード前に安全に退避します。"));
	ImGui::BulletText(HR_U8("tra/lodテンプレートはC++ではなくScene JSONを作り、Change Sceneノードから一時Worldとしてロードします。"));
	ImGui::BulletText(HR_U8("新規ファイルが Solution Explorer に出ない場合は、プロジェクトを再読み込みしてください。"));
}

namespace
{
	std::string ToLowerManagedText(std::string v)
	{
		std::transform(v.begin(), v.end(), v.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return v;
	}

	// 検索語 (小文字化済み)・種別・欠けだけの絞り込み。kindFilter は 0=すべて、1..5 が下の種別。
	bool ManagedSourcePassesFilter(const HotReloadManagedSourceState& managed, const HotReloadManagedSourceItem& item, const std::string& query)
	{
		if (!query.empty())
		{
			const std::string hay = ToLowerManagedText(item.name + " " + item.kindLabel + " " + item.dir.generic_string());
			if (hay.find(query) == std::string::npos) return false;
		}
		if (managed.showOnlyBrokenPair && item.hasHeader && item.hasCpp) return false;
		static const char* const kKindLabels[] = { "GameObject", "ECS Component", "ECS System", "ECS Installer", "Scene" };
		if (managed.kindFilter >= 1 && managed.kindFilter <= static_cast<int>(std::size(kKindLabels)) &&
			item.kindLabel != kKindLabels[managed.kindFilter - 1])
		{
			return false;
		}
		return true;
	}

	// 検索・種別の絞り込みと、削除時の扱い。
	void DrawManagedSourceFilters(HotReloadManagedSourceState& managed)
	{
		ImGui::Separator();
		ImGui::SetNextItemWidth(220.0f);
		ImGui::InputTextWithHint("##hr_managed_search", HR_U8("名前で検索"), managed.searchText, IM_ARRAYSIZE(managed.searchText));
		ImGui::SameLine();
		ImGui::SetNextItemWidth(160.0f);
		const char* kinds[] = { HR_U8("すべて"), "GameObject", HR_U8("ECSコンポーネント"), HR_U8("ECSシステム"), HR_U8("ECSインストーラ"), "シーン" };
		ImGui::Combo("##hr_managed_kind", &managed.kindFilter, kinds, IM_ARRAYSIZE(kinds));
		ImGui::SameLine();
		ImGui::Checkbox(HR_U8("欠けだけ"), &managed.showOnlyBrokenPair);

		ImGui::Checkbox(HR_U8(".HotReloadTrashへ退避"), &managed.moveToTrash);
		ImGui::SameLine();
		ImGui::Checkbox(HR_U8(".h"), &managed.deleteHeader);
		ImGui::SameLine();
		ImGui::Checkbox(HR_U8(".cpp"), &managed.deleteCpp);
		ImGui::SameLine();
		ImGui::TextDisabled(HR_U8("削除対象"));
	}

	void DrawManagedSourceTable(HotReloadManagedSourceState& managed)
	{
		const std::string query = ToLowerManagedText(managed.searchText);
		int visibleCount = 0;
		ImGui::BeginChild("##hr_managed_sources", ImVec2(0.0f, 250.0f), true, ImGuiWindowFlags_HorizontalScrollbar);
		if (ImGui::BeginTable("##hr_managed_sources_table", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY))
		{
			ImGui::TableSetupColumn(HR_U8("種別"), ImGuiTableColumnFlags_WidthFixed, 120.0f);
			ImGui::TableSetupColumn(HR_U8("名前"), ImGuiTableColumnFlags_WidthStretch);
			ImGui::TableSetupColumn(".h", ImGuiTableColumnFlags_WidthFixed, 38.0f);
			ImGui::TableSetupColumn(".cpp", ImGuiTableColumnFlags_WidthFixed, 48.0f);
			ImGui::TableSetupColumn(HR_U8("場所"), ImGuiTableColumnFlags_WidthStretch);
			ImGui::TableHeadersRow();

			for (int i = 0; i < static_cast<int>(managed.items.size()); ++i)
			{
				const auto& item = managed.items[static_cast<size_t>(i)];
				if (!ManagedSourcePassesFilter(managed, item, query)) continue;
				++visibleCount;
				ImGui::TableNextRow();
				ImGui::TableSetColumnIndex(0);
				ImGui::TextUnformatted(item.kindLabel.c_str());
				ImGui::TableSetColumnIndex(1);
				const std::string label = item.name + "##managed_item_" + std::to_string(i);
				if (ImGui::Selectable(label.c_str(), managed.selectedIndex == i, ImGuiSelectableFlags_SpanAllColumns))
				{
					managed.selectedIndex = i;
				}
				ImGui::TableSetColumnIndex(2);
				ImGui::TextUnformatted(item.hasHeader ? "OK" : "-");
				ImGui::TableSetColumnIndex(3);
				ImGui::TextUnformatted(item.hasCpp ? "OK" : "-");
				ImGui::TableSetColumnIndex(4);
				ImGui::TextUnformatted(WideToUtf8(item.dir.filename().wstring()).c_str());
			}
			ImGui::EndTable();
		}
		ImGui::EndChild();
		ImGui::TextDisabled(HR_U8("表示: %d / %d"), visibleCount, static_cast<int>(managed.items.size()));
	}

	// 選択中の項目を開く・削除する。削除は読み込み中 DLL のソースが分かる時だけ。
	void DrawSelectedManagedSource(HotReloadManagedSourceState& managed, bool canUseManagedTools,
		const std::wstring& activeManagedDllPathW, const std::string& activeManagedDllMsg)
	{
		if (managed.selectedIndex < 0 || managed.selectedIndex >= static_cast<int>(managed.items.size()))
		{
			ImGui::TextDisabled(HR_U8("一覧から項目を選択してください。"));
			return;
		}
		// 削除後に一覧を作り直すので、コピーを持つ。
		const auto item = managed.items[static_cast<size_t>(managed.selectedIndex)];
		ImGui::Separator();
		ImGui::Text(HR_U8("選択: %s / %s"), item.kindLabel.c_str(), item.name.c_str());
		ImGui::TextWrapped(".h   %s", item.hasHeader ? WideToUtf8(item.hPath.wstring()).c_str() : HR_U8("(なし)"));
		ImGui::TextWrapped(".cpp %s", item.hasCpp ? WideToUtf8(item.cppPath.wstring()).c_str() : HR_U8("(なし)"));

		if (item.hasHeader && ImGui::Button(HR_U8(".hを開く"))) ShellOpenPath(item.hPath, managed.status);
		if (item.hasHeader && item.hasCpp) ImGui::SameLine();
		if (item.hasCpp && ImGui::Button(HR_U8(".cppを開く"))) ShellOpenPath(item.cppPath, managed.status);
		ImGui::SameLine();
		if (ImGui::Button(HR_U8("フォルダを開く"))) ShellOpenFolderForPath(item.dir, managed.status);

		ImGui::Spacing();
		if (!ImGui::Button(HR_U8("選択項目を削除して Visual Studio からも消す"))) return;
		if (!canUseManagedTools)
		{
			managed.status = activeManagedDllMsg;
			return;
		}
		std::string msg;
		DeleteHotReloadManagedSourceItem(activeManagedDllPathW, item, managed.deleteHeader, managed.deleteCpp, managed.moveToTrash, msg);
		std::string refreshMsg;
		RefreshHotReloadManagedSourceList(activeManagedDllPathW, refreshMsg);
		managed.status = msg + " / " + refreshMsg;
	}
}

void HotReloadEditor::DrawGeneratedSourcesSection(BaseScene* scene)
{
	(void)scene;
	if (!ImGui::CollapsingHeader(HR_U8("4) 作成済み obj/ECS/Scene 管理"), ImGuiTreeNodeFlags_DefaultOpen)) return;

	auto& managed = HotReloadManagedSources();
	ImGui::TextDisabled(HR_U8("作成済みの obj_ / cmp_ / sys_ / ecs_ / scn_ を一覧化し、開く・削除・VS同期をまとめて行います。"));
	std::wstring activeManagedDllPathW;
	std::string activeManagedDllMsg;
	const bool canUseManagedTools = TryGetLoadedHotReloadSourcePath(activeManagedDllPathW, activeManagedDllMsg);
	if (!canUseManagedTools)
	{
		ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.25f, 1.0f), "%s", activeManagedDllMsg.c_str());
	}
	else if (!managed.hasRefreshedOnce || managed.lastRefreshDllPath != activeManagedDllPathW)
	{
		// 初回と、読み込む DLL が変わった時は自動で一覧を作る。
		RefreshHotReloadManagedSourceList(activeManagedDllPathW, managed.status);
	}

	if (ImGui::Button(HR_U8("一覧を更新")))
	{
		if (canUseManagedTools) RefreshHotReloadManagedSourceList(activeManagedDllPathW, managed.status);
		else managed.status = activeManagedDllMsg;
	}
	ImGui::SameLine();
	ImGui::TextDisabled(HR_U8("登録数: %d"), static_cast<int>(managed.items.size()));

	DrawManagedSourceFilters(managed);
	DrawManagedSourceTable(managed);
	DrawSelectedManagedSource(managed, canUseManagedTools, activeManagedDllPathW, activeManagedDllMsg);

	if (!managed.status.empty())
	{
		ImGui::Separator();
		ImGui::TextWrapped("%s", managed.status.c_str());
	}
}
