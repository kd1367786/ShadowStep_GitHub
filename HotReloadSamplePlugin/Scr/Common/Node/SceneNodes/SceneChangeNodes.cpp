#include "Pch.h"
#include "Scr/Common/Node/SceneNodes/SceneChangeNodes.h"
#include "Scr/Common/Node/SceneNodes/SceneNodeShared.h"

namespace SceneNodes
{
	std::string ResolveNodeSceneKey(const Debug::NodeGraph::NodeGraphNode& node)
	{
		const std::string key = TrimSpacesAndQuotes(node.sceneKey);
		if (!key.empty()) return NodeGraphExtensionHooks::NormalizeSceneKey(key);

		// 旧データ互換。以前にmessageへScene名を入れていた場合だけ拾う。
		// 新版では message は Scene JSON override path として使うため、.json はScene Key扱いしない。
		const std::string legacy = TrimSpacesAndQuotes(node.message);
		if (!legacy.empty() && !EndsWithIgnoreCase(legacy, ".json")) return NodeGraphExtensionHooks::NormalizeSceneKey(legacy);
		return std::string();
	}

	std::string ResolveSceneJsonOverridePath(const Debug::NodeGraph::NodeGraphNode& node)
	{
		const std::string path = TrimSpacesAndQuotes(node.message);
		if (path.empty()) return std::string();

		// 旧データで message に Scene Key が入っていた場合は、JSON override として扱わない。
		if (path == TrimSpacesAndQuotes(node.sceneKey)) return std::string();
		if (!EndsWithIgnoreCase(path, ".json")) return std::string();
		return path;
	}

	static std::string MakeSceneChangeTitle(const std::string& sceneKey, const std::string& jsonPath)
	{
		if (sceneKey.empty()) return "Change Scene";
		std::string title = "Change Scene: " + sceneKey;
		if (!jsonPath.empty())
		{
			title += " / ";
			title += FileNameFromUtf8Path(jsonPath);
		}
		return title;
	}

	void ConfigureSceneTransitionDefaults(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.cooldownSeconds = 0.0f;
		node.sceneUseTransition = true;
		node.sceneAsyncLoad = true;
		node.sceneShowLoadingBar = true;
		node.sceneTransitionType = 1;
		node.sceneFadeOutSeconds = 0.35f;
		node.sceneMinLoadingSeconds = 0.05f;
		node.sceneFadeInSeconds = 0.35f;
		if (node.sceneLoadingText.empty()) node.sceneLoadingText = "Loading...";
		node.sceneTransitionSceneDraw3D = true;
		node.sceneTransitionSceneDraw2D = true;
		node.sceneKeepLoadingSceneThroughFadeIn = true;
		node.sceneWaitForFadeOutSignal = false;
		node.sceneWaitForLoadingSignal = false;
		node.sceneWaitForFinishSignal = false;
		node.sceneTransitionIsolatedStage = false;
	}

	static bool IsSceneKeyRegistered(std::string_view key)
	{
		SceneId id{};
		return !key.empty() && SceneFactory::Instance().TryFindIdByKey(key, id);
	}

	static void ConfigureChangeScene(Debug::NodeGraph::NodeGraphNode& node)
	{
		ConfigureSceneTransitionDefaults(node);
		if (node.sceneKey.empty())
		{
			if (IsSceneKeyRegistered("scn_ReGame")) node.sceneKey = "scn_ReGame";
			else if (IsSceneKeyRegistered("scn_GameScene")) node.sceneKey = "scn_GameScene";
		}
		node.title = MakeSceneChangeTitle(ResolveNodeSceneKey(node), ResolveSceneJsonOverridePath(node));
	}


	static void DrawTransitionJsonSelector(
		const char* label,
		const char* folder,
		std::string& value)
	{
		std::vector<std::pair<std::string, std::string>> files;
		RefreshJsonFileList(folder ? folder : "", files);

		std::string preview = value.empty() ? std::string("なし") : FileNameFromUtf8Path(value);
		if (ImGui::BeginCombo(label, preview.c_str()))
		{
			if (ImGui::Selectable("なし", value.empty()))
			{
				value.clear();
			}
			if (value.empty()) ImGui::SetItemDefaultFocus();

			if (files.empty())
			{
				ImGui::MenuItem("このフォルダに .json がありません", nullptr, false, false);
			}
			for (const auto& file : files)
			{
				const bool selected = (value == file.second);
				if (ImGui::Selectable(file.first.c_str(), selected))
				{
					value = file.second;
				}
				if (selected) ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}

		ImGui::InputText((std::string(label) + " Path").c_str(), &value);
		if (ImGui::IsItemDeactivatedAfterEdit())
		{
			value = TrimSpacesAndQuotes(Win32PathUtils::NormalizeSlashes(value));
		}

		if (!value.empty() && !JsonFileExists(value))
		{
			ImGui::TextWrapped("指定JSONが見つかりません: %s", value.c_str());
		}
	}

	void RefreshSceneChangeTitle(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = MakeSceneChangeTitle(ResolveNodeSceneKey(node), ResolveSceneJsonOverridePath(node));
	}

	// SceneFactory に登録済みの切り替え先 Scene を選ぶ。
	void DrawSceneTargetCombo(Debug::NodeGraph::NodeGraphNode& node, SceneFactory& factory, const std::string& currentKey)
	{
		std::string preview = currentKey.empty() ? std::string("未設定") : currentKey;
		SceneId currentId{};
		if (!currentKey.empty() && factory.TryFindIdByKey(currentKey, currentId))
		{
			if (const SceneEntry* entry = factory.Find(currentId)) preview = entry->label.empty() ? entry->key : entry->label;
		}

		if (ImGui::BeginCombo("切り替え先Scene", preview.c_str()))
		{
			for (const auto& entry : factory.List())
			{
				const std::string key = entry.key.empty() ? entry.label : entry.key;
				if (key.empty()) continue;
				const std::string label = (entry.label.empty() ? key : entry.label) + "  [" + key + "]";
				const bool selected = (currentKey == key || currentKey == entry.label);
				if (ImGui::Selectable(label.c_str(), selected))
				{
					node.sceneKey = key;
					node.title = MakeSceneChangeTitle(key, ResolveSceneJsonOverridePath(node));
				}
				if (selected) ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}

		if (ImGui::TreeNode("直接Sceneキーを編集（上級者向け）"))
		{
			ImGui::InputText("シーンキー###Scene Key", &node.sceneKey);
			RefreshSceneChangeTitle(node);
			ImGui::TextWrapped("通常は候補から選んでください。SceneFactoryのkeyまたはlabelに一致すると切り替えます。");
			ImGui::TreePop();
		}
	}

	// 同じ SceneId のまま別の Scene JSON を読ませる上書き指定。
	void DrawSceneJsonOverride(Debug::NodeGraph::NodeGraphNode& node, SceneFactory& factory, const std::string& currentKey)
	{
		ImGui::SeparatorText("シーン JSON 読み込み上書き");
		ImGui::TextWrapped("空ならScene側の既定JSONを読みます。ここを指定すると、同じSceneIdのまま別のJSONを読み分けられます。");
		ImGui::TextDisabled("List Folder: %s（ほかにゲーム側で登録されたフォルダ）", kDefaultSceneJsonFolder);
		const std::string jsonPath = ResolveSceneJsonOverridePath(node);
		const std::string jsonPreview = jsonPath.empty() ? std::string("既定JSONを使う") : FileNameFromUtf8Path(jsonPath);
		if (ImGui::BeginCombo("シーン JSON###Scene JSON", jsonPreview.c_str()))
		{
			const bool useDefault = jsonPath.empty();
			if (ImGui::Selectable("既定JSONを使う", useDefault))
			{
				node.message.clear();
				node.title = MakeSceneChangeTitle(ResolveNodeSceneKey(node), std::string());
			}
			if (useDefault) ImGui::SetItemDefaultFocus();

			// フォルダの一覧は開いている間だけ取る (閉じている時に毎フレームディスクを走査しない)。
			const auto drawFileGroup = [&](const char* groupLabel, const char* folder)
			{
				std::vector<std::pair<std::string, std::string>> files;
				RefreshJsonFileList(folder, files);
				ImGui::SeparatorText(groupLabel);
				if (files.empty())
				{
					ImGui::MenuItem("このフォルダに .json がありません", nullptr, false, false);
					return;
				}
				for (const auto& file : files)
				{
					const bool selected = (jsonPath == file.second);
					if (ImGui::Selectable(file.first.c_str(), selected))
					{
						node.message = file.second;
						node.title = MakeSceneChangeTitle(ResolveNodeSceneKey(node), file.second);
					}
					if (selected) ImGui::SetItemDefaultFocus();
				}
			};
			drawFileGroup("Data/Scene", kDefaultSceneJsonFolder);
			NodeGraphExtensionHooks::ForEachSceneJsonFolder([&](const NodeGraphExtensionHooks::SceneJsonFolder& extra)
				{
					drawFileGroup(extra.label, extra.folder);
				});
			ImGui::EndCombo();
		}

		ImGui::InputText("シーンJSONパス###Scene JSON Path", &node.message);
		if (ImGui::IsItemDeactivatedAfterEdit())
		{
			node.message = MakeSceneJsonPathPortable(node.message);
			RefreshSceneChangeTitle(node);
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("参照..."))
		{
			std::string pick = ResolveSceneJsonOverridePath(node);
			if (OpenSceneJsonFileDialog(pick))
			{
				node.message = MakeSceneJsonPathPortable(pick);
				RefreshSceneChangeTitle(node);
			}
		}
		ImGui::SameLine();
		if (ImGui::SmallButton("既定 JSON###Default JSON"))
		{
			node.message.clear();
			node.title = MakeSceneChangeTitle(ResolveNodeSceneKey(node), std::string());
		}

		const std::string resolvedJsonPath = ResolveSceneJsonOverridePath(node);
		if (resolvedJsonPath.empty())
		{
			SceneId resolvedId{};
			if (!currentKey.empty() && factory.TryFindIdByKey(currentKey, resolvedId))
				ImGui::TextDisabled("既定: %s", SceneManager::Instance().GetDefaultSceneJsonPath(resolvedId).c_str());
		}
		else if (!JsonFileExists(resolvedJsonPath))
		{
			ImGui::TextWrapped("指定JSONがまだありません。存在しない場合は空Sceneとしてロードされます: %s", resolvedJsonPath.c_str());
		}
		else
		{
			ImGui::TextDisabled("上書き: %s", resolvedJsonPath.c_str());
		}
	}

	// 標準暗転・時間・演出 World・フェーズ待ち Signal。
	void DrawSceneTransitionSettings(Debug::NodeGraph::NodeGraphNode& node)
	{
		ImGui::SeparatorText("シーン遷移");
		const bool hasCustomTransitionWorld =
			!TrimSpacesAndQuotes(node.sceneFlowSceneJsonPath).empty() ||
			!TrimSpacesAndQuotes(node.sceneTransitionSceneJsonPath).empty() ||
			!TrimSpacesAndQuotes(node.sceneLoadingSceneJsonPath).empty();
		ImGui::TextWrapped("標準暗転と flw/tra/lod の演出Worldは別設定です。標準暗転をOFFにしても、指定したアイリス・スライドなどの演出Worldは再生されます。");
		ImGui::Checkbox("SceneManager標準暗転を重ねる", &node.sceneUseTransition);
		static const char* const kTransitionTypes[] = { "Cut（一瞬 / カスタム演出なし用）", "Fade Black（黒暗転）", "Fade White（白暗転）" };
		if (node.sceneTransitionType < 0 || node.sceneTransitionType > 2) node.sceneTransitionType = 1;
		ImGui::BeginDisabled(!node.sceneUseTransition);
		ImGui::Combo("標準暗転タイプ", &node.sceneTransitionType, kTransitionTypes, IM_ARRAYSIZE(kTransitionTypes));
		ImGui::EndDisabled();
		if (!node.sceneUseTransition)
		{
			ImGui::TextDisabled(hasCustomTransitionWorld
				? "標準暗転だけOFFです。下の演出Worldはこのまま描画されます。"
				: "標準暗転OFF、演出World未指定なので即時Cut遷移になります。");
		}

		ImGui::SeparatorText("タイミング / 読み込み");
		ImGui::Checkbox("非同期CPUロード", &node.sceneAsyncLoad);
		ImGui::Checkbox("ロードバー表示", &node.sceneShowLoadingBar);
		ImGui::DragFloat("FadeOut時間 / 演出前半", &node.sceneFadeOutSeconds, 0.01f, 0.0f, 5.0f, "%.2f 秒");
		ImGui::DragFloat("Loading最短時間", &node.sceneMinLoadingSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
		ImGui::DragFloat("FadeIn時間 / 演出後半", &node.sceneFadeInSeconds, 0.01f, 0.0f, 5.0f, "%.2f 秒");
		ImGui::InputText("読み込み中のテキスト###Loading Text", &node.sceneLoadingText);

		ImGui::SeparatorText("カスタム遷移ワールド");
		ImGui::TextWrapped("flw_*.json は全フェーズ共通、tra_*.json は主にSceneからLoadingへ入る側、lod_*.json はLoading中とSceneへ抜ける側の演出です。別Worldとして読み込むため通常SceneのPhysicsWorldは消しません。");
		DrawTransitionJsonSelector("Flow Scene JSON", kDefaultTransitionFlowFolder, node.sceneFlowSceneJsonPath);
		DrawTransitionJsonSelector("Transition Scene JSON", kDefaultTransitionSceneFolder, node.sceneTransitionSceneJsonPath);
		DrawTransitionJsonSelector("Loading Scene JSON", kDefaultLoadingSceneFolder, node.sceneLoadingSceneJsonPath);
		ImGui::Checkbox("TransitionWorld 3D 描画###TransitionWorld 3D Draw", &node.sceneTransitionSceneDraw3D);
		ImGui::SameLine();
		ImGui::Checkbox("2D 描画###2D Draw", &node.sceneTransitionSceneDraw2D);
		ImGui::Checkbox("LoadingWorldをFadeInまで描く", &node.sceneKeepLoadingSceneThroughFadeIn);

		ImGui::SeparatorText("遷移シグナルノード");
		ImGui::TextWrapped("必要ノードは Add Function > Scene Transition にまとめています。フェーズごとの専用ノードだけを使います。");
		ImGui::Checkbox("1. FadeOut完了後、FadeOut Advanceを待つ", &node.sceneWaitForFadeOutSignal);
		ImGui::Checkbox("2. Loading完了後、Loading Advanceを待つ", &node.sceneWaitForLoadingSignal);
		ImGui::Checkbox("3. FadeIn完了後、Transition Finishを待つ", &node.sceneWaitForFinishSignal);
		if ((node.sceneWaitForFadeOutSignal || node.sceneWaitForLoadingSignal || node.sceneWaitForFinishSignal) && !hasCustomTransitionWorld)
			ImGui::TextWrapped("注意: 待ちを使う場合は、flw / tra / lod のどこかに FadeOut Advance / 読み込み中 Advance / Transition Finish ノードを置いてください。置かないと遷移が待機したままになります。");
		ImGui::Checkbox("Isolated Stage（本編Sceneを背面に描かない）", &node.sceneTransitionIsolatedStage);
		ImGui::TextDisabled(node.sceneTransitionIsolatedStage
			? "遷移Worldだけを黒背景で描きます。アイリスのように本編を背面に見せる演出ではOFFにしてください。"
			: "本編Sceneを背面に描きます。アイリスアウト/インなど、現在画面の上に重ねる演出向けです。");
		ImGui::TextDisabled("Flow: Update -> TransitionRuntimeState -> flw/tra/lod World.Update -> DrawMain(必要時) -> TransitionWorld 描画 -> ExportToEditor(Iris等) -> 読み込み中 UI.");
		ImGui::TextDisabled("ロードスレッドではJSON読み込みだけを先読みし、Scene生成/GPUアップロード/ECS復元はメインスレッドで安全に行います。");
	}

	void DrawSceneSelector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		auto& factory = SceneFactory::Instance();

		ImGui::TextWrapped("SceneFactoryに登録済みのSceneIdへ切り替えます。実行はSceneManager::RequestChangeScene(SceneId)で予約されるため、描画中に即破棄しません。");
		const std::string currentKey = ResolveNodeSceneKey(node);
		DrawSceneTargetCombo(node, factory, currentKey);
		DrawSceneJsonOverride(node, factory, currentKey);
		ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
		DrawSceneTransitionSettings(node);

		if (currentKey.empty())
		{
			ImGui::TextWrapped("切り替え先Sceneが未設定です。");
			return;
		}
		SceneId id{};
		if (!factory.TryFindIdByKey(currentKey, id))
		{
			ImGui::TextWrapped("現在のSceneFactoryには '%s' が登録されていません。Scene名、生成済みSceneId、HotReloadの反映状態を確認してください。", currentKey.c_str());
			return;
		}
		if (const SceneEntry* entry = factory.Find(id))
		{
			ImGui::SeparatorText("解決結果");
			ImGui::Text("キー: %s", entry->key.c_str());
			ImGui::Text("表示名: %s", entry->label.c_str());
			ImGui::Text("カテゴリ: %s", entry->category.c_str());
		}
	}

	SceneTransitionDesc BuildSceneTransitionDescFromNode(const Debug::NodeGraph::NodeGraphNode& node)
	{
		SceneTransitionDesc desc;

		desc.flowSceneJsonPath = TrimSpacesAndQuotes(Win32PathUtils::NormalizeSlashes(node.sceneFlowSceneJsonPath));
		desc.transitionSceneJsonPath = TrimSpacesAndQuotes(Win32PathUtils::NormalizeSlashes(node.sceneTransitionSceneJsonPath));
		desc.loadingSceneJsonPath = TrimSpacesAndQuotes(Win32PathUtils::NormalizeSlashes(node.sceneLoadingSceneJsonPath));

		const bool hasCustomVisual =
			!desc.flowSceneJsonPath.empty() ||
			!desc.transitionSceneJsonPath.empty() ||
			!desc.loadingSceneJsonPath.empty();

		// sceneUseTransition は「SceneManager標準の暗転Overlayを重ねるか」だけを表す。
		// false でも flw/tra/lod のカスタム遷移演出は動かす。
		desc.drawStandardFadeOverlay = node.sceneUseTransition;

		if (!node.sceneUseTransition && !hasCustomVisual)
		{
			desc.type = SceneTransitionType::Cut;
			desc.asyncCpuLoad = true;
			desc.showLoadingBar = false;
		}
		else
		{
			switch (node.sceneTransitionType)
			{
			case 2: desc.type = SceneTransitionType::FadeWhite; break;
			case 0:
				// カスタム演出がある時はCutにすると一時Worldを生成できないため、
				// 標準Overlayは描かずにFadeBlackの時間軸だけ使う。
				desc.type = hasCustomVisual ? SceneTransitionType::FadeBlack : SceneTransitionType::Cut;
				break;
			case 1:
			default: desc.type = SceneTransitionType::FadeBlack; break;
			}
			desc.asyncCpuLoad = node.sceneAsyncLoad;
			desc.showLoadingBar = node.sceneShowLoadingBar;
		}
		desc.fadeOutSeconds = (std::max)(0.0f, node.sceneFadeOutSeconds);
		desc.minLoadingSeconds = (std::max)(0.0f, node.sceneMinLoadingSeconds);
		desc.fadeInSeconds = (std::max)(0.0f, node.sceneFadeInSeconds);
		desc.pauseSimulation = true;
		desc.loadingText = node.sceneLoadingText.empty() ? std::string("Loading...") : node.sceneLoadingText;
		desc.transitionSceneDraw3D = node.sceneTransitionSceneDraw3D;
		desc.transitionSceneDraw2D = node.sceneTransitionSceneDraw2D;

		// flw_IrisOutIn is an overlay/control Flow, not a 3D stage. Its 3D PreDraw must never
		// replace the destination camera. The visible iris itself is guaranteed by SceneManager
		// so it remains smooth even while this Flow World is only driving completion signals.
		if (EndsWithIgnoreCase(desc.flowSceneJsonPath, "flw_IrisOutIn.json"))
		{
			desc.transitionSceneDraw3D = false;
			desc.transitionSceneDraw2D = true;
			desc.showLoadingBar = false;
			desc.drawStandardFadeOverlay = false;
		}

		desc.keepLoadingSceneThroughFadeIn = node.sceneKeepLoadingSceneThroughFadeIn;
		desc.waitForFadeOutSignal = node.sceneWaitForFadeOutSignal;
		desc.waitForLoadingSignal = node.sceneWaitForLoadingSignal;
		desc.waitForFinishSignal = node.sceneWaitForFinishSignal;
		desc.isolateTransitionScene = node.sceneTransitionIsolatedStage;
		return desc;
	}

	static void ExecuteChangeScene(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node)
		{
			return;
		}

		const std::string key = ResolveNodeSceneKey(*context.node);
		if (key.empty())
		{
			Debug::Logger::Instance().Info("NodeGraph", "Change Scene failed: target scene is empty.");
			return;
		}

		SceneId id{};
		if (!SceneFactory::Instance().TryFindIdByKey(key, id))
		{
			Debug::Logger::Instance().Info("NodeGraph", "Change Scene failed: scene '%s' is not registered.", key.c_str());
			return;
		}

		const SceneTransitionDesc desc = BuildSceneTransitionDescFromNode(*context.node);
		const std::string sceneJsonPath = ResolveSceneJsonOverridePath(*context.node);
		MarkChangeSceneStartModeIfNeeded(id, sceneJsonPath);
		SceneManager::Instance().RequestChangeSceneWithJson(id, sceneJsonPath, desc);
	}

	static void ConfigureChangeSceneFirstStart(Debug::NodeGraph::NodeGraphNode& node)
	{
		ConfigureChangeScene(node);
		const std::string sceneKey = ResolveNodeSceneKey(node);
		const std::string jsonPath = ResolveSceneJsonOverridePath(node);
		node.title = sceneKey.empty() ? "Change Scene First Start" : "First Start: " + sceneKey + (jsonPath.empty() ? std::string() : " / " + FileNameFromUtf8Path(jsonPath));
	}

	static void DrawChangeSceneFirstStartInspector(Debug::NodeGraph::FunctionContext& context)
	{
		ImGui::TextWrapped("初回遷移用です。切り替え先SceneId + Scene JSONを『初回開始』として予約してからSceneを切り替えます。遷移先では SceneStage.FirstStart が自動発火します。");
		DrawSceneSelector(context);
	}

	static void ExecuteChangeSceneFirstStart(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;

		const std::string key = ResolveNodeSceneKey(*context.node);
		if (key.empty())
		{
			Debug::Logger::Instance().Info("NodeGraph", "Change Scene First Start failed: target scene is empty.");
			return;
		}

		SceneId id{};
		if (!SceneFactory::Instance().TryFindIdByKey(key, id))
		{
			Debug::Logger::Instance().Info("NodeGraph", "Change Scene First Start failed: scene '%s' is not registered.", key.c_str());
			return;
		}

		const std::string sceneJsonPath = ResolveSceneJsonOverridePath(*context.node);
		MarkNextSceneStartMode(id, sceneJsonPath, SceneStartKind::FirstStart);

		const SceneTransitionDesc desc = BuildSceneTransitionDescFromNode(*context.node);
		SceneManager::Instance().RequestChangeSceneWithJson(id, sceneJsonPath, desc);
	}

	static void ConfigureMarkCurrentSceneRetry(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Mark Current Scene Retry";
		node.cooldownSeconds = 0.0f;
	}

	static void DrawMarkCurrentSceneRetryInspector(Debug::NodeGraph::FunctionContext&)
	{
		SceneManager& manager = SceneManager::Instance();
		const SceneId currentId = manager.GetCurrentSceneId();
		const std::string currentJson = ResolveEffectiveSceneJsonPath(currentId, manager.GetCurrentSceneJsonPath());
		ImGui::TextWrapped("現在のSceneId + Scene JSONを、次回ロード時はリトライ開始として予約します。Reload Current Sceneの前に置いてください。");
		ImGui::TextDisabled("現在のJSON: %s", currentJson.empty() ? "<empty>" : currentJson.c_str());
	}

	static void ExecuteMarkCurrentSceneRetry(Debug::NodeGraph::FunctionContext&)
	{
		SceneManager& manager = SceneManager::Instance();
		const SceneId currentId = manager.GetCurrentSceneId();
		const std::string currentJson = ResolveEffectiveSceneJsonPath(currentId, manager.GetCurrentSceneJsonPath());
		MarkNextSceneStartMode(currentId, currentJson, SceneStartKind::RetryStart);
	}

	static void ConfigureEmitCurrentSceneStartKind(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Emit Scene Start Kind";
		node.cooldownSeconds = 0.0f;
	}

	static void DrawEmitCurrentSceneStartKindInspector(Debug::NodeGraph::FunctionContext&)
	{
		SceneManager& manager = SceneManager::Instance();
		const SceneId currentId = manager.GetCurrentSceneId();
		const std::string currentJson = ResolveEffectiveSceneJsonPath(currentId, manager.GetCurrentSceneJsonPath());
		ImGui::TextWrapped("手動で現在シーンの開始種別Signalを発火します。通常はSceneロード直後に自動発火するので、デバッグや特殊な再判定用です。");
		ImGui::TextDisabled("現在のJSON: %s", currentJson.empty() ? "<empty>" : currentJson.c_str());
		ImGui::TextWrapped("発火: SceneStage.Start + SceneStage.FirstStart または SceneStage.RetryStart");
	}

	static void ExecuteEmitCurrentSceneStartKind(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.world || !context.entity.IsValid()) return;
		EmitSceneStartSignalsToEntity(*context.world, context.entity, ConsumeCurrentSceneStartMode());
	}

	static void ConfigureReloadCurrentScene(Debug::NodeGraph::NodeGraphNode& node)
	{
		ConfigureSceneTransitionDefaults(node);
		node.title = "Reload Current Scene";
		node.sceneKey.clear();
		node.message.clear();
		if (node.sceneLoadingText.empty() || node.sceneLoadingText == "Loading...")
		{
			node.sceneLoadingText = "Restarting...";
		}
	}

	static void DrawReloadCurrentSceneInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;

		SceneManager& manager = SceneManager::Instance();
		const SceneId currentId = manager.GetCurrentSceneId();
		std::string currentJsonPath = manager.GetCurrentSceneJsonPath();
		if (currentJsonPath.empty())
		{
			currentJsonPath = manager.GetDefaultSceneJsonPath(currentId);
		}

		const SceneEntry* entry = SceneFactory::Instance().Find(currentId);
		const std::string currentKey = entry ? (!entry->key.empty() ? entry->key : entry->label) : std::string("<unknown>");

		ImGui::TextWrapped("現在ロード中のSceneIdとJSONをそのまま再ロードします。同じSceneIdで別のJSONを読み込んでいる場合も、そのJSONを保持してリスタートします。リロード時はSceneStage.RetryStartとして扱うため、SceneStage.FirstStartの初回演出は発火しません。");
		ImGui::TextWrapped("右OUTへ接続したノードは旧Sceneでは実行せず、再ロード後の新しいNodeGraphで続きから実行します。Reload -> Respawn -> Camera/UI のように通常のノード接続だけで再開処理を組めます。");
		ImGui::TextDisabled("OUT後に再読み込み: %s", node.nextId >= 0 ? "Connected / resume after reload" : "Not connected");
		ImGui::TextDisabled("現在のシーン: %s", currentKey.c_str());
		ImGui::TextDisabled("現在のJSON: %s", currentJsonPath.empty() ? "<empty>" : currentJsonPath.c_str());
		if (!currentJsonPath.empty() && !JsonFileExists(currentJsonPath))
		{
			ImGui::TextWrapped("注意: 現在のJSONパスが見つかりません。Scene側の既定JSONまたは空Sceneとして扱われる可能性があります: %s", currentJsonPath.c_str());
		}

		ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");

		ImGui::SeparatorText("シーン遷移");
		const bool hasCustomTransitionWorld =
			!TrimSpacesAndQuotes(node.sceneFlowSceneJsonPath).empty() ||
			!TrimSpacesAndQuotes(node.sceneTransitionSceneJsonPath).empty() ||
			!TrimSpacesAndQuotes(node.sceneLoadingSceneJsonPath).empty();

		ImGui::TextWrapped("標準暗転と flw/tra/lod の演出Worldは別設定です。標準暗転をOFFにしても、指定したアイリス・スライドなどの演出Worldは再生されます。");
		ImGui::Checkbox("SceneManager標準暗転を重ねる", &node.sceneUseTransition);
		const char* transitionTypes[] = { "Cut（一瞬 / カスタム演出なし用）", "Fade Black（黒暗転）", "Fade White（白暗転）" };
		if (node.sceneTransitionType < 0 || node.sceneTransitionType > 2) node.sceneTransitionType = 1;
		ImGui::BeginDisabled(!node.sceneUseTransition);
		ImGui::Combo("標準暗転タイプ", &node.sceneTransitionType, transitionTypes, IM_ARRAYSIZE(transitionTypes));
		ImGui::EndDisabled();
		if (!node.sceneUseTransition && hasCustomTransitionWorld)
		{
			ImGui::TextDisabled("標準暗転だけOFFです。下の演出Worldはこのまま描画されます。");
		}
		else if (!node.sceneUseTransition && !hasCustomTransitionWorld)
		{
			ImGui::TextDisabled("標準暗転OFF、演出World未指定なので即時Cut遷移になります。");
		}

		ImGui::SeparatorText("タイミング / 読み込み");
		ImGui::Checkbox("非同期CPUロード", &node.sceneAsyncLoad);
		ImGui::Checkbox("ロードバー表示", &node.sceneShowLoadingBar);
		ImGui::DragFloat("FadeOut時間 / 演出前半", &node.sceneFadeOutSeconds, 0.01f, 0.0f, 5.0f, "%.2f 秒");
		ImGui::DragFloat("Loading最短時間", &node.sceneMinLoadingSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
		ImGui::DragFloat("FadeIn時間 / 演出後半", &node.sceneFadeInSeconds, 0.01f, 0.0f, 5.0f, "%.2f 秒");
		ImGui::InputText("読み込み中のテキスト###Loading Text", &node.sceneLoadingText);

		ImGui::SeparatorText("カスタム遷移ワールド");
		ImGui::TextWrapped("リトライ演出を専用JSONで作る場合は、flw / tra / lod を指定してください。アイリスは本編Sceneを背景に使うため Isolated Stage をOFFにします。");
		DrawTransitionJsonSelector("Flow Scene JSON", kDefaultTransitionFlowFolder, node.sceneFlowSceneJsonPath);
		DrawTransitionJsonSelector("Transition Scene JSON", kDefaultTransitionSceneFolder, node.sceneTransitionSceneJsonPath);
		DrawTransitionJsonSelector("Loading Scene JSON", kDefaultLoadingSceneFolder, node.sceneLoadingSceneJsonPath);
		ImGui::Checkbox("TransitionWorld 3D 描画###TransitionWorld 3D Draw", &node.sceneTransitionSceneDraw3D);
		ImGui::SameLine();
		ImGui::Checkbox("2D 描画###2D Draw", &node.sceneTransitionSceneDraw2D);
		ImGui::Checkbox("LoadingWorldをFadeInまで描く", &node.sceneKeepLoadingSceneThroughFadeIn);

		ImGui::SeparatorText("遷移シグナルノード");
		ImGui::TextWrapped("必要ノードは Add Function > Scene Transition にまとめています。フェーズごとの専用ノードだけを使います。");
		ImGui::Checkbox("1. FadeOut完了後、FadeOut Advanceを待つ", &node.sceneWaitForFadeOutSignal);
		ImGui::Checkbox("2. Loading完了後、Loading Advanceを待つ", &node.sceneWaitForLoadingSignal);
		ImGui::Checkbox("3. FadeIn完了後、Transition Finishを待つ", &node.sceneWaitForFinishSignal);
		if ((node.sceneWaitForFadeOutSignal || node.sceneWaitForLoadingSignal || node.sceneWaitForFinishSignal) && !hasCustomTransitionWorld)
		{
			ImGui::TextWrapped("注意: 待ちを使う場合は、flw / tra / lod のどこかに FadeOut Advance / 読み込み中 Advance / Transition Finish ノードを置いてください。置かないと遷移が待機したままになります。");
		}
		ImGui::Checkbox("Isolated Stage（本編Sceneを背面に描かない）", &node.sceneTransitionIsolatedStage);
		if (node.sceneTransitionIsolatedStage)
		{
			ImGui::TextDisabled("遷移Worldだけを黒背景で描きます。アイリスのように本編を背面に見せる演出ではOFFにしてください。");
		}
		else
		{
			ImGui::TextDisabled("本編Sceneを背面に描きます。アイリスアウト/インなど、現在画面の上に重ねる演出向けです。");
		}
	}

	static void ExecuteReloadCurrentScene(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node)
		{
			return;
		}

		SceneManager& manager = SceneManager::Instance();
		const SceneId currentId = manager.GetCurrentSceneId();
		std::string currentJsonPath = manager.GetCurrentSceneJsonPath();
		if (currentJsonPath.empty())
		{
			currentJsonPath = manager.GetDefaultSceneJsonPath(currentId);
		}

		if (currentJsonPath.empty())
		{
			Debug::Logger::Instance().Info("NodeGraph", "Reload Current Scene failed: current scene JSON path is empty.");
			return;
		}

		// リロードは死亡/リトライで使われることが多い。
		// ここでRetryStartを予約しないと、同じStage JSONを再ロードしただけの時に
		// ConsumeCurrentSceneStartMode() が既定のFirstStartへ落ち、初回演出ノードが暴発する。
		MarkNextSceneStartMode(currentId, currentJsonPath, SceneStartKind::RetryStart);
		// Retry判定の主経路はSceneId単位の一回予約にする。
		// JSONパスキーは旧ノード/互換用のfallbackとして残す。
		ReserveNextSceneStartMode(currentId, SceneStartKind::RetryStart);

		// 通常のnextId接続をScene reloadの境界で切らない。
		// 旧World上では次ノードを流さず、Scene再生成後に新しいNodeGraphの同じnextIdから再開する。
		if (context.world && context.entity.IsValid() && context.node->nextId >= 0)
		{
			QueueNodeGraphCurrentSceneReloadContinuation(
				*context.world,
				context.entity,
				context.node->id,
				context.node->nextId);
		}

		const SceneTransitionDesc desc = BuildSceneTransitionDescFromNode(*context.node);
		if (Debug::CpuScopeProfiler::IsEnabled()) Debug::CpuScopeProfiler::Record("Event/Scene ReloadCurrentScene node", 1.0);
		manager.RequestChangeSceneWithJson(currentId, currentJsonPath, desc);

		// Request後に旧GraphのnextIdへ進むと、reload前のPlayerへRespawn等が実行されてしまう。
		// 継続はQueue側が新Sceneで再開するため、このフレームのChainは必ずここで止める。
		context.nextOverrideId = -1;
		context.continueExecution = false;
	}

	static void ConfigureReloadCurrentSceneAsRetry(Debug::NodeGraph::NodeGraphNode& node)
	{
		ConfigureReloadCurrentScene(node);
		node.title = "Reload Current Scene As Retry";
		if (node.sceneLoadingText.empty() || node.sceneLoadingText == "Loading...")
		{
			node.sceneLoadingText = "Restarting...";
		}
	}

	static void DrawReloadCurrentSceneAsRetryInspector(Debug::NodeGraph::FunctionContext& context)
	{
		ImGui::TextWrapped("現在ロード中のSceneId + Scene JSONをリトライ開始として予約し、そのまま同じJSONを再ロードします。遷移先では SceneStage.RetryStart が自動発火します。");
		DrawReloadCurrentSceneInspector(context);
	}

	static void ExecuteReloadCurrentSceneAsRetry(Debug::NodeGraph::FunctionContext& context)
	{
		SceneManager& manager = SceneManager::Instance();
		const SceneId currentId = manager.GetCurrentSceneId();
		const std::string currentJsonPath = ResolveEffectiveSceneJsonPath(currentId, manager.GetCurrentSceneJsonPath());
		if (!currentJsonPath.empty())
		{
			MarkNextSceneStartMode(currentId, currentJsonPath, SceneStartKind::RetryStart);
		}
		ExecuteReloadCurrentScene(context);
	}

	static void ConfigureTransitionFadeOutAdvance(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "FadeOut Advance";
		node.cooldownSeconds = 0.0f;
	}

	static void DrawTransitionFadeOutAdvanceInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		node.title = "FadeOut Advance";
		ImGui::TextWrapped("Change Scene側で『1. FadeOut完了後、FadeOut Advanceを待つ』をONにした時、FadeOut/アイリスアウト完了後にこのノードでLoadingフェーズへ進めます。");
		ImGui::TextWrapped("例: Iris Out 終了 -> FadeOut Advance -> Wait -> 読み込み中 Advance -> Iris In");
		ImGui::TextDisabled("FadeOut待機中: %s", SceneManager::Instance().IsTransitionWaitingForFadeOutSignal() ? "Yes" : "No");
	}

	static void ExecuteTransitionFadeOutAdvance(Debug::NodeGraph::FunctionContext& context)
	{
		(void)context;
		SceneManager::Instance().SignalTransitionFadeOutAdvance();
	}

	static void ConfigureTransitionLoadingAdvance(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Loading Advance";
		node.cooldownSeconds = 0.0f;
	}

	static void DrawTransitionLoadingAdvanceInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		node.title = "Loading Advance";
		ImGui::TextWrapped("Change Scene側で『2. Loading完了後、Loading Advanceを待つ』をONにした時、ロード完了後にこのノードで本編Scene生成・切替へ進めます。");
		ImGui::TextWrapped("アイリス構成なら、Loading Advance の後に Iris In を再生すると、新しいSceneを開く演出になります。");
		ImGui::TextDisabled("読み込み中待機中: %s", SceneManager::Instance().IsTransitionWaitingForLoadingSignal() ? "Yes" : "No");
	}

	static void ExecuteTransitionLoadingAdvance(Debug::NodeGraph::FunctionContext& context)
	{
		(void)context;
		SceneManager::Instance().SignalTransitionLoadingAdvance();
	}

	struct TransitionFadeInReadyNodeWait
	{
		ECS::World* ownerWorld = nullptr;
		ECS::Entity ownerEntity{};
		int nodeId = -1;
	};

	static std::vector<TransitionFadeInReadyNodeWait>& TransitionFadeInReadyNodeWaits()
	{
		static std::vector<TransitionFadeInReadyNodeWait> waits;
		return waits;
	}

	static bool IsTransitionFadeInGameplayReady()
	{
		auto& manager = SceneManager::Instance();
		if (!manager.IsTransitionFadeInVisualReady()) return false;
		return manager.GetCurrentScene() != nullptr;
	}

	static void ConfigureTransitionWaitForFadeInReady(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Wait For Gameplay Ready";
		node.cooldownSeconds = 0.0f;
	}

	static void DrawTransitionWaitForFadeInReadyInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		context.node->title = "Wait For Gameplay Ready";
		ImGui::TextWrapped("Loading Advance後、新Sceneの描画準備が整うまで待ってからIris Inを開始します。");
		ImGui::TextDisabled("Visual 準備完了: %s", SceneManager::Instance().IsTransitionFadeInVisualReady() ? "Yes" : "No");
		ImGui::TextDisabled("Gameplay 準備完了: %s", IsTransitionFadeInGameplayReady() ? "Yes" : "No");
	}

	static void ExecuteTransitionWaitForFadeInReady(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node || !context.world) return;
		if (IsTransitionFadeInGameplayReady()) return;

		auto& waits = TransitionFadeInReadyNodeWaits();
		auto it = std::find_if(waits.begin(), waits.end(), [&](const TransitionFadeInReadyNodeWait& wait)
		{
			return wait.ownerWorld == context.world && wait.ownerEntity == context.entity && wait.nodeId == context.node->id;
		});
		const TransitionFadeInReadyNodeWait wait{ context.world, context.entity, context.node->id };
		if (it != waits.end()) *it = wait;
		else waits.push_back(wait);

		context.node->runtimeWaitActive = true;
		context.node->runtimeWaitRemaining = 3600.0f; // gameplay-ready signal releases immediately; never Iris-In early on a slow cold start
		context.continueExecution = false;
	}

	void SceneChangeNodes::UpdateTransitionFadeInReadyNodeWaitRuntime(ECS::World& world)
	{
		auto& waits = TransitionFadeInReadyNodeWaits();
		const bool ready = IsTransitionFadeInGameplayReady();
		const bool transitionActive = SceneManager::Instance().IsTransitionVisualSceneActive();

		for (size_t i = 0; i < waits.size();)
		{
			const TransitionFadeInReadyNodeWait wait = waits[i];
			if (wait.ownerWorld != &world)
			{
				++i;
				continue;
			}
			if (!wait.ownerEntity.IsValid() || !world.IsAlive(wait.ownerEntity))
			{
				waits.erase(waits.begin() + static_cast<std::vector<TransitionFadeInReadyNodeWait>::difference_type>(i));
				continue;
			}

			auto* graphComponent = world.Get<cmp_NodeGraph>(wait.ownerEntity);
			auto* node = graphComponent ? graphComponent->graph.FindNode(wait.nodeId) : nullptr;
			if (!node || !node->runtimeWaitActive || node->functionKey != "SceneTransition.WaitForFadeInReady")
			{
				waits.erase(waits.begin() + static_cast<std::vector<TransitionFadeInReadyNodeWait>::difference_type>(i));
				continue;
			}

			if (ready || !transitionActive)
			{
				node->runtimeWaitRemaining = 0.0f;
				waits.erase(waits.begin() + static_cast<std::vector<TransitionFadeInReadyNodeWait>::difference_type>(i));
				continue;
			}
			++i;
		}
	}

	static void ConfigureTransitionFinish(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Transition Finish";
		node.cooldownSeconds = 0.0f;
	}

	static void DrawTransitionFinishInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		node.title = "Transition Finish";
		ImGui::TextWrapped("Change Sceneノードで『3. FadeIn完了後、Transition Finishを待つ』をONにしたとき、このノードが実行された瞬間に遷移演出Worldを破棄して通常状態へ戻します。");
		ImGui::TextWrapped("ロードから本編Sceneへ抜けるスライド演出などで、最後の画像が画面外へ出たタイミングに接続してください。");
		ImGui::TextDisabled("Finish待機中: %s", SceneManager::Instance().IsTransitionWaitingForFinishSignal() ? "Yes" : "No");
	}

	static void ExecuteTransitionFinish(Debug::NodeGraph::FunctionContext& context)
	{
		(void)context;
		SceneManager::Instance().SignalTransitionFinish();
	}

	void SceneChangeNodes::Register(Debug::NodeGraph::NodeGraphFunctionRegistry& registry, uint64_t ownerId)
	{
		registry.RegisterRaw(
			"Scene.ChangeScene",
			"Change Scene",
			"Scene",
			"SceneFactoryに登録されているSceneへ切り替えます。任意のScene JSONを指定すると、同じSceneIdで別のJSONを読み分けられます。",
			20,
			ownerId,
			&ConfigureChangeScene,
			&DrawSceneSelector,
			&ExecuteChangeScene,
			nullptr,
			std::string_view{});

		registry.RegisterRaw(
			"Scene.ReloadCurrentStage",
			"Reload Current Scene",
			"Scene",
			"現在のSceneId + Scene JSONを再ロードします。右OUTへ接続したFlowはScene再生成後の新NodeGraphで継続します。",
			25,
			ownerId,
			&ConfigureReloadCurrentScene,
			&DrawReloadCurrentSceneInspector,
			&ExecuteReloadCurrentScene,
			nullptr,
			std::string_view{});

		registry.RegisterRaw(
			"SceneStage.ChangeStageFirstStart",
			"Change Scene First Start",
			"Scene Start",
			"切り替え先のSceneId + Scene JSONを初回開始として予約してからシーン遷移します。遷移先でSceneStage.FirstStartが発火します。",
			26,
			ownerId,
			&ConfigureChangeSceneFirstStart,
			&DrawChangeSceneFirstStartInspector,
			&ExecuteChangeSceneFirstStart,
			nullptr,
			std::string_view{});

		registry.RegisterRaw(
			"SceneStage.MarkCurrentStageRetry",
			"Mark Current Scene Retry",
			"Scene Start",
			"現在のSceneId + Scene JSONを次回ロード時はリトライ開始として予約します。Reload Current Sceneの前に置きます。",
			27,
			ownerId,
			&ConfigureMarkCurrentSceneRetry,
			&DrawMarkCurrentSceneRetryInspector,
			&ExecuteMarkCurrentSceneRetry,
			nullptr,
			std::string_view{});

		registry.RegisterRaw(
			"SceneStage.ReloadCurrentStageAsRetry",
			"Reload Current Scene As Retry",
			"Scene Start",
			"現在のSceneId + Scene JSONをリトライ開始として再ロードし、右OUTのFlowをScene再生成後に継続します。",
			28,
			ownerId,
			&ConfigureReloadCurrentSceneAsRetry,
			&DrawReloadCurrentSceneAsRetryInspector,
			&ExecuteReloadCurrentSceneAsRetry,
			nullptr,
			std::string_view{});

		registry.RegisterRaw(
			"SceneStage.EmitStartKind",
			"Emit Scene Start Kind",
			"Scene Start",
			"現在シーンの開始種別Signalを手動発火します。通常はSceneロード直後に自動発火します。",
			29,
			ownerId,
			&ConfigureEmitCurrentSceneStartKind,
			&DrawEmitCurrentSceneStartKindInspector,
			&ExecuteEmitCurrentSceneStartKind,
			nullptr,
			std::string_view{});

		registry.RegisterRaw(
			"SceneTransition.FadeOutAdvance",
			"FadeOut Advance",
			"Scene Transition",
			"FadeOut/アイリスアウト完了後、Loadingフェーズへ進めます。",
			50,
			ownerId,
			&ConfigureTransitionFadeOutAdvance,
			&DrawTransitionFadeOutAdvanceInspector,
			&ExecuteTransitionFadeOutAdvance,
			nullptr,
			std::string_view{});

		registry.RegisterRaw(
			"SceneTransition.LoadingAdvance",
			"Loading Advance",
			"Scene Transition",
			"ロード完了待ち後、本編Scene生成・切替へ進めます。",
			51,
			ownerId,
			&ConfigureTransitionLoadingAdvance,
			&DrawTransitionLoadingAdvanceInspector,
			&ExecuteTransitionLoadingAdvance,
			nullptr,
			std::string_view{});

		registry.RegisterRaw(
			"SceneTransition.WaitForFadeInReady",
			"Wait For FadeIn Ready",
			"Scene Transition",
			"新Sceneの切替・GPU Upload・PreDraw準備が完了するまでOUTを待機します。Iris Inなどを安全に開始するための同期ノードです。",
			53,
			ownerId,
			&ConfigureTransitionWaitForFadeInReady,
			&DrawTransitionWaitForFadeInReadyInspector,
			&ExecuteTransitionWaitForFadeInReady,
			nullptr,
			std::string_view{});

		registry.RegisterRaw(
			"SceneTransition.Finish",
			"Transition Finish",
			"Scene Transition",
			"FadeIn完了後も残している遷移演出Worldを、任意タイミングで破棄して通常状態へ戻します。",
			52,
			ownerId,
			&ConfigureTransitionFinish,
			&DrawTransitionFinishInspector,
			&ExecuteTransitionFinish,
			nullptr,
			std::string_view{});
	}
}
