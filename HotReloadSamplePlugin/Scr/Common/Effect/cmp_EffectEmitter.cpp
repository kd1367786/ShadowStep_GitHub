#include "Pch.h"
#include "cmp_EffectEmitter.h"
#include <imgui_stdlib.h>

#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Core/Logger.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"

// ---- ヘッダーから移動したInspector補助処理 ----

void ECS::cmp_EffectEmitter::DrawEffectPathEditor(Cue& cue)
{
	ImGui::InputText("エフェクトパス", &cue.path);
	ImGui::SameLine();
	if (ImGui::SmallButton("選択..."))
	{
		std::string pick = cue.path;
		if (OpenEffectAssetFileDialog(pick))
		{
			ApplyEffectPathToCue(cue, std::move(pick));
		}
	}
	ImGui::SameLine();
	if (ImGui::SmallButton("クリア"))
	{
		cue.path.clear();
	}

	const std::string preview = cue.path.empty() ? std::string("Asset/Effectから選択") : cue.path;
	if (ImGui::BeginCombo("Asset/Effect候補", preview.c_str()))
	{
		const std::vector<std::string> effectFiles = CollectEffectAssetPaths();
		if (effectFiles.empty())
		{
			ImGui::TextDisabled("Asset/Effect に Effekseer / PNG・TGA Sprite Sheet が見つかりません。");
		}
		else
		{
			for (const auto& path : effectFiles)
			{
				const bool selected = (cue.path == path);
				if (ImGui::Selectable(path.c_str(), selected))
				{
					ApplyEffectPathToCue(cue, path);
				}
				if (selected) ImGui::SetItemDefaultFocus();
			}
		}
		ImGui::EndCombo();
	}

	if (cue.path.empty())
	{
		ImGui::TextDisabled("エフェクトパス未設定です。Asset/Effect 内の .efkefc / .tga / .png を選択してください。");
	}
	else if (IsEffekseerPackagePath(cue.path))
	{
		ImGui::TextWrapped(".efkpkg はEffekseerの移動・配布用パッケージです。ゲーム実行時は直接再生せず、Effekseerツールで開いて .efkefc とTexture等を Asset/Effect に展開してから使ってください。");
	}
	else if (!IsSupportedEffectPath(cue.path))
	{
		ImGui::TextDisabled("未対応の拡張子です。.efkefc / .efk / .efkproj / .tga / .png を使ってください。");
	}
	else if (!IsEffectFileAvailable(cue.path))
	{
		ImGui::TextDisabled("ファイルが見つかりません。Asset/Effect から選び直してください。");
	}
	else
	{
		ImGui::TextDisabled("ファイル確認済み");
	}
}



// ---- エディタ表示・保存/読込 ----

void ECS::cmp_EffectEmitter::SaveData(Json& json) const
{
	json["version"] = 5;
	json["enabled"] = enabled;
	json["scaleMultiplier"] = scaleMultiplier;
	json["cues"] = Json::array();

	for (const auto& cue : cues)
	{
		Json cueJson;
		cueJson["name"] = cue.name;
		cueJson["path"] = cue.path;
		cueJson["enabled"] = cue.enabled;
		cueJson["loop"] = cue.loop;
		cueJson["allowOverlap"] = cue.allowOverlap;
		cueJson["followEntity"] = cue.followEntity;
		cueJson["scale"] = cue.scale;
		cueJson["speed"] = cue.speed;
		cueJson["cooldownSeconds"] = cue.cooldownSeconds;
		cueJson["offset"] = Json::array({ cue.offset.x, cue.offset.y, cue.offset.z });
		cueJson["rotationRad"] = Json::array({ cue.rotationRad.x, cue.rotationRad.y, cue.rotationRad.z });
		cueJson["flipbookRenderSpace"] = cue.flipbookRenderSpace;
		cueJson["flipbookColumns"] = cue.flipbookColumns;
		cueJson["flipbookRows"] = cue.flipbookRows;
		cueJson["flipbookFrameCount"] = cue.flipbookFrameCount;
		cueJson["flipbookFps"] = cue.flipbookFps;
		cueJson["flipbookBillboard"] = cue.flipbookBillboard;
		cueJson["flipbookBillboardYAxisOnly"] = cue.flipbookBillboardYAxisOnly;
		cueJson["flipbookPreserveAspect"] = cue.flipbookPreserveAspect;
		cueJson["flipbookReverse"] = cue.flipbookReverse;
		cueJson["flipbookAlphaMode"] = cue.flipbookAlphaMode;
		cueJson["flipbookColor"] = Json::array({
			cue.flipbookColor.x, cue.flipbookColor.y, cue.flipbookColor.z, cue.flipbookColor.w });
		cueJson["effectShaderMode"] = cue.effectShaderMode;
		cueJson["effectShaderStrength"] = cue.effectShaderStrength;
		cueJson["effectShaderParam0"] = cue.effectShaderParam0;
		cueJson["effectShaderParam1"] = cue.effectShaderParam1;
		cueJson["effectShaderColor"] = Json::array({
			cue.effectShaderColor.x, cue.effectShaderColor.y, cue.effectShaderColor.z, cue.effectShaderColor.w });
		json["cues"].push_back(std::move(cueJson));
	}
}

void ECS::cmp_EffectEmitter::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	scaleMultiplier = json.value("scaleMultiplier", scaleMultiplier);
	cues.clear();

	auto loadVec3 = [](const Json& owner, const char* key, Math::Vector3& out)
		{
			if (!owner.contains(key) || !owner[key].is_array() || owner[key].size() < 3) return;
			out.x = owner[key][0].get<float>();
			out.y = owner[key][1].get<float>();
			out.z = owner[key][2].get<float>();
		};
	auto loadVec4 = [](const Json& owner, const char* key, Math::Vector4& out)
		{
			if (!owner.contains(key) || !owner[key].is_array() || owner[key].size() < 4) return;
			out.x = owner[key][0].get<float>();
			out.y = owner[key][1].get<float>();
			out.z = owner[key][2].get<float>();
			out.w = owner[key][3].get<float>();
		};

	if (json.contains("cues") && json["cues"].is_array())
	{
		for (const auto& cueJson : json["cues"])
		{
			if (!cueJson.is_object()) continue;

			Cue cue;
			cue.name = cueJson.value("name", cue.name);
			cue.path = cueJson.value("path", cue.path);
			cue.enabled = cueJson.value("enabled", cue.enabled);
			cue.loop = cueJson.value("loop", cue.loop);
			cue.allowOverlap = cueJson.value("allowOverlap", cue.allowOverlap);
			cue.followEntity = cueJson.value("followEntity", cue.followEntity);
			cue.scale = cueJson.value("scale", cue.scale);
			cue.speed = cueJson.value("speed", cue.speed);
			cue.cooldownSeconds = cueJson.value("cooldownSeconds", cue.cooldownSeconds);
			cue.flipbookRenderSpace = (std::clamp)(cueJson.value("flipbookRenderSpace", cue.flipbookRenderSpace), 0, kFlipbookRenderSpaceCount - 1);
			cue.flipbookColumns = cueJson.value("flipbookColumns", cue.flipbookColumns);
			cue.flipbookRows = cueJson.value("flipbookRows", cue.flipbookRows);
			cue.flipbookFrameCount = cueJson.value("flipbookFrameCount", cue.flipbookFrameCount);
			cue.flipbookFps = cueJson.value("flipbookFps", cue.flipbookFps);
			cue.flipbookBillboard = cueJson.value("flipbookBillboard", cue.flipbookBillboard);
			cue.flipbookBillboardYAxisOnly = cueJson.value("flipbookBillboardYAxisOnly", cue.flipbookBillboardYAxisOnly);
			cue.flipbookPreserveAspect = cueJson.value("flipbookPreserveAspect", cue.flipbookPreserveAspect);
			cue.flipbookReverse = cueJson.value("flipbookReverse", cue.flipbookReverse);
			cue.flipbookAlphaMode = cueJson.value("flipbookAlphaMode", cue.flipbookAlphaMode);
			loadVec4(cueJson, "flipbookColor", cue.flipbookColor);
			cue.effectShaderMode = (std::clamp)(cueJson.value("effectShaderMode", cue.effectShaderMode), 0, kEffectShaderModeCount - 1);
			cue.effectShaderStrength = (std::clamp)(cueJson.value("effectShaderStrength", cue.effectShaderStrength), 0.0f, 1.0f);
			cue.effectShaderParam0 = cueJson.value("effectShaderParam0", cue.effectShaderParam0);
			cue.effectShaderParam1 = cueJson.value("effectShaderParam1", cue.effectShaderParam1);
			loadVec3(cueJson, "offset", cue.offset);
			loadVec3(cueJson, "rotationRad", cue.rotationRad);
			loadVec4(cueJson, "effectShaderColor", cue.effectShaderColor);
			cues.push_back(std::move(cue));
		}
	}

	ClearRuntime();
}

void ECS::cmp_EffectEmitter::ExposeToEditor()
{
	ImGui::TextDisabled("ノード連動 / Cue: エフェクトの実体設定です");
	ImGui::TextWrapped("エフェクトを置くだけならこのComponentでCueを作ります。NodeGraphやMotionCueはCue名を呼ぶだけなので、ノード本体とは分けて管理します。");
	ImGui::Checkbox("有効", &enabled);
	ImGui::DragFloat("全体スケール倍率", &scaleMultiplier, 0.01f, 0.01f, 10.0f, "%.2f");

	ImGui::SeparatorText("エフェクトCue");
	ImGui::TextWrapped("NodeGraphからはCue名だけを呼びます。Effekseer / PNG・TGA Flipbook、位置オフセット、スケール、速度、追従はここで管理します。");
	if (ImGui::Button("+ Cue追加")) AddCue("NewCue");
	ImGui::SameLine();
	if (ImGui::Button("+ ファイルからCue追加"))
	{
		std::string pick;
		if (OpenEffectAssetFileDialog(pick))
		{
			Cue& cue = AddCue(MakeCueNameFromPath(pick));
			ApplyEffectPathToCue(cue, std::move(pick));
		}
	}
	ImGui::SameLine();
	if (ImGui::Button("全停止")) RequestStopAll();
	ImGui::SameLine();
	if (ImGui::Button("全Cue削除"))
	{
		StopAllRuntime();
		cues.clear();
	}
	if (cues.empty())
	{
		ImGui::TextDisabled("Cueはまだありません。必要な分だけ「+ Cue追加」で作成してください。");
		return;
	}

	for (size_t i = 0; i < cues.size(); ++i)
	{
		ImGui::PushID(static_cast<int>(i));
		const bool deleteRequested = EditorEffect_Cue(cues[i]);
		ImGui::PopID();
		if (!deleteRequested) continue;
		StopRuntimeCue(cues[i]);
		cues.erase(cues.begin() + static_cast<std::ptrdiff_t>(i));
		break;
	}
}

// Cue 1つ分 (見出しの再生/停止/削除ボタンと中身)。削除が押されたら true。
bool ECS::cmp_EffectEmitter::EditorEffect_Cue(Cue& cue)
{
	std::string header = cue.name.empty() ? "Cue" : cue.name;
	if (!cue.enabled) header += "  [無効]";
	const bool open = ImGui::TreeNodeEx("キュー###cue", ImGuiTreeNodeFlags_DefaultOpen, "%s", header.c_str());
	ImGui::SameLine();
	if (ImGui::SmallButton("再生"))
	{
		if (!cue.path.empty()) cue.requestPlay = true;
		else ImGui::OpenPopup("effectPathEmptyPopup");
	}
	ImGui::SameLine();
	if (ImGui::SmallButton("停止")) cue.requestStop = true;
	ImGui::SameLine();
	const bool deleteRequested = ImGui::SmallButton("削除");
	if (ImGui::BeginPopup("effectPathEmptyPopup"))
	{
		ImGui::TextUnformatted("エフェクトパスが空なので再生できません。");
		ImGui::EndPopup();
	}
	if (!open) return deleteRequested;

	ImGui::Checkbox("Cue有効", &cue.enabled);
	ImGui::InputText("Cue名", &cue.name);
	DrawEffectPathEditor(cue);
	EditorEffect_CueShader(cue);
	if (IsFlipbookEffectPath(cue.path)) EditorEffect_CueFlipbook(cue);
	ImGui::Checkbox("停止までループ", &cue.loop);
	ImGui::Checkbox("重ねて再生", &cue.allowOverlap);
	ImGui::Checkbox("ECS位置に追従", &cue.followEntity);
	ImGui::DragFloat3("位置オフセット", &cue.offset.x, 0.05f, -100.0f, 100.0f);
	ImGui::DragFloat3("回転(rad)", &cue.rotationRad.x, 0.01f, -6.28318f, 6.28318f);
	ImGui::DragFloat("スケール", &cue.scale, 0.01f, 0.01f, 20.0f, "%.2f");
	ImGui::DragFloat("再生速度", &cue.speed, 0.01f, 0.01f, 10.0f, "%.2f");
	ImGui::DragFloat("クールダウン", &cue.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
	ImGui::Text("再生中: Effekseer %d / Sprite Sheet %d",
		static_cast<int>(cue.activeHandles.size()),
		static_cast<int>(cue.activeFlipbooks.size()));
	ImGui::TreePop();
	return deleteRequested;
}

// Cue ごとの Effect Shader (モノクロ・トゥーン・ポスタライズ等)。
void ECS::cmp_EffectEmitter::EditorEffect_CueShader(Cue& cue)
{
	ImGui::SeparatorText("エフェクトシェーダー");
	cue.effectShaderMode = (std::clamp)(cue.effectShaderMode, 0, kEffectShaderModeCount - 1);
	const char* shaderModes[kEffectShaderModeCount] =
	{
		"Default", "Monochrome", "Cartoon", "Posterize", "Invert", "Silhouette"
	};
	if (ImGui::Combo("シェーダーモード###Shader Mode", &cue.effectShaderMode, shaderModes, IM_ARRAYSIZE(shaderModes)))
	{
		// Modeごとに意味が違う汎用Paramを、切替直後だけ見た目が破綻しない既定値へ戻す。
		switch (static_cast<EffectShaderMode>(cue.effectShaderMode))
		{
		case EffectShaderMode::Monochrome:
			cue.effectShaderParam0 = 1.0f; // Contrast
			cue.effectShaderParam1 = 0.0f; // Brightness
			break;
		case EffectShaderMode::Cartoon:
			cue.effectShaderParam0 = 3.0f; // Color Bands
			cue.effectShaderParam1 = 1.0f; // Saturation
			break;
		case EffectShaderMode::Posterize:
			cue.effectShaderParam0 = 4.0f; // Color Levels
			cue.effectShaderParam1 = 0.0f;
			break;
		default:
			break;
		}
	}

	if (cue.effectShaderMode != static_cast<int>(EffectShaderMode::Default))
	{
		ImGui::DragFloat("シェーダー強度###Shader Strength", &cue.effectShaderStrength, 0.01f, 0.0f, 1.0f, "%.2f");

		switch (static_cast<EffectShaderMode>(cue.effectShaderMode))
		{
		case EffectShaderMode::Monochrome:
			ImGui::DragFloat("コントラスト###Contrast", &cue.effectShaderParam0, 0.01f, 0.10f, 4.0f, "%.2f");
			ImGui::DragFloat("明るさ###Brightness", &cue.effectShaderParam1, 0.01f, -1.0f, 1.0f, "%.2f");
			break;
		case EffectShaderMode::Cartoon:
			ImGui::DragFloat("色の段階数###Color Bands", &cue.effectShaderParam0, 0.10f, 2.0f, 8.0f, "%.1f");
			ImGui::DragFloat("彩度###Saturation", &cue.effectShaderParam1, 0.01f, 0.0f, 2.0f, "%.2f");
			break;
		case EffectShaderMode::Posterize:
			ImGui::DragFloat("色階調数###Color Levels", &cue.effectShaderParam0, 0.10f, 2.0f, 16.0f, "%.1f");
			break;
		case EffectShaderMode::Silhouette:
			ImGui::ColorEdit4("シルエット色###Silhouette Color", &cue.effectShaderColor.x);
			break;
		default:
			break;
		}

		if (IsEffekseerEffectPath(cue.path))
		{
			ImGui::TextWrapped("Effekseerもエンジン側のEffect RTへCue単位で分離描画し、このShader Modeを自動適用します。.efkefc側のCustom Material変更は不要です。");
		}
	}
}

// PNG / TGA の Sprite Sheet (Flipbook) 再生設定。
void ECS::cmp_EffectEmitter::EditorEffect_CueFlipbook(Cue& cue)
{
	ImGui::SeparatorText("PNG・TGAスプライトシートVFX");
	ImGui::TextWrapped("PNG/TGAを共通のFlipbookとして再生します。末尾の _8x8 / _20x4、192x192 のようなセルサイズFolder、透明領域解析の順で自動判定します。0は自動です。");

	const char* renderSpaces[] = { "3D（ワールド）", "2D（画面）" };
	cue.flipbookRenderSpace = (std::clamp)(cue.flipbookRenderSpace, 0, kFlipbookRenderSpaceCount - 1);
	ImGui::Combo("描画空間", &cue.flipbookRenderSpace, renderSpaces, IM_ARRAYSIZE(renderSpaces));

	ImGui::DragInt("列 (0=自動)", &cue.flipbookColumns, 1.0f, 0, 256);
	ImGui::DragInt("行 (0=自動)", &cue.flipbookRows, 1.0f, 0, 256);
	ImGui::DragInt("フレーム数 (0=全セル)", &cue.flipbookFrameCount, 1.0f, 0, 65536);
	ImGui::DragFloat("フリップブックFPS###Flipbook FPS", &cue.flipbookFps, 0.25f, 0.01f, 240.0f, "%.2f");

	if (ResolveFlipbookRenderSpace(cue) == FlipbookRenderSpace::World3D)
	{
		ImGui::Checkbox("カメラ正面を向く", &cue.flipbookBillboard);
		if (cue.flipbookBillboard)
		{
			ImGui::Indent();
			ImGui::Checkbox("Y軸だけビルボード", &cue.flipbookBillboardYAxisOnly);
			ImGui::Unindent();
		}
	}
	else
	{
		ImGui::TextDisabled("2Dは画面中央原点・ピクセル単位。位置オフセットX/Y、回転Zを使用します。Scale 1.0で1セルの元ピクセルサイズです。");
	}

	ImGui::Checkbox("セル縦横比を維持", &cue.flipbookPreserveAspect);
	ImGui::Checkbox("逆再生", &cue.flipbookReverse);

	const char* alphaModes[] = { "自動 (PNG Alpha / TGA形式)", "テクスチャのα", "RGBの明るさをAlpha化" };
	cue.flipbookAlphaMode = (std::clamp)(cue.flipbookAlphaMode, 0, 2);
	ImGui::Combo("透過方式", &cue.flipbookAlphaMode, alphaModes, IM_ARRAYSIZE(alphaModes));
	ImGui::ColorEdit4("フリップブック色・透明度###Flipbook Tint / Alpha", &cue.flipbookColor.x);

	int pathColumns = 0;
	int pathRows = 0;
	const bool hasPathGrid = TryParseFlipbookGridFromPath(cue.path, pathColumns, pathRows);
	const bool hasExplicitGrid = cue.flipbookColumns > 0 || cue.flipbookRows > 0 || hasPathGrid;
	if (hasExplicitGrid)
	{
		int columns = 1;
		int rows = 1;
		int frameCount = 1;
		ResolveFlipbookGrid(cue, columns, rows, frameCount);
		const float fps = (std::max)(0.01f, cue.flipbookFps);
		const float speed = (std::max)(0.01f, cue.speed);
		const float duration = static_cast<float>(frameCount) / (fps * speed);
		ImGui::TextDisabled("解決済み: %dx%d / %d frames / %.2f sec", columns, rows, frameCount, duration);
	}
	else
	{
		ImGui::TextDisabled("解決済み: 実行時にセルサイズFolder / 透明領域から自動解析");
		if (cue.flipbookFrameCount > 0)
		{
			ImGui::TextDisabled("フレーム上書き: %d / FPS %.2f", cue.flipbookFrameCount, cue.flipbookFps);
		}
	}
}

namespace HRGen_cmp_EffectEmitter
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_EffectEmitter);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 265;
	static constexpr ECS::Editor::ComponentCategory kCategory =
		ECS::Editor::ComponentCategory::Effect;

	static bool Has(ECS::World& world, ECS::Entity entity)
	{
		return world.Has<cmp_EffectEmitter>(entity);
	}

	static void Add(ECS::World& world, ECS::Entity entity)
	{
		if (!world.Has<ECS::TransformComponent>(entity))
		{
			world.Emplace<ECS::TransformComponent>(entity);
		}

		if (!world.Has<cmp_EffectEmitter>(entity))
		{
			world.Emplace<cmp_EffectEmitter>(entity);
		}
	}

	static void Remove(ECS::World& world, ECS::Entity entity)
	{
		if (auto* component = world.Get<cmp_EffectEmitter>(entity))
		{
			component->StopAllRuntime();
		}
		world.Remove<cmp_EffectEmitter>(entity);
	}

	static void Draw(ECS::World& world, ECS::Entity entity)
	{
		if (auto* component = world.Get<cmp_EffectEmitter>(entity))
		{
			component->ExposeToEditor();
		}
	}
}

namespace HRGen_cmp_EffectEmitterNodeGraph
{
	static std::string ResolveCueName(const Debug::NodeGraph::NodeGraphNode& node)
	{
		return node.soundCueName;
	}

	static cmp_EffectEmitter* FindEmitter(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.world || !context.entity.IsValid()) return nullptr;
		return context.world->Get<cmp_EffectEmitter>(context.entity);
	}

	static void ConfigurePlayCue(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Play Effect Cue";
		node.soundCueName.clear();
		node.cooldownSeconds = 0.0f;
	}

	static void ConfigureStopCue(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Stop Effect Cue";
		node.soundCueName.clear();
		node.cooldownSeconds = 0.0f;
	}

	static void ConfigureStopAllCues(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Stop All Effect Cues";
		node.soundCueName.clear();
		node.cooldownSeconds = 0.0f;
	}

	static bool DrawCueCombo(cmp_EffectEmitter& emitter, Debug::NodeGraph::NodeGraphNode& node)
	{
		const std::string preview = node.soundCueName.empty() ? std::string("未設定") : node.soundCueName;
		bool changed = false;

		if (emitter.cues.empty())
		{
			ImGui::TextDisabled("cmp_EffectEmitterにCueがありません。");
			return false;
		}

		if (ImGui::BeginCombo("Effect Cue選択", preview.c_str()))
		{
			for (auto& cue : emitter.cues)
			{
				if (cue.name.empty()) continue;
				const bool selected = (node.soundCueName == cue.name);
				std::string label = cue.name;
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

	static void DrawSelectedCueSummary(cmp_EffectEmitter& emitter, Debug::NodeGraph::NodeGraphNode& node)
	{
		if (node.soundCueName.empty())
		{
			ImGui::TextDisabled("Cueが未選択です。先にCueを選ぶか、Cue名を入力してください。");
			return;
		}

		ECS::cmp_EffectEmitter::Cue* cue = emitter.FindCue(node.soundCueName);
		if (!cue)
		{
			ImGui::TextWrapped("選択中のCueはcmp_EffectEmitterに存在しません。");
			if (ImGui::Button("このCueをcmp_EffectEmitterに作成"))
			{
				emitter.EnsureCue(node.soundCueName);
			}
			return;
		}

		ImGui::SeparatorText("選択Effect Cue");
		emitter.DrawEffectPathEditor(*cue);
		ImGui::Text("種類: %s", ECS::cmp_EffectEmitter::IsFlipbookEffectPath(cue->path) ? "PNG/TGA Sprite Sheet" : "Effekseer");
		ImGui::Text("モード: %s / %s", cue->loop ? "Loop until Stop" : "OneShot", cue->followEntity ? "Follow ECS" : "Spawn Only");
		ImGui::Text("倍率: %.2f  速度: %.2f  クールダウン: %.2f", cue->scale * emitter.scaleMultiplier, cue->speed, cue->cooldownSeconds);

		if (cue->path.empty())
		{
			ImGui::TextDisabled("エフェクトパス未設定のため、テスト再生は行いません。");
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

		ImGui::TextWrapped("同じECSオブジェクトのcmp_EffectEmitterにあるCueを選んで呼びます。Effekseer / PNG・TGA Sprite Sheetやスケール、追従設定はcmp_EffectEmitter側で管理します。");

		if (!context.world || !context.entity.IsValid())
		{
			ImGui::TextUnformatted("ECSオブジェクトが選択されていません。");
			ImGui::InputText("Cue名", &node.soundCueName);
			ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
			return;
		}

		cmp_EffectEmitter* emitter = FindEmitter(context);
		if (!emitter)
		{
			ImGui::TextWrapped("このECSオブジェクトにはcmp_EffectEmitterがありません。");
			ImGui::TextUnformatted("エフェクトノードはECS Object Tree側でcmp_EffectEmitterを追加してから、NodeGraphの「登録関数 > Effect」から作成してください。");
			return;
		}

		if (emitter->cues.empty())
		{
			ImGui::TextDisabled("cmp_EffectEmitterにCueがありません。");
			if (ImGui::Button("+ NewCueを作成"))
			{
				auto& cue = emitter->AddCue("NewCue");
				node.soundCueName = cue.name;
				node.title = (node.functionKey == "Effect.StopCue" ? "Stop " : "Play ") + node.soundCueName;
			}
		}

		const bool changedByCombo = DrawCueCombo(*emitter, node);
		ImGui::InputText("Cue名", &node.soundCueName);

		if (changedByCombo)
		{
			if (node.functionKey == "Effect.StopCue") node.title = "Stop " + node.soundCueName;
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
		ImGui::TextWrapped("同じECSオブジェクトのcmp_EffectEmitterが管理しているEffekseer / PNG・TGA Sprite Sheetをすべて停止します。エンジン全体のStopAllではありません。");
		if (context.world && context.entity.IsValid() && !FindEmitter(context))
		{
			ImGui::TextWrapped("このECSオブジェクトにはcmp_EffectEmitterがありません。");
			ImGui::TextUnformatted("ECS Object Tree側でcmp_EffectEmitterを追加してから使ってください。");
		}
		if (context.node)
		{
			ImGui::DragFloat("ノード側クールダウン", &context.node->cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
		}
	}

	static void ExecutePlayCue(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;

		cmp_EffectEmitter* emitter = FindEmitter(context);
		if (!emitter)
		{
			Debug::Logger::Instance().Info("NodeGraph", "Play Effect Cue failed: cmp_EffectEmitter is missing.");
			return;
		}

		const std::string cueName = ResolveCueName(*context.node);
		if (cueName.empty())
		{
			Debug::Logger::Instance().Info("NodeGraph", "Play Effect Cue failed: Cue is not selected.");
			return;
		}

		if (!emitter->FindCue(cueName))
		{
			Debug::Logger::Instance().Info("NodeGraph", "Play Effect Cue failed: Cue is missing: %s", cueName.c_str());
			return;
		}
		emitter->RequestPlay(cueName);
	}

	static void ExecuteStopCue(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;

		cmp_EffectEmitter* emitter = FindEmitter(context);
		if (!emitter)
		{
			Debug::Logger::Instance().Info("NodeGraph", "Stop Effect Cue failed: cmp_EffectEmitter is missing.");
			return;
		}

		const std::string cueName = ResolveCueName(*context.node);
		if (cueName.empty())
		{
			Debug::Logger::Instance().Info("NodeGraph", "Stop Effect Cue failed: Cue is not selected.");
			return;
		}
		emitter->RequestStop(cueName);
	}

	static void ExecuteStopAllCues(Debug::NodeGraph::FunctionContext& context)
	{
		cmp_EffectEmitter* emitter = FindEmitter(context);
		if (!emitter)
		{
			Debug::Logger::Instance().Info("NodeGraph", "Stop All Effect Cues failed: cmp_EffectEmitter is missing.");
			return;
		}

		emitter->RequestStopAll();
	}

	static void RegisterNodeGraphFunctions(uint64_t ownerId, HotReload::HostContext& host)
	{
		auto& registry = Debug::NodeGraph::NodeGraphFunctionRegistry::Instance();

		registry.RegisterRaw(
			"Effect.PlayCue",
			"Play Effect Cue",
			"Effect",
			"cmp_EffectEmitterのCue名を指定してEffekseer / PNG・TGA Sprite Sheet再生リクエストを出します。NodeGraphはエフェクト設定を持ちません。",
			10,
			ownerId,
			&ConfigurePlayCue,
			&DrawCueInspector,
			&ExecutePlayCue,
			nullptr,
			HRGen_cmp_EffectEmitter::kTypeKey);

		registry.RegisterRaw(
			"Effect.StopCue",
			"Stop Effect Cue",
			"Effect",
			"cmp_EffectEmitterの指定Cueを停止します。",
			20,
			ownerId,
			&ConfigureStopCue,
			&DrawCueInspector,
			&ExecuteStopCue,
			nullptr,
			HRGen_cmp_EffectEmitter::kTypeKey);

		registry.RegisterRaw(
			"Effect.StopAllCues",
			"Stop All Effect Cues",
			"Effect",
			"このECSオブジェクトのcmp_EffectEmitterが管理しているエフェクトをすべて停止します。",
			30,
			ownerId,
			&ConfigureStopAllCues,
			&DrawStopAllInspector,
			&ExecuteStopAllCues,
			nullptr,
			HRGen_cmp_EffectEmitter::kTypeKey);

		if (host.Log)
		{
			host.Log("Registered cmp_EffectEmitter NodeGraph cue nodes.");
		}
	}
}

void Register_cmp_EffectEmitter(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_EffectEmitter,
		HRGen_cmp_EffectEmitter::kCategory,
		HRGen_cmp_EffectEmitter::kOrder,
		&HRGen_cmp_EffectEmitter::Has,
		&HRGen_cmp_EffectEmitter::Add,
		&HRGen_cmp_EffectEmitter::Remove,
		&HRGen_cmp_EffectEmitter::Draw);

	HOTRELOAD_REGISTER_ECS_COMPONENT_FACTORY_AUTO(cmp_EffectEmitter, HRGen_cmp_EffectEmitter::kOrder, ownerId);

	HRGen_cmp_EffectEmitterNodeGraph::RegisterNodeGraphFunctions(ownerId, host);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_EffectEmitter::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_EffectEmitter::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
