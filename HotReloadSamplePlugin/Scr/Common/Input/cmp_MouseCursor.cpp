#include "Pch.h"
#include "cmp_MouseCursor.h"

#include "Framework/Core/Logger.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"


// ---- エディタ表示・保存/読込 ----

void ECS::cmp_MouseCursor::SaveData(Json& json) const
{
	json["version"] = 1;
	json["enabled"] = enabled;
	json["visible"] = visible;
	json["locked"] = locked;
	json["hideCursorWhileLocked"] = hideCursorWhileLocked;
	json["lockOnlyInPlay"] = lockOnlyInPlay;
	json["cues"] = Json::array();

	for (const auto& cue : cues)
	{
		Json cueJson;
		cueJson["name"] = cue.name;
		cueJson["enabled"] = cue.enabled;
		cueJson["command"] = CommandSaveName(cue.command);
		json["cues"].push_back(std::move(cueJson));
	}
}

void ECS::cmp_MouseCursor::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	visible = json.value("visible", visible);
	locked = json.value("locked", locked);
	hideCursorWhileLocked = json.value("hideCursorWhileLocked", hideCursorWhileLocked);
	lockOnlyInPlay = json.value("lockOnlyInPlay", lockOnlyInPlay);

	cues.clear();
	if (json.contains("cues") && json["cues"].is_array())
	{
		for (const auto& cueJson : json["cues"])
		{
			if (!cueJson.is_object()) continue;

			Cue cue;
			cue.name = cueJson.value("name", cue.name);
			cue.enabled = cueJson.value("enabled", cue.enabled);

			if (cueJson.contains("command"))
			{
				if (cueJson["command"].is_string()) cue.command = CommandFromString(cueJson["command"].get<std::string>());
				else if (cueJson["command"].is_number_integer()) cue.command = CommandFromInt(cueJson["command"].get<int>());
			}

			cues.push_back(std::move(cue));
		}
	}

	ClearRuntime();
}

void ECS::cmp_MouseCursor::ExposeToEditor()
{
	ImGui::Checkbox("有効", &enabled);

	ImGui::SeparatorText("現在の状態");
	ImGui::Text("要求値 : %s / %s", VisibleLabel(visible), LockedLabel(locked));
	ImGui::Text("適用済み : %s / %s", VisibleLabel(runtimeAppliedVisible), LockedLabel(runtimeAppliedLocked));
	ImGui::Text("OS状態: %s / クリップ: %s", VisibleLabel(runtimeOsVisible), BoolLabel(runtimeOsClipActive));
	ImGui::Text("Play: %s / ロック許可: %s / Manager: %s", BoolLabel(runtimePlayMode), BoolLabel(runtimeLockAllowed), BoolLabel(runtimeManagerActive));
	if (hasLastRequestedCommand)
	{
		ImGui::Text("最後    : %s", CommandLabel(lastRequestedCommand));
	}
	if (runtimePendingRequests > 0)
	{
		ImGui::Text("変更予定 : %d request(s) in this frame", runtimePendingRequests);
	}
	ImGui::TextWrapped("状態: %s", runtimeStatus.c_str());

	ImGui::SeparatorText("マウスカーソル設定");
	ImGui::TextWrapped("表示・非表示・固定・解除をここで一元管理します。TPS/FPSカメラはこのECSを直接参照せず、入力デルタだけを使います。");
	ImGui::Checkbox("表示###Visible", &visible);
	ImGui::Checkbox("固定中###Locked", &locked);
	ImGui::Checkbox("Cursor While Lockedを非表示###Hide Cursor While Locked", &hideCursorWhileLocked);
	ImGui::Checkbox("Play中のみ固定###Lock Only In Play", &lockOnlyInPlay);
	ImGui::TextDisabled("Locked: ウィンドウ内に閉じ込め、毎フレーム中央へ戻します。TPS/FPSの無限回転用です。");

	if (ImGui::Button("表示###Show")) RequestCommand(Command::Show);
	ImGui::SameLine();
	if (ImGui::Button("非表示###Hide")) RequestCommand(Command::Hide);
	ImGui::SameLine();
	if (ImGui::Button("固定###Lock")) RequestCommand(Command::Lock);
	ImGui::SameLine();
	if (ImGui::Button("固定解除###Unlock")) RequestCommand(Command::Unlock);

	if (ImGui::Button("+ Lockを非表示###Hide + Lock")) RequestCommand(Command::HideAndLock);
	ImGui::SameLine();
	if (ImGui::Button("+ Unlockを表示###Show + Unlock")) RequestCommand(Command::ShowAndUnlock);

	ImGui::SeparatorText("マウスカーソルCue");
	ImGui::TextWrapped("NodeGraphからはCue名だけを呼びます。Cueの中身はこのECSで管理します。");

	if (ImGui::Button("+ Cue追加"))
	{
		AddCue("NewCue", Command::Show);
	}
	ImGui::SameLine();
	if (ImGui::Button("標準Cueを作成"))
	{
		EnsureDefaultCues();
	}
	ImGui::SameLine();
	if (ImGui::Button("全Cue削除"))
	{
		cues.clear();
	}

	if (cues.empty())
	{
		ImGui::TextDisabled("Cueはまだありません。ノードを作ると必要なCueだけ作られます。手動で作る場合は「+ Cue追加」を使ってください。");
		return;
	}

	int deleteIndex = -1;
	for (size_t i = 0; i < cues.size(); ++i)
	{
		Cue& cue = cues[i];
		ImGui::PushID(static_cast<int>(i));

		std::string header = cue.name.empty() ? "Cue" : cue.name;
		header += "  [";
		header += CommandLabel(cue.command);
		header += "]";
		if (!cue.enabled) header += "  [無効]";

		const bool open = ImGui::TreeNodeEx("キュー###cue", ImGuiTreeNodeFlags_DefaultOpen, "%s", header.c_str());
		ImGui::SameLine();
		if (ImGui::SmallButton("実行")) RequestCue(cue.name);
		ImGui::SameLine();
		if (ImGui::SmallButton("削除")) deleteIndex = static_cast<int>(i);

		if (open)
		{
			ImGui::Checkbox("Cue有効", &cue.enabled);
			ImGui::InputText("Cue名", &cue.name);

			int commandIndex = static_cast<int>(cue.command);
			const char* labels[] = { "表示", "非表示", "ロック", "ロック解除", "非表示＋ロック", "表示＋ロック解除" };
			if (ImGui::Combo("コマンド###Command", &commandIndex, labels, IM_ARRAYSIZE(labels)))
			{
				cue.command = CommandFromInt(commandIndex);
			}
			ImGui::TextWrapped("%s", CommandDescription(cue.command));
			ImGui::TreePop();
		}

		ImGui::PopID();
		if (deleteIndex >= 0) break;
	}

	if (deleteIndex >= 0 && deleteIndex < static_cast<int>(cues.size()))
	{
		cues.erase(cues.begin() + static_cast<std::ptrdiff_t>(deleteIndex));
	}
}

namespace HRGen_cmp_MouseCursor
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_MouseCursor);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 180;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Other;

	static bool Has(ECS::World& world, ECS::Entity entity)
	{
		return world.Has<cmp_MouseCursor>(entity);
	}

	static void Add(ECS::World& world, ECS::Entity entity)
	{
		if (!world.Has<cmp_MouseCursor>(entity))
		{
			// 追加しただけではCueを自動生成しない。
			// NodeGraphからMouse.Cursor.*ノードを作った時に、そのノードに必要なCueだけ作る。
			world.Emplace<cmp_MouseCursor>(entity);
		}
	}

	static void Remove(ECS::World& world, ECS::Entity entity)
	{
		world.Remove<cmp_MouseCursor>(entity);
	}

	static void Draw(ECS::World& world, ECS::Entity entity)
	{
		if (auto* component = world.Get<cmp_MouseCursor>(entity))
		{
			component->ExposeToEditor();
		}
	}
}

namespace HRGen_cmp_MouseCursorNodeGraph
{
	static cmp_MouseCursor* FindCursor(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.world || !context.entity.IsValid()) return nullptr;
		return context.world->Get<cmp_MouseCursor>(context.entity);
	}

	static void ConfigureCue(Debug::NodeGraph::NodeGraphNode& node, const char* title, const char* cueName)
	{
		node.title = title ? title : "Mouse Cursor Cue";
		node.soundCueName = cueName ? cueName : "";
		node.cooldownSeconds = 0.0f;
	}

	static void ConfigurePlayCue(Debug::NodeGraph::NodeGraphNode& node) { ConfigureCue(node, "Mouse Cursor Play Cue", ""); }
	static void ConfigureShow(Debug::NodeGraph::NodeGraphNode& node) { ConfigureCue(node, "Mouse Show Cursor", "Show"); }
	static void ConfigureHide(Debug::NodeGraph::NodeGraphNode& node) { ConfigureCue(node, "Mouse Hide Cursor", "Hide"); }
	static void ConfigureLock(Debug::NodeGraph::NodeGraphNode& node) { ConfigureCue(node, "Mouse Lock Cursor", "Lock"); }
	static void ConfigureUnlock(Debug::NodeGraph::NodeGraphNode& node) { ConfigureCue(node, "Mouse Unlock Cursor", "Unlock"); }
	static void ConfigureHideAndLock(Debug::NodeGraph::NodeGraphNode& node) { ConfigureCue(node, "Mouse Hide + Lock", "HideAndLock"); }
	static void ConfigureShowAndUnlock(Debug::NodeGraph::NodeGraphNode& node) { ConfigureCue(node, "Mouse Show + Unlock", "ShowAndUnlock"); }

	static void EnsureCueForNode(cmp_MouseCursor& cursor, Debug::NodeGraph::NodeGraphNode& node)
	{
		if (node.soundCueName == "Show") cursor.EnsureCue("Show", ECS::cmp_MouseCursor::Command::Show);
		else if (node.soundCueName == "Hide") cursor.EnsureCue("Hide", ECS::cmp_MouseCursor::Command::Hide);
		else if (node.soundCueName == "Lock") cursor.EnsureCue("Lock", ECS::cmp_MouseCursor::Command::Lock);
		else if (node.soundCueName == "Unlock") cursor.EnsureCue("Unlock", ECS::cmp_MouseCursor::Command::Unlock);
		else if (node.soundCueName == "HideAndLock") cursor.EnsureCue("HideAndLock", ECS::cmp_MouseCursor::Command::HideAndLock);
		else if (node.soundCueName == "ShowAndUnlock") cursor.EnsureCue("ShowAndUnlock", ECS::cmp_MouseCursor::Command::ShowAndUnlock);
	}

	static bool DrawCueCombo(cmp_MouseCursor& cursor, Debug::NodeGraph::NodeGraphNode& node)
	{
		const std::string preview = node.soundCueName.empty() ? std::string("未設定") : node.soundCueName;
		bool changed = false;

		if (cursor.cues.empty())
		{
			ImGui::TextDisabled("cmp_MouseCursorにCueがありません。");
			return false;
		}

		if (ImGui::BeginCombo("Cue選択", preview.c_str()))
		{
			for (auto& cue : cursor.cues)
			{
				if (cue.name.empty()) continue;
				const bool selected = (node.soundCueName == cue.name);
				std::string label = cue.name;
				label += "  [";
				label += ECS::cmp_MouseCursor::CommandLabel(cue.command);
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

	static void DrawCueInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;

		ImGui::TextWrapped("同じECSオブジェクトのcmp_MouseCursorにあるCueを呼びます。表示・非表示・固定・解除の中身はcmp_MouseCursor側で管理します。");

		if (!context.world || !context.entity.IsValid())
		{
			ImGui::TextUnformatted("ECSオブジェクトが選択されていません。");
			ImGui::InputText("Cue名", &node.soundCueName);
			ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
			return;
		}

		cmp_MouseCursor* cursor = FindCursor(context);
		if (!cursor)
		{
			ImGui::TextWrapped("このECSオブジェクトにはcmp_MouseCursorがありません。");
			ImGui::TextUnformatted("ECS Object Tree側でcmp_MouseCursorを追加してから、NodeGraphの「登録関数 > Mouse」から作成してください。");
			return;
		}

		if (cursor->cues.empty())
		{
			ImGui::TextDisabled("cmp_MouseCursorにCueがありません。このノードに必要なCueだけを自動作成します。");
		}

		EnsureCueForNode(*cursor, node);
		const bool changedByCombo = DrawCueCombo(*cursor, node);
		ImGui::InputText("Cue名", &node.soundCueName);

		if (changedByCombo && !node.soundCueName.empty())
		{
			node.title = "Mouse " + node.soundCueName;
		}

		ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");

		if (!node.soundCueName.empty() && !cursor->FindCue(node.soundCueName))
		{
			if (ImGui::Button("入力したCue名で新規作成"))
			{
				cursor->EnsureCue(node.soundCueName, ECS::cmp_MouseCursor::Command::Show);
			}
		}

		if (!node.soundCueName.empty())
		{
			if (auto* cue = cursor->FindCue(node.soundCueName))
			{
				ImGui::SeparatorText("選択Cue");
				ImGui::Text("コマンド: %s", ECS::cmp_MouseCursor::CommandLabel(cue->command));
				ImGui::TextWrapped("%s", ECS::cmp_MouseCursor::CommandDescription(cue->command));
				if (ImGui::SmallButton("このCueをテスト実行"))
				{
					cursor->RequestCue(node.soundCueName);
				}
			}
		}
	}

	static void ExecutePlayCue(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;

		cmp_MouseCursor* cursor = FindCursor(context);
		if (!cursor)
		{
			Debug::Logger::Instance().Info("NodeGraph", "Mouse cursor cue failed: cmp_MouseCursor is missing.");
			return;
		}

		EnsureCueForNode(*cursor, *context.node);
		if (context.node->soundCueName.empty())
		{
			Debug::Logger::Instance().Info("NodeGraph", "Mouse cursor cue failed: Cue is not selected.");
			return;
		}

		if (!cursor->RequestCue(context.node->soundCueName))
		{
			Debug::Logger::Instance().Info("NodeGraph", "Mouse cursor cue failed: Cue is missing or disabled: %s", context.node->soundCueName.c_str());
		}
	}

	static void RegisterNodeGraphFunctions(uint64_t ownerId, HotReload::HostContext& host)
	{
		auto& registry = Debug::NodeGraph::NodeGraphFunctionRegistry::Instance();
		constexpr const char* requiredComponent = HRGen_cmp_MouseCursor::kTypeKey;

		registry.RegisterRaw("Mouse.Cursor.PlayCue", "Play Cursor Cue", "Mouse", "cmp_MouseCursorのCue名を指定して実行します。", 0, ownerId, &ConfigurePlayCue, &DrawCueInspector, &ExecutePlayCue, nullptr, requiredComponent);
		registry.RegisterRaw("Mouse.Cursor.Show", "Show Cursor", "Mouse", "cmp_MouseCursorのShow Cueを実行します。", 10, ownerId, &ConfigureShow, &DrawCueInspector, &ExecutePlayCue, nullptr, requiredComponent);
		registry.RegisterRaw("Mouse.Cursor.Hide", "Hide Cursor", "Mouse", "cmp_MouseCursorのHide Cueを実行します。", 20, ownerId, &ConfigureHide, &DrawCueInspector, &ExecutePlayCue, nullptr, requiredComponent);
		registry.RegisterRaw("Mouse.Cursor.Lock", "Lock Cursor", "Mouse", "cmp_MouseCursorのLock Cueを実行します。", 30, ownerId, &ConfigureLock, &DrawCueInspector, &ExecutePlayCue, nullptr, requiredComponent);
		registry.RegisterRaw("Mouse.Cursor.Unlock", "Unlock Cursor", "Mouse", "cmp_MouseCursorのUnlock Cueを実行します。", 40, ownerId, &ConfigureUnlock, &DrawCueInspector, &ExecutePlayCue, nullptr, requiredComponent);
		registry.RegisterRaw("Mouse.Cursor.HideAndLock", "Hide + Lock Cursor", "Mouse", "TPS/FPS向けに、カーソルを非表示にして固定します。", 50, ownerId, &ConfigureHideAndLock, &DrawCueInspector, &ExecutePlayCue, nullptr, requiredComponent);
		registry.RegisterRaw("Mouse.Cursor.ShowAndUnlock", "Show + Unlock Cursor", "Mouse", "UI操作向けに、固定を解除してカーソルを表示します。", 60, ownerId, &ConfigureShowAndUnlock, &DrawCueInspector, &ExecutePlayCue, nullptr, requiredComponent);

		if (host.Log)
		{
			host.Log("Registered cmp_MouseCursor NodeGraph cue nodes.");
		}
	}
}

void Register_cmp_MouseCursor(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_MouseCursor,
		HRGen_cmp_MouseCursor::kCategory,
		HRGen_cmp_MouseCursor::kOrder,
		&HRGen_cmp_MouseCursor::Has,
		&HRGen_cmp_MouseCursor::Add,
		&HRGen_cmp_MouseCursor::Remove,
		&HRGen_cmp_MouseCursor::Draw);

	HOTRELOAD_REGISTER_ECS_COMPONENT_FACTORY_AUTO(cmp_MouseCursor, HRGen_cmp_MouseCursor::kOrder, ownerId);

	HRGen_cmp_MouseCursorNodeGraph::RegisterNodeGraphFunctions(ownerId, host);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_MouseCursor::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_MouseCursor::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
