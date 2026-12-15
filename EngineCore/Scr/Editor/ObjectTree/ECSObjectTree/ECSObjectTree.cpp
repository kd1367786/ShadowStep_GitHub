#include "Editor/ObjectTree/ECSObjectTree/ECSObjectTree.h"

#include <exception>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

#include "Framework/ECS/ECSObject.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Editor/ImGuiManager.h"
#include "Editor/Selection/EditorSelection.h"
#include "Editor/UndoRedo/EditorUndoRedo.h"
#include "Framework/Core/Utf8StringUtil.h"
#include "Framework/Platform/Win32PathUtils.h"

namespace
{
	using ECS::Entity;

	struct EcsDragPayload_Tree
	{
		Entity entity{};
		BaseScene* scene = nullptr;
		uint64_t sceneSerial = 0;
	};

	static bool IsCurrentDragPayload_Tree(const EcsDragPayload_Tree& payload, BaseScene* scene)
	{
		return payload.entity.IsValid() && payload.scene == scene &&
			payload.sceneSerial == SceneManager::Instance().GetSceneChangeSerial();
	}

	static uint64_t MakeImGuiId(Entity e)
	{
		return (static_cast<uint64_t>(e.generation) << 32) | static_cast<uint64_t>(e.index);
	}

	static bool EndsWithIgnoreCase_Tree(const std::string& value, const std::string& suffix)
	{
		if (value.size() < suffix.size()) return false;
		const size_t off = value.size() - suffix.size();
		for (size_t i = 0; i < suffix.size(); ++i)
		{
			unsigned char a = static_cast<unsigned char>(value[off + i]);
			unsigned char b = static_cast<unsigned char>(suffix[i]);
			if (std::tolower(a) != std::tolower(b)) return false;
		}
		return true;
	}

	static void CopyToCharBuffer_Tree(char* dst, size_t dstSize, const std::string& src)
	{
		Utf8StringUtil::CopyUtf8ToBuffer(dst, dstSize, src);
	}

	static std::string TrimSpacesAndQuotes_Tree(std::string value)
	{
		while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front()))) value.erase(value.begin());
		while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back()))) value.pop_back();
		if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
		{
			value = value.substr(1, value.size() - 2);
		}
		return value;
	}

#if defined(_WIN32)
	static std::wstring MultiByteToWide_Tree(const std::string& text, UINT codePage, DWORD flags)
	{
		if (text.empty()) return std::wstring();
		const int srcLen = static_cast<int>(text.size());
		int count = MultiByteToWideChar(codePage, flags, text.data(), srcLen, nullptr, 0);
		if (count <= 0) return std::wstring();

		std::wstring out(static_cast<size_t>(count), L'\0');
		const int written = MultiByteToWideChar(codePage, flags, text.data(), srcLen, out.data(), count);
		if (written <= 0) return std::wstring();
		if (written < count) out.resize(static_cast<size_t>(written));
		return out;
	}

	static std::wstring ToWidePathString_Tree(const std::string& text)
	{
		std::wstring wide = MultiByteToWide_Tree(text, CP_UTF8, MB_ERR_INVALID_CHARS);
		if (!wide.empty() || text.empty()) return wide;

		wide = MultiByteToWide_Tree(text, CP_ACP, 0);
		if (!wide.empty()) return wide;

		wide.reserve(text.size());
		for (unsigned char c : text)
		{
			wide.push_back((c >= 32 && c < 127) ? static_cast<wchar_t>(c) : L'_');
		}
		return wide;
	}

	static std::string WideToUtf8_Tree(const std::wstring& text)
	{
		if (text.empty()) return std::string();
		const int srcLen = static_cast<int>(text.size());
		int count = WideCharToMultiByte(CP_UTF8, 0, text.data(), srcLen, nullptr, 0, nullptr, nullptr);
		if (count <= 0) return std::string();

		std::string out(static_cast<size_t>(count), '\0');
		const int written = WideCharToMultiByte(CP_UTF8, 0, text.data(), srcLen, out.data(), count, nullptr, nullptr);
		if (written <= 0) return std::string();
		if (written < count) out.resize(static_cast<size_t>(written));
		return out;
	}
#endif

	static std::filesystem::path MakeFilesystemPath_Tree(const std::string& text)
	{
		return Win32PathUtils::Utf8ToFsPath(Utf8StringUtil::NormalizeUtf8(text));
	}

	static std::string PathToUtf8String_Tree(const std::filesystem::path& path)
	{
		return Win32PathUtils::NormalizeSlashes(Win32PathUtils::FsPathToUtf8Generic(path));
	}

	static std::string SanitizeEcsObjectFileStem_Tree(std::string name)
	{
		name = Utf8StringUtil::NormalizeUtf8(TrimSpacesAndQuotes_Tree(std::move(name)));

		// 拡張子は常に .ecsobj.json に統一する。foo.json のような別形式名が
		// ライブラリへ混ざるとScene/設定JSONと区別できなくなる。
		if (EndsWithIgnoreCase_Tree(name, ".ecsobj.json"))
			name.resize(name.size() - std::string(".ecsobj.json").size());
		else if (EndsWithIgnoreCase_Tree(name, ".json"))
			name.resize(name.size() - std::string(".json").size());
		else if (EndsWithIgnoreCase_Tree(name, ".ecsobj"))
			name.resize(name.size() - std::string(".ecsobj").size());

		for (char& c : name)
		{
			const unsigned char uc = static_cast<unsigned char>(c);
			if (uc < 32) { c = '_'; continue; }
			switch (c)
			{
			case '<': case '>': case ':': case '"':
			case '/': case '\\': case '|': case '?': case '*':
				c = '_'; break;
			default:
				break;
			}
		}
		while (!name.empty() && (name.back() == ' ' || name.back() == '.')) name.pop_back();
		if (name.empty()) name = "ECSObject";
		return name;
	}

	static std::string SanitizeEcsObjectSubfolder_Tree(std::string folder)
	{
		folder = Utf8StringUtil::NormalizeUtf8(TrimSpacesAndQuotes_Tree(std::move(folder)));
		for (char& c : folder)
		{
			if (c == '\\') c = '/';
		}

		std::filesystem::path safe;
		try
		{
			const std::filesystem::path raw = MakeFilesystemPath_Tree(folder);
			for (const auto& part : raw)
			{
				std::string piece = PathToUtf8String_Tree(part);
				if (piece.empty() || piece == "." || piece == "..") continue;
				for (char& c : piece)
				{
					switch (c)
					{
					case '<': case '>': case ':': case '"': case '|': case '?': case '*': c = '_'; break;
					default: break;
					}
				}
				while (!piece.empty() && (piece.back() == ' ' || piece.back() == '.')) piece.pop_back();
				if (!piece.empty()) safe /= MakeFilesystemPath_Tree(piece);
			}
		}
		catch (...)
		{
			return std::string();
		}
		return PathToUtf8String_Tree(safe);
	}

	static std::string BuildEcsObjectLibraryPath_Tree(const char* folder, const char* subfolder, const char* saveName)
	{
		std::string dir = Utf8StringUtil::NormalizeUtf8(TrimSpacesAndQuotes_Tree((folder && folder[0]) ? folder : "Data/Save/ECSObjects"));
		if (dir.empty()) dir = "Data/Save/ECSObjects";

		const std::string sub = SanitizeEcsObjectSubfolder_Tree((subfolder && subfolder[0]) ? subfolder : "");
		std::filesystem::path path = MakeFilesystemPath_Tree(dir);
		if (!sub.empty()) path /= MakeFilesystemPath_Tree(sub);
		path /= MakeFilesystemPath_Tree(SanitizeEcsObjectFileStem_Tree((saveName && saveName[0]) ? saveName : "ECSObject") + ".ecsobj.json");
		return PathToUtf8String_Tree(path);
	}

	static void RefreshEcsObjectJsonFileListForTree(
		const char* folder,
		std::vector<std::string>& outLabels,
		std::vector<std::string>& outPaths)
	{
		outLabels.clear();
		outPaths.clear();

		try
		{
			const std::string folderText = TrimSpacesAndQuotes_Tree((folder && folder[0]) ? folder : "Data/Save/ECSObjects");
			std::filesystem::path dir = MakeFilesystemPath_Tree(folderText.empty() ? "Data/Save/ECSObjects" : folderText);
			std::error_code ec;
			if (!std::filesystem::exists(dir, ec) || ec) return;
			ec.clear();
			if (!std::filesystem::is_directory(dir, ec) || ec) return;

			std::vector<std::pair<std::string, std::string>> tmp;
			for (std::filesystem::recursive_directory_iterator it(
				dir, std::filesystem::directory_options::skip_permission_denied, ec), end;
				!ec && it != end; it.increment(ec))
			{
				const auto& entry = *it;
				ec.clear();
				if (!entry.is_regular_file(ec) || ec) continue;

				const auto p = entry.path();
				const std::string fn = PathToUtf8String_Tree(p.filename());
				if (!EndsWithIgnoreCase_Tree(fn, ".ecsobj.json")) continue;

				std::filesystem::path rel = std::filesystem::relative(p, dir, ec);
				if (ec)
				{
					ec.clear();
					rel = p.filename();
				}
				const std::string label = PathToUtf8String_Tree(rel);
				const std::string absUtf8 = PathToUtf8String_Tree(p);
				std::string portable = Win32PathUtils::MakePortableProjectPathUtf8NoThrow(absUtf8.c_str());
				if (portable.empty()) portable = absUtf8;
				tmp.emplace_back(label, Win32PathUtils::NormalizeSlashes(std::move(portable)));
			}
			std::sort(tmp.begin(), tmp.end(),
				[](const auto& a, const auto& b) { return a.first < b.first; });

			for (const auto& it : tmp)
			{
				outLabels.push_back(it.first);
				outPaths.push_back(it.second);
			}
		}
		catch (...)
		{
			outLabels.clear();
			outPaths.clear();
		}
	}


	static bool ContainsCaseInsensitive_Tree(const std::string& text, const char* needle)
	{
		if (!needle || !needle[0]) return true;
		const auto lower = [](unsigned char c) { return (unsigned char)std::tolower(c); };
		for (size_t i = 0; i < text.size(); ++i)
		{
			size_t ti = i;
			size_t ni = 0;
			while (ti < text.size() && needle[ni] &&
				lower((unsigned char)text[ti]) == lower((unsigned char)needle[ni]))
			{
				++ti;
				++ni;
			}
			if (!needle[ni]) return true;
		}
		return false;
	}

	static bool IsDeleteShortcutPressed_EcsTree()
	{
		const ImGuiIO& io = ImGui::GetIO();
		if (io.WantTextInput) return false;
		if (ImGui::IsAnyItemActive()) return false;
		if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) return false;
		return ImGui::IsKeyPressed(ImGuiKey_Delete);
	}


	static const std::vector<Entity>* FindEcsRangeOrder_Tree(
		Entity anchor,
		Entity clicked,
		const std::vector<Entity>& currentOrder,
		const std::vector<Entity>& previousOrder)
	{
		auto containsBoth = [anchor, clicked](const std::vector<Entity>& order)
		{
			return std::find(order.begin(), order.end(), anchor) != order.end() &&
				std::find(order.begin(), order.end(), clicked) != order.end();
		};

		if (containsBoth(currentOrder)) return &currentOrder;
		if (containsBoth(previousOrder)) return &previousOrder;
		return nullptr;
	}

	static bool SelectEcsRange_Tree(
		Entity anchor,
		Entity clicked,
		bool additive,
		const std::vector<Entity>& currentOrder,
		const std::vector<Entity>& previousOrder)
	{
		const auto* order = FindEcsRangeOrder_Tree(anchor, clicked, currentOrder, previousOrder);
		if (!order) return false;

		auto anchorIt = std::find(order->begin(), order->end(), anchor);
		auto clickedIt = std::find(order->begin(), order->end(), clicked);
		if (anchorIt == order->end() || clickedIt == order->end()) return false;

		size_t first = static_cast<size_t>(std::distance(order->begin(), anchorIt));
		size_t last = static_cast<size_t>(std::distance(order->begin(), clickedIt));
		if (first > last) std::swap(first, last);

		std::vector<Entity> range;
		range.reserve(last - first + 1);
		for (size_t i = first; i <= last; ++i)
		{
			if ((*order)[i].IsValid()) range.push_back((*order)[i]);
		}
		EditorSelection::SetEcsSelection(range, clicked, additive);
		return true;
	}

	static void SelectEcsFromTree(
		ECSObjectTree* self,
		Entity entity,
		bool rightClick,
		Entity& anchor,
		const std::vector<Entity>& currentOrder,
		const std::vector<Entity>& previousOrder)
	{
		if (!self || !entity.IsValid()) return;

		if (rightClick)
		{
			if (EditorSelection::IsEcsSelected(entity)) EditorSelection::SetPrimaryEcs(entity);
			else EditorSelection::SelectEcs(entity);
		}
		else
		{
			const ImGuiIO& io = ImGui::GetIO();
			if (io.KeyShift && anchor.IsValid())
			{
				if (!SelectEcsRange_Tree(anchor, entity, io.KeyCtrl, currentOrder, previousOrder))
				{
					EditorSelection::SelectEcs(entity);
					anchor = entity;
				}
			}
			else if (io.KeyCtrl)
			{
				EditorSelection::ToggleEcs(entity);
				anchor = entity;
			}
			else
			{
				EditorSelection::SelectEcs(entity);
				anchor = entity;
			}
		}

		if (EditorSelection::IsEcsSelected(entity)) self->SetSelected(entity);
		else if (EditorSelection::GetKind() == EditorSelection::Kind::ECS) self->SetSelected(EditorSelection::GetEcs());
		else self->ClearSelected();
	}

	struct EcsLibraryUiState_Tree
	{
		bool duplicateWithChildren = true;
		bool librarySaveWithChildren = true;
		char libraryFolder[260] = "Data/Save/ECSObjects";
		char librarySubfolder[128] = "";
		char librarySaveName[128] = "";
		char libraryFilter[128] = "";
		int selectedIndex = -1;
		std::vector<std::string> labels;
		std::vector<std::string> paths;
		std::string status;
		bool needRefresh = true;

		// Tree描画中に vector を erase すると、同じフレームで作った Node::listIndex が古くなる。
		// そのため、削除や親子解除はここに予約して DrawNodeRecursive 終了後にまとめて反映する。
		bool pendingDelete = false;
		bool pendingDeleteWithChildren = false;
		Entity pendingDeleteEntity{};

		bool pendingDetach = false;
		Entity pendingDetachEntity{};

		// Delete/Detach予約はEntity handleを保持するため、Scene reloadでhandleが
		// 再利用される前に、所有Sceneとcontent serialの変化を検出して破棄する。
		BaseScene* pendingActionScene = nullptr;
		uint64_t pendingActionSceneSerial = 0;
	};

	static EcsLibraryUiState_Tree& GetEcsLibraryUiState_Tree()
	{
		static EcsLibraryUiState_Tree s;
		return s;
	}

	static void ClearPendingTreeActions_Tree(EcsLibraryUiState_Tree& ui)
	{
		ui.pendingDelete = false;
		ui.pendingDeleteWithChildren = false;
		ui.pendingDeleteEntity = {};
		ui.pendingDetach = false;
		ui.pendingDetachEntity = {};
	}

	static void SyncPendingTreeActionsScene_Tree(EcsLibraryUiState_Tree& ui)
	{
		BaseScene* currentScene = SceneManager::Instance().GetCurrentScene();
		const uint64_t currentSerial = SceneManager::Instance().GetSceneChangeSerial();
		if (ui.pendingActionScene == currentScene &&
			ui.pendingActionSceneSerial == currentSerial)
		{
			return;
		}

		ClearPendingTreeActions_Tree(ui);
		ui.pendingActionScene = currentScene;
		ui.pendingActionSceneSerial = currentSerial;
	}

	static bool DeleteAllSelectedFromEcsTree(
		BaseScene* scene,
		ECSObjectTree* self,
		EcsLibraryUiState_Tree* ui)
	{
		if (!scene || !self || EditorSelection::GetSelectionCount() == 0) return false;

		const EditorSelection::DeleteResult result = EditorSelection::DeleteAllSelected(scene, false);
		if (result.TotalDeleted() <= 0)
		{
			if (ui) ui->status = "Delete failed: selected objects could not be deleted.";
			return false;
		}

		self->ClearSelected();
		self->MarkHierarchyDirty();
		if (ui)
		{
			ui->status =
				"Deleted " + std::to_string(result.TotalDeleted()) +
				" selected object(s). Undo: Ctrl+Z";
		}
		return true;
	}

	static void RefreshLibraryListPreserveSelection_Tree(EcsLibraryUiState_Tree& ui)
	{
		const std::string keep = (ui.selectedIndex >= 0 && ui.selectedIndex < (int)ui.paths.size())
			? ui.paths[ui.selectedIndex]
			: std::string();

		RefreshEcsObjectJsonFileListForTree(ui.libraryFolder, ui.labels, ui.paths);
		ui.selectedIndex = -1;

		for (int i = 0; i < (int)ui.paths.size(); ++i)
		{
			if (!keep.empty() && ui.paths[i] == keep)
			{
				ui.selectedIndex = i;
				break;
			}
		}

		ui.needRefresh = false;
	}

	static std::string GetEntityNameForSave_Tree(
		const std::vector<ECS::ECSObject>& all,
		Entity e)
	{
		for (const auto& obj : all)
		{
			if (!obj.IsValid()) continue;
			if (obj.Handle() == e)
			{
				std::string n = Utf8StringUtil::NormalizeUtf8(obj.GetName());
				if (!n.empty()) return n;
				break;
			}
		}
		return "Entity_" + std::to_string(e.index);
	}

	static uint64_t PackEntityKeyForWorld_Tree(Entity e)
	{
		return (static_cast<uint64_t>(e.generation) << 32) | static_cast<uint64_t>(e.index);
	}

	static bool HasECSChildFromWorld_Tree(ECS::World& world, const std::vector<ECS::ECSObject>& all, Entity parent)
	{
		if (!parent.IsValid() || !world.IsAlive(parent)) return false;
		for (const auto& obj : all)
		{
			if (!obj.IsValid()) continue;
			const Entity e = obj.Handle();
			if (!world.IsAlive(e) || e == parent) continue;
			const auto* tr = world.Get<ECS::TransformComponent>(e);
			if (!tr || !tr->hasParent) continue;
			if (tr->parent == parent && world.IsAlive(tr->parent)) return true;
		}
		return false;
	}

	static Math::Matrix ComputeECSWorldMatrixRecursive_Tree(
		ECS::World& world,
		Entity e,
		std::unordered_set<uint64_t>& visiting,
		int depth = 0)
	{
		auto* tr = world.Get<ECS::TransformComponent>(e);
		if (!tr) return Math::Matrix::Identity;

		Math::Matrix local = tr->transform.GetLocalMatrixSM();
		if (depth > 64) return local;

		const bool hasValidParent =
			tr->hasParent &&
			tr->parent.IsValid() &&
			tr->parent != e &&
			world.IsAlive(tr->parent) &&
			world.Has<ECS::TransformComponent>(tr->parent);
		if (!hasValidParent) return local;

		const uint64_t key = PackEntityKeyForWorld_Tree(e);
		if (!visiting.insert(key).second) return local;

		const Math::Matrix parentWorld = ComputeECSWorldMatrixRecursive_Tree(world, tr->parent, visiting, depth + 1);
		visiting.erase(key);
		return local * parentWorld;
	}

	static Math::Matrix ComputeECSWorldMatrix_Tree(ECS::World& world, Entity e)
	{
		std::unordered_set<uint64_t> visiting;
		visiting.reserve(16);
		return ComputeECSWorldMatrixRecursive_Tree(world, e, visiting, 0);
	}

	static bool WouldMakeCycle(ECS::World& world, Entity child, Entity newParent)
	{
		if (!child.IsValid() || !newParent.IsValid()) return false;
		if (child == newParent) return true;

		Entity cur = newParent;
		for (int depth = 0; depth < 64; ++depth)
		{
			if (!world.IsAlive(cur)) return false;
			if (cur == child) return true;

			auto* tr = world.Get<ECS::TransformComponent>(cur);
			if (!tr || !tr->hasParent) return false;
			cur = tr->parent;
		}
		return true;
	}

	static void ReparentKeepWorld(ECS::World& world, Entity child, Entity newParent, bool toRoot)
	{
		if (!child.IsValid()) return;
		if (!world.IsAlive(child)) return;
		if (!toRoot && (!newParent.IsValid() || !world.IsAlive(newParent))) return;
		if (!toRoot && child == newParent) return;
		if (!toRoot && WouldMakeCycle(world, child, newParent)) return;

		auto* childTr = world.Get<ECS::TransformComponent>(child);
		if (!childTr) return;

		// 親を変更しても現在のワールド変換を維持する。
		// ECSでは親子関係を TransformComponent::parent で管理し、
		// Transform::parent ポインタは使わない。古いTransform*が残ると、
		// ImGui表示や一部キャッシュだけ旧親にぶら下がって見えるため常に掃除する。
		const Math::Matrix keepWorld = ComputeECSWorldMatrix_Tree(world, child);

		if (toRoot)
		{
			childTr->hasParent = false;
			childTr->parent = {};
			childTr->transform.SetParent(nullptr);

			// ルート化後は local == world。Matrix を TRS に再分解して作り直すと
			// Rotation / Scale の微小誤差が積み重なるため、正確な行列をそのまま保持する。
			childTr->transform.SetLocalMatrix(keepWorld);
			childTr->transform.MarkDirty();

			childTr->world = keepWorld;
			childTr->dirty = true;
			return;
		}

		auto* parentTr = world.Get<ECS::TransformComponent>(newParent);
		if (!parentTr) return;

		Math::Matrix invParentWorld = ComputeECSWorldMatrix_Tree(world, newParent);
		invParentWorld = invParentWorld.Invert();

		const Math::Matrix newLocal = keepWorld * invParentWorld;

		childTr->hasParent = true;
		childTr->parent = newParent;
		childTr->transform.SetParent(nullptr);

		// 親の逆行列を掛けた結果には非一様 Scale + Rotation 由来の shear が含まれる場合がある。
		// TRS に戻さず localMatrix を正として保持し、親子変更を繰り返しても数値を劣化させない。
		childTr->transform.SetLocalMatrix(newLocal);
		childTr->transform.MarkDirty();

		childTr->world = keepWorld;
		childTr->dirty = true;
	}

	using ComponentEntryList_Tree = std::vector<ECS::ECSComponentFactory::Entry>;

	static bool HasVisualComponent_Tree(
		ECS::World& world,
		Entity e,
		const ComponentEntryList_Tree& entries)
	{
		if (!e.IsValid() || !world.IsAlive(e)) return false;
		for (const auto& entry : entries)
		{
			if (!entry.has || !entry.has(world, e)) continue;

			std::string key = entry.key;
			std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c)
			{
				return static_cast<char>(std::tolower(c));
			});

			// 描画コンポーネント名はHotReload側でも Render / Sprite / Effect 系に統一されている。
			// TransformやColliderなど、画面に姿を持たない親は自動ピボット調整の対象にする。
			if (key.find("render") != std::string::npos ||
				key.find("sprite") != std::string::npos ||
				key.find("effect") != std::string::npos)
			{
				return true;
			}
		}
		return false;
	}

	static void CollectDirectChildren_Tree(
		ECS::World& world,
		const std::vector<ECS::ECSObject>& all,
		Entity parent,
		std::vector<Entity>& out)
	{
		out.clear();
		if (!parent.IsValid() || !world.IsAlive(parent)) return;
		for (const auto& obj : all)
		{
			if (!obj.IsValid()) continue;
			const Entity e = obj.Handle();
			if (!world.IsAlive(e) || e == parent) continue;
			const auto* tr = world.Get<ECS::TransformComponent>(e);
			if (tr && tr->hasParent && tr->parent == parent) out.push_back(e);
		}
	}

	static bool CenterUndrawnParentOnChildList_Tree(
		ECS::World& world,
		Entity parent,
		const std::vector<Entity>& children,
		const ComponentEntryList_Tree* cachedEntries = nullptr)
	{
		if (!parent.IsValid() || !world.IsAlive(parent) || children.empty()) return false;

		ComponentEntryList_Tree localEntries;
		if (!cachedEntries)
		{
			localEntries = ECS::ECSComponentFactory::Instance().List();
			cachedEntries = &localEntries;
		}
		if (HasVisualComponent_Tree(world, parent, *cachedEntries)) return false;

		auto* parentTr = world.Get<ECS::TransformComponent>(parent);
		if (!parentTr) return false;

		struct ChildWorld
		{
			Entity e{};
			Math::Matrix world = Math::Matrix::Identity;
		};
		std::vector<ChildWorld> childWorlds;
		childWorlds.reserve(children.size());

		Math::Vector3 minPos(FLT_MAX, FLT_MAX, FLT_MAX);
		Math::Vector3 maxPos(-FLT_MAX, -FLT_MAX, -FLT_MAX);
		for (Entity child : children)
		{
			if (!child.IsValid() || !world.IsAlive(child) || !world.Has<ECS::TransformComponent>(child)) continue;
			const Math::Matrix childWorld = ComputeECSWorldMatrix_Tree(world, child);
			const Math::Vector3 pos(childWorld._41, childWorld._42, childWorld._43);
			minPos.x = std::min(minPos.x, pos.x);
			minPos.y = std::min(minPos.y, pos.y);
			minPos.z = std::min(minPos.z, pos.z);
			maxPos.x = std::max(maxPos.x, pos.x);
			maxPos.y = std::max(maxPos.y, pos.y);
			maxPos.z = std::max(maxPos.z, pos.z);
			childWorlds.push_back(ChildWorld{ child, childWorld });
		}
		if (childWorlds.empty()) return false;

		const Math::Vector3 center = (minPos + maxPos) * 0.5f;
		Math::Matrix parentWorld = ComputeECSWorldMatrix_Tree(world, parent);
		const Math::Vector3 oldPos(parentWorld._41, parentWorld._42, parentWorld._43);
		if ((center - oldPos).LengthSquared() <= 0.00000001f) return false;

		parentWorld._41 = center.x;
		parentWorld._42 = center.y;
		parentWorld._43 = center.z;

		Math::Matrix parentLocal = parentWorld;
		if (parentTr->hasParent && parentTr->parent.IsValid() && world.IsAlive(parentTr->parent) &&
			world.Has<ECS::TransformComponent>(parentTr->parent))
		{
			parentLocal = parentWorld * ComputeECSWorldMatrix_Tree(world, parentTr->parent).Invert();
		}

		parentTr->transform.SetLocalMatrix(parentLocal);
		parentTr->transform.SetParent(nullptr);
		parentTr->transform.MarkDirty();
		parentTr->world = parentWorld;
		parentTr->dirty = true;

		const Math::Matrix invParentWorld = parentWorld.Invert();
		for (const ChildWorld& child : childWorlds)
		{
			auto* childTr = world.Get<ECS::TransformComponent>(child.e);
			if (!childTr) continue;
			childTr->transform.SetLocalMatrix(child.world * invParentWorld);
			childTr->transform.SetParent(nullptr);
			childTr->transform.MarkDirty();
			childTr->world = child.world;
			childTr->dirty = true;
		}
		return true;
	}

	static bool CenterUndrawnParentOnChildren_Tree(
		ECS::World& world,
		const std::vector<ECS::ECSObject>& all,
		Entity parent)
	{
		std::vector<Entity> children;
		CollectDirectChildren_Tree(world, all, parent, children);
		return CenterUndrawnParentOnChildList_Tree(world, parent, children);
	}

	static int EntityHierarchyDepth_Tree(ECS::World& world, Entity e)
	{
		int depth = 0;
		std::unordered_set<uint64_t> visited;
		while (e.IsValid() && world.IsAlive(e) && depth < 4096)
		{
			const uint64_t key =
				(static_cast<uint64_t>(e.generation) << 32) |
				static_cast<uint64_t>(e.index);
			if (!visited.insert(key).second) break;

			const auto* tr = world.Get<ECS::TransformComponent>(e);
			if (!tr || !tr->hasParent || !tr->parent.IsValid() || !world.IsAlive(tr->parent)) break;
			e = tr->parent;
			++depth;
		}
		return depth;
	}

	static void CenterExistingUndrawnParents_Tree(
		ECS::World& world,
		const std::vector<ECS::ECSObject>& all)
	{
		ComponentEntryList_Tree entries = ECS::ECSComponentFactory::Instance().List();
		std::unordered_map<Entity, std::vector<Entity>, ECS::EntityHash> childrenByParent;
		childrenByParent.reserve(all.size());

		for (const auto& obj : all)
		{
			if (!obj.IsValid()) continue;
			const Entity child = obj.Handle();
			if (!world.IsAlive(child)) continue;
			const auto* tr = world.Get<ECS::TransformComponent>(child);
			if (!tr || !tr->hasParent || !tr->parent.IsValid() || !world.IsAlive(tr->parent)) continue;
			childrenByParent[tr->parent].push_back(child);
		}

		std::vector<std::pair<int, Entity>> parents;
		parents.reserve(childrenByParent.size());
		for (const auto& entry : childrenByParent)
		{
			const Entity parent = entry.first;
			if (!HasVisualComponent_Tree(world, parent, entries))
			{
				parents.emplace_back(EntityHierarchyDepth_Tree(world, parent), parent);
			}
		}

		// 子側の空親から先に直すと、多段階層でも上位親が最終的な子座標の中央になる。
		std::stable_sort(parents.begin(), parents.end(), [](const auto& a, const auto& b)
		{
			return a.first > b.first;
		});
		for (const auto& pair : parents)
		{
			auto it = childrenByParent.find(pair.second);
			if (it != childrenByParent.end())
			{
				CenterUndrawnParentOnChildList_Tree(world, pair.second, it->second, &entries);
			}
		}
	}

	static void AppendAffectedParentAndChildren_Tree(
		ECS::World& world,
		const std::vector<ECS::ECSObject>& all,
		Entity parent,
		std::vector<Entity>& affected)
	{
		if (!parent.IsValid() || !world.IsAlive(parent)) return;
		if (std::find(affected.begin(), affected.end(), parent) == affected.end()) affected.push_back(parent);
		std::vector<Entity> children;
		CollectDirectChildren_Tree(world, all, parent, children);
		for (Entity child : children)
		{
			if (std::find(affected.begin(), affected.end(), child) == affected.end()) affected.push_back(child);
		}
	}

	static void AppendAffectedParentChainAndChildren_Tree(
		ECS::World& world,
		const std::vector<ECS::ECSObject>& all,
		Entity startParent,
		std::vector<Entity>& affected)
	{
		std::unordered_set<uint64_t> visited;
		Entity current = startParent;
		while (current.IsValid() && world.IsAlive(current))
		{
			const uint64_t key =
				(static_cast<uint64_t>(current.generation) << 32) |
				static_cast<uint64_t>(current.index);
			if (!visited.insert(key).second) break;

			AppendAffectedParentAndChildren_Tree(world, all, current, affected);
			const auto* tr = world.Get<ECS::TransformComponent>(current);
			if (!tr || !tr->hasParent || !tr->parent.IsValid() || !world.IsAlive(tr->parent)) break;
			current = tr->parent;
		}
	}

	static void CenterUndrawnParentChain_Tree(
		ECS::World& world,
		const std::vector<ECS::ECSObject>& all,
		Entity startParent)
	{
		ComponentEntryList_Tree entries = ECS::ECSComponentFactory::Instance().List();
		std::unordered_set<uint64_t> visited;
		Entity current = startParent;
		while (current.IsValid() && world.IsAlive(current))
		{
			const uint64_t key =
				(static_cast<uint64_t>(current.generation) << 32) |
				static_cast<uint64_t>(current.index);
			if (!visited.insert(key).second) break;

			auto* tr = world.Get<ECS::TransformComponent>(current);
			const Entity nextParent =
				(tr && tr->hasParent && tr->parent.IsValid() && world.IsAlive(tr->parent))
				? tr->parent
				: Entity{};

			std::vector<Entity> children;
			CollectDirectChildren_Tree(world, all, current, children);
			if (!CenterUndrawnParentOnChildList_Tree(world, current, children, &entries)) break;
			current = nextParent;
		}
	}

	static bool ReparentKeepWorldAndCenter_Tree(
		BaseScene* scene,
		ECS::World& world,
		const std::vector<ECS::ECSObject>& all,
		Entity child,
		Entity newParent,
		bool toRoot,
		const char* undoLabel)
	{
		if (!child.IsValid() || !world.IsAlive(child)) return false;
		if (!toRoot && (!newParent.IsValid() || !world.IsAlive(newParent) || child == newParent || WouldMakeCycle(world, child, newParent))) return false;
		auto* childTr = world.Get<ECS::TransformComponent>(child);
		if (!childTr) return false;

		const Entity oldParent = childTr->hasParent ? childTr->parent : Entity{};
		if ((toRoot && !oldParent.IsValid()) || (!toRoot && oldParent == newParent)) return false;

		std::vector<Entity> affected{ child };
		AppendAffectedParentChainAndChildren_Tree(world, all, oldParent, affected);
		if (!toRoot) AppendAffectedParentChainAndChildren_Tree(world, all, newParent, affected);

		std::unordered_map<Entity, Json, ECS::EntityHash> before;
		if (scene)
		{
			for (Entity e : affected) before.emplace(e, scene->CaptureEditorECSObjectSnapshot(e));
		}

		ReparentKeepWorld(world, child, newParent, toRoot);
		CenterUndrawnParentChain_Tree(world, all, oldParent);
		if (!toRoot) CenterUndrawnParentChain_Tree(world, all, newParent);

		AppendAffectedParentChainAndChildren_Tree(world, all, oldParent, affected);
		if (!toRoot) AppendAffectedParentChainAndChildren_Tree(world, all, newParent, affected);

		if (scene)
		{
			auto& undo = EditorUndoRedo::Instance();
			const bool grouped = undo.BeginGroup(undoLabel ? undoLabel : "Reparent ECS Object");
			for (Entity e : affected)
			{
				auto it = before.find(e);
				if (it == before.end()) continue;
				const Json after = scene->CaptureEditorECSObjectSnapshot(e);
				if (it->second != after) undo.RecordECSObjectEdited(scene, e, it->second, after, undoLabel);
			}
			if (grouped) undo.EndGroup();
		}
		return true;
	}

	static uint64_t PackEntityKey_Tree(Entity e)
	{
		return (static_cast<uint64_t>(e.generation) << 32) | static_cast<uint64_t>(e.index);
	}

	static ECS::ECSObject* FindECSObjectWrapper_Tree(std::vector<ECS::ECSObject>& all, Entity e)
	{
		for (auto& obj : all)
		{
			if (!obj.IsValid()) continue;
			if (obj.Handle() == e) return &obj;
		}
		return nullptr;
	}

	static ECS::ECSObject* ResolveNodeObject_Tree(ECS::World& world, std::vector<ECS::ECSObject>& all, ECSObjectTree::Node n)
	{
		if (!n.e.IsValid() || !world.IsAlive(n.e)) return nullptr;
		if (n.listIndex >= 0 && n.listIndex < static_cast<int>(all.size()))
		{
			auto& obj = all[static_cast<size_t>(n.listIndex)];
			if (obj.IsValid() && obj.Handle() == n.e && world.IsAlive(obj.Handle()))
			{
				return &obj;
			}
		}
		return FindECSObjectWrapper_Tree(all, n.e);
	}

	static bool NodeStillBelongsToDrawSlot_Tree(ECS::World& world, Entity e, Entity expectedParent, bool expectedRoot)
	{
		if (!e.IsValid() || !world.IsAlive(e)) return false;
		auto* tr = world.Get<ECS::TransformComponent>(e);
		const bool hasValidParent =
			tr &&
			tr->hasParent &&
			tr->parent.IsValid() &&
			world.IsAlive(tr->parent) &&
			world.Has<ECS::TransformComponent>(tr->parent);

		if (expectedRoot)
		{
			return !hasValidParent;
		}
		return hasValidParent && tr->parent == expectedParent;
	}

	static void CollectECSDeleteTargets_Tree(
		ECS::World& world,
		std::vector<ECS::ECSObject>& all,
		Entity root,
		bool includeChildren,
		std::vector<Entity>& out)
	{
		out.clear();
		if (!root.IsValid() || !world.IsAlive(root)) return;
		out.push_back(root);
		if (!includeChildren) return;

		std::unordered_map<Entity, std::vector<Entity>, ECS::EntityHash> children;
		children.reserve(all.size());
		for (const auto& obj : all)
		{
			if (!obj.IsValid()) continue;
			const Entity e = obj.Handle();
			if (!world.IsAlive(e)) continue;
			const auto* tr = world.Get<ECS::TransformComponent>(e);
			if (!tr || !tr->hasParent || !world.IsAlive(tr->parent)) continue;
			children[tr->parent].push_back(e);
		}

		std::unordered_set<uint64_t> visited;
		visited.reserve(all.size() * 2 + 1);
		std::vector<Entity> stack;
		stack.push_back(root);
		out.clear();

		while (!stack.empty())
		{
			const Entity e = stack.back();
			stack.pop_back();
			if (!world.IsAlive(e)) continue;
			if (!visited.insert(PackEntityKey_Tree(e)).second) continue;

			out.push_back(e);

			auto it = children.find(e);
			if (it == children.end()) continue;
			for (auto rit = it->second.rbegin(); rit != it->second.rend(); ++rit)
			{
				stack.push_back(*rit);
			}
		}
	}

	static void DeleteECSObjectsFromTree_Tree(
		ECS::World& world,
		std::vector<ECS::ECSObject>& all,
		Entity root,
		bool includeChildren,
		ECSObjectTree* self)
	{
		std::vector<Entity> targets;
		CollectECSDeleteTargets_Tree(world, all, root, includeChildren, targets);
		if (targets.empty()) return;

		std::unordered_set<uint64_t> deleteSet;
		deleteSet.reserve(targets.size() * 2 + 1);
		for (Entity e : targets)
		{
			deleteSet.insert(PackEntityKey_Tree(e));
		}

		// 子を一緒に消さない場合、消える親を参照している子はルートへ戻す。
		// これをしないと次フレーム以降も dead parent を持ったままになる。
		for (const auto& obj : all)
		{
			if (!obj.IsValid()) continue;
			const Entity e = obj.Handle();
			if (!world.IsAlive(e)) continue;
			if (deleteSet.find(PackEntityKey_Tree(e)) != deleteSet.end()) continue;

			auto* tr = world.Get<ECS::TransformComponent>(e);
			if (!tr || !tr->hasParent) continue;
			if (deleteSet.find(PackEntityKey_Tree(tr->parent)) != deleteSet.end())
			{
				ReparentKeepWorld(world, e, {}, true);
			}
		}

		for (Entity e : targets)
		{
			world.Destroy(e);
			EditorSelection::ClearIfSelected(e);
		}

		all.erase(
			std::remove_if(all.begin(), all.end(),
				[&](const ECS::ECSObject& obj)
				{
					if (!obj.IsValid()) return true;
					const Entity e = obj.Handle();
					if (deleteSet.find(PackEntityKey_Tree(e)) != deleteSet.end()) return true;
					return !world.IsAlive(e);
				}),
			all.end());

		if (self)
		{
			if (self->HasSelected())
			{
				const Entity selected = self->GetSelected();
				if (!selected.IsValid() || !world.IsAlive(selected) ||
					deleteSet.find(PackEntityKey_Tree(selected)) != deleteSet.end())
				{
					self->ClearSelected();
				}
			}
			self->MarkHierarchyDirty();
		}
	}

	static void ProcessPendingTreeActions_Tree(
		ECS::World& world,
		std::vector<ECS::ECSObject>& all,
		ECSObjectTree* self,
		EcsLibraryUiState_Tree& ui)
	{
		// 呼び出し元が増えても、古いSceneの予約操作を新しいEntityへ適用しない。
		SyncPendingTreeActionsScene_Tree(ui);

		if (ui.pendingDetach)
		{
			const Entity e = ui.pendingDetachEntity;
			ui.pendingDetach = false;
			ui.pendingDetachEntity = {};
			if (e.IsValid() && world.IsAlive(e))
			{
				BaseScene* scene = SceneManager::Instance().GetCurrentScene();
				ReparentKeepWorldAndCenter_Tree(scene, world, all, e, {}, true, "Detach ECS Object Parent");
				if (self) self->MarkHierarchyDirty();
				// ツリーは次のBuildHierarchyで即ルート側へ移る。
				ui.status = "Detached ECS object from parent.";
			}
		}

		if (ui.pendingDelete)
		{
			const Entity e = ui.pendingDeleteEntity;
			const bool withChildren = ui.pendingDeleteWithChildren;
			ui.pendingDelete = false;
			ui.pendingDeleteWithChildren = false;
			ui.pendingDeleteEntity = {};

			BaseScene* scene = SceneManager::Instance().GetCurrentScene();
			Json before;
			bool deleted = false;
			if (scene)
			{
				deleted = scene->DeleteEditorECSObject(e, withChildren, &before);
				if (deleted)
				{
					EditorUndoRedo::Instance().RecordECSObjectDeleted(scene, e, before, withChildren ? "Delete ECS Object With Children" : "Delete ECS Object");
				}
			}
			if (!deleted)
			{
				DeleteECSObjectsFromTree_Tree(world, all, e, withChildren, self);
			}
			EditorSelection::ClearIfSelected(e);
			if (self) self->MarkHierarchyDirty();
			ui.status = withChildren ? "Deleted ECS object with children." : "Deleted ECS object.";
		}
	}


	static void DrawEcsContextMenuContents_Tree(
		ECS::World& world,
		BaseScene* scene,
		std::vector<ECS::ECSObject>& all,
		Entity entity,
		ECSObjectTree* self,
		bool hasChild,
		const std::string& entityName)
	{
		auto& ui = GetEcsLibraryUiState_Tree();

		ImGui::Text("ECS Entity (%u,%u)", entity.index, entity.generation);
		if (!entityName.empty())
		{
			ImGui::TextDisabled("%s", entityName.c_str());
		}
		ImGui::Separator();

		bool dupChildren = ui.duplicateWithChildren;
		if (ImGui::MenuItem("複製###Duplicate", nullptr, false, scene != nullptr))
		{
			if (scene)
			{
				if (auto* dup = scene->DuplicateECSObject(entity, ui.duplicateWithChildren))
				{
					if (self) self->SetSelected(dup->Handle());
					EditorSelection::SelectEcs(dup->Handle());
					EditorUndoRedo::Instance().RecordECSObjectCreated(dup->Handle(), ui.duplicateWithChildren, "Duplicate ECS Object");
					ui.status = "Duplicated ECS object.";
				}
				else
				{
					ui.status = "Duplicate failed.";
				}
			}
		}
		if (ImGui::MenuItem("子も含めて複製###Duplicate With Children", nullptr, &dupChildren))
		{
			ui.duplicateWithChildren = dupChildren;
		}

		if (ImGui::MenuItem("ライブラリへ保存###Save To Library", nullptr, false, scene != nullptr))
		{
			if (scene)
			{
				const std::string autoName = GetEntityNameForSave_Tree(all, entity);
				CopyToCharBuffer_Tree(ui.librarySaveName, IM_ARRAYSIZE(ui.librarySaveName), autoName);
				const std::string savePath = BuildEcsObjectLibraryPath_Tree(ui.libraryFolder, ui.librarySubfolder, autoName.c_str());
				if (scene->SaveECSObjectJsonFile(entity, savePath, ui.librarySaveWithChildren))
				{
					ui.needRefresh = true;
					ui.status = "Saved ECS object to library: " + savePath;
				}
				else
				{
					ui.status = "Save to library failed: " + savePath;
				}
			}
		}

		ImGui::Separator();
		auto* tr = world.Get<ECS::TransformComponent>(entity);
		const bool hasParent = (tr && tr->hasParent && world.IsAlive(tr->parent));

		if (ImGui::MenuItem("親から切り離す###Detach From Parent", nullptr, false, hasParent))
		{
			ui.pendingDetach = true;
			ui.pendingDetachEntity = entity;
		}
		if (ImGui::MenuItem("削除###Delete", nullptr, false, self != nullptr))
		{
			ui.pendingDelete = true;
			ui.pendingDeleteWithChildren = false;
			ui.pendingDeleteEntity = entity;
		}
		if (ImGui::MenuItem("子も含めて削除###Delete With Children", nullptr, false, self != nullptr && hasChild))
		{
			ui.pendingDelete = true;
			ui.pendingDeleteWithChildren = true;
			ui.pendingDeleteEntity = entity;
		}
	}

	static void BuildHierarchy(
		ECS::World& world,
		std::vector<ECS::ECSObject>& all,
		std::vector<ECSObjectTree::Node>& roots,
		std::unordered_map<Entity, std::vector<ECSObjectTree::Node>, ECS::EntityHash>& children,
		std::unordered_map<Entity, int, ECS::EntityHash>& indexMap)
	{
		roots.clear();
		children.clear();
		indexMap.clear();

		for (int i = 0; i < static_cast<int>(all.size()); ++i)
		{
			auto& obj = all[i];
			if (!obj.IsValid()) continue;
			Entity e = obj.Handle();
			if (!world.IsAlive(e)) continue;
			indexMap.emplace(e, i);
		}

		// parent の有効性を確認する。
		for (int i = 0; i < static_cast<int>(all.size()); ++i)
		{
			auto& obj = all[i];
			if (!obj.IsValid()) continue;
			Entity e = obj.Handle();
			if (!world.IsAlive(e)) continue;

			auto* tr = world.Get<ECS::TransformComponent>(e);
			if (tr && tr->hasParent)
			{
				auto it = indexMap.find(tr->parent);
				const bool validParent =
					(it != indexMap.end()) &&
					world.IsAlive(tr->parent) &&
					world.Has<ECS::TransformComponent>(tr->parent);

				if (validParent)
				{
					// ECS階層は TransformComponent::parent だけで扱う。
					// Transform::parent の古いポインタが残るとツリーやワールド行列キャッシュが
					// 旧親を参照し続けて見えるため、ECS Transformでは常にnullptrに揃える。
					if (tr->transform.parent != nullptr)
					{
						tr->transform.SetParent(nullptr);
					}
					children[tr->parent].push_back(ECSObjectTree::Node{ e, i });
					continue;
				}

				// 削除済み親や、Transformを持たない親への参照はここで掃除する。
				tr->hasParent = false;
				tr->parent = {};
				if (tr->transform.parent != nullptr)
				{
					tr->transform.SetParent(nullptr);
				}
				tr->dirty = true;
				tr->transform.MarkDirty();
			}
			else if (tr)
			{
				// Entity親子を持たないECS Transformが、古いTransform*親だけを持ち続けないようにする。
				if (tr->transform.parent != nullptr)
				{
					tr->transform.SetParent(nullptr);
				}
			}

			roots.push_back(ECSObjectTree::Node{ e, i });
		}
	}

	static std::string GetNodeLabelForWidth_Tree(
		const std::vector<ECS::ECSObject>& all,
		ECSObjectTree::Node node)
	{
		if (node.listIndex >= 0 && node.listIndex < static_cast<int>(all.size()) && all[node.listIndex].IsValid())
		{
			std::string label = Utf8StringUtil::NormalizeUtf8(all[node.listIndex].GetName());
			if (!label.empty()) return label;
		}
		return "Entity(" + std::to_string(node.e.index) + "," + std::to_string(node.e.generation) + ")";
	}

	static float MeasureTreeNodeWidth_Tree(
		const std::vector<ECS::ECSObject>& all,
		ECSObjectTree::Node node,
		const std::unordered_map<Entity, std::vector<ECSObjectTree::Node>, ECS::EntityHash>& children,
		int depth)
	{
		const ImGuiStyle& style = ImGui::GetStyle();
		const std::string label = GetNodeLabelForWidth_Tree(all, node);
		const float indentWidth = style.IndentSpacing * static_cast<float>((std::max)(0, depth));
		const float nodeDecorationWidth =
			ImGui::GetTreeNodeToLabelSpacing() + style.FramePadding.x * 2.0f + 24.0f;
		float width = indentWidth + nodeDecorationWidth + ImGui::CalcTextSize(label.c_str()).x;

		auto it = children.find(node.e);
		if (it != children.end())
		{
			for (const auto& child : it->second)
			{
				width = (std::max)(width, MeasureTreeNodeWidth_Tree(all, child, children, depth + 1));
			}
		}
		return width;
	}

	static float MeasureTreeContentWidth_Tree(
		ECS::World& world,
		const std::vector<ECS::ECSObject>& all,
		const std::vector<ECSObjectTree::Node>& roots,
		const std::unordered_map<Entity, std::vector<ECSObjectTree::Node>, ECS::EntityHash>& children,
		const char* filter)
	{
		float width = 0.0f;
		const ImGuiStyle& style = ImGui::GetStyle();
		const float flatDecorationWidth = style.FramePadding.x * 2.0f + 24.0f;

		if (filter && filter[0] != '\0')
		{
			for (const auto& obj : all)
			{
				if (!obj.IsValid()) continue;
				const Entity e = obj.Handle();
				if (!world.IsAlive(e)) continue;
				std::string label = Utf8StringUtil::NormalizeUtf8(obj.GetName());
				if (label.empty())
				{
					label = "Entity(" + std::to_string(e.index) + "," + std::to_string(e.generation) + ")";
				}
				if (!ContainsCaseInsensitive_Tree(label, filter)) continue;
				width = (std::max)(width, flatDecorationWidth + ImGui::CalcTextSize(label.c_str()).x);
			}
		}
		else
		{
			for (const auto& root : roots)
			{
				width = (std::max)(width, MeasureTreeNodeWidth_Tree(all, root, children, 0));
			}
		}

		return width + 20.0f;
	}

	static void DrawClippedTreeLabelTooltip_Tree(const std::string& label)
	{
		constexpr float tooltipTextWidth = 420.0f;
		ImGui::BeginTooltip();
		const ImVec2 cursor = ImGui::GetCursorPos();
		ImGui::Dummy(ImVec2(tooltipTextWidth, 0.0f));
		ImGui::SetCursorPos(cursor);
		ImGui::PushTextWrapPos(cursor.x + tooltipTextWidth);
		ImGui::TextUnformatted(label.c_str());
		ImGui::PopTextWrapPos();
		ImGui::EndTooltip();
	}

	static void DrawNodeRecursive(
		ECS::World& world,
		BaseScene* scene,
		std::vector<ECS::ECSObject>& all,
		ECSObjectTree::Node n,
		ECSObjectTree* self,
		std::unordered_map<Entity, std::vector<ECSObjectTree::Node>, ECS::EntityHash>& children,
		Entity expectedParent,
		bool expectedRoot,
		Entity& selectionAnchor,
		std::vector<Entity>& visibleOrderCurrent,
		const std::vector<Entity>& visibleOrderPrevious)
	{
		// Drag&DropやDetachは描画中に親子情報を変更するため、
		// このフレーム開始時に作ったchildren表と実データがずれることがある。
		// ずれたNodeは古い場所に描かず、次フレームの再構築に任せる。
		if (!NodeStillBelongsToDrawSlot_Tree(world, n.e, expectedParent, expectedRoot)) return;

		ECS::ECSObject* nodeObj = ResolveNodeObject_Tree(world, all, n);
		if (!nodeObj) return;
		const std::string nodeNameSnapshot = Utf8StringUtil::NormalizeUtf8(nodeObj->GetName());

		auto itChild = children.find(n.e);
		const bool hasVisibleChild = (itChild != children.end() && !itChild->second.empty());
		const bool hasChild = hasVisibleChild || HasECSChildFromWorld_Tree(world, all, n.e);

		ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanFullWidth;
		flags |= hasVisibleChild ? 0 : ImGuiTreeNodeFlags_Leaf;
		flags |= ImGuiTreeNodeFlags_OpenOnArrow;
		if (EditorSelection::IsEcsSelected(n.e)) flags |= ImGuiTreeNodeFlags_Selected;

		visibleOrderCurrent.push_back(n.e);
		const uint64_t id = MakeImGuiId(n.e);
		std::string label = nodeNameSnapshot;
		if (label.empty())
		{
			label = "Entity(" + std::to_string(n.e.index) + "," + std::to_string(n.e.generation) + ")";
		}
		// TreeNodeEx(ptr_id, ...) は ptr_id 側でIDが分離されている。
		// labelへ "##index" を付けると、この環境のImGuiでは表示文字として出てしまい、
		// Entity名が "player##10" のように壊れて見える。
		const float labelAvailable = (std::max)(
			32.0f,
			ImGui::GetContentRegionAvail().x - ImGui::GetTreeNodeToLabelSpacing() - ImGui::GetStyle().FramePadding.x * 2.0f);
		const bool labelClipped = ImGui::CalcTextSize(label.c_str()).x > labelAvailable;
		const bool opened = ImGui::TreeNodeEx((void*)(uintptr_t)id, flags, "%s", label.c_str());
		const bool nodeHovered = ImGui::IsItemHovered();

		if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && self)
		{
			SelectEcsFromTree(self, n.e, false, selectionAnchor, visibleOrderCurrent, visibleOrderPrevious);
		}
		else if (ImGui::IsItemClicked(ImGuiMouseButton_Right) && self)
		{
			SelectEcsFromTree(self, n.e, true, selectionAnchor, visibleOrderCurrent, visibleOrderPrevious);
		}

		// BeginPopupContextItem に固定IDを渡すと、同じフレームに表示されている全Entityの
		// 右クリックメニューが同一IDになり、親子ツリーを閉じた状態などで複数メニューが
		// 同時に開いたように描画される。TreeNodeEx の item ID は Entity ごとに分離済みなので、
		// nullptr を使って直前のTreeNodeのIDをそのまま使う。
		if (ImGui::BeginPopupContextItem())
		{
			DrawEcsContextMenuContents_Tree(world, scene, all, n.e, self, hasChild, nodeNameSnapshot);
			ImGui::EndPopup();
		}

		if (ImGui::BeginDragDropSource())
		{
			EcsDragPayload_Tree payload{};
			payload.entity = n.e;
			payload.scene = scene;
			payload.sceneSerial = SceneManager::Instance().GetSceneChangeSerial();
			ImGui::SetDragDropPayload("DND_ECS", &payload, sizeof(payload));
			const std::string& nm = nodeNameSnapshot;
			ImGui::Text("%s", nm.empty() ? "(unnamed entity)" : nm.c_str());
			ImGui::EndDragDropSource();
		}

		if (ImGui::BeginDragDropTarget())
		{
			if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("DND_ECS"))
			{
				if (payload->DataSize == static_cast<int>(sizeof(EcsDragPayload_Tree)))
				{
					const auto& drag = *static_cast<const EcsDragPayload_Tree*>(payload->Data);
					if (IsCurrentDragPayload_Tree(drag, scene) &&
						ReparentKeepWorldAndCenter_Tree(scene, world, all, drag.entity, n.e, false, "Reparent ECS Object"))
					{
						if (self) self->MarkHierarchyDirty();
						GetEcsLibraryUiState_Tree().status = "Changed ECS object parent.";
					}
				}
			}
			ImGui::EndDragDropTarget();
		}

		if (nodeHovered && labelClipped && !ImGui::IsMouseDragging(ImGuiMouseButton_Left))
		{
			DrawClippedTreeLabelTooltip_Tree(label);
		}

		if (opened)
		{
			// hasChild は実データからの補完も含むため、children表にないケースでは
			// itChild を参照しない。次フレームの BuildHierarchy で揃える。
			if (hasVisibleChild)
			{
				for (auto& c : itChild->second)
				{
					DrawNodeRecursive(world, scene, all, c, self, children, n.e, false, selectionAnchor, visibleOrderCurrent, visibleOrderPrevious);
				}
			}
			ImGui::TreePop();
		}
	}
}


void ECSObjectTree::Init()
{
	// sv
}

void ECSObjectTree::PreDraw()
{
	// UI 更新。
}

void ECSObjectTree::DrawContextMenuContents(ECS::Entity e)
{
	auto& ui = GetEcsLibraryUiState_Tree();
	SyncPendingTreeActionsScene_Tree(ui);

	BaseScene* scene = SceneManager::Instance().GetCurrentScene();
	if (!scene)
	{
		ImGui::TextDisabled("シーンを利用できません。");
		return;
	}

	ECS::World& world = scene->GetECS();
	auto& all = scene->GetECSGameObjects();
	if (!e.IsValid() || !world.IsAlive(e))
	{
		ImGui::TextDisabled("選択中のECS Entityは既に存在しません。");
		return;
	}

	SetSelected(e);
	const bool hasChild = HasECSChildFromWorld_Tree(world, all, e);
	const std::string entityName = GetEntityNameForSave_Tree(all, e);
	DrawEcsContextMenuContents_Tree(world, scene, all, e, this, hasChild, entityName);

	// Viewportメニューはツリー再帰描画中ではないため、予約操作をこの場で安全に反映できる。
	// Object Treeウィンドウが閉じていてもDelete/Detachが確実に実行される。
	ProcessPendingTreeActions_Tree(world, all, this, ui);
}

namespace
{
	// ライブラリのルートの下に保存用サブフォルダを作る。結果は ui.status に書く。
	void CreateLibrarySubfolder_Tree(EcsLibraryUiState_Tree& ui)
	{
		const std::string sub = SanitizeEcsObjectSubfolder_Tree(ui.librarySubfolder);
		if (sub.empty())
		{
			ui.status = "Create folder failed: subfolder name is empty.";
			return;
		}

		std::string rootFolder = TrimSpacesAndQuotes_Tree(ui.libraryFolder);
		if (rootFolder.empty()) rootFolder = "Data/Save/ECSObjects";
		std::filesystem::path folderPath = MakeFilesystemPath_Tree(rootFolder);
		folderPath /= MakeFilesystemPath_Tree(sub);
		std::error_code folderEc;
		if (std::filesystem::create_directories(folderPath, folderEc) || (!folderEc && std::filesystem::is_directory(folderPath, folderEc)))
		{
			ui.needRefresh = true;
			ui.status = "Created/selected library subfolder: " + sub;
		}
		else
		{
			ui.status = "Create folder failed: " + sub;
		}
	}
}

void ECSObjectTree::DrawUI()
{
	auto& ui = GetEcsLibraryUiState_Tree();
	SyncPendingTreeActionsScene_Tree(ui);

	BaseScene* scene = SceneManager::Instance().GetCurrentScene();
	ResetSelectionOnSceneChange(scene);

	// 初回表示時の横幅を広めにし、細すぎるレイアウトになりにくくする。
	// Dock中でもスプリッタ操作時の最小幅として効くため、Entity名や検索欄が潰れにくい。
	ImGui::SetNextWindowSize(ImVec2(520.0f, 680.0f), ImGuiCond_FirstUseEver);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(420.0f, 260.0f));
	const bool windowVisible = ImGui::Begin("オブジェクトツリー（ECS）###Object Tree (ECS)");
	ImGui::PopStyleVar();
	if (!windowVisible)
	{
		ImGui::End();
		return;
	}
	if (!scene)
	{
		ImGui::Text("シーン: なし");
		ImGui::End();
		return;
	}

	ECS::World& world = scene->GetECS();
	auto& all = scene->GetECSGameObjects();
	DropDeadSelection(world);

	// 前フレーム末などに残った予約操作があれば、ツリー構築前に必ず反映する。
	// これにより、Detach/Delete後のImGuiツリーが古いchildren表で描かれ続けることを防ぐ。
	ProcessPendingTreeActions_Tree(world, all, this, ui);

	if (EditorSelection::GetSelectionCount() > 0 && IsDeleteShortcutPressed_EcsTree())
	{
		DeleteAllSelectedFromEcsTree(scene, this, &ui);
	}

	if (ImGui::Button("Entityを追加###Add Entity"))
	{
		AddNewEntity(scene);
	}
	ImGui::SameLine();
	ImGui::TextDisabled("右クリック: メニュー / ドラッグ: 親子付け / Del: 選択を削除");
	DrawWindowContextMenu(scene);

	if (ImGui::CollapsingHeader("ECSオブジェクトライブラリ・保存／読み込み###ECS Object Library / Save & Load"))
	{
		DrawLibrarySection(scene, world, all);
	}

	ImGui::Separator();
	ImGui::SetNextItemWidth(-1.0f);
	if (ImGui::InputTextWithHint("##ecs_tree_filter", "Search ECS Object", m_treeFilter, IM_ARRAYSIZE(m_treeFilter)))
	{
		// 表示順が変わるので、Shift 範囲選択の起点を捨てる。
		m_selectionAnchor = {};
		m_visibleOrderCurrent.clear();
		m_visibleOrderPrevious.clear();
	}

	BuildHierarchy(world, all, m_roots, m_children, m_indexMap);
	DrawSelectionSummary(scene, world, all);
	DrawTreeBody(scene, world, all);

	ProcessPendingTreeActions_Tree(world, all, this, ui);

	ImGui::End();
}

void ECSObjectTree::ResetSelectionOnSceneChange(BaseScene* scene)
{
	const uint64_t sceneSerial = SceneManager::Instance().GetSceneChangeSerial();
	if (m_selectionScene != scene || m_selectionSceneSerial != sceneSerial)
	{
		m_selectionScene = scene;
		m_selectionSceneSerial = sceneSerial;
		m_selectionAnchor = {};
		m_visibleOrderCurrent.clear();
		m_visibleOrderPrevious.clear();
		ClearSelected();
		m_parentPivotScene = nullptr;
	}
	// Object Treeウィンドウを折りたたんでいても、EditorでSceneを初めて扱う時に
	// 保存済みの空親ピボットを一度だけ正規化する。
	if (scene && !ImGuiManager::Instance().GetPlayMode() && m_parentPivotScene != scene)
	{
		CenterExistingUndrawnParents_Tree(scene->GetECS(), scene->GetECSGameObjects());
		m_parentPivotScene = scene;
	}
}

void ECSObjectTree::DropDeadSelection(ECS::World& world)
{
	if (m_hasSelected && (!m_selected.IsValid() || !world.IsAlive(m_selected)))
	{
		EditorSelection::ClearIfSelected(m_selected);
		ClearSelected();
	}
	if (m_selectionAnchor.IsValid() && !world.IsAlive(m_selectionAnchor))
	{
		m_selectionAnchor = {};
	}
}

void ECSObjectTree::AddNewEntity(BaseScene* scene)
{
	auto& obj = scene->CreateECSGameObject("New Entity");
	if (!obj.Has<ECS::TransformComponent>())
	{
		obj.Add<ECS::TransformComponent>();
	}
	SetSelected(obj.Handle());
	EditorSelection::SelectEcs(obj.Handle());
	EditorUndoRedo::Instance().RecordECSObjectCreated(obj.Handle(), true);
	GetEcsLibraryUiState_Tree().status = "Added new ECS entity.";
}

void ECSObjectTree::LoadLibraryObject(BaseScene* scene, const std::string& path, const char* loadedStatus)
{
	auto& ui = GetEcsLibraryUiState_Tree();
	if (auto* restored = scene->LoadECSObjectJsonFile(path))
	{
		SetSelected(restored->Handle());
		EditorSelection::SelectEcs(restored->Handle());
		EditorUndoRedo::Instance().RecordECSObjectCreated(restored->Handle(), true, "Load ECS Object From Library");
		ui.status = loadedStatus;
	}
	else
	{
		ui.status = "Load failed.";
	}
}

void ECSObjectTree::DrawWindowContextMenu(BaseScene* scene)
{
	if (!ImGui::BeginPopupContextWindow("##ecs_tree_window_ctx"))
		return;

	auto& ui = GetEcsLibraryUiState_Tree();
	if (ImGui::MenuItem("Entityを追加###Add Entity"))
	{
		AddNewEntity(scene);
	}
	if (ImGui::MenuItem("ライブラリを更新###Refresh Library"))
	{
		ui.needRefresh = true;
	}
	ImGui::MenuItem("子も含めて複製###Duplicate With Children", nullptr, &ui.duplicateWithChildren);
	ImGui::MenuItem("子も含めて保存###Save With Children", nullptr, &ui.librarySaveWithChildren);

	const bool canLoadSelected = (ui.selectedIndex >= 0 && ui.selectedIndex < static_cast<int>(ui.paths.size()));
	if (ImGui::MenuItem("選択したライブラリのオブジェクトを新規読み込み###Load Selected Library Object As New", nullptr, false, canLoadSelected))
	{
		LoadLibraryObject(scene, ui.paths[ui.selectedIndex], "Loaded selected library object.");
	}
	ImGui::EndPopup();
}

void ECSObjectTree::DrawLibrarySection(BaseScene* scene, ECS::World& world, std::vector<ECS::ECSObject>& all)
{
	auto& ui = GetEcsLibraryUiState_Tree();
	if (ImGui::InputText("ライブラリフォルダー###Library Folder", ui.libraryFolder, IM_ARRAYSIZE(ui.libraryFolder)))
	{
		ui.needRefresh = true;
	}
	ImGui::SameLine();
	if (ImGui::SmallButton("更新###Refresh"))
	{
		ui.needRefresh = true;
	}
	if (ui.needRefresh)
	{
		RefreshLibraryListPreserveSelection_Tree(ui);
	}

	ImGui::SetNextItemWidth(220.0f);
	ImGui::InputTextWithHint("保存先サブフォルダー###Save Subfolder", "例: Weapons/Swords", ui.librarySubfolder, IM_ARRAYSIZE(ui.librarySubfolder));
	ImGui::SameLine();
	if (ImGui::SmallButton("フォルダーを作成###Create Folder"))
	{
		CreateLibrarySubfolder_Tree(ui);
	}
	ImGui::TextDisabled("サブフォルダーも再帰的に探索します。空欄ならライブラリのルートへ保存します。");

	ImGui::Checkbox("子も含めて複製###Duplicate With Children", &ui.duplicateWithChildren);
	ImGui::SameLine();
	ImGui::Checkbox("子も含めて保存###Save With Children", &ui.librarySaveWithChildren);

	DrawLibrarySaveControls(scene, world, all);
	ImGui::Separator();
	DrawLibraryFileList(scene);

	if (!ui.status.empty())
	{
		ImGui::Separator();
		ImGui::TextWrapped("%s", ui.status.c_str());
	}
}

void ECSObjectTree::DrawLibrarySaveControls(BaseScene* scene, ECS::World& world, std::vector<ECS::ECSObject>& all)
{
	auto& ui = GetEcsLibraryUiState_Tree();
	if (!m_hasSelected || !m_selected.IsValid() || !world.IsAlive(m_selected))
	{
		ImGui::TextDisabled("保存するECSオブジェクトをツリーで選択してください。");
		return;
	}

	ImGui::Text("Save 対象: (%u,%u)", m_selected.index, m_selected.generation);
	ImGui::InputText("保存ファイル名###Save File Name", ui.librarySaveName, IM_ARRAYSIZE(ui.librarySaveName));
	ImGui::SameLine();
	if (ImGui::SmallButton("選択名を使用###Use Selected Name"))
	{
		CopyToCharBuffer_Tree(ui.librarySaveName, IM_ARRAYSIZE(ui.librarySaveName), GetEntityNameForSave_Tree(all, m_selected));
	}

	// 保存名が空なら Entity 名で保存する。
	std::string resolvedSaveName = TrimSpacesAndQuotes_Tree(ui.librarySaveName);
	if (resolvedSaveName.empty())
	{
		resolvedSaveName = GetEntityNameForSave_Tree(all, m_selected);
	}
	const std::string resolvedSavePath = BuildEcsObjectLibraryPath_Tree(ui.libraryFolder, ui.librarySubfolder, resolvedSaveName.c_str());
	ImGui::TextWrapped("保存パス: %s", resolvedSavePath.c_str());

	if (ImGui::Button("選択項目をライブラリへ保存###Save Selected To Library"))
	{
		if (TrimSpacesAndQuotes_Tree(ui.librarySaveName).empty())
		{
			CopyToCharBuffer_Tree(ui.librarySaveName, IM_ARRAYSIZE(ui.librarySaveName), resolvedSaveName);
		}
		if (scene->SaveECSObjectJsonFile(m_selected, resolvedSavePath, ui.librarySaveWithChildren))
		{
			ui.needRefresh = true;
			ui.status = "Saved selected ECS object.";
		}
		else
		{
			ui.status = "Save failed.";
		}
	}
}

void ECSObjectTree::DrawLibraryFileList(BaseScene* scene)
{
	auto& ui = GetEcsLibraryUiState_Tree();
	ImGui::InputText("ファイルを絞り込む###Filter Files", ui.libraryFilter, IM_ARRAYSIZE(ui.libraryFilter));

	ImGui::BeginChild("##ecs_library_files", ImVec2(0.0f, 170.0f), true);
	if (ui.labels.empty())
	{
		ImGui::TextUnformatted("（JSONファイルがありません）");
	}
	else
	{
		bool anyVisible = false;
		for (int i = 0; i < static_cast<int>(ui.labels.size()); ++i)
		{
			if (!ContainsCaseInsensitive_Tree(ui.labels[i], ui.libraryFilter))
				continue;

			anyVisible = true;
			if (ImGui::Selectable(ui.labels[i].c_str(), i == ui.selectedIndex))
			{
				ui.selectedIndex = i;
			}
			if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
			{
				LoadLibraryObject(scene, ui.paths[i], "Loaded library object.");
			}
			if (ImGui::BeginPopupContextItem())
			{
				if (ImGui::MenuItem("新規として読み込む###Load As New"))
				{
					LoadLibraryObject(scene, ui.paths[i], "Loaded library object.");
				}
				if (ImGui::MenuItem("ファイル名を保存名に使用###Use File Name For Save Name"))
				{
					CopyToCharBuffer_Tree(ui.librarySaveName, IM_ARRAYSIZE(ui.librarySaveName), ui.labels[i]);
				}
				ImGui::EndPopup();
			}
		}
		if (!anyVisible)
		{
			ImGui::TextUnformatted("（条件に一致するファイルがありません）");
		}
	}
	ImGui::EndChild();

	const bool hasLibrarySelection = (ui.selectedIndex >= 0 && ui.selectedIndex < static_cast<int>(ui.paths.size()));
	if (!hasLibrarySelection)
	{
		ImGui::TextDisabled("読み込む保存済みオブジェクトファイルを選択してください。");
		return;
	}
	ImGui::TextWrapped("選択中 File: %s", ui.paths[ui.selectedIndex].c_str());
	if (ImGui::Button("選択項目を新規として読み込む###Load Selected As New"))
	{
		LoadLibraryObject(scene, ui.paths[ui.selectedIndex], "Loaded selected library object.");
	}
}

void ECSObjectTree::DrawSelectionSummary(BaseScene* scene, ECS::World& world, std::vector<ECS::ECSObject>& all)
{
	// 下部に大きな選択詳細エリアを予約すると、Entity数が少ない時に空白が目立つ。
	// 選択情報と削除/親解除ボタンはツリー上部の1〜2行へ寄せ、ツリー本体を残り全体へ広げる。
	const size_t selectedCount = EditorSelection::GetSelectionCount();
	if (selectedCount == 0)
	{
		ImGui::TextDisabled("選択なし");
		return;
	}

	auto& ui = GetEcsLibraryUiState_Tree();
	ImGui::Text("選択中: %dオブジェクト", static_cast<int>(selectedCount));
	const bool selectedAlive =
		m_hasSelected &&
		m_selected.IsValid() &&
		world.IsAlive(m_selected) &&
		EditorSelection::IsEcsSelected(m_selected);
	const bool singleEntitySelected = selectedCount == 1 && !EditorSelection::HasEcsBatchInstance();

	ImGui::SameLine();
	if (ImGui::SmallButton("選択項目を削除###Delete Selected"))
	{
		DeleteAllSelectedFromEcsTree(scene, this, &ui);
	}

	if (selectedAlive)
	{
		const bool isPrimary =
			EditorSelection::GetKind() == EditorSelection::Kind::ECS &&
			EditorSelection::GetEcs() == m_selected;
		ImGui::SameLine();
		ImGui::TextDisabled("%s: (%u,%u)",
			isPrimary ? "Primary" : "Selected ECS",
			m_selected.index, m_selected.generation);

		if (singleEntitySelected && HasECSChildFromWorld_Tree(world, all, m_selected))
		{
			ImGui::SameLine();
			if (ImGui::SmallButton("子も含めて削除###Delete With Children"))
			{
				ui.pendingDelete = true;
				ui.pendingDeleteWithChildren = true;
				ui.pendingDeleteEntity = m_selected;
			}
		}

		if (!EditorSelection::HasEcsBatchInstance())
		{
			if (auto* tr = world.Get<ECS::TransformComponent>(m_selected))
			{
				if (selectedCount == 1 && tr->hasParent && world.IsAlive(tr->parent))
				{
					ImGui::SameLine();
					if (ImGui::SmallButton("切り離す###Detach"))
					{
						ui.pendingDetach = true;
						ui.pendingDetachEntity = m_selected;
					}
				}
				ImGui::TextDisabled("ワールド位置: %.2f, %.2f, %.2f", tr->world._41, tr->world._42, tr->world._43);
			}
		}
	}
	ImGui::TextDisabled("Shift＋クリック: 範囲選択 / Ctrl＋クリック: 追加・解除");
}

void ECSObjectTree::DrawTreeBody(BaseScene* scene, ECS::World& world, std::vector<ECS::ECSObject>& all)
{
	m_visibleOrderCurrent.clear();
	const float treeAvailableWidth = ImGui::GetContentRegionAvail().x;
	const float treeRequiredWidth = MeasureTreeContentWidth_Tree(world, all, m_roots, m_children, m_treeFilter);
	if (treeRequiredWidth > treeAvailableWidth)
	{
		ImGui::SetNextWindowContentSize(ImVec2(treeRequiredWidth, 0.0f));
	}
	// BeginChild直後のScrollMaxXによる手動補正は行わない。
	// 内容幅が確定する前に補正すると、横スクロール操作が毎フレーム取り消される。
	ImGui::BeginChild("##ecs_tree_body", ImVec2(0.0f, 0.0f), true, ImGuiWindowFlags_HorizontalScrollbar);

	// ツリーの空白へドロップしたらルートへ外す。
	if (ImGui::BeginDragDropTarget())
	{
		if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("DND_ECS"))
		{
			if (payload->DataSize == static_cast<int>(sizeof(EcsDragPayload_Tree)))
			{
				const auto& drag = *static_cast<const EcsDragPayload_Tree*>(payload->Data);
				if (IsCurrentDragPayload_Tree(drag, scene) &&
					ReparentKeepWorldAndCenter_Tree(scene, world, all, drag.entity, {}, true, "Detach ECS Object Parent"))
				{
					MarkHierarchyDirty();
					GetEcsLibraryUiState_Tree().status = "Detached ECS object to root.";
				}
			}
		}
		ImGui::EndDragDropTarget();
	}

	if (m_treeFilter[0] != '\0')
	{
		DrawFilteredEntityList(world, all);
	}
	else
	{
		for (auto& r : m_roots)
		{
			DrawNodeRecursive(world, scene, all, r, this, m_children, {}, true, m_selectionAnchor, m_visibleOrderCurrent, m_visibleOrderPrevious);
		}
	}
	ImGui::EndChild();
	m_visibleOrderPrevious = m_visibleOrderCurrent;
}

// 検索中は階層を使わず、名前が一致した Entity を平らに並べる。
void ECSObjectTree::DrawFilteredEntityList(ECS::World& world, std::vector<ECS::ECSObject>& all)
{
	int visible = 0;
	for (auto& object : all)
	{
		if (!object.IsValid()) continue;
		const Entity e = object.Handle();
		if (!world.IsAlive(e)) continue;

		std::string name = Utf8StringUtil::NormalizeUtf8(object.GetName());
		if (name.empty())
		{
			name = "Entity(" + std::to_string(e.index) + "," + std::to_string(e.generation) + ")";
		}
		if (!ContainsCaseInsensitive_Tree(name, m_treeFilter)) continue;
		++visible;
		m_visibleOrderCurrent.push_back(e);

		const uint64_t id = MakeImGuiId(e);
		ImGui::PushID((void*)(uintptr_t)id);
		if (ImGui::Selectable(name.c_str(), EditorSelection::IsEcsSelected(e)))
		{
			SelectEcsFromTree(this, e, false, m_selectionAnchor, m_visibleOrderCurrent, m_visibleOrderPrevious);
		}
		const bool clipped = ImGui::CalcTextSize(name.c_str()).x >
			(ImGui::GetItemRectSize().x - ImGui::GetStyle().FramePadding.x * 2.0f);
		if (clipped && ImGui::IsItemHovered() && !ImGui::IsMouseDragging(ImGuiMouseButton_Left))
		{
			DrawClippedTreeLabelTooltip_Tree(name);
		}
		ImGui::PopID();
	}
	if (visible == 0) ImGui::TextDisabled("一致するECSオブジェクトはありません。");
}
