#include "Pch.h"
#include "cmp_SoundEmitter.h"
#include <imgui_stdlib.h>

#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Scr/Common/Ui/cmp_SettingSlider2D.h"
#include "Scr/Common/Ui/cmp_SettingCheckBox2D.h"
#include "Framework/Core/Logger.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Scr/Common/Audio/SoundCueHooks.h"
#include <random>

// ---- ヘッダーから移動したInspector補助処理 ----

bool ECS::cmp_SoundEmitter::DrawCueCategoryCombo(const char* label, int& category)
{
	category = ClampCueCategoryIndex(category);
	bool changed = false;
	if (ImGui::BeginCombo(label, CategoryLabel(category)))
	{
		for (int i = 0; i < kSoundCategoryCount; ++i)
		{
			const bool selected = (category == i);
			if (ImGui::Selectable(CategoryLabel(i), selected))
			{
				category = i;
				changed = true;
			}
			if (selected) ImGui::SetItemDefaultFocus();
		}
		ImGui::EndCombo();
	}
	return changed;
}

bool ECS::cmp_SoundEmitter::DrawCategoryCombo(const char* label, int& category)
{
	category = ClampCategoryIndex(category);
	bool changed = false;
	if (ImGui::BeginCombo(label, CategoryLabel(category)))
	{
		const int order[kSoundTargetCount] =
		{
			SoundCategory_Master,
			SoundCategory_UI,
			SoundCategory_Environment,
			SoundCategory_Effect,
			SoundCategory_BGM,
			SoundCategory_SE,
			SoundCategory_Voice,
			SoundCategory_System,
			SoundCategory_Other,
		};

		for (int i = 0; i < kSoundTargetCount; ++i)
		{
			const int value = order[i];
			const bool selected = (category == value);
			if (ImGui::Selectable(CategoryLabel(value), selected))
			{
				category = value;
				changed = true;
			}
			if (selected) ImGui::SetItemDefaultFocus();
		}
		ImGui::EndCombo();
	}
	return changed;
}

void ECS::cmp_SoundEmitter::DrawSoundPathEditor(Cue& cue)
{
	ImGui::InputText("サウンドパス", &cue.path);
	ImGui::SameLine();
	if (ImGui::SmallButton("選択..."))
	{
		std::string pick = cue.path;
		if (OpenSoundAssetFileDialog(pick))
		{
			ApplySoundPathToCue(cue, std::move(pick));
		}
	}
	ImGui::SameLine();
	if (ImGui::SmallButton("クリア"))
	{
		cue.path.clear();
	}

	const std::string preview = cue.path.empty() ? std::string("Asset/Soundから選択") : cue.path;
	if (ImGui::BeginCombo("Asset/Sound候補", preview.c_str()))
	{
		const std::vector<std::string> soundFiles = CollectSoundAssetPaths();
		if (soundFiles.empty())
		{
			ImGui::TextDisabled("Asset/Sound に .wav / .xwb が見つかりません。");
		}
		else
		{
			for (const auto& path : soundFiles)
			{
				const bool selected = (cue.path == path);
				if (ImGui::Selectable(path.c_str(), selected))
				{
					ApplySoundPathToCue(cue, path);
				}
				if (selected) ImGui::SetItemDefaultFocus();
			}
		}
		ImGui::EndCombo();
	}

	if (cue.path.empty())
	{
		ImGui::TextDisabled("サウンドパス未設定です。Asset/Sound 内の wav を選択してください。");
	}
	else if (!IsSupportedSoundPath(cue.path))
	{
		ImGui::TextDisabled("未対応の拡張子です。まずは .wav / .xwb を使ってください。");
	}
	else if (!Win32PathUtils::ProjectFileExistsUtf8NoThrow(cue.path.c_str()))
	{
		ImGui::TextDisabled("ファイルが見つかりません。Asset/Sound から選び直してください。");
	}
	else
	{
		ImGui::TextDisabled("ファイル確認済み");
	}
}




// ---- エディタ表示・保存/読込 ----

void ECS::cmp_SoundEmitter::SaveData(Json& json) const
{
	json["version"] = 3;
	json["enabled"] = enabled;
	json["muted"] = muted;
	json["volumeScale"] = volumeScale;
	json["muteWhenWindowInactive"] = muteWhenWindowInactive;
	json["stopWhenWindowInactive"] = stopWhenWindowInactive;
	json["muteWhenEntityUpdateStopped"] = muteWhenEntityUpdateStopped;
	json["stopWhenEntityUpdateStopped"] = stopWhenEntityUpdateStopped;
	json["categories"] = Json::array();
	for (int i = 0; i < kSoundCategoryCount; ++i)
	{
		Json categoryJson;
		categoryJson["name"] = CategoryName(i);
		categoryJson["volume"] = categoryControls[static_cast<size_t>(i)].volume;
		categoryJson["muted"] = categoryControls[static_cast<size_t>(i)].muted;
		json["categories"].push_back(std::move(categoryJson));
	}
	json["cues"] = Json::array();

	for (const auto& cue : cues)
	{
		Json cueJson;
		cueJson["name"] = cue.name;
		cueJson["path"] = cue.path;
		cueJson["category"] = ClampCueCategoryIndex(cue.category);
		cueJson["enabled"] = cue.enabled;
		cueJson["is3D"] = cue.is3D;
		cueJson["loop"] = cue.loop;
		cueJson["allowOverlap"] = cue.allowOverlap;
		cueJson["timeMixExempt"] = cue.timeMixExempt;
		cueJson["volume"] = cue.volume;
		cueJson["pitch"] = cue.pitch;
		cueJson["cooldownSeconds"] = cue.cooldownSeconds;
		cueJson["distanceScale"] = cue.distanceScale;
		json["cues"].push_back(std::move(cueJson));
	}
}

void ECS::cmp_SoundEmitter::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	muted = json.value("muted", muted);
	volumeScale = json.value("volumeScale", volumeScale);
	muteWhenWindowInactive = json.value("muteWhenWindowInactive", muteWhenWindowInactive);
	stopWhenWindowInactive = json.value("stopWhenWindowInactive", stopWhenWindowInactive);
	muteWhenEntityUpdateStopped = json.value("muteWhenEntityUpdateStopped", muteWhenEntityUpdateStopped);
	stopWhenEntityUpdateStopped = json.value("stopWhenEntityUpdateStopped", stopWhenEntityUpdateStopped);

	if (json.contains("categories") && json["categories"].is_array())
	{
		int index = 0;
		for (const auto& categoryJson : json["categories"])
		{
			if (index >= kSoundCategoryCount) break;
			if (categoryJson.is_object())
			{
				categoryControls[static_cast<size_t>(index)].volume = categoryJson.value("volume", categoryControls[static_cast<size_t>(index)].volume);
				categoryControls[static_cast<size_t>(index)].muted = categoryJson.value("muted", categoryControls[static_cast<size_t>(index)].muted);
			}
			++index;
		}
	}

	cues.clear();

	if (json.contains("cues") && json["cues"].is_array())
	{
		for (const auto& cueJson : json["cues"])
		{
			if (!cueJson.is_object()) continue;

			Cue cue;
			cue.name = cueJson.value("name", cue.name);
			cue.path = cueJson.value("path", cue.path);
			cue.category = ClampCueCategoryIndex(cueJson.value("category", cue.category));
			cue.enabled = cueJson.value("enabled", cue.enabled);
			cue.is3D = cueJson.value("is3D", cue.is3D);
			cue.loop = cueJson.value("loop", cue.loop);
			cue.allowOverlap = cueJson.value("allowOverlap", cue.allowOverlap);
			cue.timeMixExempt = cueJson.value("timeMixExempt", cue.timeMixExempt);
			cue.volume = cueJson.value("volume", cue.volume);
			cue.pitch = cueJson.value("pitch", cue.pitch);
			cue.cooldownSeconds = cueJson.value("cooldownSeconds", cue.cooldownSeconds);
			cue.distanceScale = cueJson.value("distanceScale", cue.distanceScale);
			cues.push_back(std::move(cue));
		}
	}

	ClearRuntime();
}

void ECS::cmp_SoundEmitter::ExposeToEditor()
{
	ImGui::TextDisabled("ノード連動 / Cue: 音の実体設定です");
	ImGui::TextWrapped("音を置くだけならこのComponentでCueを作ります。NodeGraphやMotionCueはCue名を呼ぶだけなので、ノード本体とは分けて管理します。");
	ImGui::Checkbox("有効", &enabled);
	ImGui::SameLine();
	ImGui::Checkbox("全体ミュート", &muted);
	ImGui::DragFloat("全体音量", &volumeScale, 0.01f, 0.0f, 2.0f, "%.2f");

	ImGui::SeparatorText("カテゴリ音量 / ミュート");
	ImGui::TextWrapped("Cueごとに UI / Environment / Effect / BGM / SE / Voice / System / Other を選び、ここでカテゴリ単位に調整できます。Master / 全体 は上の「全体音量」「全体ミュート」です。");
	for (int i = 0; i < kSoundCategoryCount; ++i)
	{
		ImGui::PushID(i);
		ImGui::TextUnformatted(CategoryLabel(i));
		ImGui::SameLine(180.0f);
		ImGui::SetNextItemWidth(110.0f);
		ImGui::DragFloat("音量", &categoryControls[static_cast<size_t>(i)].volume, 0.01f, 0.0f, 2.0f, "%.2f");
		ImGui::SameLine();
		ImGui::Checkbox("ミュート", &categoryControls[static_cast<size_t>(i)].muted);
		ImGui::PopID();
	}

	ImGui::SeparatorText("非アクティブ時の音");
	ImGui::Checkbox("ウィンドウ非アクティブ時はミュート", &muteWhenWindowInactive);
	ImGui::SameLine();
	ImGui::Checkbox("ウィンドウ非アクティブ時は停止", &stopWhenWindowInactive);
	ImGui::Checkbox("Entity更新停止中はミュート", &muteWhenEntityUpdateStopped);
	ImGui::SameLine();
	ImGui::Checkbox("Entity更新停止中は停止", &stopWhenEntityUpdateStopped);

	ImGui::SeparatorText("サウンドCue");
	ImGui::TextWrapped("NodeGraphからはCue名だけを呼びます。音ファイル、ループ、3D、音量、クールダウンはここで管理します。");

	if (ImGui::Button("+ Cue追加"))
	{
		AddCue("NewCue");
	}
	ImGui::SameLine();
	if (ImGui::Button("+ ファイルからCue追加"))
	{
		std::string pick;
		if (OpenSoundAssetFileDialog(pick))
		{
			Cue& cue = AddCue(MakeCueNameFromPath(pick));
			ApplySoundPathToCue(cue, std::move(pick));
		}
	}
	ImGui::SameLine();
	if (ImGui::Button("全停止"))
	{
		RequestStopAll();
	}
	ImGui::SameLine();
	if (ImGui::Button("全Cue削除"))
	{
		cues.clear();
		requestStopAll = true;
	}

	if (cues.empty())
	{
		ImGui::TextDisabled("Cueはまだありません。必要な分だけ「+ Cue追加」で作成してください。");
		return;
	}

	int deleteIndex = -1;
	for (size_t i = 0; i < cues.size(); ++i)
	{
		Cue& cue = cues[i];
		ImGui::PushID(static_cast<int>(i));

		std::string header = cue.name.empty() ? "Cue" : cue.name;
		header += cue.enabled ? "" : "  [無効]";

		const bool open = ImGui::TreeNodeEx("キュー###cue", ImGuiTreeNodeFlags_DefaultOpen, "%s", header.c_str());
		ImGui::SameLine();
		if (ImGui::SmallButton("再生"))
		{
			if (!cue.path.empty()) cue.requestPlay = true;
			else ImGui::OpenPopup("soundPathEmptyPopup");
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("停止")) cue.requestStop = true;
		ImGui::SameLine();
		if (ImGui::SmallButton("削除")) deleteIndex = static_cast<int>(i);

		if (ImGui::BeginPopup("soundPathEmptyPopup"))
		{
			ImGui::TextUnformatted("サウンドパスが空なので再生できません。");
			ImGui::EndPopup();
		}

		if (open)
		{
			ImGui::Checkbox("Cue有効", &cue.enabled);
			ImGui::InputText("Cue名", &cue.name);
			DrawCueCategoryCombo("カテゴリ", cue.category);
			DrawSoundPathEditor(cue);
			ImGui::Checkbox("3D音", &cue.is3D);
			ImGui::Checkbox("ループ", &cue.loop);
			ImGui::Checkbox("重ねて再生", &cue.allowOverlap);
			ImGui::Checkbox("時間操作で音程を変えない", &cue.timeMixExempt);
			ImGui::DragFloat("音量", &cue.volume, 0.01f, 0.0f, 2.0f, "%.2f");
			ImGui::DragFloat("ピッチ", &cue.pitch, 0.01f, -1.0f, 1.0f, "%.2f");
			ImGui::DragFloat("クールダウン", &cue.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
			if (cue.is3D)
			{
				ImGui::DragFloat("距離スケール", &cue.distanceScale, 0.05f, 0.01f, 100.0f, "%.2f");
			}

			ImGui::Text("再生中: 2D %d / 3D %d",
				static_cast<int>(cue.active2D.size()),
				static_cast<int>(cue.active3D.size()));
			ImGui::TreePop();
		}

		ImGui::PopID();

		if (deleteIndex >= 0)
		{
			break;
		}
	}

	if (deleteIndex >= 0 && deleteIndex < static_cast<int>(cues.size()))
	{
		cues.erase(cues.begin() + static_cast<std::ptrdiff_t>(deleteIndex));
	}
}

namespace HRGen_cmp_SoundEmitter
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_SoundEmitter);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 260;
	static constexpr ECS::Editor::ComponentCategory kCategory =
		ECS::Editor::ComponentCategory::Audio;

	static bool Has(ECS::World& world, ECS::Entity entity)
	{
		return world.Has<cmp_SoundEmitter>(entity);
	}

	static void Add(ECS::World& world, ECS::Entity entity)
	{
		if (!world.Has<ECS::TransformComponent>(entity))
		{
			world.Emplace<ECS::TransformComponent>(entity);
		}

		if (!world.Has<cmp_SoundEmitter>(entity))
		{
			world.Emplace<cmp_SoundEmitter>(entity);
		}
	}

	static void Remove(ECS::World& world, ECS::Entity entity)
	{
		world.Remove<cmp_SoundEmitter>(entity);
	}

	static void Draw(ECS::World& world, ECS::Entity entity)
	{
		if (auto* component = world.Get<cmp_SoundEmitter>(entity))
		{
			component->ExposeToEditor();
		}
	}
}

namespace HRGen_cmp_SoundEmitterNodeGraph
{
	static constexpr const char* kParamCategory = "category";
	// Play Sound Cue の音程（半音）。Cue の音程に足す。
	static constexpr const char* kParamPitchSemitones = "pitchSemitones";
	// 毎回ランダムにずらす幅（± 半音）。
	static constexpr const char* kParamPitchRandomSemitones = "pitchRandomSemitones";
	static constexpr const char* kParamVolume = "volume";
	static constexpr const char* kParamMuted = "muted";
	static constexpr const char* kParamApplyToScene = "applyToScene";
	static constexpr const char* kParamWindowMute = "windowMute";
	static constexpr const char* kParamWindowStop = "windowStop";
	static constexpr const char* kParamEntityMute = "entityMute";
	static constexpr const char* kParamEntityStop = "entityStop";
	static constexpr const char* kParamUseSourceSliderValue = "useSourceSliderValue";
	static constexpr const char* kParamUseSourceCheckBoxValue = "useSourceCheckBoxValue";

	static std::string ResolveCueName(const Debug::NodeGraph::NodeGraphNode& node)
	{
		return node.soundCueName;
	}

	static cmp_SoundEmitter* FindEmitter(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.world || !context.entity.IsValid()) return nullptr;
		return context.world->Get<cmp_SoundEmitter>(context.entity);
	}

	template <class Fn>
	static void ForEachTargetEmitter(Debug::NodeGraph::FunctionContext& context, bool applyToScene, Fn&& fn)
	{
		if (!context.world) return;

		if (applyToScene)
		{
			context.world->ViewAll<cmp_SoundEmitter>([&](ECS::Entity, cmp_SoundEmitter& emitter)
				{
					fn(emitter);
				});
			return;
		}

		if (cmp_SoundEmitter* emitter = FindEmitter(context))
		{
			fn(*emitter);
		}
	}

	static int GetCategoryParam(const Debug::NodeGraph::NodeGraphNode& node)
	{
		return ECS::cmp_SoundEmitter::ClampCategoryIndex(node.GetParam(kParamCategory, ECS::cmp_SoundEmitter::SoundCategory_Effect));
	}

	static float GetVolumeParam(const Debug::NodeGraph::NodeGraphNode& node)
	{
		return (std::max)(0.0f, node.GetParam(kParamVolume, 1.0f));
	}

	static bool TryGetSourceSliderValue(Debug::NodeGraph::FunctionContext& context, float& outValue)
	{
		if (!context.world || !context.entity.IsValid()) return false;

		if (const auto* slider = context.world->Get<ECS::cmp_SettingSlider2D>(context.entity))
		{
			outValue = (std::max)(0.0f, slider->value);
			return true;
		}
		return false;
	}

	static float ResolveVolumeParam(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return 1.0f;

		const bool useSourceSliderValue = context.node->GetParam(kParamUseSourceSliderValue, true);
		float sliderValue = 0.0f;
		if (useSourceSliderValue && TryGetSourceSliderValue(context, sliderValue))
		{
			return sliderValue;
		}
		return GetVolumeParam(*context.node);
	}

	static bool GetMutedParam(const Debug::NodeGraph::NodeGraphNode& node)
	{
		return node.GetParam(kParamMuted, true);
	}

	static bool TryGetSourceCheckBoxValue(Debug::NodeGraph::FunctionContext& context, bool& outValue)
	{
		if (!context.world || !context.entity.IsValid()) return false;

		if (const auto* checkbox = context.world->Get<ECS::cmp_SettingCheckBox2D>(context.entity))
		{
			outValue = checkbox->value;
			return true;
		}
		return false;
	}

	static bool ResolveMutedParam(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return true;

		bool checkBoxValue = false;
		if (TryGetSourceCheckBoxValue(context, checkBoxValue))
		{
			return checkBoxValue;
		}
		return GetMutedParam(*context.node);
	}

	static bool GetApplyToSceneParam(const Debug::NodeGraph::NodeGraphNode& node)
	{
		return node.GetParam(kParamApplyToScene, false);
	}

	static void DrawApplyScope(Debug::NodeGraph::NodeGraphNode& node)
	{
		bool applyToScene = GetApplyToSceneParam(node);
		if (ImGui::Checkbox("シーン内の全SoundEmitterへ適用", &applyToScene))
		{
			node.SetParam(kParamApplyToScene, applyToScene);
		}
		if (!applyToScene)
		{
			ImGui::TextDisabled("OFFの場合は、このNodeGraphを持つECSのcmp_SoundEmitterだけを調整します。");
		}
	}

	static void DrawCategoryParam(Debug::NodeGraph::NodeGraphNode& node)
	{
		int category = GetCategoryParam(node);
		if (ECS::cmp_SoundEmitter::DrawCategoryCombo("カテゴリ", category))
		{
			node.SetParam(kParamCategory, category);
		}
	}

	static void ConfigurePlayCue(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Play Sound Cue";
		node.soundCueName.clear();
		node.cooldownSeconds = 0.0f;
	}

	static void ConfigureStopCue(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Stop Sound Cue";
		node.soundCueName.clear();
		node.cooldownSeconds = 0.0f;
	}

	static void ConfigureStopAllCues(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Stop All Sound Cues";
		node.soundCueName.clear();
		node.cooldownSeconds = 0.0f;
	}

	static void ConfigureSetCategoryVolume(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Set Audio Category Volume";
		node.SetParam(kParamCategory, ECS::cmp_SoundEmitter::SoundCategory_Effect);
		node.SetParam(kParamVolume, 1.0f);
		node.SetParam(kParamUseSourceSliderValue, true);
		node.SetParam(kParamApplyToScene, true);
	}


	static void ConfigureSetCategoryMute(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Set Audio Category Mute";
		node.SetParam(kParamCategory, ECS::cmp_SoundEmitter::SoundCategory_Effect);
		node.SetParam(kParamMuted, true);
		node.SetParam(kParamApplyToScene, true);
	}

	static void ConfigureStopCategory(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Stop Audio Category";
		node.SetParam(kParamCategory, ECS::cmp_SoundEmitter::SoundCategory_Effect);
		node.SetParam(kParamApplyToScene, true);
	}

	static void ConfigureSetEmitterMute(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Set Audio Mute";
		node.SetParam(kParamMuted, true);
		node.SetParam(kParamApplyToScene, true);
	}

	static void ConfigureInactivePolicy(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Set Audio Inactive Policy";
		node.SetParam(kParamWindowMute, true);
		node.SetParam(kParamWindowStop, false);
		node.SetParam(kParamEntityMute, false);
		node.SetParam(kParamEntityStop, false);
		node.SetParam(kParamUseSourceCheckBoxValue, true);
		node.SetParam(kParamApplyToScene, true);
	}

	static bool DrawCueCombo(cmp_SoundEmitter& emitter, Debug::NodeGraph::NodeGraphNode& node)
	{
		const std::string preview = node.soundCueName.empty() ? std::string("未設定") : node.soundCueName;
		bool changed = false;

		if (emitter.cues.empty())
		{
			ImGui::TextDisabled("cmp_SoundEmitterにCueがありません。");
			return false;
		}

		if (ImGui::BeginCombo("Cue選択", preview.c_str()))
		{
			for (auto& cue : emitter.cues)
			{
				if (cue.name.empty()) continue;
				const bool selected = (node.soundCueName == cue.name);
				std::string label = cue.name;
				label += "  [";
				label += ECS::cmp_SoundEmitter::CategoryName(cue.category);
				label += "]";
				if (!cue.enabled) label += "  [無効]";
				if (ImGui::Selectable(label.c_str(), selected))
				{
					node.soundCueName = cue.name;
					changed = true;
				}
				if (selected) ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}

		return changed;
	}

	static void DrawSelectedCueSummary(cmp_SoundEmitter& emitter, Debug::NodeGraph::NodeGraphNode& node)
	{
		if (node.soundCueName.empty())
		{
			ImGui::TextDisabled("Cueが未選択です。先にCueを選ぶか、Cue名を入力してください。");
			return;
		}

		ECS::cmp_SoundEmitter::Cue* cue = emitter.FindCue(node.soundCueName);
		if (!cue)
		{
			ImGui::TextWrapped("選択中のCueはcmp_SoundEmitterに存在しません。");
			if (ImGui::Button("このCueをcmp_SoundEmitterに作成"))
			{
				emitter.EnsureCue(node.soundCueName);
			}
			return;
		}

		ImGui::SeparatorText("選択Cue");
		ECS::cmp_SoundEmitter::DrawCueCategoryCombo("カテゴリ", cue->category);
		emitter.DrawSoundPathEditor(*cue);
		ImGui::Text("モード: %s / %s", cue->is3D ? "3D" : "2D", cue->loop ? "Loop" : "OneShot");
		ImGui::Text("カテゴリ: %s", ECS::cmp_SoundEmitter::CategoryLabel(cue->category));
		ImGui::Text("音量: %.2f  カテゴリ音量: %.2f  クールダウン: %.2f",
			cue->volume * emitter.volumeScale,
			emitter.GetCategoryVolume(cue->category),
			cue->cooldownSeconds);

		if (cue->path.empty())
		{
			ImGui::TextDisabled("サウンドパス未設定のため、テスト再生は行いません。");
		}
		else if (ImGui::SmallButton("このCueをテスト再生"))
		{
			cue->requestPlay = true;
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("このCueを停止"))
		{
			cue->requestStop = true;
		}
	}

	static void DrawCueInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;

		ImGui::TextWrapped("同じECSオブジェクトのcmp_SoundEmitterにあるCueを選んで呼びます。音ファイル、カテゴリ、音量、3D、ループはcmp_SoundEmitter側で管理します。");

		if (!context.world || !context.entity.IsValid())
		{
			ImGui::TextUnformatted("ECSオブジェクトが選択されていません。");
			ImGui::InputText("Cue名", &node.soundCueName);
			ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
			return;
		}

		cmp_SoundEmitter* emitter = FindEmitter(context);
		if (!emitter)
		{
			ImGui::TextWrapped("このECSオブジェクトにはcmp_SoundEmitterがありません。");
			ImGui::TextUnformatted("音ノードはECS Object Tree側でcmp_SoundEmitterを追加してから、NodeGraphの「登録関数 > Audio」から作成してください。");
			return;
		}

		if (emitter->cues.empty())
		{
			ImGui::TextDisabled("cmp_SoundEmitterにCueがありません。");
			if (ImGui::Button("+ NewCueを作成"))
			{
				auto& cue = emitter->AddCue("NewCue");
				node.soundCueName = cue.name;
				node.title = (node.functionKey == "Audio.StopCue" ? "Stop " : "Play ") + node.soundCueName;
			}
		}

		const bool changedByCombo = DrawCueCombo(*emitter, node);
		ImGui::InputText("Cue名", &node.soundCueName);

		if (changedByCombo)
		{
			if (node.functionKey == "Audio.StopCue") node.title = "Stop " + node.soundCueName;
			else node.title = "Play " + node.soundCueName;
		}

		ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");

		if (!node.soundCueName.empty() && !emitter->FindCue(node.soundCueName))
		{
			if (ImGui::Button("入力したCue名で新規作成"))
			{
				emitter->EnsureCue(node.soundCueName);
			}
		}

		DrawSelectedCueSummary(*emitter, node);
	}

	static void DrawStopAllInspector(Debug::NodeGraph::FunctionContext& context)
	{
		ImGui::TextWrapped("同じECSオブジェクトのcmp_SoundEmitterが管理している音をすべて停止します。MyAudio全体のStopAllではありません。");
		if (context.world && context.entity.IsValid() && !FindEmitter(context))
		{
			ImGui::TextWrapped("このECSオブジェクトにはcmp_SoundEmitterがありません。");
			ImGui::TextUnformatted("ECS Object Tree側でcmp_SoundEmitterを追加してから使ってください。");
		}
		if (context.node)
		{
			ImGui::DragFloat("ノード側クールダウン", &context.node->cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
		}
	}

	static void DrawCategoryVolumeInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		ImGui::TextWrapped("選んだカテゴリの音量を変更します。UI音だけ下げる、環境音だけ消す、などに使います。Master / 全体を選ぶと全体音量になります。");
		DrawApplyScope(node);
		DrawCategoryParam(node);

		bool useSourceSliderValue = node.GetParam(kParamUseSourceSliderValue, true);
		if (ImGui::Checkbox("同じEntityのSlider2Dの値を使う", &useSourceSliderValue))
		{
			node.SetParam(kParamUseSourceSliderValue, useSourceSliderValue);
		}

		float volume = GetVolumeParam(node);
		if (ImGui::DragFloat("固定音量", &volume, 0.01f, 0.0f, 2.0f, "%.2f"))
		{
			node.SetParam(kParamVolume, (std::max)(0.0f, volume));
		}

		if (useSourceSliderValue)
		{
			ImGui::TextDisabled("このNodeGraphを持つEntityにcmp_SettingSlider2Dがある場合、そのvalueを優先します。無い場合は固定音量を使います。");
		}
	}

	static void DrawCategoryMuteInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		ImGui::TextWrapped("選んだカテゴリをミュート/解除します。音は停止せず、音量だけ0になります。");
		DrawApplyScope(node);
		DrawCategoryParam(node);
		bool muted = GetMutedParam(node);
		if (ImGui::Checkbox("固定ミュート", &muted))
		{
			node.SetParam(kParamMuted, muted);
		}
		if (context.world && context.entity.IsValid() && context.world->Has<ECS::cmp_SettingCheckBox2D>(context.entity))
		{
			ImGui::TextDisabled("このEntityにCheckBox2Dがあるため、実行時はCheckBox2DのValueを自動で使います。");
		}
		else
		{
			ImGui::TextDisabled("CheckBox2D付きEntityで実行すると、チェックON/OFFを自動でミュートON/OFFに使います。");
		}
	}

	static void DrawStopCategoryInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		ImGui::TextWrapped("選んだカテゴリで再生中の音だけを停止します。BGMを残してEffectだけ止める、などに使います。");
		DrawApplyScope(node);
		DrawCategoryParam(node);
	}

	static void DrawEmitterMuteInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		ImGui::TextWrapped("SoundEmitter全体をミュート/解除します。音は停止せず、音量だけ0になります。");
		DrawApplyScope(node);
		bool muted = GetMutedParam(node);
		if (ImGui::Checkbox("固定ミュート", &muted))
		{
			node.SetParam(kParamMuted, muted);
		}
		if (context.world && context.entity.IsValid() && context.world->Has<ECS::cmp_SettingCheckBox2D>(context.entity))
		{
			ImGui::TextDisabled("このEntityにCheckBox2Dがあるため、実行時はCheckBox2DのValueを自動で使います。");
		}
		else
		{
			ImGui::TextDisabled("CheckBox2D付きEntityで実行すると、チェックON/OFFを自動でミュートON/OFFに使います。");
		}
	}

	static void DrawInactivePolicyInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		ImGui::TextWrapped("ウィンドウが非アクティブになった時、またはEntityのUpdateが止まった時の音の扱いを変更します。停止は復帰時に途中から戻れるよう、内部では一時停止/再開として扱います。");
		DrawApplyScope(node);

		bool useSourceCheckBoxValue = node.GetParam(kParamUseSourceCheckBoxValue, true);
		if (ImGui::Checkbox("同じEntityのCheckBox2Dの値で有効/無効を切り替える", &useSourceCheckBoxValue))
		{
			node.SetParam(kParamUseSourceCheckBoxValue, useSourceCheckBoxValue);
		}

		bool windowMute = node.GetParam(kParamWindowMute, true);
		bool windowStop = node.GetParam(kParamWindowStop, false);
		bool entityMute = node.GetParam(kParamEntityMute, false);
		bool entityStop = node.GetParam(kParamEntityStop, false);

		if (ImGui::Checkbox("ウィンドウ非アクティブ時はミュート", &windowMute)) node.SetParam(kParamWindowMute, windowMute);
		if (ImGui::Checkbox("ウィンドウ非アクティブ時は停止", &windowStop)) node.SetParam(kParamWindowStop, windowStop);
		if (ImGui::Checkbox("Entity更新停止中はミュート", &entityMute)) node.SetParam(kParamEntityMute, entityMute);
		if (ImGui::Checkbox("Entity更新停止中は停止", &entityStop)) node.SetParam(kParamEntityStop, entityStop);

		if (useSourceCheckBoxValue)
		{
			ImGui::TextDisabled("CheckBox2Dが同じEntityにある場合、ONのときだけこの非アクティブ時ポリシーを有効にします。OFFなら全て無効になります。");
		}
	}

	static float ResolvePitchOffsetOctaves(const Debug::NodeGraph::NodeGraphNode& node);

	static void ExecutePlayCue(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;

		cmp_SoundEmitter* emitter = FindEmitter(context);
		if (!emitter)
		{
			Debug::Logger::Instance().Info("NodeGraph", "Play Sound Cue failed: cmp_SoundEmitter is missing.");
			return;
		}

		const std::string cueName = ResolveCueName(*context.node);
		if (cueName.empty())
		{
			Debug::Logger::Instance().Info("NodeGraph", "Play Sound Cue failed: Cue is not selected.");
			return;
		}

		if (!emitter->FindCue(cueName))
		{
			Debug::Logger::Instance().Info("NodeGraph", "Play Sound Cue failed: Cue is missing: %s", cueName.c_str());
			return;
		}
		// ゲーム固有の再生条件（例: チュートリアル中は特定のSEを鳴らさない）は SoundCueHooks に登録されたフィルタで判定する。
		if (!SoundCueHooks::IsPlayAllowed(context.world, context.entity, cueName)) return;
		emitter->RequestPlay(cueName, ResolvePitchOffsetOctaves(*context.node));
	}

	// ノードの「音程」と「ばらつき」から、この回に足す音程（オクターブ）を決める。
	static float ResolvePitchOffsetOctaves(const Debug::NodeGraph::NodeGraphNode& node)
	{
		float semitones = node.GetParam(kParamPitchSemitones, 0.0f);
		const float randomRange = (std::max)(0.0f, node.GetParam(kParamPitchRandomSemitones, 0.0f));
		if (randomRange > 0.0f)
		{
			static std::mt19937 rng{ std::random_device{}() };
			std::uniform_real_distribution<float> dist(-randomRange, randomRange);
			semitones += dist(rng);
		}
		return semitones / 12.0f;
	}

	static void DrawPlayCueInspector(Debug::NodeGraph::FunctionContext& context)
	{
		DrawCueInspector(context);
		if (!context.node) return;
		auto& node = *context.node;

		ImGui::SeparatorText("音程");
		float semitones = node.GetParam(kParamPitchSemitones, 0.0f);
		if (ImGui::DragFloat("音程（半音）", &semitones, 0.1f, -12.0f, 12.0f, "%+.1f"))
			node.SetParam(kParamPitchSemitones, (std::clamp)(semitones, -12.0f, 12.0f));
		float randomRange = node.GetParam(kParamPitchRandomSemitones, 0.0f);
		if (ImGui::DragFloat("毎回のばらつき（± 半音）", &randomRange, 0.05f, 0.0f, 12.0f, "%.2f"))
			node.SetParam(kParamPitchRandomSemitones, (std::clamp)(randomRange, 0.0f, 12.0f));
		ImGui::TextDisabled("Cue の音程に足します。12 で 1 オクターブ上、合計は ±1 オクターブまで。");
	}

	static void ExecuteStopCue(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;

		cmp_SoundEmitter* emitter = FindEmitter(context);
		if (!emitter)
		{
			Debug::Logger::Instance().Info("NodeGraph", "Stop Sound Cue failed: cmp_SoundEmitter is missing.");
			return;
		}

		const std::string cueName = ResolveCueName(*context.node);
		if (cueName.empty())
		{
			Debug::Logger::Instance().Info("NodeGraph", "Stop Sound Cue failed: Cue is not selected.");
			return;
		}
		emitter->RequestStop(cueName);
	}

	static void ExecuteStopAllCues(Debug::NodeGraph::FunctionContext& context)
	{
		cmp_SoundEmitter* emitter = FindEmitter(context);
		if (!emitter)
		{
			Debug::Logger::Instance().Info("NodeGraph", "Stop All Sound Cues failed: cmp_SoundEmitter is missing.");
			return;
		}

		emitter->RequestStopAll();
	}

	static void ExecuteSetCategoryVolume(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		const int category = GetCategoryParam(*context.node);
		const float volume = ResolveVolumeParam(context);
		const bool applyToScene = GetApplyToSceneParam(*context.node);
		ForEachTargetEmitter(context, applyToScene, [&](cmp_SoundEmitter& emitter)
			{
				emitter.SetCategoryVolume(category, volume);
			});
	}

	static void ExecuteSetCategoryMute(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		const int category = GetCategoryParam(*context.node);
		const bool muted = ResolveMutedParam(context);
		const bool applyToScene = GetApplyToSceneParam(*context.node);
		ForEachTargetEmitter(context, applyToScene, [&](cmp_SoundEmitter& emitter)
			{
				emitter.SetCategoryMuted(category, muted);
			});
	}

	static void ExecuteStopCategory(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		const int category = GetCategoryParam(*context.node);
		const bool applyToScene = GetApplyToSceneParam(*context.node);
		ForEachTargetEmitter(context, applyToScene, [&](cmp_SoundEmitter& emitter)
			{
				emitter.RequestStopCategory(category);
			});
	}

	static void ExecuteSetEmitterMute(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		const bool muted = ResolveMutedParam(context);
		const bool applyToScene = GetApplyToSceneParam(*context.node);
		ForEachTargetEmitter(context, applyToScene, [&](cmp_SoundEmitter& emitter)
			{
				emitter.SetMuted(muted);
			});
	}

	static void ExecuteInactivePolicy(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		const bool applyToScene = GetApplyToSceneParam(*context.node);

		bool policyEnabled = true;
		const bool useSourceCheckBoxValue = context.node->GetParam(kParamUseSourceCheckBoxValue, true);
		if (useSourceCheckBoxValue)
		{
			bool checkBoxValue = false;
			if (TryGetSourceCheckBoxValue(context, checkBoxValue))
			{
				policyEnabled = checkBoxValue;
			}
		}

		const bool windowMute = policyEnabled && context.node->GetParam(kParamWindowMute, true);
		const bool windowStop = policyEnabled && context.node->GetParam(kParamWindowStop, false);
		const bool entityMute = policyEnabled && context.node->GetParam(kParamEntityMute, false);
		const bool entityStop = policyEnabled && context.node->GetParam(kParamEntityStop, false);

		ForEachTargetEmitter(context, applyToScene, [&](cmp_SoundEmitter& emitter)
			{
				emitter.muteWhenWindowInactive = windowMute;
				emitter.stopWhenWindowInactive = windowStop;
				emitter.muteWhenEntityUpdateStopped = entityMute;
				emitter.stopWhenEntityUpdateStopped = entityStop;
			});
	}
}

namespace HRGen_cmp_SoundEmitterNodeGraphRegister
{
	static void RegisterNodeGraphFunctions(uint64_t ownerId, HotReload::HostContext& host)
	{
		auto& registry = Debug::NodeGraph::NodeGraphFunctionRegistry::Instance();

		registry.RegisterRaw(
			"Audio.PlayCue",
			"Play Sound Cue",
			"Audio",
			"cmp_SoundEmitterのCue名を指定して再生リクエストを出します。NodeGraphは音設定を持ちません。",
			10,
			ownerId,
			&HRGen_cmp_SoundEmitterNodeGraph::ConfigurePlayCue,
			&HRGen_cmp_SoundEmitterNodeGraph::DrawPlayCueInspector,
			&HRGen_cmp_SoundEmitterNodeGraph::ExecutePlayCue,
			nullptr,
			HRGen_cmp_SoundEmitter::kTypeKey);

		registry.RegisterRaw(
			"Audio.StopCue",
			"Stop Sound Cue",
			"Audio",
			"cmp_SoundEmitterの指定Cueを停止します。",
			20,
			ownerId,
			&HRGen_cmp_SoundEmitterNodeGraph::ConfigureStopCue,
			&HRGen_cmp_SoundEmitterNodeGraph::DrawCueInspector,
			&HRGen_cmp_SoundEmitterNodeGraph::ExecuteStopCue,
			nullptr,
			HRGen_cmp_SoundEmitter::kTypeKey);

		registry.RegisterRaw(
			"Audio.StopAllCues",
			"Stop All Sound Cues",
			"Audio",
			"このECSオブジェクトのcmp_SoundEmitterが管理している音をすべて停止します。",
			30,
			ownerId,
			&HRGen_cmp_SoundEmitterNodeGraph::ConfigureStopAllCues,
			&HRGen_cmp_SoundEmitterNodeGraph::DrawStopAllInspector,
			&HRGen_cmp_SoundEmitterNodeGraph::ExecuteStopAllCues,
			nullptr,
			HRGen_cmp_SoundEmitter::kTypeKey);

		registry.RegisterRaw(
			"Audio.SetCategoryVolume",
			"Set Audio Category Volume",
			"Audio",
			"Master / UI / Environment / Effect / BGM / SE / Voice / System / Other の音量を変更します。",
			40,
			ownerId,
			&HRGen_cmp_SoundEmitterNodeGraph::ConfigureSetCategoryVolume,
			&HRGen_cmp_SoundEmitterNodeGraph::DrawCategoryVolumeInspector,
			&HRGen_cmp_SoundEmitterNodeGraph::ExecuteSetCategoryVolume,
			nullptr);


		registry.RegisterRaw(
			"Audio.SetCategoryMute",
			"Set Audio Category Mute",
			"Audio",
			"カテゴリ単位でミュート/解除します。",
			50,
			ownerId,
			&HRGen_cmp_SoundEmitterNodeGraph::ConfigureSetCategoryMute,
			&HRGen_cmp_SoundEmitterNodeGraph::DrawCategoryMuteInspector,
			&HRGen_cmp_SoundEmitterNodeGraph::ExecuteSetCategoryMute,
			nullptr);

		registry.RegisterRaw(
			"Audio.StopCategory",
			"Stop Audio Category",
			"Audio",
			"カテゴリ単位で再生中の音を停止します。",
			60,
			ownerId,
			&HRGen_cmp_SoundEmitterNodeGraph::ConfigureStopCategory,
			&HRGen_cmp_SoundEmitterNodeGraph::DrawStopCategoryInspector,
			&HRGen_cmp_SoundEmitterNodeGraph::ExecuteStopCategory,
			nullptr);

		registry.RegisterRaw(
			"Audio.SetMute",
			"Set Audio Mute",
			"Audio",
			"SoundEmitter全体をミュート/解除します。",
			70,
			ownerId,
			&HRGen_cmp_SoundEmitterNodeGraph::ConfigureSetEmitterMute,
			&HRGen_cmp_SoundEmitterNodeGraph::DrawEmitterMuteInspector,
			&HRGen_cmp_SoundEmitterNodeGraph::ExecuteSetEmitterMute,
			nullptr);

		registry.RegisterRaw(
			"Audio.SetInactivePolicy",
			"Set Audio Inactive Policy",
			"Audio",
			"ウィンドウ非アクティブ時やEntity更新停止中の音のミュート/停止設定を変更します。",
			80,
			ownerId,
			&HRGen_cmp_SoundEmitterNodeGraph::ConfigureInactivePolicy,
			&HRGen_cmp_SoundEmitterNodeGraph::DrawInactivePolicyInspector,
			&HRGen_cmp_SoundEmitterNodeGraph::ExecuteInactivePolicy,
			nullptr);

		if (host.Log)
		{
			host.Log("Registered cmp_SoundEmitter NodeGraph cue/category nodes.");
		}
	}
}

void Register_cmp_SoundEmitter(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_SoundEmitter,
		HRGen_cmp_SoundEmitter::kCategory,
		HRGen_cmp_SoundEmitter::kOrder,
		&HRGen_cmp_SoundEmitter::Has,
		&HRGen_cmp_SoundEmitter::Add,
		&HRGen_cmp_SoundEmitter::Remove,
		&HRGen_cmp_SoundEmitter::Draw);

	HOTRELOAD_REGISTER_ECS_COMPONENT_FACTORY_AUTO(cmp_SoundEmitter, HRGen_cmp_SoundEmitter::kOrder, ownerId);

	HRGen_cmp_SoundEmitterNodeGraphRegister::RegisterNodeGraphFunctions(ownerId, host);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_SoundEmitter::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_SoundEmitter::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
