#include "Pch.h"
#include "Editor/NodeGraph/NodeGraphEditor.h"

#include <imgui_stdlib.h>

#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Framework/NodeGraph/NodeGraphNodeTypes.h"
#include "Framework/NodeGraph/NodeGraphTargetRegistry.h"
#include "Editor/Selection/EditorSelection.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/Core/ProjectSettingsBridge.h"

namespace Debug::NodeGraph
{
	namespace
	{
		struct KeyChoice
		{
			const char* label;
			int code;
		};

		constexpr KeyChoice kKeyChoices[] =
		{
			{ "Esc", 0x1B },
			{ "Up", 0x26 },
			{ "Down", 0x28 },
			{ "Left", 0x25 },
			{ "Right", 0x27 },
			{ "Enter", 0x0D },
			{ "Space", 0x20 },
			{ "Shift", 0x10 },
			{ "Ctrl", 0x11 },
			{ "0", '0' }, { "1", '1' }, { "2", '2' }, { "3", '3' }, { "4", '4' },
			{ "5", '5' }, { "6", '6' }, { "7", '7' }, { "8", '8' }, { "9", '9' },
			{ "Num 0", 0x60 }, { "Num 1", 0x61 }, { "Num 2", 0x62 }, { "Num 3", 0x63 }, { "Num 4", 0x64 },
			{ "Num 5", 0x65 }, { "Num 6", 0x66 }, { "Num 7", 0x67 }, { "Num 8", 0x68 }, { "Num 9", 0x69 },
			{ "A", 'A' }, { "B", 'B' }, { "C", 'C' }, { "D", 'D' },
			{ "E", 'E' }, { "F", 'F' }, { "G", 'G' }, { "H", 'H' },
			{ "I", 'I' }, { "J", 'J' }, { "K", 'K' }, { "L", 'L' },
			{ "M", 'M' }, { "N", 'N' }, { "O", 'O' }, { "P", 'P' },
			{ "Q", 'Q' }, { "R", 'R' }, { "S", 'S' }, { "T", 'T' },
			{ "U", 'U' }, { "V", 'V' }, { "W", 'W' }, { "X", 'X' },
			{ "Y", 'Y' }, { "Z", 'Z' },
		};

		constexpr float kCanvasZoomMin = 0.45f;
		constexpr float kCanvasZoomMax = 2.50f;
		constexpr float kCanvasZoomDefault = 1.00f;

		float s_canvasZoom = kCanvasZoomDefault;
		ImVec2 s_canvasPan(0.0f, 0.0f);
		ImVec2 s_lastVisibleGraphCenter(48.0f, 84.0f);
		bool s_hasVisibleGraphCenter = false;
		bool s_openLargeNodeGraphWindow = false;
		ECS::Entity s_nodeGraphEditorOverrideEntity{};

		struct CanvasInteractionState
		{
			int pendingLinkFromId = -1;
			int pinDragBlockNodeId = -1;
			bool pendingLinkIsMouseDown = false;
			bool pendingLinkMoved = false;
			bool pendingLinkFromSecondaryOutput = false;
			int pendingLinkOutputIndex = 0;
			ImVec2 pendingLinkStartMouse = ImVec2(0.0f, 0.0f);
			ImGuiID pendingLinkOwnerCanvasId = 0;
			ImGuiID panningOwnerCanvasId = 0;
		};

		CanvasInteractionState s_canvasInteraction;

		void ResetCanvasInteraction()
		{
			s_canvasInteraction = CanvasInteractionState{};
		}

		const char* KeyLabel(int code)
		{
			for (const auto& key : kKeyChoices)
			{
				if (key.code == code) return key.label;
			}
			return "Custom";
		}

		const char* KeyModeLabel(KeyMode mode)
		{
			switch (mode)
			{
			case KeyMode::Pressed: return "押した瞬間";
			case KeyMode::Down: return "押している間";
			case KeyMode::Released: return "離した瞬間";
			default: return "不明";
			}
		}

		const char* NodeKindLabel(NodeKind kind)
		{
			switch (kind)
			{
			case NodeKind::KeyInput: return "入力イベント";
			case NodeKind::PlaySound2D: return "Sound Cue再生 2D（旧）";
			case NodeKind::PlaySound3D: return "Sound Cue再生 3D（旧）";
			case NodeKind::StopAllSounds: return "Sound Cue全停止（旧）";
			case NodeKind::MoveTransform: return "移動（旧）";
			case NodeKind::Log: return "ログ / コメント";
			case NodeKind::Function: return "登録関数";
			case NodeKind::ProgramSignal: return "プログラムイベント";
			case NodeKind::Comment: return "コメント（旧）";
			default: return "不明";
			}
		}

		// ---- ノード種類 (カテゴリ) の表示 ----
		// 種類の判定そのものは Framework/NodeGraph/NodeGraphNodeTypes で行い、ここでは色と表示名だけを決める。

		struct NodeTypeView
		{
			NodeCategory category = NodeCategory::Other;
			std::string registryCategory; // 登録関数 / コード側イベントのカテゴリ名
			std::string displayName;      // 登録関数 / コード側イベントの表示名
		};

		NodeTypeView GetNodeTypeView(const NodeGraphNode& node)
		{
			NodeTypeView view;
			if (node.kind == NodeKind::Function)
			{
				const auto entry = NodeGraphFunctionRegistry::Instance().Find(node.functionKey);
				view.registryCategory = entry.category;
				view.displayName = entry.displayName.empty() ? node.functionKey : entry.displayName;
			}
			else if (node.kind == NodeKind::ProgramSignal)
			{
				const auto entry = NodeGraphSignalRegistry::Instance().Find(node.signalKey);
				view.registryCategory = entry.category;
				view.displayName = entry.displayName.empty() ? node.signalKey : entry.displayName;
			}
			view.category = GetNodeTypeSchema(node, view.registryCategory).category;
			return view;
		}

		ImU32 CategoryColor(NodeCategory category, int alpha = 255)
		{
			const NodeCategoryInfo& info = GetNodeCategoryInfo(category);
			return IM_COL32(info.r, info.g, info.b, alpha);
		}

		// メニュー文字用。カテゴリ色を白へ寄せて、暗い背景でも読めるようにする。
		ImVec4 CategoryTextColor(NodeCategory category)
		{
			const NodeCategoryInfo& info = GetNodeCategoryInfo(category);
			auto lift = [](uint8_t v) { return (static_cast<float>(v) / 255.0f) * 0.55f + 0.45f; };
			return ImVec4(lift(info.r), lift(info.g), lift(info.b), 1.0f);
		}

		bool IsStartEventNode(const NodeGraphNode& node)
		{
			return node.kind == NodeKind::KeyInput || node.kind == NodeKind::ProgramSignal;
		}

		bool IsBranchFunctionNode(const NodeGraphNode& node)
		{
			if (node.kind != NodeKind::Function) return false;
			return node.functionKey == "Flow.Branch";
		}

		bool IsForLoopFunctionNode(const NodeGraphNode& node)
		{
			return node.kind == NodeKind::Function && node.functionKey == "Flow.ForLoop";
		}

		bool IsWhileLoopFunctionNode(const NodeGraphNode& node)
		{
			return node.kind == NodeKind::Function && node.functionKey == "Flow.WhileLoop";
		}

		bool IsSequence2FunctionNode(const NodeGraphNode& node)
		{
			return node.kind == NodeKind::Function && node.functionKey == "Flow.Sequence2";
		}

		bool IsSequenceNFunctionNode(const NodeGraphNode& node)
		{
			return node.kind == NodeKind::Function && node.functionKey == "Flow.Sequence";
		}

		bool IsSwitchIntFunctionNode(const NodeGraphNode& node)
		{
			return node.kind == NodeKind::Function && node.functionKey == "Flow.SwitchInt";
		}

		bool IsSwitchStringFunctionNode(const NodeGraphNode& node)
		{
			return node.kind == NodeKind::Function && node.functionKey == "Flow.SwitchString";
		}

		bool IsSwitchFunctionNode(const NodeGraphNode& node)
		{
			return IsSwitchIntFunctionNode(node) || IsSwitchStringFunctionNode(node);
		}

		bool IsCsvSettingsFunctionNode(const NodeGraphNode& node)
		{
			return node.kind == NodeKind::Function && node.functionKey == "CSV.Settings";
		}

		bool HasSecondOutputFunctionNode(const NodeGraphNode& node)
		{
			return IsBranchFunctionNode(node)
				|| IsForLoopFunctionNode(node)
				|| IsWhileLoopFunctionNode(node)
				|| IsSequence2FunctionNode(node)
				|| IsSequenceNFunctionNode(node)
				|| IsSwitchFunctionNode(node)
				|| IsCsvSettingsFunctionNode(node);
		}

		int GetOutputCount(const NodeGraphNode& node)
		{
			if (IsSwitchFunctionNode(node)) return std::clamp(static_cast<int>(node.switchCaseValues.size()) + 1, 2, 8);
			if (IsSequenceNFunctionNode(node)) return std::clamp(node.flowOutputCount, 2, 8);
			return HasSecondOutputFunctionNode(node) ? 2 : 1;
		}

		int GetOutputId(const NodeGraphNode& node, int outputIndex)
		{
			if (outputIndex == 0) return node.nextId;
			if (outputIndex == 1) return node.falseNextId;
			const int extraIndex = outputIndex - 2;
			if (extraIndex >= 0 && extraIndex < static_cast<int>(node.extraNextIds.size()))
			{
				return node.extraNextIds[static_cast<size_t>(extraIndex)];
			}
			return -1;
		}

		void SetOutputId(NodeGraphNode& node, int outputIndex, int targetId)
		{
			if (outputIndex == 0) { node.nextId = targetId; return; }
			if (outputIndex == 1) { node.falseNextId = targetId; return; }
			const int extraIndex = outputIndex - 2;
			if (extraIndex < 0) return;
			if (static_cast<int>(node.extraNextIds.size()) <= extraIndex)
			{
				node.extraNextIds.resize(static_cast<size_t>(extraIndex + 1), -1);
			}
			node.extraNextIds[static_cast<size_t>(extraIndex)] = targetId;
		}

		const char* PrimaryOutputLabel(const NodeGraphNode& node);
		const char* SecondaryOutputLabel(const NodeGraphNode& node);

		std::string OutputLabel(const NodeGraphNode& node, int outputIndex)
		{
			if (IsSwitchFunctionNode(node))
			{
				if (outputIndex >= 0 && outputIndex < static_cast<int>(node.switchCaseValues.size()))
				{
					return std::string("Case ") + std::to_string(outputIndex) + ": " + node.switchCaseValues[static_cast<size_t>(outputIndex)];
				}
				return node.switchDefaultLabel.empty() ? std::string("Default") : node.switchDefaultLabel;
			}
			if (IsSequenceNFunctionNode(node)) return std::string("Out") + std::to_string(outputIndex);
			if (outputIndex == 0) return PrimaryOutputLabel(node);
			if (outputIndex == 1) return SecondaryOutputLabel(node);
			return std::string("Out") + std::to_string(outputIndex);
		}

		const char* PrimaryOutputLabel(const NodeGraphNode& node)
		{
			if (IsBranchFunctionNode(node)) return "TRUE";
			if (IsCsvSettingsFunctionNode(node)) return "TRUE/OK";
			if (IsForLoopFunctionNode(node) || IsWhileLoopFunctionNode(node)) return "LOOP";
			if (IsSequence2FunctionNode(node)) return "A";
			return "OUT";
		}

		const char* SecondaryOutputLabel(const NodeGraphNode& node)
		{
			if (IsBranchFunctionNode(node)) return "FALSE";
			if (IsCsvSettingsFunctionNode(node)) return "FALSE/FAIL";
			if (IsForLoopFunctionNode(node) || IsWhileLoopFunctionNode(node)) return "DONE";
			if (IsSequence2FunctionNode(node)) return "B";
			return "OUT2";
		}

		bool CanReceiveInput(const NodeGraphNode& node)
		{
			// KeyInput / ProgramSignal は開始地点専用。
			// 途中に接続できると、Hover In から別イベントへ素通りしてしまう。
			return !IsStartEventNode(node);
		}

		ImVec2 GetNodeSize(const NodeGraphNode& node)
		{
			switch (node.kind)
			{
			case NodeKind::KeyInput: return ImVec2(210.0f, 96.0f);
			case NodeKind::MoveTransform: return ImVec2(210.0f, 96.0f);
			case NodeKind::PlaySound2D:
			case NodeKind::PlaySound3D: return ImVec2(240.0f, 100.0f);
			case NodeKind::Function: return HasSecondOutputFunctionNode(node) ? ImVec2(280.0f, std::max(128.0f, 78.0f + static_cast<float>(GetOutputCount(node)) * 24.0f)) : ImVec2(240.0f, 104.0f);
			case NodeKind::ProgramSignal: return ImVec2(250.0f, 96.0f);
			case NodeKind::StopAllSounds: return ImVec2(210.0f, 76.0f);
			case NodeKind::Log: return ImVec2(230.0f, 96.0f);
			case NodeKind::Comment: return ImVec2(230.0f, 96.0f);
			default: return ImVec2(190.0f, 72.0f);
			}
		}

		ImVec2 GetNodeSize(const NodeGraphNode& node, float zoom)
		{
			const ImVec2 size = GetNodeSize(node);
			return ImVec2(size.x * zoom, size.y * zoom);
		}

		ImVec2 ToCanvasPoint(const ImVec2& origin, float x, float y, float zoom)
		{
			return ImVec2(origin.x + x * zoom, origin.y + y * zoom);
		}

		ImVec2 NodeInputPoint(const NodeGraphNode& node, const ImVec2& base, float zoom)
		{
			const ImVec2 size = GetNodeSize(node, zoom);
			const ImVec2 nodeMin = ToCanvasPoint(base, node.x, node.y, zoom);
			return ImVec2(nodeMin.x, nodeMin.y + size.y * 0.5f);
		}

		ImVec2 NodeOutputPointByIndex(const NodeGraphNode& node, const ImVec2& base, float zoom, int outputIndex)
		{
			const ImVec2 size = GetNodeSize(node, zoom);
			const ImVec2 nodeMin = ToCanvasPoint(base, node.x, node.y, zoom);
			const int count = GetOutputCount(node);
			float yRate = 0.5f;
			if (count > 1)
			{
				const float first = 0.34f;
				const float last = 0.78f;
				yRate = first + (last - first) * (static_cast<float>(outputIndex) / static_cast<float>(std::max(1, count - 1)));
			}
			return ImVec2(nodeMin.x + size.x, nodeMin.y + size.y * yRate);
		}

		ImVec2 NodeOutputPoint(const NodeGraphNode& node, const ImVec2& base, float zoom)
		{
			return NodeOutputPointByIndex(node, base, zoom, 0);
		}

		ImVec2 NodeFalseOutputPoint(const NodeGraphNode& node, const ImVec2& base, float zoom)
		{
			return NodeOutputPointByIndex(node, base, zoom, 1);
		}

		ImVec2 ScaledOffset(float x, float y, float zoom)
		{
			return ImVec2(x * zoom, y * zoom);
		}

		int Utf8CharByteCount(unsigned char c)
		{
			if (c < 0x80) return 1;
			if ((c & 0xE0) == 0xC0) return 2;
			if ((c & 0xF0) == 0xE0) return 3;
			if ((c & 0xF8) == 0xF0) return 4;
			return 1;
		}

		std::string FitTextToWidth(const char* text, float maxWidth)
		{
			if (!text || !text[0] || maxWidth <= 1.0f) return std::string();

			const ImVec2 fullSize = ImGui::CalcTextSize(text);
			if (fullSize.x <= maxWidth) return std::string(text);

			const char* ellipsis = "...";
			const float ellipsisWidth = ImGui::CalcTextSize(ellipsis).x;
			if (maxWidth <= ellipsisWidth + 1.0f) return std::string();

			std::string fitted;
			const size_t length = std::strlen(text);
			size_t i = 0;
			while (i < length)
			{
				const unsigned char c = static_cast<unsigned char>(text[i]);
				const int charBytes = Utf8CharByteCount(c);
				if (i + static_cast<size_t>(charBytes) > length) break;

				std::string candidate = fitted;
				candidate.append(text + i, static_cast<size_t>(charBytes));
				candidate += ellipsis;

				if (ImGui::CalcTextSize(candidate.c_str()).x > maxWidth) break;
				fitted.append(text + i, static_cast<size_t>(charBytes));
				i += static_cast<size_t>(charBytes);
			}

			if (fitted.empty()) return std::string();
			fitted += ellipsis;
			return fitted;
		}

		void DrawTextScaled(ImDrawList* drawList, const ImVec2& pos, ImU32 color, const char* text, float zoom)
		{
			(void)zoom;
			if (!text || !text[0]) return;

			// Dear ImGui 1.92+ は AddText(font, size, ...) で現在のBakeサイズと違う
			// font size を渡すと、描画中にFontAtlasの追加Bake/Texture更新を要求する。
			// NodeGraphのCtrl+Wheelズームで毎フレーム別サイズを渡すと、
			// ImGui_ImplDX12_UpdateTexture() 経路に入り、文字が消える/灰色画面/停止の原因になる。
			// そのため、文字サイズ自体は現在のEditorフォントサイズのままにする。
			drawList->AddText(pos, color, text);
		}

		void DrawNodeText(ImDrawList* drawList, const ImVec2& pos, ImU32 color, const char* text, float zoom, const ImVec2& clipMin, const ImVec2& clipMax)
		{
			(void)zoom;
			if (!text || !text[0]) return;
			if (clipMax.x <= clipMin.x + 1.0f || clipMax.y <= clipMin.y + 1.0f) return;
			if (pos.y > clipMax.y || pos.y + ImGui::GetTextLineHeight() < clipMin.y) return;

			const float maxWidth = clipMax.x - pos.x;
			if (maxWidth <= 1.0f) return;

			const std::string fitted = FitTextToWidth(text, maxWidth);
			if (fitted.empty()) return;

			drawList->PushClipRect(clipMin, clipMax, true);
			drawList->AddText(pos, color, fitted.c_str());
			drawList->PopClipRect();
		}

		bool IsPointNear(const ImVec2& a, const ImVec2& b, float radius)
		{
			const float dx = a.x - b.x;
			const float dy = a.y - b.y;
			return (dx * dx + dy * dy) <= (radius * radius);
		}

		void DrawGrid(ImDrawList* drawList, const ImVec2& min, const ImVec2& max, float zoom, const ImVec2& pan)
		{
			const float grid = (std::max)(12.0f, 32.0f * zoom);
			const ImU32 color = IM_COL32(80, 80, 80, 55);

			float startX = min.x + std::fmod(pan.x, grid);
			float startY = min.y + std::fmod(pan.y, grid);
			if (startX > min.x) startX -= grid;
			if (startY > min.y) startY -= grid;

			for (float x = startX; x < max.x; x += grid)
			{
				drawList->AddLine(ImVec2(x, min.y), ImVec2(x, max.y), color);
			}
			for (float y = startY; y < max.y; y += grid)
			{
				drawList->AddLine(ImVec2(min.x, y), ImVec2(max.x, y), color);
			}
		}

		NodeGraphNode& AddNodeAtAutoPosition(NodeGraphData& graph, NodeKind kind)
		{
			// 新規ノードは、現在見えているキャンバス中央のグラフ座標へ生成する。
			// 以前の固定グリッド配置だと、パン/拡大編集後に画面外や遠い場所へ生成されていた。
			ImVec2 pos = s_hasVisibleGraphCenter ? s_lastVisibleGraphCenter : ImVec2(48.0f, 84.0f);
			if (!std::isfinite(pos.x) || !std::isfinite(pos.y))
			{
				pos = ImVec2(48.0f, 84.0f);
			}

			NodeGraphNode preview{};
			preview.kind = kind;
			const ImVec2 size = GetNodeSize(preview);
			pos.x -= size.x * 0.5f;
			pos.y -= size.y * 0.5f;
			return graph.AddNode(kind, pos.x, pos.y);
		}

		void AddFunctionNode(NodeGraphData& graph, const NodeGraphFunctionRegistry::Entry& entry)
		{
			NodeGraphNode& node = AddNodeAtAutoPosition(graph, NodeKind::Function);
			node.functionKey = entry.key;
			node.title = entry.displayName;
			node.message.clear();
			if (entry.configureNode) entry.configureNode(node);
		}

		bool HasProgramReceiveKey(const NodeGraphData& graph, const std::string& key)
		{
			if (key.empty()) return false;
			for (const auto& node : graph.nodes)
			{
				if (node.kind == NodeKind::ProgramSignal && node.signalKey == key) return true;
			}
			return false;
		}

		std::string MakeUniqueReceiveEventKey(const NodeGraphData& graph)
		{
			for (int i = 1; i < 10000; ++i)
			{
				char buffer[64]{};
				std::snprintf(buffer, sizeof(buffer), "Event%03d", i);
				if (!HasProgramReceiveKey(graph, buffer)) return std::string(buffer);
			}
			return "Event";
		}

		NodeGraphNode& AddReceiveEventNode(NodeGraphData& graph, const std::string& key = std::string(), const std::string& label = std::string())
		{
			NodeGraphNode& node = AddNodeAtAutoPosition(graph, NodeKind::ProgramSignal);
			node.signalKey = key.empty() ? MakeUniqueReceiveEventKey(graph) : key;
			node.title = label.empty() ? std::string("Register / Receive: ") + node.signalKey : label;
			return node;
		}

		void AddProgramSignalNode(NodeGraphData& graph, const NodeGraphSignalRegistry::Entry& entry)
		{
			NodeGraphNode& node = AddReceiveEventNode(graph, entry.key, entry.displayName.empty() ? entry.key : entry.displayName);
			if (!node.title.empty() && node.title.find("Receive") == std::string::npos && node.title.find("Register") == std::string::npos)
			{
				node.title = std::string("Register / Receive: ") + node.title;
			}
		}

		void BringNodeToFront(NodeGraphData& graph, int nodeId)
		{
			auto it = std::find_if(graph.nodes.begin(), graph.nodes.end(),
				[nodeId](const NodeGraphNode& node) { return node.id == nodeId; });
			if (it == graph.nodes.end()) return;

			NodeGraphNode copy = *it;
			graph.nodes.erase(it);
			graph.nodes.push_back(copy);
		}

		void AutoLayoutNodes(NodeGraphData& graph)
		{
			constexpr float startX = 64.0f;
			constexpr float startY = 72.0f;
			constexpr float columnWidth = 340.0f;
			constexpr float rowHeight = 150.0f;

			std::set<int> hasIncoming;
			for (const auto& node : graph.nodes)
			{
				if (node.nextId >= 0) hasIncoming.insert(node.nextId);
				if (node.falseNextId >= 0) hasIncoming.insert(node.falseNextId);
				for (int extraNextId : node.extraNextIds)
				{
					if (extraNextId >= 0) hasIncoming.insert(extraNextId);
				}
			}

			std::set<int> placed;
			int nextFreeRow = 0;

			auto placeChain = [&](auto&& self, int nodeId, int depth, int row) -> void
			{
				NodeGraphNode* node = graph.FindNode(nodeId);
				if (!node || placed.count(nodeId)) return;

				placed.insert(nodeId);
				node->x = startX + static_cast<float>(depth) * columnWidth;
				node->y = startY + static_cast<float>(row) * rowHeight;

				const int outputCount = GetOutputCount(*node);
				if (outputCount > 1)
				{
					for (int outputIndex = 0; outputIndex < outputCount; ++outputIndex)
					{
						const int nextId = GetOutputId(*node, outputIndex);
						if (nextId >= 0) self(self, nextId, depth + 1, row + outputIndex);
					}
				}
				else if (node->nextId >= 0)
				{
					self(self, node->nextId, depth + 1, row);
				}
			};

			for (const auto& node : graph.nodes)
			{
				if (!IsStartEventNode(node)) continue;
				placeChain(placeChain, node.id, 0, nextFreeRow);
				nextFreeRow += 2;
			}

			for (const auto& node : graph.nodes)
			{
				if (placed.count(node.id) || hasIncoming.count(node.id)) continue;
				placeChain(placeChain, node.id, 0, nextFreeRow++);
			}

			for (auto& node : graph.nodes)
			{
				if (placed.count(node.id)) continue;
				node.x = startX;
				node.y = startY + static_cast<float>(nextFreeRow++) * rowHeight;
			}
		}

		bool HasRequiredComponentForSignal(ECS::World& world, ECS::Entity entity, const NodeGraphSignalRegistry::Entry& entry)
		{
			if (entry.requiredComponentKey.empty()) return true;

			ECS::ECSComponentFactory::Entry componentEntry;
			if (!ECS::ECSComponentFactory::Instance().TryGet(entry.requiredComponentKey, componentEntry)) return false;
			if (!componentEntry.has) return false;
			return componentEntry.has(world, entity);
		}

		std::string BuildSignalLabel(const NodeGraphSignalRegistry::Entry& entry, bool showKey = true)
		{
			std::string label = entry.category.empty()
				? entry.displayName
				: entry.category + " / " + entry.displayName;
			if (showKey && !entry.key.empty())
			{
				label += "  [";
				label += entry.key;
				label += "]";
			}
			if (!entry.requiredComponentKey.empty())
			{
				label += "  要:";
				label += entry.requiredComponentKey;
			}
			return label;
		}

		void DrawMissingRequiredComponentText(const NodeGraphSignalRegistry::Entry& entry)
		{
			if (entry.requiredComponentKey.empty()) return;
			ImGui::TextWrapped("必要コンポーネント: %s", entry.requiredComponentKey.c_str());
			ImGui::TextUnformatted("このイベントは、対象ECSオブジェクトに必要コンポーネントが付いている場合だけ追加・実行できます。");
		}

		std::string_view TrimRequiredComponentKey(std::string_view value)
		{
			while (!value.empty() && (value.front() == ' ' || value.front() == '\t'))
			{
				value.remove_prefix(1);
			}
			while (!value.empty() && (value.back() == ' ' || value.back() == '\t'))
			{
				value.remove_suffix(1);
			}
			return value;
		}

		bool HasComponentByTypeKey(ECS::World& world, ECS::Entity entity, std::string_view componentKey)
		{
			componentKey = TrimRequiredComponentKey(componentKey);
			if (componentKey.empty()) return false;
			if (!entity.IsValid() || !world.IsAlive(entity)) return false;

			ECS::ECSComponentFactory::Entry componentEntry;
			if (!ECS::ECSComponentFactory::Instance().TryGet(componentKey, componentEntry)) return false;
			if (!componentEntry.has) return false;
			return componentEntry.has(world, entity);
		}

		bool HasRequiredComponentForFunction(ECS::World& world, ECS::Entity entity, const NodeGraphFunctionRegistry::Entry& entry)
		{
			if (entry.requiredComponentKey.empty()) return true;

			// "cmp_A|cmp_B" はOR条件。Camera.ControlをCamera系Component専用にするために使う。
			std::string_view keys(entry.requiredComponentKey);
			bool hasAnyRequirementToken = false;
			size_t start = 0;
			while (start <= keys.size())
			{
				const size_t end = keys.find_first_of("|,;", start);
				const std::string_view token = TrimRequiredComponentKey(keys.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start));
				if (!token.empty())
				{
					hasAnyRequirementToken = true;
					if (HasComponentByTypeKey(world, entity, token)) return true;
				}
				if (end == std::string_view::npos) break;
				start = end + 1;
			}
			return !hasAnyRequirementToken;
		}

		bool TryGetSingleMissingRequiredComponent(ECS::World& world,
			ECS::Entity entity,
			const NodeGraphFunctionRegistry::Entry& entry,
			std::string& outComponentKey)
		{
			outComponentKey.clear();
			if (entry.requiredComponentKey.empty()) return false;
			if (!entity.IsValid() || !world.IsAlive(entity)) return false;
			if (HasRequiredComponentForFunction(world, entity, entry)) return false;

			std::string_view keys(entry.requiredComponentKey);
			size_t start = 0;
			int addableCount = 0;

			while (start <= keys.size())
			{
				const size_t end = keys.find_first_of("|,;", start);
				const std::string_view token = TrimRequiredComponentKey(keys.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start));
				if (!token.empty())
				{
					ECS::ECSComponentFactory::Entry componentEntry;
					if (ECS::ECSComponentFactory::Instance().TryGet(token, componentEntry) &&
						componentEntry.create &&
						(!componentEntry.has || !componentEntry.has(world, entity)))
					{
						++addableCount;
						outComponentKey.assign(token.data(), token.size());
					}
				}

				if (end == std::string_view::npos) break;
				start = end + 1;
			}

			// OR指定のCamera系などは自動追加対象が複数になり得るため、1つに確定できる時だけ自動追加する。
			if (addableCount != 1)
			{
				outComponentKey.clear();
				return false;
			}
			return true;
		}

		bool AddSingleMissingRequiredComponent(ECS::World& world,
			ECS::Entity entity,
			const NodeGraphFunctionRegistry::Entry& entry)
		{
			std::string componentKey;
			if (!TryGetSingleMissingRequiredComponent(world, entity, entry, componentKey)) return false;

			ECS::ECSComponentFactory::Entry componentEntry;
			if (!ECS::ECSComponentFactory::Instance().TryGet(componentKey, componentEntry) || !componentEntry.create) return false;
			componentEntry.create(world, entity);
			return HasRequiredComponentForFunction(world, entity, entry);
		}

		std::string FormatRequiredComponentKeys(const std::string& requiredComponentKey)
		{
			std::string result;
			std::string_view keys(requiredComponentKey);
			size_t start = 0;
			while (start <= keys.size())
			{
				const size_t end = keys.find_first_of("|,;", start);
				const std::string_view token = TrimRequiredComponentKey(keys.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start));
				if (!token.empty())
				{
					if (!result.empty()) result += " / ";
					result.append(token.data(), token.size());
				}
				if (end == std::string_view::npos) break;
				start = end + 1;
			}
			return result.empty() ? requiredComponentKey : result;
		}

		std::string BuildFunctionLabel(const NodeGraphFunctionRegistry::Entry& entry, bool showKey = false)
		{
			std::string label = entry.category.empty()
				? entry.displayName
				: entry.category + " / " + entry.displayName;
			if (showKey && !entry.key.empty())
			{
				label += "  [";
				label += entry.key;
				label += "]";
			}
			if (!entry.requiredComponentKey.empty())
			{
				label += "  要:";
				label += FormatRequiredComponentKeys(entry.requiredComponentKey);
			}
			return label;
		}

		void DrawMissingRequiredComponentText(const NodeGraphFunctionRegistry::Entry& entry)
		{
			if (entry.requiredComponentKey.empty()) return;
			const std::string formatted = FormatRequiredComponentKeys(entry.requiredComponentKey);
			ImGui::TextWrapped("必要コンポーネント: %s", formatted.c_str());
			ImGui::TextUnformatted("この登録関数は、対象ECSオブジェクトに必要コンポーネントが付いている場合だけ追加・実行できます。");
		}

		bool IsHiddenSignalInAddMenu(const NodeGraphSignalRegistry::Entry& entry)
		{
			// 3Dと同じ考え方にする。
			// 通常の2D当たり判定(cmp_Collider2D)はプログラム側の判定部品で、
			// NodeGraphで使う2D当たり判定はcmp_CollisionNode2D / Collision2Dだけにする。
			if (entry.key.rfind("Collider2D.", 0) == 0) return true;
			if (entry.category == "Collider2D") return true;
			return false;
		}

		bool IsHiddenFunctionInAddMenu(const NodeGraphFunctionRegistry::Entry& entry)
		{
			// 通常2D判定のcmp_Collider2DはNodeGraph用ではないため、2DノードはCollision2Dだけにする。
			if (entry.category == "Collision2D/Legacy") return true;
			if (entry.key.rfind("Collider2D.", 0) == 0) return true;
			return false;
		}

		// ---- 種類 (NodeCategory) ごとのメニュー ----

		NodeCategory FunctionEntryCategory(const NodeGraphFunctionRegistry::Entry& entry)
		{
			return ClassifyNodeCategory(entry.category, entry.key);
		}

		std::string BuildFunctionMenuItemLabel(const NodeGraphFunctionRegistry::Entry& entry, bool available)
		{
			std::string label = entry.displayName.empty() ? entry.key : entry.displayName;
			if (!entry.requiredComponentKey.empty())
			{
				label += "  要:";
				label += FormatRequiredComponentKeys(entry.requiredComponentKey);
			}
			if (!available) label += "  ※未追加";
			return label;
		}

		bool ContainsIgnoreCase(const std::string& text, const std::string& query)
		{
			if (query.empty()) return true;
			auto lower = [](std::string value)
			{
				for (char& c : value) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
				return value;
			};
			return lower(text).find(lower(query)) != std::string::npos;
		}

		bool FunctionMatchesSearch(const NodeGraphFunctionRegistry::Entry& entry, const std::string& query)
		{
			return ContainsIgnoreCase(entry.displayName, query) || ContainsIgnoreCase(entry.key, query) || ContainsIgnoreCase(entry.category, query);
		}

		bool SignalMatchesSearch(const NodeGraphSignalRegistry::Entry& entry, const std::string& query)
		{
			return ContainsIgnoreCase(entry.displayName, query) || ContainsIgnoreCase(entry.key, query) || ContainsIgnoreCase(entry.category, query);
		}

		void DrawFunctionAddMenuItem(ECS::World& world,
			ECS::Entity entity,
			NodeGraphData& graph,
			const NodeGraphFunctionRegistry::Entry& entry,
			bool showCategoryPrefix)
		{
			const bool available = HasRequiredComponentForFunction(world, entity, entry);
			std::string autoAddComponentKey;
			const bool canAutoAddRequired = !available && TryGetSingleMissingRequiredComponent(world, entity, entry, autoAddComponentKey);

			std::string label = BuildFunctionMenuItemLabel(entry, available || canAutoAddRequired);
			if (showCategoryPrefix)
			{
				label = std::string(GetNodeCategoryInfo(FunctionEntryCategory(entry)).label) + " / " + label;
			}
			if (canAutoAddRequired) label += "  +cmpも追加";
			label += "###AddFn_";
			label += entry.key;

			if (ImGui::MenuItem(label.c_str(), nullptr, false, available || canAutoAddRequired))
			{
				if (available || AddSingleMissingRequiredComponent(world, entity, entry))
				{
					AddFunctionNode(graph, entry);
				}
			}
			if (!entry.description.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			{
				ImGui::SetTooltip("%s\n[%s]", entry.description.c_str(), entry.key.c_str());
			}
		}

		void DrawSignalAddMenuItem(ECS::World& world, ECS::Entity entity, NodeGraphData& graph, const NodeGraphSignalRegistry::Entry& entry, bool showCategoryPrefix)
		{
			const bool available = HasRequiredComponentForSignal(world, entity, entry);
			std::string label = entry.displayName.empty() ? entry.key : entry.displayName;
			if (showCategoryPrefix) label = std::string("イベント受信 / ") + label;
			if (!entry.requiredComponentKey.empty())
			{
				label += "  要:";
				label += entry.requiredComponentKey;
			}
			if (!available) label += "  ※未追加";
			label += "###AddSig_";
			label += entry.key;

			if (ImGui::MenuItem(label.c_str(), nullptr, false, available))
			{
				AddProgramSignalNode(graph, entry);
			}
			if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			{
				if (entry.description.empty()) ImGui::SetTooltip("[%s]", entry.key.c_str());
				else ImGui::SetTooltip("%s\n[%s]", entry.description.c_str(), entry.key.c_str());
			}
		}

		// 1つの種類 (NodeCategory) に属する登録関数を、登録カテゴリ (細分類) ごとに並べる。
		void DrawFunctionsOfCategory(ECS::World& world,
			ECS::Entity entity,
			NodeGraphData& graph,
			const std::vector<NodeGraphFunctionRegistry::Entry>& entries,
			NodeCategory category)
		{
			std::vector<std::string> subCategories;
			for (const auto& entry : entries)
			{
				if (IsHiddenFunctionInAddMenu(entry)) continue;
				if (FunctionEntryCategory(entry) != category) continue;
				const std::string sub = entry.category.empty() ? "General" : entry.category;
				if (std::find(subCategories.begin(), subCategories.end(), sub) == subCategories.end()) subCategories.push_back(sub);
			}
			std::sort(subCategories.begin(), subCategories.end());

			const bool useSubMenus = subCategories.size() > 1;
			for (const auto& sub : subCategories)
			{
				const bool open = useSubMenus ? ImGui::BeginMenu(sub.c_str()) : true;
				if (!open) continue;
				for (const auto& entry : entries)
				{
					if (IsHiddenFunctionInAddMenu(entry)) continue;
					if (FunctionEntryCategory(entry) != category) continue;
					const std::string entrySub = entry.category.empty() ? "General" : entry.category;
					if (entrySub != sub) continue;
					DrawFunctionAddMenuItem(world, entity, graph, entry, false);
				}
				if (useSubMenus) ImGui::EndMenu();
			}
		}

		int CountFunctionsOfCategory(const std::vector<NodeGraphFunctionRegistry::Entry>& entries, NodeCategory category)
		{
			int count = 0;
			for (const auto& entry : entries)
			{
				if (IsHiddenFunctionInAddMenu(entry)) continue;
				if (FunctionEntryCategory(entry) == category) ++count;
			}
			return count;
		}

		bool BeginCategoryMenu(NodeCategory category, int count)
		{
			const NodeCategoryInfo& info = GetNodeCategoryInfo(category);
			char label[160]{};
			if (count >= 0) std::snprintf(label, sizeof(label), "%s  (%d)###Cat_%s", info.label, count, info.key);
			else std::snprintf(label, sizeof(label), "%s###Cat_%s", info.label, info.key);

			ImGui::PushStyleColor(ImGuiCol_Text, CategoryTextColor(category));
			const bool open = ImGui::BeginMenu(label);
			ImGui::PopStyleColor();
			if (ImGui::IsItemHovered() && info.description[0] != '\0') ImGui::SetTooltip("%s", info.description);
			return open;
		}

		void DrawProgramSignalSelector(ECS::World& world, ECS::Entity entity, NodeGraphNode& node)
		{
			std::string preview = node.signalKey.empty() ? std::string("未設定") : node.signalKey;
			NodeGraphSignalRegistry::Entry current = NodeGraphSignalRegistry::Instance().Find(node.signalKey);
			if (!current.displayName.empty()) preview = current.displayName + std::string("  [") + node.signalKey + "]";

			ImGui::TextWrapped("このノードは登録 / 受信専用です。別Entityまたは同じEntityの Call Registered Event ノードから、ここで設定した登録名を指定して呼び出します。");
			ImGui::TextDisabled("1つのEntityに複数置けます。例: OnDamage / OnOpen / OnClear");

			ImGui::InputText("登録名", &node.signalKey);
			if (node.signalKey.empty())
			{
				ImGui::TextDisabled("登録名が空の間は呼び出されません。");
			}
			else if (node.title.empty() || node.title == "Program Signal" || node.title == "Register / Receive Event")
			{
				node.title = std::string("Register / Receive: ") + node.signalKey;
			}

			if (ImGui::Button("登録名からタイトルを更新"))
			{
				node.title = node.signalKey.empty() ? "Register / Receive Event" : std::string("Register / Receive: ") + node.signalKey;
			}

			const auto entries = NodeGraphSignalRegistry::Instance().List();
			if (!entries.empty() && ImGui::BeginCombo("コード側イベントから選ぶ", preview.c_str()))
			{
				for (const auto& entry : entries)
				{
					if (IsHiddenSignalInAddMenu(entry) && node.signalKey != entry.key) continue;
					const bool selected = (node.signalKey == entry.key);
					const bool available = HasRequiredComponentForSignal(world, entity, entry);
					std::string label = BuildSignalLabel(entry);
					if (!available) label += "  ※追加不可";

					if (available)
					{
						if (ImGui::Selectable(label.c_str(), selected))
						{
							node.signalKey = entry.key;
							node.title = std::string("Register / Receive: ") + (entry.displayName.empty() ? entry.key : entry.displayName);
						}
					}
					else
					{
						ImGui::Selectable(label.c_str(), false);
					}
					if (selected) ImGui::SetItemDefaultFocus();
				}
				ImGui::EndCombo();
			}

			current = NodeGraphSignalRegistry::Instance().Find(node.signalKey);
			if (!current.key.empty() && !HasRequiredComponentForSignal(world, entity, current))
			{
				ImGui::Separator();
				ImGui::TextUnformatted("このコード側イベントは現在のECSオブジェクトでは使えません。");
				DrawMissingRequiredComponentText(current);
			}
			if (!current.description.empty())
			{
				ImGui::PushTextWrapPos(0.0f);
				ImGui::TextUnformatted(current.description.c_str());
				ImGui::PopTextWrapPos();
			}
			if (!current.file.empty())
			{
				ImGui::TextDisabled("%s:%d", current.file.c_str(), current.line);
			}
		}

		void DrawFunctionSelector(ECS::World& world, ECS::Entity entity, NodeGraphData& graph, NodeGraphNode& node)
		{
			const auto entries = NodeGraphFunctionRegistry::Instance().List();
			std::string preview = "未設定";
			NodeGraphFunctionRegistry::Entry current = NodeGraphFunctionRegistry::Instance().Find(node.functionKey);
			if (!current.displayName.empty()) preview = current.displayName;
			else if (!node.functionKey.empty()) preview = node.functionKey;

			if (ImGui::BeginCombo("登録関数", preview.c_str()))
			{
				// 種類 (NodeCategory) ごとに見出しを付けて並べる。今のノードと同じ種類を先頭にする。
				const NodeCategory currentCategory = current.key.empty() ? GetNodeTypeSchema(node).category : FunctionEntryCategory(current);
				std::vector<NodeCategory> order;
				order.push_back(currentCategory);
				for (int i = 0; i < NodeCategoryCount(); ++i)
				{
					const NodeCategory category = static_cast<NodeCategory>(i);
					if (category != currentCategory) order.push_back(category);
				}

				bool firstGroup = true;
				for (const NodeCategory category : order)
				{
					bool hasVisibleInGroup = false;
					for (const auto& entry : entries)
					{
						const bool selected = (node.functionKey == entry.key);
						if (!selected && IsHiddenFunctionInAddMenu(entry)) continue;
						if (FunctionEntryCategory(entry) != category) continue;
						hasVisibleInGroup = true;
						break;
					}
					if (!hasVisibleInGroup) continue;

					if (!firstGroup) ImGui::Separator();
					ImGui::PushStyleColor(ImGuiCol_Text, CategoryTextColor(category));
					ImGui::TextUnformatted(GetNodeCategoryInfo(category).label);
					ImGui::PopStyleColor();
					firstGroup = false;

					for (const auto& entry : entries)
					{
						const bool selected = (node.functionKey == entry.key);
						if (!selected && IsHiddenFunctionInAddMenu(entry)) continue;
						if (FunctionEntryCategory(entry) != category) continue;

						const bool available = HasRequiredComponentForFunction(world, entity, entry);
						std::string autoAddComponentKey;
						const bool canAutoAddRequired = !available && TryGetSingleMissingRequiredComponent(world, entity, entry, autoAddComponentKey);

						std::string label = BuildFunctionLabel(entry);
						if (!available)
						{
							label += canAutoAddRequired ? "  +cmpも追加" : "  ※未追加";
						}
						label += "###SelFn_";
						label += entry.key;

						if (available || canAutoAddRequired)
						{
							if (ImGui::Selectable(label.c_str(), selected))
							{
								if (available || AddSingleMissingRequiredComponent(world, entity, entry))
								{
									node.functionKey = entry.key;
									node.title = entry.displayName;
									NodeGraphFunctionRegistry::Instance().ConfigureNode(entry.key, node);
								}
							}
						}
						else
						{
							ImGui::BeginDisabled();
							ImGui::Selectable(label.c_str(), false);
							ImGui::EndDisabled();
						}
						if (selected) ImGui::SetItemDefaultFocus();
					}
				}
				ImGui::EndCombo();
			}

			current = NodeGraphFunctionRegistry::Instance().Find(node.functionKey);
			if (!current.key.empty() && !HasRequiredComponentForFunction(world, entity, current))
			{
				ImGui::Separator();
				ImGui::TextUnformatted("この登録関数は現在のECSオブジェクトでは使えません。");
				DrawMissingRequiredComponentText(current);
				ImGui::TextUnformatted("ECS Object Tree 側で必要コンポーネントを追加してから設定してください。");
				return;
			}

			if (!current.description.empty())
			{
				ImGui::PushTextWrapPos(0.0f);
				ImGui::TextUnformatted(current.description.c_str());
				ImGui::PopTextWrapPos();
			}

			FunctionContext context;
			context.world = &world;
			context.entity = entity;
			context.node = &node;
			context.graph = &graph;
			context.deltaTime = 0.0f;

			if (!NodeGraphFunctionRegistry::Instance().DrawInspector(node.functionKey, context))
			{
				ImGui::InputText("文字列", &node.message);
				ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
				if (!node.functionKey.empty() && current.key.empty())
				{
					ImGui::TextUnformatted("この関数は現在登録されていません。プラグインを読み込んでください。");
				}
			}
		}

		bool CanSelectNodeKindInEditor(NodeKind kind)
		{
			switch (kind)
			{
			case NodeKind::PlaySound2D:
			case NodeKind::PlaySound3D:
			case NodeKind::StopAllSounds:
			case NodeKind::MoveTransform:
			case NodeKind::Comment:
				return false;
			default:
				return true;
			}
		}

		// 選択ノードの種類と、その種類が使う (保存する) 項目を表示する。
		void DrawNodeTypeHeader(const NodeGraphNode& node)
		{
			const NodeTypeView view = GetNodeTypeView(node);
			const NodeTypeSchema schema = GetNodeTypeSchema(node, view.registryCategory);
			const NodeCategoryInfo& info = GetNodeCategoryInfo(view.category);

			ImDrawList* drawList = ImGui::GetWindowDrawList();
			const ImVec2 p = ImGui::GetCursorScreenPos();
			const float h = ImGui::GetTextLineHeight();
			drawList->AddRectFilled(p, ImVec2(p.x + h, p.y + h), CategoryColor(view.category), 3.0f);
			ImGui::Dummy(ImVec2(h, h));
			ImGui::SameLine();
			ImGui::PushStyleColor(ImGuiCol_Text, CategoryTextColor(view.category));
			ImGui::Text("種類: %s", info.label);
			ImGui::PopStyleColor();
			if (!view.registryCategory.empty())
			{
				ImGui::SameLine();
				ImGui::TextDisabled("(%s)", view.registryCategory.c_str());
			}
			ImGui::TextDisabled("型キー: %s", schema.typeKey.c_str());

			std::string fields;
			for (int bit = 0; bit <= NodeField_LastBit; ++bit)
			{
				const auto group = static_cast<NodeFieldGroup>(1u << bit);
				if ((schema.fieldGroups & group) == 0u) continue;
				if (!fields.empty()) fields += " / ";
				fields += NodeFieldGroupLabel(group);
			}
			if (fields.empty()) fields = "なし";
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextDisabled("この種類の項目: %s", fields.c_str());
			ImGui::PopTextWrapPos();
			ImGui::Separator();
		}

		void DrawNodeDetails(ECS::World& world, ECS::Entity entity, NodeGraphData& graph, NodeGraphNode& node)
		{
			DrawNodeTypeHeader(node);
			ImGui::Checkbox("有効", &node.enabled);
			ImGui::InputText("表示名", &node.title);

			switch (node.kind)
			{
			case NodeKind::KeyInput:
			{
				if (ImGui::BeginCombo("キー", KeyLabel(node.keyCode)))
				{
					for (const auto& key : kKeyChoices)
					{
						const bool selected = (node.keyCode == key.code);
						if (ImGui::Selectable(key.label, selected)) node.keyCode = key.code;
						if (selected) ImGui::SetItemDefaultFocus();
					}
					ImGui::EndCombo();
				}
				ImGui::InputInt("直接キーコード", &node.keyCode);

				if (ImGui::BeginCombo("反応タイミング", KeyModeLabel(node.keyMode)))
				{
					for (int i = 0; i < KeyModeCount(); ++i)
					{
						const KeyMode mode = static_cast<KeyMode>(i);
						const bool selected = (node.keyMode == mode);
						if (ImGui::Selectable(KeyModeLabel(mode), selected)) node.keyMode = mode;
						if (selected) ImGui::SetItemDefaultFocus();
					}
					ImGui::EndCombo();
				}
				break;
			}
			case NodeKind::PlaySound2D:
			case NodeKind::PlaySound3D:
				ImGui::TextWrapped("旧形式です。新規作成は「+ ノード追加 > 登録関数 > Audio > Play Sound Cue」を使ってください。");
				ImGui::InputText("Cue名", &node.soundCueName);
				ImGui::DragFloat("ノード側クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
				break;
			case NodeKind::MoveTransform:
				ImGui::DragFloat3("移動方向", &node.moveX, 0.05f, -10.0f, 10.0f);
				ImGui::DragFloat("移動速度", &node.moveSpeed, 0.05f, 0.0f, 100.0f);
				break;
			case NodeKind::Log:
				ImGui::InputTextMultiline("メッセージ", &node.message, ImVec2(-1.0f, 80.0f));
				ImGui::Checkbox("実行時にログへ出力", &node.outputToLog);
				if (node.outputToLog)
				{
					ImGui::DragFloat("クールダウン", &node.cooldownSeconds, 0.01f, 0.0f, 10.0f, "%.2f 秒");
				}
				else
				{
					ImGui::TextUnformatted("ログへ出さない場合は、ノード上のメモとしてだけ使います。");
				}
				break;
			case NodeKind::Function:
				DrawFunctionSelector(world, entity, graph, node);
				break;
			case NodeKind::ProgramSignal:
				DrawProgramSignalSelector(world, entity, node);
				break;
			case NodeKind::Comment:
				node.kind = NodeKind::Log;
				node.outputToLog = false;
				ImGui::InputTextMultiline("メッセージ", &node.message, ImVec2(-1.0f, 80.0f));
				ImGui::TextUnformatted("旧コメントノードをログ / コメントノードへ変換しました。");
				break;
			default:
				break;
			}

			if (ImGui::CollapsingHeader("詳細", ImGuiTreeNodeFlags_DefaultOpen))
			{
				int kindValue = static_cast<int>(node.kind);
				if (ImGui::BeginCombo("種類", NodeKindLabel(node.kind)))
				{
					for (int i = 0; i < NodeKindCount(); ++i)
					{
						const NodeKind kind = static_cast<NodeKind>(i);
						const bool selected = (kindValue == i);
						if (!selected && !CanSelectNodeKindInEditor(kind)) continue;
						if (ImGui::Selectable(NodeKindLabel(kind), selected))
						{
							node.kind = kind;
							if (node.title.empty()) node.title = NodeKindLabel(kind);
						}
						if (selected) ImGui::SetItemDefaultFocus();
					}
					ImGui::EndCombo();
				}

				ImGui::DragFloat("位置 X", &node.x, 1.0f, -2000.0f, 4000.0f);
				ImGui::DragFloat("位置 Y", &node.y, 1.0f, -2000.0f, 4000.0f);
			}
		}

		bool WouldCreateCycle(const NodeGraphData& graph, int fromNodeId, int toNodeId);

		void DrawOutputCombo(NodeGraphData& graph, NodeGraphNode& node, const char* label, int outputIndex)
		{
			int linkId = GetOutputId(node, outputIndex);
			const char* preview = "未接続";
			if (const NodeGraphNode* next = graph.FindNode(linkId))
			{
				preview = next->title.empty() ? NodeKindLabel(next->kind) : next->title.c_str();
			}

			if (ImGui::BeginCombo(label, preview))
			{
				if (ImGui::Selectable("未接続", linkId < 0)) SetOutputId(node, outputIndex, -1);
				for (const auto& candidate : graph.nodes)
				{
					if (candidate.id == node.id) continue;
					if (!CanReceiveInput(candidate)) continue;
					if (WouldCreateCycle(graph, node.id, candidate.id)) continue;

					char itemLabel[256]{};
					std::snprintf(itemLabel, sizeof(itemLabel), "%s  #%d", candidate.title.empty() ? NodeKindLabel(candidate.kind) : candidate.title.c_str(), candidate.id);
					const bool selected = (linkId == candidate.id);
					if (ImGui::Selectable(itemLabel, selected)) SetOutputId(node, outputIndex, candidate.id);
					if (selected) ImGui::SetItemDefaultFocus();
				}
				ImGui::EndCombo();
			}
		}

		void DrawNextCombo(NodeGraphData& graph, NodeGraphNode& node)
		{
			const int outputCount = GetOutputCount(node);
			for (int outputIndex = 0; outputIndex < outputCount; ++outputIndex)
			{
				const std::string label = OutputLabel(node, outputIndex) + " 出力先";
				DrawOutputCombo(graph, node, label.c_str(), outputIndex);
			}
		}


		int FindNodeAtInput(const NodeGraphData& graph, const ImVec2& origin, const ImVec2& mouse, float radius, float zoom)
		{
			int result = -1;
			for (const auto& node : graph.nodes)
			{
				if (!CanReceiveInput(node)) continue;
				if (IsPointNear(mouse, NodeInputPoint(node, origin, zoom), radius)) result = node.id;
			}
			return result;
		}

		int FindNodeAtOutput(const NodeGraphData& graph, const ImVec2& origin, const ImVec2& mouse, float radius, float zoom, bool* outSecondary = nullptr, int* outOutputIndex = nullptr)
		{
			int result = -1;
			int outputIndexResult = 0;
			for (const auto& node : graph.nodes)
			{
				const int outputCount = GetOutputCount(node);
				for (int outputIndex = 0; outputIndex < outputCount; ++outputIndex)
				{
					if (IsPointNear(mouse, NodeOutputPointByIndex(node, origin, zoom, outputIndex), radius))
					{
						result = node.id;
						outputIndexResult = outputIndex;
					}
				}
			}
			if (outSecondary) *outSecondary = (outputIndexResult == 1);
			if (outOutputIndex) *outOutputIndex = outputIndexResult;
			return result;
		}

		int FindIncomingNodeId(const NodeGraphData& graph, int targetNodeId, bool* outSecondary = nullptr, int* outOutputIndex = nullptr)
		{
			for (const auto& node : graph.nodes)
			{
				const int outputCount = GetOutputCount(node);
				for (int outputIndex = 0; outputIndex < outputCount; ++outputIndex)
				{
					if (GetOutputId(node, outputIndex) == targetNodeId)
					{
						if (outSecondary) *outSecondary = (outputIndex == 1);
						if (outOutputIndex) *outOutputIndex = outputIndex;
						return node.id;
					}
				}
			}
			if (outSecondary) *outSecondary = false;
			if (outOutputIndex) *outOutputIndex = 0;
			return -1;
		}

		void DisconnectIncoming(NodeGraphData& graph, int targetNodeId, int exceptSourceNodeId)
		{
			for (auto& node : graph.nodes)
			{
				if (node.id == exceptSourceNodeId) continue;
				const int outputCount = GetOutputCount(node);
				for (int outputIndex = 0; outputIndex < outputCount; ++outputIndex)
				{
					if (GetOutputId(node, outputIndex) == targetNodeId)
					{
						SetOutputId(node, outputIndex, -1);
					}
				}
			}
		}

		bool WouldCreateCycleVisit(const NodeGraphData& graph, int fromNodeId, int cursor, std::set<int>& visiting)
		{
			if (cursor < 0) return false;
			if (cursor == fromNodeId) return true;
			if (!visiting.insert(cursor).second) return false;
			const NodeGraphNode* node = graph.FindNode(cursor);
			if (!node) return false;
			const int outputCount = GetOutputCount(*node);
			for (int outputIndex = 0; outputIndex < outputCount; ++outputIndex)
			{
				if (WouldCreateCycleVisit(graph, fromNodeId, GetOutputId(*node, outputIndex), visiting)) return true;
			}
			return false;
		}

		bool WouldCreateCycle(const NodeGraphData& graph, int fromNodeId, int toNodeId)
		{
			if (fromNodeId == toNodeId) return true;
			std::set<int> visiting;
			return WouldCreateCycleVisit(graph, fromNodeId, toNodeId, visiting);
		}

		float DistanceSquared(const ImVec2& a, const ImVec2& b)
		{
			const float dx = a.x - b.x;
			const float dy = a.y - b.y;
			return dx * dx + dy * dy;
		}

		void DrawConnection(ImDrawList* drawList, const ImVec2& p0, const ImVec2& p1, ImU32 color, float thickness, float zoom)
		{
			const float dx = (std::max)(60.0f * zoom, std::abs(p1.x - p0.x) * 0.5f);
			drawList->AddBezierCubic(
				p0,
				ImVec2(p0.x + dx, p0.y),
				ImVec2(p1.x - dx, p1.y),
				p1,
				color,
				thickness * zoom);
		}

		// 1フレーム分のキャンバスの座標とマウスの状態。描画と入力処理の各段階で共有する。
		struct CanvasFrame
		{
			ImDrawList* drawList = nullptr;
			ImGuiID canvasId = 0;
			ImVec2 origin{};
			ImVec2 canvasMin{};
			ImVec2 canvasMax{};
			ImVec2 mouse{};
			float zoom = 1.0f;
			bool inputEnabled = false;
			bool mouseInsideCanvas = false;
			bool shiftHeld = false;
			bool panningCanvas = false;
			// このキャンバスが接続中のリンクを持っているか。
			bool ownsPendingLink = false;
			int hoveredInputId = -1;
			int hoveredOutputId = -1;
			int hoveredOutputIndex = 0;
		};

		bool CanLinkTo(const NodeGraphData& graph, int fromId, int toId)
		{
			return toId >= 0 && toId != fromId && !WouldCreateCycle(graph, fromId, toId);
		}

		void BeginPendingLink(int fromId, int outputIndex, bool fromSecondaryOutput, const ImVec2& mouse, ImGuiID canvasId)
		{
			CanvasInteractionState& interaction = s_canvasInteraction;
			interaction.pendingLinkFromId = fromId;
			interaction.pendingLinkIsMouseDown = true;
			interaction.pendingLinkMoved = false;
			interaction.pendingLinkFromSecondaryOutput = fromSecondaryOutput;
			interaction.pendingLinkOutputIndex = outputIndex;
			interaction.pendingLinkStartMouse = mouse;
			interaction.pendingLinkOwnerCanvasId = canvasId;
		}

		// 接続中のリンクを toId の入力へつなぐ。つなげない組み合わせなら何もせず false。
		bool ConnectPendingLink(NodeGraphData& graph, int toId)
		{
			const CanvasInteractionState& interaction = s_canvasInteraction;
			if (!CanLinkTo(graph, interaction.pendingLinkFromId, toId))
				return false;
			DisconnectIncoming(graph, toId, interaction.pendingLinkFromId);
			if (NodeGraphNode* from = graph.FindNode(interaction.pendingLinkFromId))
			{
				SetOutputId(*from, interaction.pendingLinkOutputIndex, toId);
			}
			return true;
		}

		// Ctrl + ホイールでマウス位置を中心に拡大縮小し、中ドラッグ / Shift + 左ドラッグで移動する。
		void UpdateCanvasZoomAndPan(CanvasFrame& f, float& zoom)
		{
			CanvasInteractionState& interaction = s_canvasInteraction;
			const ImGuiIO& io = ImGui::GetIO();
			if (f.mouseInsideCanvas && io.KeyCtrl && io.MouseWheel != 0.0f)
			{
				const float oldZoom = zoom;
				zoom = std::clamp(zoom + io.MouseWheel * 0.10f, kCanvasZoomMin, kCanvasZoomMax);
				if (oldZoom > 0.0001f && std::fabs(oldZoom - zoom) > 0.0001f)
				{
					const ImVec2 cursor = ImGui::GetCursorScreenPos();
					const ImVec2 graphMouse((f.mouse.x - cursor.x - s_canvasPan.x) / oldZoom, (f.mouse.y - cursor.y - s_canvasPan.y) / oldZoom);
					s_canvasPan.x = f.mouse.x - cursor.x - graphMouse.x * zoom;
					s_canvasPan.y = f.mouse.y - cursor.y - graphMouse.y * zoom;
				}
			}

			// The canvas child is marked NoMove so dragging its empty area never starts
			// moving the parent ImGui window. Shift + left drag is reserved for canvas
			// panning, preventing node dragging/context actions from running together.
			// Shift + right drag conflicted with normal ImGui/window gestures in large canvases.
			// Keep right click for context/cancel only; panning is middle drag or Shift + left drag.
			const bool panGestureDown = ImGui::IsMouseDragging(ImGuiMouseButton_Middle) ||
				(f.shiftHeld && ImGui::IsMouseDragging(ImGuiMouseButton_Left));

			if (f.mouseInsideCanvas && panGestureDown && interaction.panningOwnerCanvasId == 0)
			{
				interaction.panningOwnerCanvasId = f.canvasId;
			}

			f.panningCanvas = f.inputEnabled &&
				interaction.panningOwnerCanvasId == f.canvasId &&
				panGestureDown;
			if (f.panningCanvas)
			{
				s_canvasPan.x += io.MouseDelta.x;
				s_canvasPan.y += io.MouseDelta.y;
			}
			if (interaction.panningOwnerCanvasId == f.canvasId && !panGestureDown)
			{
				interaction.panningOwnerCanvasId = 0;
			}
		}

		void DrawConnections(const NodeGraphData& graph, const CanvasFrame& f)
		{
			const CanvasInteractionState& interaction = s_canvasInteraction;
			for (const auto& node : graph.nodes)
			{
				const int outputCount = GetOutputCount(node);
				for (int outputIndex = 0; outputIndex < outputCount; ++outputIndex)
				{
					const int nextId = GetOutputId(node, outputIndex);
					if (nextId < 0) continue;
					const NodeGraphNode* next = graph.FindNode(nextId);
					if (!next || !CanReceiveInput(*next)) continue;
					// 付け替え中の線は薄く細く描く。
					const bool isRewiringThisLine =
						interaction.pendingLinkFromId == node.id &&
						interaction.pendingLinkIsMouseDown &&
						interaction.pendingLinkOutputIndex == outputIndex;
					const ImU32 baseColor = (outputIndex == 0)
						? IM_COL32(120, 170, 255, 220)
						: IM_COL32(255, 170, 100, 220);
					const ImU32 rewindColor = (outputIndex == 0)
						? IM_COL32(120, 170, 255, 90)
						: IM_COL32(255, 170, 100, 90);
					DrawConnection(f.drawList,
						NodeOutputPointByIndex(node, f.origin, f.zoom, outputIndex),
						NodeInputPoint(*next, f.origin, f.zoom),
						isRewiringThisLine ? rewindColor : baseColor,
						isRewiringThisLine ? 2.0f : 3.0f,
						f.zoom);
				}
			}

			// 接続中のリンクは出力ピンからマウスまで。つなげる INピンの上では緑にする。
			if (!f.ownsPendingLink)
				return;
			const NodeGraphNode* pending = graph.FindNode(interaction.pendingLinkFromId);
			if (!pending)
				return;
			const bool validDrop = CanLinkTo(graph, pending->id, f.hoveredInputId);
			DrawConnection(f.drawList,
				NodeOutputPointByIndex(*pending, f.origin, f.zoom, interaction.pendingLinkOutputIndex),
				f.mouse,
				validDrop ? IM_COL32(120, 255, 160, 235) : IM_COL32(255, 210, 120, 220),
				validDrop ? 3.2f : 2.5f,
				f.zoom);
		}

		// Function ノードの本文。関数名に、主要な設定値を添える。
		std::string FunctionNodeSummary(const NodeGraphNode& node)
		{
			// 種類と表示名はノード2行目に出すので、ここでは登録カテゴリ (細分類) と設定値の要約だけにする。
			auto entry = NodeGraphFunctionRegistry::Instance().Find(node.functionKey);
			std::string label = entry.key.empty()
				? (node.functionKey.empty() ? std::string("登録関数 未設定") : std::string("未登録: ") + node.functionKey)
				: entry.category;
			const std::string& key = node.functionKey;
			if ((key == "Audio.PlayCue" || key == "Audio.StopCue" || key == "Effect.PlayCue" || key == "Effect.StopCue")
				&& !node.soundCueName.empty())
			{
				label += "  Cue: ";
				label += node.soundCueName;
			}
			else if ((key == "Motion.PlayCue" || key == "Motion.StopCue") && !node.motionCueName.empty())
			{
				label += "  Cue: ";
				label += node.motionCueName;
				if (key == "Motion.PlayCue")
				{
					label += " / OUT:";
					label += (node.motionOutputTiming == 2) ? "終了" : ((node.motionOutputTiming == 1) ? "開始" : "即時");
				}
			}
			else if ((key == "Collision.StartCue" || key == "Collision.StartCueForSeconds"
				|| key == "Collision.StopCue" || key == "Collision.ClearHitHistory")
				&& !node.collisionCueName.empty())
			{
				label += "  Cue: ";
				label += node.collisionCueName;
			}
			else if (key == "Flow.DoOnce")
			{
				label += (node.runtimeCooldown < 0.0f) ? " / Consumed" : " / Ready";
			}
			else if (key == "Flow.WaitSeconds")
			{
				char text[64]{};
				std::snprintf(text, sizeof(text), "  %.2f sec", node.waitSeconds);
				label += text;
			}
			else if (IsBranchFunctionNode(node))
			{
				label += node.conditionInvert ? " / If NOT" : " / If";
			}
			else if (key == "Flow.ForLoop")
			{
				char text[64]{};
				std::snprintf(text, sizeof(text), "  x%d", node.loopCount);
				label += text;
			}
			else if (key == "Flow.WhileLoop")
			{
				char text[96]{};
				std::snprintf(text, sizeof(text), "  max %d", node.loopMaxIterations);
				label += text;
			}
			else if (key == "Flow.Sequence2")
			{
				label += " / A -> B";
			}
			else if (key == "Flow.Sequence")
			{
				char text[64]{};
				std::snprintf(text, sizeof(text), " / %d OUT", GetOutputCount(node));
				label += text;
			}
			else if (key == "Flow.SwitchInt")
			{
				label += " / var:";
				label += node.message.empty() ? "?" : node.message;
			}
			else if (key == "Flow.SwitchString")
			{
				if (node.GetParam<int>("switchStringSourceMode", 0) == 1)
				{
					label += " / list:";
					label += node.conditionTargetName.empty() ? "self" : node.conditionTargetName;
				}
				else
				{
					label += " / var:";
					label += node.message.empty() ? "?" : node.message;
				}
			}
			else if (key.rfind("Variable.", 0) == 0)
			{
				label += " / ";
				label += node.message.empty() ? "var?" : node.message;
			}
			else if (key == "Graph.CallRegisteredEvent" || key == "Graph.CallRegisteredEventWhileStopped")
			{
				label += (key == "Graph.CallRegisteredEventWhileStopped") ? "  allow+call -> " : "  -> ";
				label += node.callTargetName.empty() ? "self" : node.callTargetName;
				if (!node.callSignalKey.empty())
				{
					label += " : ";
					label += node.callSignalKey;
				}
			}
			return label.empty() ? "function not set" : label;
		}

		// ノード本文に出す設定の要約。表示するものがない種類は空文字。
		std::string NodeBodySummary(const NodeGraphNode& node)
		{
			switch (node.kind)
			{
			case NodeKind::KeyInput:
			{
				char text[128]{};
				std::snprintf(text, sizeof(text), "%s / %s", KeyLabel(node.keyCode), KeyModeLabel(node.keyMode));
				return text;
			}
			case NodeKind::MoveTransform:
			{
				char text[128]{};
				std::snprintf(text, sizeof(text), "dir %.1f %.1f %.1f  speed %.1f", node.moveX, node.moveY, node.moveZ, node.moveSpeed);
				return text;
			}
			case NodeKind::PlaySound2D:
			case NodeKind::PlaySound3D:
				return std::string("Cue: ") + (node.soundCueName.empty() ? "未設定" : node.soundCueName);
			case NodeKind::Function:
				return FunctionNodeSummary(node);
			case NodeKind::ProgramSignal:
			{
				// 種類と表示名はノード2行目に出すので、ここではイベント名 (登録キー) を出す。
				return node.signalKey.empty() ? std::string("イベント名 未設定") : std::string("[") + node.signalKey + "]";
			}
			case NodeKind::Log:
				return node.outputToLog ? "ログ出力" : "メモのみ";
			case NodeKind::Comment:
				return node.message;
			default:
				return std::string();
			}
		}

		void DrawNode(const NodeGraphData& graph, const NodeGraphNode& node, const CanvasFrame& f)
		{
			const CanvasInteractionState& interaction = s_canvasInteraction;
			ImDrawList* drawList = f.drawList;
			const float zoom = f.zoom;
			const ImVec2 size = GetNodeSize(node, zoom);
			const ImVec2 nodeMin = ToCanvasPoint(f.origin, node.x, node.y, zoom);
			const ImVec2 nodeMax(nodeMin.x + size.x, nodeMin.y + size.y);
			const ImVec2 inputPoint = NodeInputPoint(node, f.origin, zoom);
			const bool inputHovered = (f.hoveredInputId == node.id);
			const bool anyOutputHovered = (f.hoveredOutputId == node.id);
			const bool selected = (graph.selectedNodeId == node.id);
			const bool canDropHere =
				interaction.pendingLinkFromId >= 0 &&
				inputHovered &&
				CanLinkTo(graph, interaction.pendingLinkFromId, node.id);
			const bool invalidDropHere =
				interaction.pendingLinkFromId >= 0 &&
				inputHovered &&
				!canDropHere;

			// 本体
			const ImU32 fill = selected ? IM_COL32(58, 72, 96, 245) : IM_COL32(38, 38, 44, 245);
			const ImU32 border = selected ? IM_COL32(130, 180, 255, 255) : IM_COL32(95, 95, 105, 255);
			// ヘッダーはノード種類 (カテゴリ) ごとの色。無効ノードは暗くする。
			const NodeTypeView typeView = GetNodeTypeView(node);
			const ImU32 header = node.enabled ? CategoryColor(typeView.category) : IM_COL32(80, 70, 70, 255);
			drawList->AddRectFilled(nodeMin, nodeMax, fill, 8.0f * zoom);
			drawList->AddRectFilled(nodeMin, ImVec2(nodeMax.x, nodeMin.y + 28.0f * zoom), header, 8.0f * zoom, ImDrawFlags_RoundCornersTop);
			// 本体左端にも種類の色帯を引いて、縮小時でも種類が分かるようにする。
			drawList->AddRectFilled(ImVec2(nodeMin.x, nodeMin.y + 28.0f * zoom), ImVec2(nodeMin.x + 4.0f * zoom, nodeMax.y - 6.0f * zoom), CategoryColor(typeView.category, node.enabled ? 220 : 90));
			drawList->AddRect(nodeMin, nodeMax, border, 8.0f * zoom, 0, (selected ? 3.0f : 1.5f) * zoom);

			// ピン。つなげる INピンは緑、つなげない INピンは赤。
			const bool canReceiveInput = CanReceiveInput(node);
			if (canReceiveInput)
			{
				const ImU32 inputColor = canDropHere ? IM_COL32(120, 255, 160, 255) : (invalidDropHere ? IM_COL32(255, 110, 110, 255) : IM_COL32(180, 220, 255, 255));
				drawList->AddCircleFilled(inputPoint, (inputHovered ? 8.5f : 6.0f) * zoom, inputColor);
			}
			const int outputCount = GetOutputCount(node);
			for (int outputIndex = 0; outputIndex < outputCount; ++outputIndex)
			{
				const ImVec2 point = NodeOutputPointByIndex(node, f.origin, zoom, outputIndex);
				const bool hovered = anyOutputHovered && f.hoveredOutputIndex == outputIndex;
				const ImU32 pinColor = outputIndex == 0
					? (hovered ? IM_COL32(255, 230, 170, 255) : IM_COL32(255, 210, 150, 255))
					: (hovered ? IM_COL32(255, 205, 130, 255) : IM_COL32(255, 170, 100, 255));
				drawList->AddCircleFilled(point, (hovered ? 8.5f : 6.0f) * zoom, pinColor);
				if (zoom >= 0.72f)
				{
					const std::string label = OutputLabel(node, outputIndex);
					DrawTextScaled(drawList, ImVec2(point.x - 68.0f * zoom, point.y - 7.0f * zoom), outputIndex == 0 ? IM_COL32(120, 255, 160, 230) : IM_COL32(255, 170, 100, 230), label.c_str(), zoom);
				}
			}
			if ((canReceiveInput && inputHovered) || anyOutputHovered)
			{
				const ImVec2 hoveredPin = (canReceiveInput && inputHovered)
					? inputPoint
					: NodeOutputPointByIndex(node, f.origin, zoom, f.hoveredOutputIndex);
				drawList->AddCircle(hoveredPin, 15.0f * zoom, IM_COL32(255, 255, 255, 130), 24, 2.0f * zoom);
			}
			if (canDropHere && canReceiveInput)
			{
				drawList->AddCircle(inputPoint, 20.0f * zoom, IM_COL32(120, 255, 160, 170), 24, 3.0f * zoom);
			}
			if (canReceiveInput && zoom >= 0.72f)
			{
				DrawTextScaled(drawList, ImVec2(inputPoint.x + 8.0f * zoom, inputPoint.y - 7.0f * zoom), IM_COL32(180, 220, 255, 230), "IN", zoom);
			}

			// 文字。縮小しすぎた時はタイトルと番号だけにする。
			const ImVec2 clipMin(nodeMin.x + 4.0f * zoom, nodeMin.y + 4.0f * zoom);
			const ImVec2 clipMax(nodeMax.x - 4.0f * zoom, nodeMax.y - 4.0f * zoom);
			const char* title = node.title.empty() ? NodeKindLabel(node.kind) : node.title.c_str();
			DrawNodeText(drawList, ImVec2(nodeMin.x + 10.0f * zoom, nodeMin.y + 7.0f * zoom), IM_COL32(255, 255, 255, 255), title, zoom, clipMin, clipMax);

			char idText[64]{};
			std::snprintf(idText, sizeof(idText), "#%d", node.id);
			DrawNodeText(drawList, ImVec2(nodeMax.x - 46.0f * zoom, nodeMin.y + 7.0f * zoom), IM_COL32(220, 220, 220, 255), idText, zoom, clipMin, clipMax);

			if (zoom < 0.64f)
				return;
			// 2行目は「種類 / 表示名」。登録関数も「登録関数」ではなく実際の種類名を出す。
			std::string typeLine = GetNodeCategoryInfo(typeView.category).label;
			if (node.kind == NodeKind::Function || node.kind == NodeKind::ProgramSignal)
			{
				typeLine += node.kind == NodeKind::ProgramSignal ? " / 受信: " : " / ";
				typeLine += typeView.displayName.empty() ? std::string("未設定") : typeView.displayName;
			}
			else
			{
				typeLine += " / ";
				typeLine += NodeKindLabel(node.kind);
			}
			const ImVec4 typeTextColor = CategoryTextColor(typeView.category);
			DrawNodeText(drawList, ImVec2(nodeMin.x + 10.0f * zoom, nodeMin.y + 36.0f * zoom), ImGui::ColorConvertFloat4ToU32(typeTextColor), typeLine.c_str(), zoom, clipMin, clipMax);
			const std::string summary = NodeBodySummary(node);
			if (!summary.empty())
			{
				// Comment は種類名の直下から本文を書く。
				const float summaryY = (node.kind == NodeKind::Comment) ? 48.0f : 62.0f;
				DrawNodeText(drawList, ImVec2(nodeMin.x + 10.0f * zoom, nodeMin.y + summaryY * zoom), IM_COL32(230, 230, 230, 255), summary.c_str(), zoom, clipMin, clipMax);
			}
		}

		// ノード上のクリック・ドラッグ・右クリックメニュー。ノードを削除したら true（ImGui の ID は呼び出し側で戻す）。
		bool HandleNodeInput(NodeGraphData& graph, NodeGraphNode& node, const CanvasFrame& f, bool& handledMouse, int& bringNodeToFrontId)
		{
			CanvasInteractionState& interaction = s_canvasInteraction;
			const bool inputHovered = (f.hoveredInputId == node.id);
			const bool anyOutputHovered = (f.hoveredOutputId == node.id);

			ImGui::SetCursorScreenPos(ToCanvasPoint(f.origin, node.x, node.y, f.zoom));
			ImGui::InvisibleButton("node", GetNodeSize(node, f.zoom));

			if (!f.shiftHeld && ImGui::IsItemClicked(ImGuiMouseButton_Left))
			{
				handledMouse = true;
				graph.selectedNodeId = node.id;
				bringNodeToFrontId = node.id;

				if (anyOutputHovered)
				{
					// 出力ピンから新しいリンクを引き出す。
					BeginPendingLink(node.id, f.hoveredOutputIndex, f.hoveredOutputIndex == 1, f.mouse, f.canvasId);
					interaction.pinDragBlockNodeId = node.id;
				}
				else if (inputHovered)
				{
					interaction.pinDragBlockNodeId = node.id;
					if (f.ownsPendingLink && interaction.pendingLinkFromId >= 0 && !interaction.pendingLinkIsMouseDown)
					{
						// クリックで始めたリンクを、この INピンのクリックでつなぐ。
						ConnectPendingLink(graph, node.id);
						ResetCanvasInteraction();
					}
					else
					{
						// つながっている入力ピンをつかむと、既存のリンクを付け替える。
						bool incomingIsSecondary = false;
						int incomingOutputIndex = 0;
						const int incoming = FindIncomingNodeId(graph, node.id, &incomingIsSecondary, &incomingOutputIndex);
						if (incoming >= 0)
						{
							BeginPendingLink(incoming, incomingOutputIndex, incomingIsSecondary, f.mouse, f.canvasId);
						}
					}
				}
			}

			if (!f.shiftHeld && ImGui::IsItemClicked(ImGuiMouseButton_Right))
			{
				handledMouse = true;
				graph.selectedNodeId = node.id;
				bringNodeToFrontId = node.id;

				if (anyOutputHovered)
				{
					SetOutputId(node, f.hoveredOutputIndex, -1);
					if (f.ownsPendingLink && interaction.pendingLinkFromId == node.id) ResetCanvasInteraction();
				}
				else if (inputHovered)
				{
					DisconnectIncoming(graph, node.id, -1);
				}
				else
				{
					ImGui::OpenPopup("nodeContext");
				}
			}

			if (ImGui::IsItemActive()
				&& !f.shiftHeld
				&& ImGui::IsMouseDragging(ImGuiMouseButton_Left)
				&& interaction.pinDragBlockNodeId != node.id
				&& interaction.pendingLinkFromId < 0
				&& !f.panningCanvas)
			{
				const ImVec2 delta = ImGui::GetIO().MouseDelta;
				node.x += delta.x / f.zoom;
				node.y += delta.y / f.zoom;
			}

			if (ImGui::BeginPopup("nodeContext"))
			{
				if (ImGui::MenuItem("このノードを削除"))
				{
					graph.RemoveNode(node.id);
					ImGui::EndPopup();
					return true;
				}
				if (ImGui::MenuItem("出力を切る"))
				{
					node.nextId = -1;
					node.falseNextId = -1;
					for (int& extraNextId : node.extraNextIds) extraNextId = -1;
				}
				ImGui::EndPopup();
			}
			return false;
		}

		// ノードの外で起きたリンク操作（ドラッグで離した・空白クリック・右クリック）を片付ける。
		void FinishPendingLinkInput(NodeGraphData& graph, const CanvasFrame& f, bool handledMouse)
		{
			CanvasInteractionState& interaction = s_canvasInteraction;
			if (!f.ownsPendingLink)
				return;

			if (interaction.pendingLinkFromId >= 0 && interaction.pendingLinkIsMouseDown && ImGui::IsMouseReleased(ImGuiMouseButton_Left))
			{
				if (ConnectPendingLink(graph, f.hoveredInputId))
				{
					graph.selectedNodeId = f.hoveredInputId;
					ResetCanvasInteraction();
				}
				else if (interaction.pendingLinkMoved)
				{
					ResetCanvasInteraction();
				}
				else
				{
					// 動かさずに離した時は、次の INピンのクリックでつなぐ待ち状態にする。
					interaction.pendingLinkIsMouseDown = false;
					interaction.pendingLinkMoved = false;
					interaction.pinDragBlockNodeId = -1;
				}
			}

			if (!f.mouseInsideCanvas)
				return;
			const bool overNoPin = f.hoveredInputId < 0 && f.hoveredOutputId < 0;
			if (!handledMouse && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && overNoPin)
			{
				ResetCanvasInteraction();
			}
			if (interaction.pendingLinkFromId >= 0)
			{
				ImGui::SetTooltip("緑色になったINピンで離すと接続します。右クリックでキャンセルできます。");
			}
			if (!f.shiftHeld && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && interaction.pendingLinkFromId >= 0 && overNoPin)
			{
				ResetCanvasInteraction();
			}
		}

		void DrawCanvasCenteredText(const CanvasFrame& f, const char* text, float y, ImU32 color)
		{
			const ImVec2 textSize = ImGui::CalcTextSize(text);
			f.drawList->AddText(ImVec2((f.canvasMin.x + f.canvasMax.x - textSize.x) * 0.5f, y), color, text);
		}

		void DrawCanvas(NodeGraphData& graph, float& zoom, const char* canvasId, bool inputEnabled)
		{
			CanvasInteractionState& interaction = s_canvasInteraction;
			zoom = std::clamp(zoom, kCanvasZoomMin, kCanvasZoomMax);

			const ImVec2 canvasSize = ImGui::GetContentRegionAvail();
			const float minHeight = 640.0f;
			const ImVec2 childSize(canvasSize.x, (std::max)(canvasSize.y, minHeight));
			ImGui::BeginChild(canvasId, childSize, true, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoMove);

			CanvasFrame f;
			f.drawList = ImGui::GetWindowDrawList();
			f.canvasId = ImGui::GetID("##NodeCanvasInteractionOwner");
			f.inputEnabled = inputEnabled;
			f.canvasMin = ImGui::GetWindowPos();
			f.canvasMax = ImVec2(f.canvasMin.x + ImGui::GetWindowSize().x, f.canvasMin.y + ImGui::GetWindowSize().y);
			f.mouse = ImGui::GetIO().MousePos;
			f.shiftHeld = ImGui::GetIO().KeyShift;
			f.mouseInsideCanvas = inputEnabled &&
				ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
				f.mouse.x >= f.canvasMin.x && f.mouse.x <= f.canvasMax.x &&
				f.mouse.y >= f.canvasMin.y && f.mouse.y <= f.canvasMax.y;
			f.ownsPendingLink = interaction.pendingLinkOwnerCanvasId == f.canvasId;

			// ノード追加位置に使う、いま見えている範囲の中心（グラフ座標）。ズーム/移動前の値を記録する。
			{
				const ImVec2 origin(ImGui::GetCursorScreenPos().x + s_canvasPan.x, ImGui::GetCursorScreenPos().y + s_canvasPan.y);
				if (zoom > 0.0001f && f.canvasMax.x > f.canvasMin.x && f.canvasMax.y > f.canvasMin.y)
				{
					const ImVec2 centerScreen((f.canvasMin.x + f.canvasMax.x) * 0.5f, (f.canvasMin.y + f.canvasMax.y) * 0.5f);
					s_lastVisibleGraphCenter = ImVec2((centerScreen.x - origin.x) / zoom, (centerScreen.y - origin.y) / zoom);
					s_hasVisibleGraphCenter = std::isfinite(s_lastVisibleGraphCenter.x) && std::isfinite(s_lastVisibleGraphCenter.y);
				}
				f.origin = origin;
			}

			UpdateCanvasZoomAndPan(f, zoom);
			f.zoom = zoom;

			const float pinHitRadius = (std::max)(18.0f, 32.0f * zoom);
			if (f.mouseInsideCanvas)
			{
				bool hoveredOutputIsSecondary = false;
				f.hoveredInputId = FindNodeAtInput(graph, f.origin, f.mouse, pinHitRadius, zoom);
				f.hoveredOutputId = FindNodeAtOutput(graph, f.origin, f.mouse, pinHitRadius, zoom, &hoveredOutputIsSecondary, &f.hoveredOutputIndex);
			}

			if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
			{
				interaction.pinDragBlockNodeId = -1;
			}
			if (interaction.pendingLinkFromId >= 0 && !graph.FindNode(interaction.pendingLinkFromId))
			{
				ResetCanvasInteraction();
			}
			// 押したまま少し動かしたら「ドラッグでつなぐ」操作とみなす。
			if (f.ownsPendingLink && interaction.pendingLinkFromId >= 0 && interaction.pendingLinkIsMouseDown && ImGui::IsMouseDown(ImGuiMouseButton_Left))
			{
				if (DistanceSquared(f.mouse, interaction.pendingLinkStartMouse) > 36.0f)
				{
					interaction.pendingLinkMoved = true;
				}
			}

			f.drawList->PushClipRect(f.canvasMin, f.canvasMax, true);
			DrawGrid(f.drawList, f.canvasMin, f.canvasMax, zoom, s_canvasPan);
			DrawConnections(graph, f);

			if (graph.nodes.empty())
			{
				const char* msg = "まだノードがありません。上の「+ ノード追加」から始めてください。";
				DrawCanvasCenteredText(f, msg, (f.canvasMin.y + f.canvasMax.y - ImGui::CalcTextSize(msg).y) * 0.5f, IM_COL32(210, 210, 210, 220));
			}

			bool handledMouse = false;
			int bringNodeToFrontId = -1;
			for (auto& node : graph.nodes)
			{
				ImGui::PushID(node.id);
				DrawNode(graph, node, f);
				const bool removed = inputEnabled && HandleNodeInput(graph, node, f, handledMouse, bringNodeToFrontId);
				ImGui::PopID();
				if (removed)
					break;
			}
			if (bringNodeToFrontId >= 0)
			{
				BringNodeToFront(graph, bringNodeToFrontId);
			}

			FinishPendingLinkInput(graph, f, handledMouse);

			if (!inputEnabled)
			{
				f.drawList->AddRectFilled(f.canvasMin, f.canvasMax, IM_COL32(20, 20, 24, 145));
				DrawCanvasCenteredText(f, "大きい編集ウィンドウを表示中です。操作は大きい編集ウィンドウ側で行ってください。", f.canvasMin.y + 24.0f, IM_COL32(235, 235, 235, 240));
			}

			f.drawList->PopClipRect();
			ImGui::EndChild();
		}

		void DrawAddNodePopup(ECS::World& world, ECS::Entity entity, NodeGraphData& graph)
		{
			if (!ImGui::BeginPopup("NodeGraphAddPopup")) return;

			static std::string s_addNodeSearch;
			if (ImGui::IsWindowAppearing())
			{
				s_addNodeSearch.clear();
				ImGui::SetKeyboardFocusHere();
			}
			ImGui::SetNextItemWidth(320.0f);
			ImGui::InputTextWithHint("##NodeGraphAddSearch", "検索（表示名・キー・カテゴリ）", &s_addNodeSearch);
			ImGui::Separator();

			const auto signals = NodeGraphSignalRegistry::Instance().List();
			const auto entries = NodeGraphFunctionRegistry::Instance().List();

			// 検索中は種類をまたいで一覧にする。
			if (!s_addNodeSearch.empty())
			{
				int shown = 0;
				constexpr int kMaxSearchResults = 80;
				for (const auto& entry : entries)
				{
					if (shown >= kMaxSearchResults) break;
					if (IsHiddenFunctionInAddMenu(entry) || !FunctionMatchesSearch(entry, s_addNodeSearch)) continue;
					DrawFunctionAddMenuItem(world, entity, graph, entry, true);
					++shown;
				}
				for (const auto& entry : signals)
				{
					if (shown >= kMaxSearchResults) break;
					if (IsHiddenSignalInAddMenu(entry) || !SignalMatchesSearch(entry, s_addNodeSearch)) continue;
					DrawSignalAddMenuItem(world, entity, graph, entry, true);
					++shown;
				}
				if (ContainsIgnoreCase("キー入力 key input", s_addNodeSearch) && ImGui::MenuItem("イベント / キー入力")) AddNodeAtAutoPosition(graph, NodeKind::KeyInput);
				if (ContainsIgnoreCase("ログ コメント log comment", s_addNodeSearch) && ImGui::MenuItem("ログ・コメント / ログ / コメント")) AddNodeAtAutoPosition(graph, NodeKind::Log);
				if (shown == 0) ImGui::MenuItem("一致するノードがありません", nullptr, false, false);
				ImGui::EndPopup();
				return;
			}

			// 種類 (NodeCategory) ごとのメニュー。並び順は NodeGraphNodeTypes の定義順。
			for (int i = 0; i < NodeCategoryCount(); ++i)
			{
				const NodeCategory category = static_cast<NodeCategory>(i);
				if (category == NodeCategory::Event)
				{
					if (!BeginCategoryMenu(category, -1)) continue;
					if (ImGui::MenuItem("キー入力")) AddNodeAtAutoPosition(graph, NodeKind::KeyInput);
					if (ImGui::MenuItem("イベント登録・受信（名前を付けて受け取る）###Register / Receive Event")) AddReceiveEventNode(graph);
					ImGui::Separator();

					std::set<std::string> signalCategories;
					for (const auto& entry : signals)
					{
						if (IsHiddenSignalInAddMenu(entry)) continue;
						signalCategories.insert(entry.category.empty() ? "Program" : entry.category);
					}
					if (signalCategories.empty())
					{
						ImGui::MenuItem("コード側イベントがありません", nullptr, false, false);
					}
					else
					{
						ImGui::TextDisabled("コード側イベントを受け取る");
						for (const auto& signalCategory : signalCategories)
						{
							if (!ImGui::BeginMenu(signalCategory.c_str())) continue;
							for (const auto& entry : signals)
							{
								if (IsHiddenSignalInAddMenu(entry)) continue;
								const std::string entryCategory = entry.category.empty() ? "Program" : entry.category;
								if (entryCategory != signalCategory) continue;
								DrawSignalAddMenuItem(world, entity, graph, entry, false);
							}
							ImGui::EndMenu();
						}
					}
					ImGui::EndMenu();
					continue;
				}

				const int count = CountFunctionsOfCategory(entries, category) + (category == NodeCategory::Debug ? 1 : 0);
				if (count == 0) continue;
				if (!BeginCategoryMenu(category, count)) continue;
				if (category == NodeCategory::Debug)
				{
					if (ImGui::MenuItem("ログ / コメント")) AddNodeAtAutoPosition(graph, NodeKind::Log);
				}
				if (category == NodeCategory::Flow)
				{
					// Register/Receive と Call は対になる機能なので、Call と同じメニューにも置く。
					if (ImGui::MenuItem("イベント登録・受信（Call の受け口）###Register / Receive Event Flow")) AddReceiveEventNode(graph);
					ImGui::Separator();
				}
				DrawFunctionsOfCategory(world, entity, graph, entries, category);
				ImGui::EndMenu();
			}

			ImGui::EndPopup();
		}


		void DrawNodeGraphHelpCompact()
		{
			if (!ImGui::CollapsingHeader("操作説明 / 接続ルール")) return;

			ImGui::BulletText("イベントノード（キー入力・プログラムイベント）は開始地点専用です。INピンは出さず、処理ノードへだけ接続できます。");
			ImGui::BulletText("OUTピンから処理ノードのINピンへドラッグ、またはOUTピンをクリックしてからINピンをクリックすると接続できます。");
			ImGui::BulletText("「+ ノード追加」はノードの種類（イベント / フロー制御 / 変数・データ / サウンド / モーション・描画 / 演出 / シーン / カメラ / UI / 入力 / 移動・当たり判定 / ゲーム・ギミック / ログ）ごとに分かれています。上の検索欄で名前やキーからも探せます。");
			ImGui::BulletText("ノードのヘッダー色は種類ごとに違います。保存時はその種類が使う項目だけを書き出します（古い保存データもそのまま読めます）。");
			ImGui::BulletText("「要:cmp_〇〇」が付いたノードは、対象ECSオブジェクトにそのコンポーネントが必要です。足りないコンポーネントが1つだけなら「+cmpも追加」で一緒に追加できます。");
			ImGui::BulletText("Flow > If / Branch はTRUE/FALSE、For/While はLOOP/DONE、Sequence/Switchは複数OUTを持ちます。各OUTピンから直接ドラッグ接続できます。");
			ImGui::BulletText("Variable > Set/Add/Toggle でNodeGraph内変数を持てます。Branch/Switchはこの変数を条件にできます。");
			ImGui::BulletText("Graph > Register / Receive Event を受け口として置き、同じGraphメニューの Call Registered Event から同じEntityまたは別Entityの登録名を指定して発火できます。");
			ImGui::BulletText("音は「サウンド」、エフェクト・モデルモーションは「モーション・描画」、Collision2Dは「移動・当たり判定」から追加します。");
			ImGui::BulletText("鍵・鎖・解錠ゾーンの音とエフェクトは、イベント > コード側イベント（Key Item / Chain Lock）を受け取るノードを置くとノード側で鳴らせます。置かない場合は従来どおりコンポーネントのCue名で鳴ります。");
			ImGui::BulletText("1回だけ実行したい場合は、先頭に フロー制御 > Flow > Do Once を接続します。Endノードは不要です。");
			ImGui::BulletText("Ctrl+ホイールで拡縮、中ボタンドラッグ / Shift+左ドラッグでキャンバス移動です。Shift+右ドラッグはウィンドウ移動との競合を避けるため使いません。");
		}

		std::string BuildEcsObjectLabel(BaseScene& scene, ECS::World& world, ECS::Entity entity)
		{
			std::string name;
			for (auto& obj : scene.GetECSGameObjects())
			{
				if (!obj.IsValid()) continue;
				if (obj.Handle() == entity)
				{
					name = obj.GetName();
					break;
				}
			}
			if (name.empty()) name = "ECSObject";

			char suffix[64]{};
			std::snprintf(suffix, sizeof(suffix), "  #%u:%u", entity.index, entity.generation);
			name += suffix;
			if (!world.IsAlive(entity)) name += "  (dead)";
			return name;
		}

		ECS::Entity DrawNodeGraphTargetSelector(BaseScene& scene, ECS::World& world, ECS::Entity selectedEntity)
		{
			if (s_nodeGraphEditorOverrideEntity.IsValid() && !world.IsAlive(s_nodeGraphEditorOverrideEntity))
			{
				s_nodeGraphEditorOverrideEntity = {};
			}

			ECS::Entity activeEntity = (s_nodeGraphEditorOverrideEntity.IsValid() && world.IsAlive(s_nodeGraphEditorOverrideEntity))
				? s_nodeGraphEditorOverrideEntity
				: selectedEntity;

			std::string preview = BuildEcsObjectLabel(scene, world, activeEntity);
			ImGui::SetNextItemWidth(360.0f);
			if (ImGui::BeginCombo("NodeGraph編集対象", preview.c_str()))
			{
				const bool selectedTree = !s_nodeGraphEditorOverrideEntity.IsValid();
				std::string treeLabel = "ECS Object Tree の選択を使う: " + BuildEcsObjectLabel(scene, world, selectedEntity);
				if (ImGui::Selectable(treeLabel.c_str(), selectedTree))
				{
					s_nodeGraphEditorOverrideEntity = {};
					activeEntity = selectedEntity;
				}
				if (selectedTree) ImGui::SetItemDefaultFocus();

				ImGui::Separator();
				for (auto& obj : scene.GetECSGameObjects())
				{
					if (!obj.IsValid()) continue;
					const ECS::Entity e = obj.Handle();
					if (!world.IsAlive(e)) continue;
					const bool selected = (activeEntity == e);
					std::string label = BuildEcsObjectLabel(scene, world, e);
					if (ImGui::Selectable(label.c_str(), selected))
					{
						s_nodeGraphEditorOverrideEntity = e;
						activeEntity = e;
					}
					if (selected) ImGui::SetItemDefaultFocus();
				}
				ImGui::EndCombo();
			}

			if (s_nodeGraphEditorOverrideEntity.IsValid())
			{
				ImGui::SameLine();
				if (ImGui::SmallButton("Tree選択に戻す"))
				{
					s_nodeGraphEditorOverrideEntity = {};
					activeEntity = selectedEntity;
				}
			}
			return activeEntity;
		}

		void DrawGraphEditor(ECS::World& world, ECS::Entity entity, NodeGraphData& graph)
		{
			const bool wasLargeCanvasOpen = s_openLargeNodeGraphWindow;

			ImGui::Checkbox("有効", &graph.enabled);
			ImGui::SameLine();
			if (ImGui::Button("+ ノード追加")) ImGui::OpenPopup("NodeGraphAddPopup");
			ImGui::SameLine();
			if (ImGui::Button("全削除")) graph.Clear();
			ImGui::SameLine();
			if (ImGui::Button("自動整列")) AutoLayoutNodes(graph);
			ImGui::SameLine();
			if (ImGui::Button("表示位置リセット")) s_canvasPan = ImVec2(0.0f, 0.0f);
			ImGui::SameLine();
			if (ImGui::Button("大きく編集"))
			{
				ResetCanvasInteraction();
				s_openLargeNodeGraphWindow = true;
			}
			ImGui::SameLine();
			ImGui::SetNextItemWidth(140.0f);
			if (ImGui::SliderFloat("表示倍率", &s_canvasZoom, kCanvasZoomMin, kCanvasZoomMax, "x %.2f"))
			{
				s_canvasZoom = std::clamp(s_canvasZoom, kCanvasZoomMin, kCanvasZoomMax);
			}
			ImGui::SameLine();
			if (ImGui::SmallButton("等倍")) s_canvasZoom = kCanvasZoomDefault;

			DrawAddNodePopup(world, entity, graph);

			DrawNodeGraphHelpCompact();
			ImGui::Separator();

			const float propertiesWidth = 320.0f;
			ImVec2 avail = ImGui::GetContentRegionAvail();
			if (avail.x < 900.0f) avail.x = 900.0f;
			ImGui::BeginChild("GraphArea", ImVec2(avail.x - propertiesWidth - 8.0f, 0.0f), false);
			DrawCanvas(graph, s_canvasZoom, "EmbeddedNodeCanvas", !s_openLargeNodeGraphWindow);
			ImGui::EndChild();

			ImGui::SameLine();

			ImGui::BeginChild("NodeProperties", ImVec2(propertiesWidth, 0.0f), true);
			ImGui::TextUnformatted("選択ノード");
			ImGui::Separator();

			NodeGraphNode* selected = graph.FindNode(graph.selectedNodeId);
			if (!selected)
			{
				ImGui::TextUnformatted("ノードを選択してください。");
			}
			else
			{
				DrawNodeDetails(world, entity, graph, *selected);
				ImGui::Separator();
				DrawNextCombo(graph, *selected);
				ImGui::Separator();
				if (ImGui::Button("選択ノードを削除")) graph.RemoveNode(selected->id);
			}

			ImGui::Separator();
			if (ImGui::CollapsingHeader("グラフ変数###Graph Variables"))
			{
				static std::string s_newVariableName;
				ImGui::InputText("新規変数名", &s_newVariableName);
				ImGui::SameLine();
				if (ImGui::SmallButton("追加") && !s_newVariableName.empty())
				{
					graph.GetOrAddVariable(s_newVariableName);
					s_newVariableName.clear();
				}

				if (ImGui::SmallButton("ノードで使用中の変数名を取り込む"))
				{
					auto addVariableByName = [&](const std::string& name)
					{
						if (!name.empty() && !graph.FindVariable(name)) graph.GetOrAddVariable(name);
					};

					for (const auto& node : graph.nodes)
					{
						if (!node.loopIndexVariableName.empty()) addVariableByName(node.loopIndexVariableName);
						if (node.kind != NodeKind::Function) continue;

						const bool usesMessageAsVariable =
							node.functionKey.rfind("Variable.", 0) == 0 ||
							node.functionKey == "Flow.SwitchInt" ||
							node.functionKey == "Flow.SwitchString" ||
							((node.functionKey == "Flow.Branch" || node.functionKey == "Flow.WhileLoop") &&
								node.conditionMode >= 6 && node.conditionMode <= 9);
						if (usesMessageAsVariable) addVariableByName(node.message);
					}
				}

				if (graph.variables.empty())
				{
					ImGui::TextDisabled("変数はまだありません。If / Switch / Variableノード側から追加できます。");
				}
				else
				{
					for (size_t i = 0; i < graph.variables.size();)
					{
						auto& variable = graph.variables[i];
						ImGui::PushID(static_cast<int>(i));
						ImGui::Separator();
						ImGui::InputText("名前", &variable.name);
						ImGui::Checkbox("真偽値###bool", &variable.boolValue);
						ImGui::DragInt("整数###int", &variable.intValue, 1, -1000000, 1000000);
						ImGui::DragFloat("小数###float", &variable.floatValue, 0.05f, -1000000.0f, 1000000.0f, "%.3f");
						ImGui::InputText("文字列###string", &variable.stringValue);
						bool erased = false;
						if (ImGui::SmallButton("削除"))
						{
							graph.variables.erase(graph.variables.begin() + static_cast<int>(i));
							erased = true;
						}
						ImGui::PopID();
						if (!erased) ++i;
					}
				}
			}

			ImGui::EndChild();

			if (s_openLargeNodeGraphWindow)
			{
				ImGui::SetNextWindowSize(ImVec2(1280.0f, 820.0f), ImGuiCond_FirstUseEver);
				const ImGuiWindowFlags largeWindowFlags = ImGui::GetIO().KeyShift ? ImGuiWindowFlags_NoMove : 0;
				if (ImGui::Begin("ノードグラフ（大きいキャンバス）###Node Graph - Large Canvas", &s_openLargeNodeGraphWindow, largeWindowFlags))
				{
					ImGui::TextUnformatted("広いキャンバスです。中ボタンドラッグ / Shift+左ドラッグで移動、Ctrl+ホイールで拡縮できます。Shift+右ドラッグは競合防止のため無効です。");
					ImGui::SameLine();
					if (ImGui::SmallButton("自動整列##large")) AutoLayoutNodes(graph);
					ImGui::SameLine();
					if (ImGui::SmallButton("表示位置リセット##large")) s_canvasPan = ImVec2(0.0f, 0.0f);
					DrawCanvas(graph, s_canvasZoom, "LargeNodeCanvas", true);
				}
				ImGui::End();
			}

			if (wasLargeCanvasOpen && !s_openLargeNodeGraphWindow)
			{
				ResetCanvasInteraction();
			}
		}
	}

	void NodeGraphEditor::DrawUI()
	{
		const ImGuiWindowFlags windowFlags = ImGui::GetIO().KeyShift ? ImGuiWindowFlags_NoMove : 0;
		ImGui::Begin("ノードグラフ###Node Graph", nullptr, windowFlags);

		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene)
		{
			ImGui::TextUnformatted("シーンを利用できません。");
			ImGui::End();
			return;
		}

		if (EditorSelection::GetKind() != EditorSelection::Kind::ECS)
		{
			ImGui::TextUnformatted("ECS Object Tree で対象のECSオブジェクトを選択してください。");
			ImGui::End();
			return;
		}

		ECS::World& world = scene->GetECS();
		const ECS::Entity selectedEntity = EditorSelection::GetEcs();
		if (!selectedEntity.IsValid() || !world.IsAlive(selectedEntity))
		{
			ImGui::TextUnformatted("選択中のECSオブジェクトが無効です。");
			ImGui::End();
			return;
		}

		const ECS::Entity entity = DrawNodeGraphTargetSelector(*scene, world, selectedEntity);
		if (!entity.IsValid() || !world.IsAlive(entity))
		{
			ImGui::TextUnformatted("NodeGraph編集対象が無効です。");
			ImGui::End();
			return;
		}

		auto targets = NodeGraphTargetRegistry::Instance().List();
		if (targets.empty())
		{
			ImGui::TextUnformatted("NodeGraphの対象Componentが登録されていません。");
			ImGui::TextUnformatted(PROJECT_PLUGIN_NAME " を読み込んでください。");
			ImGui::End();
			return;
		}

		NodeGraphData* graph = nullptr;
		const NodeGraphTargetRegistry::Entry* activeEntry = nullptr;
		for (const auto& entry : targets)
		{
			if (!entry.has || !entry.getData) continue;
			if (!entry.has(world, entity)) continue;
			graph = entry.getData(world, entity);
			if (graph)
			{
				activeEntry = &entry;
				break;
			}
		}

		if (!graph)
		{
			ImGui::TextUnformatted("NodeGraph編集対象にはNodeGraphコンポーネントがありません。");
			for (const auto& entry : targets)
			{
				if (!entry.add) continue;
				std::string label = "+ ";
				label += entry.name;
				if (ImGui::Button(label.c_str()))
				{
					entry.add(world, entity);
					break;
				}
			}
			ImGui::End();
			return;
		}

		ImGui::Text("コンポーネント: %s", activeEntry ? activeEntry->name.c_str() : "NodeGraph");
		ImGui::SameLine();
		if (activeEntry && activeEntry->remove && ImGui::SmallButton("NodeGraphを外す"))
		{
			activeEntry->remove(world, entity);
			ImGui::End();
			return;
		}

		DrawGraphEditor(world, entity, *graph);
		ImGui::End();
	}
}
