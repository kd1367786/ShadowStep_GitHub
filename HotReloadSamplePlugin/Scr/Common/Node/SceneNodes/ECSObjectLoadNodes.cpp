#include "Pch.h"
#include "Scr/Common/Node/SceneNodes/ECSObjectLoadNodes.h"
#include "Scr/Common/Node/SceneNodes/SceneNodeShared.h"

namespace SceneNodes
{
	static std::string MakeLoadECSObjectTitle(const std::string& path)
	{
		const std::string fileName = FileNameFromUtf8Path(path);
		if (fileName.empty()) return "Load ECS Object Save";
		return "Load ECS Object: " + fileName;
	}


	static void ConfigureLoadECSObjectSave(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = MakeLoadECSObjectTitle(ResolveEcsObjectSavePath(node));
		node.cooldownSeconds = 0.0f;
		if (node.message.empty()) node.message = kDefaultEcsObjectLibraryFolder;
		node.sceneUseTransition = false;
	}

	static void DrawLoadECSObjectSaveInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;
		if (node.message.empty()) node.message = kDefaultEcsObjectLibraryFolder;

		ImGui::TextWrapped("ECS Object Tree の個別セーブJSONを、現在のSceneへ新しいECSオブジェクトとしてロードします。");
		ImGui::TextDisabled("保存先: message=Library Folder / sceneKey=JSON Path / sceneUseTransition=Use Caller Transform");

		ImGui::InputText("Library フォルダー###Library Folder", &node.message);
		ImGui::SameLine();
		if (ImGui::SmallButton("既定###Default"))
		{
			node.message = kDefaultEcsObjectLibraryFolder;
		}

		const std::string folder = ResolveEcsObjectLibraryFolder(node);
		std::vector<std::pair<std::string, std::string>> files;
		RefreshEcsObjectJsonFileList(folder, files);

		std::string currentPath = ResolveEcsObjectSavePath(node);
		std::string preview = currentPath.empty() ? std::string("未設定") : FileNameFromUtf8Path(currentPath);
		for (const auto& file : files)
		{
			if (currentPath == file.second)
			{
				// サブフォルダを分けた時に同名ファイルを判別できるよう、相対パスを表示する。
				preview = file.first;
				break;
			}
		}
		if (ImGui::BeginCombo("個別セーブ", preview.c_str()))
		{
			if (files.empty())
			{
				ImGui::MenuItem("このフォルダに .json がありません", nullptr, false, false);
			}
			for (const auto& file : files)
			{
				const bool selected = (currentPath == file.second);
				if (ImGui::Selectable(file.first.c_str(), selected))
				{
					node.sceneKey = file.second;
					node.title = MakeLoadECSObjectTitle(file.second);
				}
				if (selected) ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}

		ImGui::InputText("直接ファイルパス", &node.sceneKey);
		if (ImGui::IsItemDeactivatedAfterEdit())
		{
			node.title = MakeLoadECSObjectTitle(node.sceneKey);
		}

		ImGui::Checkbox("ロードRootをこのEntityの位置に置く", &node.sceneUseTransition);
		ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");

		currentPath = ResolveEcsObjectSavePath(node);
		if (currentPath.empty())
		{
			ImGui::TextWrapped("ロードする個別セーブが未設定です。");
		}
		else if (!EcsObjectSaveFileExists(currentPath))
		{
			ImGui::TextWrapped("ファイルが見つかりません: %s", currentPath.c_str());
		}
		else
		{
			ImGui::TextWrapped("解決結果: %s", currentPath.c_str());
		}
	}

	void MoveLoadedRootToCallerPosition(ECS::World& world, ECS::Entity caller, ECS::Entity loadedRoot)
	{
		if (!caller.IsValid() || !loadedRoot.IsValid()) return;
		if (!world.IsAlive(caller) || !world.IsAlive(loadedRoot)) return;

		const auto* callerTransform = world.Get<ECS::TransformComponent>(caller);
		if (!callerTransform) return;

		auto* rootTransform = world.Get<ECS::TransformComponent>(loadedRoot);
		if (!rootTransform)
		{
			rootTransform = world.Emplace<ECS::TransformComponent>(loadedRoot);
		}
		if (!rootTransform) return;

		const DirectX::XMFLOAT3 callerWorldPosition = callerTransform->transform.GetWorldPosition();

		// 保存済みの回転・Scale・shearを壊さず、平行移動成分だけを呼び出し元へ差し替える。
		// positionへ直接代入してTRSモードへ戻すと、非一様Scaleを含む個別保存で形が変わる。
		Math::Matrix movedRootMatrix = rootTransform->transform.GetLocalMatrixSM();
		movedRootMatrix._41 = callerWorldPosition.x;
		movedRootMatrix._42 = callerWorldPosition.y;
		movedRootMatrix._43 = callerWorldPosition.z;
		movedRootMatrix._44 = 1.0f;

		rootTransform->hasParent = false;
		rootTransform->parent = {};
		rootTransform->transform.SetParent(nullptr);
		rootTransform->transform.SetLocalMatrix(movedRootMatrix);
		rootTransform->transform.MarkDirty();
		rootTransform->dirty = true;
	}

	static void ExecuteLoadECSObjectSave(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node || !context.world)
		{
			return;
		}

		const std::string path = ResolveEcsObjectSavePath(*context.node);
		if (path.empty())
		{
			Debug::Logger::Instance().Info("NodeGraph", "Load ECS Object Save failed: path is empty.");
			return;
		}

		if (!EcsObjectSaveFileExists(path))
		{
			Debug::Logger::Instance().Info("NodeGraph", "Load ECS Object Save failed: file not found: %s", path.c_str());
			return;
		}

		PendingECSObjectLoad request;
		request.world = context.world;
		request.caller = context.entity;
		request.path = path;
		request.useCallerTransform = context.node->sceneUseTransition;
		PendingECSObjectLoadQueue().push_back(std::move(request));
	}

	void ECSObjectLoadNodes::Register(Debug::NodeGraph::NodeGraphFunctionRegistry& registry, uint64_t ownerId)
	{
		registry.RegisterRaw(
			"ECSObject.LoadSave",
			"Load ECS Object Save",
			"ECS Object",
			"ECS Object Treeの個別セーブJSONを現在のSceneへ新規ロードします。",
			10,
			ownerId,
			&ConfigureLoadECSObjectSave,
			&DrawLoadECSObjectSaveInspector,
			&ExecuteLoadECSObjectSave,
			nullptr,
			std::string_view{});
	}
}
