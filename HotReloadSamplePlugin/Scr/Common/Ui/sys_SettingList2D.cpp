#include "Pch.h"
#include "Scr/Common/Ui/sys_SettingList2D.h"

#include "Scr/Common/Ui/sys_ScrollView2D.h"
#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"
#include "Framework/Runtime/EditorRuntimeState.h"

namespace
{
	static constexpr const char* kSettingList2DChangedSignalKey = "UI.SettingList2D.Changed";

	static void EmitSettingList2DChangedSignal(ECS::World& world, ECS::Entity source, const ECS::cmp_SettingList2D& list)
	{
		auto emitTo = [&](ECS::Entity target)
			{
				if (!target.IsValid() || !world.IsAlive(target) || !world.Get<cmp_NodeGraph>(target)) return;
				Debug::NodeGraph::EmitProgramSignal(world,
					target,
					kSettingList2DChangedSignalKey,
					"List2D Changed",
					"Setting UI",
					"cmp_SettingList2Dの選択Index/選択Maskが実際に変わった瞬間だけ発火します。スクロールや開閉だけでは発火しません。",
					__FILE__,
					__LINE__);
			};

		if (list.applyToAllNodeGraphs)
		{
			world.ViewAll<cmp_NodeGraph>([&](ECS::Entity graphEntity, cmp_NodeGraph&)
				{
					emitTo(graphEntity);
				});
			return;
		}

		emitTo(source);
	}

	static DirectX::XMFLOAT2 TransformPoint2D(const DirectX::XMMATRIX& m, float x, float y)
	{
		const DirectX::XMVECTOR p = DirectX::XMVectorSet(x, y, 0.0f, 1.0f);
		const DirectX::XMVECTOR wp = DirectX::XMVector3TransformCoord(p, m);
		DirectX::XMFLOAT3 out{};
		DirectX::XMStoreFloat3(&out, wp);
		return { out.x, out.y };
	}

	static float Cross2(const DirectX::XMFLOAT2& a, const DirectX::XMFLOAT2& b, const DirectX::XMFLOAT2& c)
	{
		return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
	}

	static bool PointInTriangle(const DirectX::XMFLOAT2& p, const DirectX::XMFLOAT2& a,
		const DirectX::XMFLOAT2& b, const DirectX::XMFLOAT2& c)
	{
		const float c1 = Cross2(a, b, p);
		const float c2 = Cross2(b, c, p);
		const float c3 = Cross2(c, a, p);
		const bool hasNeg = c1 < 0.0f || c2 < 0.0f || c3 < 0.0f;
		const bool hasPos = c1 > 0.0f || c2 > 0.0f || c3 > 0.0f;
		return !(hasNeg && hasPos);
	}

	static bool PointInQuad(const DirectX::XMFLOAT2& p, const std::array<DirectX::XMFLOAT2, 4>& q)
	{
		return PointInTriangle(p, q[0], q[1], q[2]) || PointInTriangle(p, q[0], q[2], q[3]);
	}

	static Texture g_settingListFontAtlasTexture;
	static int g_settingListFontAtlasWidth = 0;
	static int g_settingListFontAtlasHeight = 0;
	static int g_settingListFontAtlasCachedFontCount = -1;
	static bool g_settingListFontAtlasForceRebuild = false;
	static std::unordered_set<size_t> g_settingListSeenGlyphKeys;

	static void NoteSettingListGlyphAtlasDependency(ImFont* font, float atlasFontSize, uint32_t codepoint)
	{
		if (!font || codepoint == 0) return;

		const int roundedSize = std::clamp(static_cast<int>(std::lround(std::max(1.0f, atlasFontSize) * 64.0f)), 1, 256 * 64);
		size_t key = reinterpret_cast<size_t>(font);
		key ^= static_cast<size_t>(roundedSize) + 0x9e3779b97f4a7c15ull + (key << 6) + (key >> 2);
		key ^= static_cast<size_t>(codepoint) + 0x9e3779b97f4a7c15ull + (key << 6) + (key >> 2);

		if (g_settingListSeenGlyphKeys.insert(key).second && g_settingListFontAtlasTexture.GetResource())
		{
			g_settingListFontAtlasForceRebuild = true;
		}
	}
}

Math::Matrix ECS::sys_SettingList2D::BuildFreshTransformWorldMatrix(World& world, Entity e, const TransformComponent& tr, int depth)
{
	(void)e;
	if (depth > 64) return tr.world;

	Math::Matrix parentWorld = Math::Matrix::Identity;
	if (tr.hasParent && tr.parent.IsValid() && world.IsAlive(tr.parent))
	{
		if (const auto* parent = world.Get<TransformComponent>(tr.parent))
		{
			parentWorld = BuildFreshTransformWorldMatrix(world, tr.parent, *parent, depth + 1);
		}
	}
	return tr.transform.GetLocalMatrixSM() * parentWorld;
}

DirectX::XMMATRIX ECS::sys_SettingList2D::ResolveWidgetWorldMatrix(World& world, Entity e)
{
	if (auto* tr = world.Get<TransformComponent>(e))
	{
		tr->world = BuildFreshTransformWorldMatrix(world, e, *tr);
		tr->dirty = false;
		return static_cast<DirectX::XMMATRIX>(tr->world);
	}
	return DirectX::XMMatrixIdentity();
}

ECS::sys_SettingList2D::Viewport2D ECS::sys_SettingList2D::ResolveViewport()
{
	Viewport2D out{};

	if (!ImGui::GetCurrentContext())
	{
		out.width = static_cast<float>(Dx12Device::Instance().GetWidth());
		out.height = static_cast<float>(Dx12Device::Instance().GetHeight());
		out.valid = out.width > 1.0f && out.height > 1.0f;
		out.hovered = true;
		return out;
	}

	if (EditorRuntimeState::IsEditorUiVisible())
	{
		const EditorRuntimeState::GameViewport gameViewport = EditorRuntimeState::GetGameViewport();
		if (gameViewport.IsValid())
		{
			const auto& vp = gameViewport;
			out.x = vp.x;
			out.y = vp.y;
			out.width = vp.width;
			out.height = vp.height;
			out.valid = vp.width > 1.0f && vp.height > 1.0f;
			const ImVec2 mouse = ImGui::GetIO().MousePos;
			const bool mouseInsideViewport = mouse.x >= vp.x && mouse.x <= vp.x + vp.width &&
				mouse.y >= vp.y && mouse.y <= vp.y + vp.height;
			// GameScreen側のhoverフラグがfalseでも、描画済みDropdown上では座標で拾えるようにする。
			out.hovered = vp.hovered || mouseInsideViewport;

			// GameScreen が持っている drawList を使う。
			// DrawSprite2D 中は ImGui の CurrentWindow が無いことがあるため、
			// ImGui::GetForegroundDrawList() を直接呼ぶとクラッシュする。
			if (EditorRuntimeState::HasCurrentFrameDrawTarget(gameViewport))
			{
				out.drawList = vp.drawList;
			}
			return out;
		}
	}

	ImGuiViewport* mainVp = ImGui::GetMainViewport();
	out.x = mainVp ? mainVp->Pos.x : 0.0f;
	out.y = mainVp ? mainVp->Pos.y : 0.0f;
	out.width = mainVp ? mainVp->Size.x : ImGui::GetIO().DisplaySize.x;
	out.height = mainVp ? mainVp->Size.y : ImGui::GetIO().DisplaySize.y;
	out.valid = out.width > 1.0f && out.height > 1.0f;

	// ImGui 1.92 系では CurrentWindow が無い状態で ForegroundDrawList を取得すると
	// GImGui->CurrentWindow の nullptr 参照になる場合がある。
	if (mainVp && GImGui && GImGui->CurrentWindow)
	{
		out.drawList = ImGui::GetForegroundDrawList(mainVp);
	}

	const ImVec2 mouse = ImGui::GetIO().MousePos;
	out.hovered = mouse.x >= out.x && mouse.x <= out.x + out.width &&
		mouse.y >= out.y && mouse.y <= out.y + out.height;
	return out;
}

bool ECS::sys_SettingList2D::ResolveMouseGamePosition(DirectX::XMFLOAT2& outGame, Viewport2D* outViewport)
{
	if (!ImGui::GetCurrentContext()) return false;

	const Viewport2D viewport = ResolveViewport();
	if (outViewport) *outViewport = viewport;
	if (!viewport.valid) return false;

	const ImVec2 mouse = ImGui::GetIO().MousePos;
	if (!std::isfinite(mouse.x) || !std::isfinite(mouse.y)) return false;

	const float renderW = Sprite2DCanvas::Width();
	const float renderH = Sprite2DCanvas::Height();
	if (renderW <= 1.0f || renderH <= 1.0f) return false;

	outGame.x = ((mouse.x - viewport.x) / viewport.width) * renderW - renderW * 0.5f;
	outGame.y = renderH * 0.5f - ((mouse.y - viewport.y) / viewport.height) * renderH;
	return std::isfinite(outGame.x) && std::isfinite(outGame.y);
}

bool ECS::sys_SettingList2D::GameToScreen(const Viewport2D& viewport, const DirectX::XMFLOAT2& gamePoint, ImVec2& outScreen)
{
	if (!viewport.valid) return false;
	const float renderW = Sprite2DCanvas::Width();
	const float renderH = Sprite2DCanvas::Height();
	if (renderW <= 1.0f || renderH <= 1.0f) return false;

	outScreen.x = viewport.x + ((gamePoint.x + renderW * 0.5f) / renderW) * viewport.width;
	outScreen.y = viewport.y + ((renderH * 0.5f - gamePoint.y) / renderH) * viewport.height;
	return std::isfinite(outScreen.x) && std::isfinite(outScreen.y);
}

bool ECS::sys_SettingList2D::IsPointInsideList(World& world, Entity e, const cmp_SettingList2D& list, const DirectX::XMFLOAT2& gamePoint, DirectX::XMFLOAT2* outLocal)
{
	float left = 0.0f;
	float right = 0.0f;
	float top = 0.0f;
	float bottom = 0.0f;
	list.GetLocalInteractiveBounds(left, right, top, bottom);

	const DirectX::XMMATRIX w = ResolveWidgetWorldMatrix(world, e);
	std::array<DirectX::XMFLOAT2, 4> q{
		TransformPoint2D(w, left,  top),
		TransformPoint2D(w, right, top),
		TransformPoint2D(w, right, bottom),
		TransformPoint2D(w, left,  bottom),
	};

	const bool inside = PointInQuad(gamePoint, q);
	if (inside && outLocal)
	{
		DirectX::XMVECTOR det{};
		const DirectX::XMMATRIX inv = DirectX::XMMatrixInverse(&det, w);
		const DirectX::XMVECTOR p = DirectX::XMVectorSet(gamePoint.x, gamePoint.y, 0.0f, 1.0f);
		const DirectX::XMVECTOR lp = DirectX::XMVector3TransformCoord(p, inv);
		DirectX::XMFLOAT3 local{};
		DirectX::XMStoreFloat3(&local, lp);
		outLocal->x = local.x;
		outLocal->y = local.y;
	}
	return inside;
}


void ECS::sys_SettingList2D::UpdateDropdownRuntimeLayout(World& world, Entity e, cmp_SettingList2D& list, const Viewport2D& viewport)
{
	list.runtimeDropdownOpenUp = false;
	list.runtimeDropdownVisibleItems = 0;

	if (!list.IsRuntimeVisible() || !list.IsDropdownMode()) return;

	const int itemCount = static_cast<int>(list.items.size());
	if (itemCount <= 0) return;

	const int requested = std::clamp(list.dropdownMaxVisibleItems, 1, itemCount);
	if (!list.dropdownClampToGameView || !viewport.valid)
	{
		list.runtimeDropdownVisibleItems = requested;
		return;
	}

	const float renderH = Sprite2DCanvas::Height();
	if (renderH <= 1.0f || viewport.height <= 1.0f)
	{
		list.runtimeDropdownVisibleItems = requested;
		return;
	}

	const DirectX::XMMATRIX w = ResolveWidgetWorldMatrix(world, e);
	const float halfHeaderH = list.HeaderHeight() * 0.5f;

	ImVec2 topScreen{};
	ImVec2 bottomScreen{};
	GameToScreen(viewport, TransformPoint2D(w, 0.0f, halfHeaderH), topScreen);
	GameToScreen(viewport, TransformPoint2D(w, 0.0f, -halfHeaderH), bottomScreen);

	const float headerTop = std::min(topScreen.y, bottomScreen.y);
	const float headerBottom = std::max(topScreen.y, bottomScreen.y);
	const float marginPx = std::max(0.0f, list.dropdownViewportMargin);
	const float belowPx = std::max(0.0f, viewport.y + viewport.height - marginPx - headerBottom);
	const float abovePx = std::max(0.0f, headerTop - (viewport.y + marginPx));
	const float pxToGameY = renderH / viewport.height;
	const float belowGame = belowPx * pxToGameY;
	const float aboveGame = abovePx * pxToGameY;

	bool openUp = false;
	float availableGame = belowGame;
	if (list.dropdownAutoFlipUp && aboveGame > belowGame)
	{
		const float requestedPopupH = list.paddingY * 2.0f + static_cast<float>(requested) * list.itemHeight + static_cast<float>(std::max(0, requested - 1)) * list.itemSpacing;
		const float neededWithGap = list.itemSpacing + requestedPopupH;
		if (belowGame < neededWithGap || aboveGame >= neededWithGap)
		{
			openUp = true;
			availableGame = aboveGame;
		}
	}

	// ヘッダーとの隙間分を先に差し引き、候補枠そのものに使える高さだけで表示数を決める。
	const float usablePopupH = std::max(0.0f, availableGame - list.itemSpacing - list.paddingY * 2.0f);
	const float rowStep = std::max(1.0f, list.itemHeight + list.itemSpacing);
	int visible = static_cast<int>(std::floor((usablePopupH + list.itemSpacing) / rowStep));
	visible = std::clamp(visible, 1, requested);

	list.runtimeDropdownOpenUp = openUp;
	list.runtimeDropdownVisibleItems = visible;
	list.scrollOffsetIndex = std::clamp(list.scrollOffsetIndex, 0, list.MaxScrollOffset());
}

bool ECS::sys_SettingList2D::IsLocalPointInsideHeader(const cmp_SettingList2D& list, const DirectX::XMFLOAT2& localPoint)
{
	if (!list.IsDropdownMode()) return false;
	const float halfW = std::max(1.0f, list.size.x) * 0.5f;
	const float halfH = list.HeaderHeight() * 0.5f;
	return localPoint.x >= -halfW && localPoint.x <= halfW &&
		localPoint.y >= -halfH && localPoint.y <= halfH;
}

int ECS::sys_SettingList2D::LocalPointToItemIndex(const cmp_SettingList2D& list, const DirectX::XMFLOAT2& localPoint)
{
	const float itemW = std::max(1.0f, list.size.x - list.paddingX * 2.0f);
	const float left = -list.size.x * 0.5f + list.paddingX;
	const float right = left + itemW;
	if (localPoint.x < left || localPoint.x > right) return -1;

	const int maxVisible = list.MaxVisibleItems();
	const float step = std::max(1.0f, list.itemHeight + list.itemSpacing);

	if (list.IsDropdownMode())
	{
		if (!list.runtimeDropdownOpen) return -1;

		const float firstCenterY = list.runtimeDropdownOpenUp
			? (list.HeaderHeight() * 0.5f + list.itemSpacing + list.paddingY + list.itemHeight * 0.5f)
			: (-list.HeaderHeight() * 0.5f - list.itemSpacing - list.paddingY - list.itemHeight * 0.5f);
		for (int visible = 0; visible < maxVisible; ++visible)
		{
			const int index = list.scrollOffsetIndex + visible;
			if (index < 0 || index >= static_cast<int>(list.items.size())) continue;
			const float cy = list.runtimeDropdownOpenUp
				? (firstCenterY + static_cast<float>(visible) * step)
				: (firstCenterY - static_cast<float>(visible) * step);
			const float yMin = cy - list.itemHeight * 0.5f;
			const float yMax = cy + list.itemHeight * 0.5f;
			if (localPoint.y >= yMin && localPoint.y <= yMax)
			{
				return index;
			}
		}
		return -1;
	}

	const float topCenterY = list.size.y * 0.5f - list.paddingY - list.itemHeight * 0.5f;
	for (int visible = 0; visible < maxVisible; ++visible)
	{
		const int index = list.scrollOffsetIndex + visible;
		if (index < 0 || index >= static_cast<int>(list.items.size())) continue;
		const float cy = topCenterY - static_cast<float>(visible) * step;
		const float yMin = cy - list.itemHeight * 0.5f;
		const float yMax = cy + list.itemHeight * 0.5f;
		if (localPoint.y >= yMin && localPoint.y <= yMax)
		{
			return index;
		}
	}

	return -1;
}

void ECS::sys_SettingList2D::SyncCollision2D(World& world, Entity e, cmp_SettingList2D& list)
{
	if (!list.autoCollision2D) return;

	auto* collision = world.Get<cmp_CollisionNode2D>(e);
	if (!collision)
	{
		collision = world.Emplace<cmp_CollisionNode2D>(e);
	}
	if (!collision) return;

	float left = 0.0f;
	float right = 0.0f;
	float top = 0.0f;
	float bottom = 0.0f;
	list.GetLocalInteractiveBounds(left, right, top, bottom);

	const float halfW = std::max(0.5f, (right - left) * 0.5f);
	const float halfH = std::max(0.5f, (top - bottom) * 0.5f);
	const DirectX::XMFLOAT2 center{ (left + right) * 0.5f, (top + bottom) * 0.5f };

	collision->enabled = list.IsRuntimeInteractable();
	auto& cue = collision->EnsureCue(list.collisionCueName);
	cue.enabled = list.IsRuntimeInteractable();
	cue.startActive = true;
	cue.active = true;
	cue.emitPointerSignals = true;
	cue.emitOverlapSignals = false;
	cue.emitNamedSignals = true;
	cue.debugDraw = list.debugCollision2D;
	cue.plane = CollisionNode2DPlane::XY;
	cue.shape = CollisionNode2DShapeDesc::MakeRect(halfW, halfH);
	cue.shape.localOffset = center;
	cue.scaleLocalOffsetByTransform = false;
	cue.scaleShapeSizeByTransform = false;
}

std::string ECS::sys_SettingList2D::MakeVariableSafeName(std::string s)
{
	for (char& c : s)
	{
		const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
		if (!ok) c = '_';
	}
	if (s.empty()) s = "item";
	return s;
}

void ECS::sys_SettingList2D::ApplyNodeGraphVariable(World& world, const cmp_SettingList2D& list, bool force)
{
	if (list.variableName.empty() && !list.createPerItemVariables) return;
	if (!force && !list.writeVariableEveryFrame && !list.runtimeChanged && !list.runtimeClicked) return;

	bool wrote = false;
	const int selectionCount = list.SelectionCount();
	const std::string selectedNames = list.SelectedNamesCsv();

	world.View<::cmp_NodeGraph>([&](Entity, ::cmp_NodeGraph& graphComponent)
		{
			if (!list.applyToAllNodeGraphs && wrote) return;

			if (!list.variableName.empty())
			{
				auto* variable = graphComponent.graph.FindVariable(list.variableName);
				if (!variable && list.createVariableIfMissing)
				{
					variable = &graphComponent.graph.GetOrAddVariable(list.variableName);
				}
				if (variable)
				{
					if (list.multiSelect)
					{
						variable->intValue = list.SelectedMask();
						variable->floatValue = static_cast<float>(selectionCount);
					}
					else
					{
						variable->intValue = list.selectedIndex;
						variable->floatValue = static_cast<float>(list.selectedIndex);
					}
					variable->boolValue = selectionCount > 0;
					variable->stringValue = selectedNames;
					wrote = true;
				}
			}

			if (list.createPerItemVariables)
			{
				std::string prefix = list.perItemVariablePrefix;
				if (prefix.empty()) prefix = list.variableName.empty() ? std::string("list_") : (list.variableName + "_");
				for (int i = 0; i < static_cast<int>(list.items.size()); ++i)
				{
					const auto& item = list.items[static_cast<size_t>(i)];
					const std::string name = prefix + MakeVariableSafeName(item.name);
					auto* variable = graphComponent.graph.FindVariable(name);
					if (!variable && list.createVariableIfMissing)
					{
						variable = &graphComponent.graph.GetOrAddVariable(name);
					}
					if (!variable) continue;
					const bool selected = list.IsItemSelected(i);
					variable->boolValue = selected;
					variable->intValue = selected ? 1 : 0;
					variable->floatValue = selected ? 1.0f : 0.0f;
					variable->stringValue = item.name;
					wrote = true;
				}
			}
		});
}

float ECS::sys_SettingList2D::ReadScrollInputDelta(const cmp_SettingList2D& list)
{
	if (!ImGui::GetCurrentContext()) return 0.0f;

	const ImGuiIO& io = ImGui::GetIO();
	float delta = list.mouseWheelScroll ? io.MouseWheel : 0.0f;

	// ノートPCのタッチパッド2本指スクロールは環境によって
	// MouseWheel に小さい値で入る場合と、MouseWheelH 側へ入る場合がある。
	// 縦方向が無い場合だけ横方向も候補として拾い、Dropdown候補の閲覧に使えるようにする。
	if (list.touchpadTwoFingerScroll)
	{
		if (std::fabs(delta) <= 0.0001f && std::fabs(io.MouseWheelH) > 0.0001f)
		{
			delta = io.MouseWheelH;
		}
	}

	if (!std::isfinite(delta) || std::fabs(delta) <= 0.0001f) return 0.0f;
	return delta;
}

bool ECS::sys_SettingList2D::ApplyScrollDelta(cmp_SettingList2D& list, float scrollDelta)
{
	if (!std::isfinite(scrollDelta) || std::fabs(scrollDelta) <= 0.0001f) return false;
	if (list.MaxScrollOffset() <= 0)
	{
		list.smoothScrollAccumulator = 0.0f;
		return false;
	}

	// 通常ホイールは 1.0 単位で来るが、タッチパッド2本指スクロールは
	// 0.05〜0.3 程度の小さい値で来ることがある。
	// 小さい入力でもすぐ1行動くよう、入力値そのものを行数として蓄積する。
	const float sensitivity = (std::fabs(scrollDelta) < 0.99f) ? 5.0f : 1.0f;
	list.smoothScrollAccumulator += scrollDelta * sensitivity;
	list.smoothScrollAccumulator = std::clamp(list.smoothScrollAccumulator, -12.0f, 12.0f);

	int offsetDelta = 0;
	while (list.smoothScrollAccumulator >= 1.0f)
	{
		--offsetDelta;
		list.smoothScrollAccumulator -= 1.0f;
	}
	while (list.smoothScrollAccumulator <= -1.0f)
	{
		++offsetDelta;
		list.smoothScrollAccumulator += 1.0f;
	}

	if (offsetDelta == 0) return false;

	const int oldOffset = list.scrollOffsetIndex;
	list.scrollOffsetIndex = std::clamp(list.scrollOffsetIndex + offsetDelta, 0, list.MaxScrollOffset());
	if (oldOffset == list.scrollOffsetIndex)
	{
		// 端で止まった場合は、反対方向へ戻しやすいよう蓄積を消す。
		list.smoothScrollAccumulator = 0.0f;
		return false;
	}
	return true;
}

bool ECS::sys_SettingList2D::HandleScrollInput(World& world, Entity e, cmp_SettingList2D& list, const Viewport2D& viewport)
{
	if (!ImGui::GetCurrentContext()) return false;
	if (!list.IsRuntimeInteractable() || !(list.mouseWheelScroll || list.touchpadTwoFingerScroll)) return false;

	const int frame = ImGui::GetFrameCount();
	if (list.runtimeLastScrollFrame == frame) return false;

	const float wheel = ReadScrollInputDelta(list);
	if (std::fabs(wheel) <= 0.0001f) return false;

	DirectX::XMFLOAT2 mouseGame{};
	Viewport2D unused{};
	if (!ResolveMouseGamePosition(mouseGame, &unused)) return false;

	DirectX::XMFLOAT2 local{};
	const bool viewportOK = !list.requireMouseInsideGameView || viewport.hovered;
	const bool scrollViewInputOK = sys_ScrollView2D::IsPointAllowedForEntity(world, e, mouseGame);
	const bool hover = viewportOK && scrollViewInputOK && IsPointInsideList(world, e, list, mouseGame, &local);
	const bool allowDropdownWideScroll = list.IsDropdownMode() && list.runtimeDropdownOpen && list.scrollOpenDropdownWithoutItemHover && viewportOK && scrollViewInputOK;
	const bool allowListScroll = list.IsDropdownMode()
		? (list.runtimeDropdownOpen && (hover || allowDropdownWideScroll))
		: hover;

	if (!allowListScroll) return false;

	list.runtimeLastScrollFrame = frame;
	const bool changed = ApplyScrollDelta(list, wheel);
	if (changed)
	{
		list.runtimeHoverIndex = hover ? LocalPointToItemIndex(list, local) : -1;
		list.runtimeStatus = "候補をスクロールしました";
	}
	return changed;
}

namespace
{
	// 項目をクリックで選ぶ。選択が変わったかを runtimeChanged に入れる。
	void SelectClickedSettingItem(ECS::cmp_SettingList2D& list, int index)
	{
		const int oldIndex = list.selectedIndex;
		const int oldMask = list.SelectedMask();
		list.SelectIndex(index);
		list.runtimeClicked = true;
		list.runtimeClickedIndex = index;
		list.runtimeChanged = (oldIndex != list.selectedIndex) || (oldMask != list.SelectedMask());
	}

	// 開いた時に選択中の項目が見える位置までスクロールする。
	void ScrollSettingListToSelection(ECS::cmp_SettingList2D& list)
	{
		if (list.selectedIndex < 0) return;
		const int maxVisible = list.MaxVisibleItems();
		if (list.selectedIndex < list.scrollOffsetIndex) list.scrollOffsetIndex = list.selectedIndex;
		else if (list.selectedIndex >= list.scrollOffsetIndex + maxVisible) list.scrollOffsetIndex = list.selectedIndex - maxVisible + 1;
		list.scrollOffsetIndex = std::clamp(list.scrollOffsetIndex, 0, list.MaxScrollOffset());
	}

	void ResetSettingListFrameState(ECS::cmp_SettingList2D& list)
	{
		if (list.runtimePointerBlockFrames > 0) --list.runtimePointerBlockFrames;
		list.runtimeClicked = false;
		list.runtimeChanged = false;
		list.runtimeHover = false;
		list.runtimePressed = false;
		list.runtimeHoverHeader = false;
		list.runtimeHoverIndex = -1;
		list.runtimeClickedIndex = -1;
		list.NormalizeSelection();
	}
}

void ECS::sys_SettingList2D::Update(World& world, float dt)
{
	(void)dt;

	// JSON復元用dt=0更新では入力処理やFontAtlas生成を行わない。
	// Collider用のレイアウト同期だけを済ませる。
	if (world.IsInitializationPass())
	{
		const Viewport2D viewport = ResolveViewport();
		world.View<cmp_SettingList2D>([&](Entity e, cmp_SettingList2D& list)
		{
			list.NormalizeSelection();
			UpdateDropdownRuntimeLayout(world, e, list, viewport);
			SyncCollision2D(world, e, list);
		});
		return;
	}

	PrepareFontResources(world);

	ListPointerInput input{};
	input.hasMouse = ResolveMouseGamePosition(input.mouseGame, &input.viewport);
	input.mouseDown = ImGui::GetCurrentContext() && ImGui::IsMouseDown(ImGuiMouseButton_Left);
	input.mouseClicked = ImGui::GetCurrentContext() && ImGui::IsMouseClicked(ImGuiMouseButton_Left);

	world.View<cmp_SettingList2D>([&](Entity e, cmp_SettingList2D& list)
	{
		ResetSettingListFrameState(list);
		const int beginSelectedIndex = list.selectedIndex;
		const int beginSelectedMask = list.SelectedMask();
		UpdateDropdownRuntimeLayout(world, e, list, input.viewport);
		SyncCollision2D(world, e, list);

		if (!list.IsRuntimeVisible())
		{
			list.runtimeDropdownOpen = false;
			list.runtimeStatus = list.enabled ? "List非表示" : "List無効";
			return;
		}
		if (!list.IsRuntimeInteractable())
		{
			list.runtimeDropdownOpen = false;
			list.runtimeStatus = "Listクリック不可";
			ApplyNodeGraphVariable(world, list, false);
			return;
		}

		DirectX::XMFLOAT2 local{};
		const bool viewportOK = !list.requireMouseInsideGameView || input.viewport.hovered;
		const bool scrollViewInputOK = sys_ScrollView2D::IsPointAllowedForEntity(world, e, input.mouseGame);
		const bool hover = input.hasMouse && viewportOK && scrollViewInputOK && IsPointInsideList(world, e, list, input.mouseGame, &local);
		list.runtimeHover = hover;

		if (list.IsDropdownMode()) HandleDropdownInput(world, e, list, input, hover, local);
		else HandleListBoxInput(world, e, list, input, hover, local);

		ApplyNodeGraphVariable(world, list, false);
		const bool selectionChanged = (beginSelectedIndex != list.selectedIndex) || (beginSelectedMask != list.SelectedMask());
		if (selectionChanged) EmitSettingList2DChangedSignal(world, e, list);
	});
}

// Dropdown: 1欄のクリックで開閉、候補のクリックで選択、外側クリックで閉じる。
void ECS::sys_SettingList2D::HandleDropdownInput(World& world, Entity e, cmp_SettingList2D& list, const ListPointerInput& input,
	bool hover, const DirectX::XMFLOAT2& local)
{
	const bool headerHover = hover && IsLocalPointInsideHeader(list, local);
	list.runtimeHoverHeader = headerHover;
	list.runtimeHoverIndex = hover ? LocalPointToItemIndex(list, local) : -1;

	// スクロールすると同じマウス位置の候補が変わる。
	const bool scrolled = HandleScrollInput(world, e, list, input.viewport);
	if (scrolled) list.runtimeHoverIndex = hover ? LocalPointToItemIndex(list, local) : -1;
	const int hoverIndex = list.runtimeHoverIndex;

	if (input.mouseClicked)
	{
		if (headerHover)
		{
			list.runtimeDropdownOpen = !list.runtimeDropdownOpen;
			if (list.runtimeDropdownOpen) ScrollSettingListToSelection(list);
			list.runtimeClicked = true;
			list.runtimePointerBlockFrames = std::max(list.runtimePointerBlockFrames, 2);
			list.runtimeStatus = list.runtimeDropdownOpen ? "候補を開きました" : "候補を閉じました";
		}
		else if (list.runtimeDropdownOpen && hoverIndex >= 0)
		{
			SelectClickedSettingItem(list, hoverIndex);
			if (!list.multiSelect && list.dropdownCloseWhenSelectSingle) list.runtimeDropdownOpen = false;
			list.runtimePointerBlockFrames = std::max(list.runtimePointerBlockFrames, 2);
		}
		else if (!hover && list.runtimeDropdownOpen && list.dropdownCloseWhenClickOutside)
		{
			list.runtimeDropdownOpen = false;
			list.runtimePointerBlockFrames = std::max(list.runtimePointerBlockFrames, 2);
			list.runtimeStatus = "外側クリックで閉じました";
		}
	}

	list.runtimePressed = hover && input.mouseDown;
	list.runtimeSelectionCount = list.SelectionCount();
	list.runtimeSelectedNames = list.SelectedNamesCsv();
	if (!list.runtimeClicked && !list.runtimeChanged && !scrolled)
	{
		if (headerHover) list.runtimeStatus = "1欄にMouse Hover";
		else if (hoverIndex >= 0) list.runtimeStatus = "候補にMouse Hover";
		else list.runtimeStatus = list.runtimeDropdownOpen ? "候補展開中" : "待機中";
	}
	if (list.runtimeChanged) list.runtimeStatus = "選択を変更しました";
}

// ListBox: 常に全候補を出し、クリックした項目を選ぶ。
void ECS::sys_SettingList2D::HandleListBoxInput(World& world, Entity e, cmp_SettingList2D& list, const ListPointerInput& input,
	bool hover, const DirectX::XMFLOAT2& local)
{
	const int hoverIndex = hover ? LocalPointToItemIndex(list, local) : -1;
	list.runtimeHoverIndex = hoverIndex;
	list.runtimeChanged = list.runtimeChanged || HandleScrollInput(world, e, list, input.viewport);
	if (hoverIndex >= 0 && input.mouseClicked) SelectClickedSettingItem(list, hoverIndex);

	list.runtimePressed = hover && input.mouseDown;
	list.runtimeSelectionCount = list.SelectionCount();
	list.runtimeSelectedNames = list.SelectedNamesCsv();
	list.runtimeStatus = hover ? "Mouse Hover" : "待機中";
	if (list.runtimeClicked) list.runtimeStatus = "項目をクリックしました";
	if (list.runtimeChanged) list.runtimeStatus = "選択を変更しました";
}

uint32_t ECS::sys_SettingList2D::DecodeUtf8Codepoint(const std::string& bytes)
{
	if (bytes.empty()) return 0;
	const unsigned char c0 = static_cast<unsigned char>(bytes[0]);
	if ((c0 & 0x80u) == 0u) return c0;
	if ((c0 & 0xE0u) == 0xC0u && bytes.size() >= 2)
	{
		const unsigned char c1 = static_cast<unsigned char>(bytes[1]);
		return ((c0 & 0x1Fu) << 6) | (c1 & 0x3Fu);
	}
	if ((c0 & 0xF0u) == 0xE0u && bytes.size() >= 3)
	{
		const unsigned char c1 = static_cast<unsigned char>(bytes[1]);
		const unsigned char c2 = static_cast<unsigned char>(bytes[2]);
		return ((c0 & 0x0Fu) << 12) | ((c1 & 0x3Fu) << 6) | (c2 & 0x3Fu);
	}
	if ((c0 & 0xF8u) == 0xF0u && bytes.size() >= 4)
	{
		const unsigned char c1 = static_cast<unsigned char>(bytes[1]);
		const unsigned char c2 = static_cast<unsigned char>(bytes[2]);
		const unsigned char c3 = static_cast<unsigned char>(bytes[3]);
		return ((c0 & 0x07u) << 18) | ((c1 & 0x3Fu) << 12) | ((c2 & 0x3Fu) << 6) | (c3 & 0x3Fu);
	}
	return c0;
}

std::vector<std::string> ECS::sys_SettingList2D::SplitUtf8Text(const std::string& text)
{
	std::vector<std::string> out;
	out.reserve(text.size());
	for (size_t i = 0; i < text.size();)
	{
		const unsigned char c = static_cast<unsigned char>(text[i]);
		size_t len = 1;
		if ((c & 0x80u) == 0u) len = 1;
		else if ((c & 0xE0u) == 0xC0u) len = 2;
		else if ((c & 0xF0u) == 0xE0u) len = 3;
		else if ((c & 0xF8u) == 0xF0u) len = 4;
		if (i + len > text.size()) len = 1;
		out.emplace_back(text.substr(i, len));
		i += len;
	}
	return out;
}

float ECS::sys_SettingList2D::GetDefaultAtlasFontSize()
{
	if (ImGui::GetCurrentContext())
	{
		const float s = ImGui::GetFontSize();
		if (std::isfinite(s) && s > 1.0f) return s;
	}
	return 18.0f;
}

float ECS::sys_SettingList2D::GetStableAtlasFontSize(const std::string& fontPath)
{
	return fontPath.empty() ? GetDefaultAtlasFontSize() : RuntimeFontManager::GetRuntimeBakeSize();
}

ImFont* ECS::sys_SettingList2D::ResolveTextFont(cmp_SettingList2D& list, float atlasFontSize, bool* outFallbackDefault)
{
	if (outFallbackDefault) *outFallbackDefault = false;
	if (!ImGui::GetCurrentContext()) return nullptr;

	list.editorLastFontLoadFailed = false;
	if (list.fontPath.empty())
	{
		return ImGui::GetFont();
	}

	if (!cmp_SettingList2D::IsSupportedFontPath(list.fontPath))
	{
		list.editorLastFontLoadFailed = true;
		if (outFallbackDefault) *outFallbackDefault = true;
		return ImGui::GetFont();
	}

	bool failed = false;
	ImFont* font = RuntimeFontManager::Instance().RequestFont(list.fontPath, atlasFontSize, &failed);
	if (failed)
	{
		list.editorLastFontLoadFailed = true;
	}

	if (!font)
	{
		if (outFallbackDefault) *outFallbackDefault = true;
		return ImGui::GetFont();
	}

	if (font == ImGui::GetFont() && !list.fontPath.empty())
	{
		if (outFallbackDefault) *outFallbackDefault = true;
	}
	return font;
}

bool ECS::sys_SettingList2D::EnsureFontAtlasTexture(bool allowGpuUpload)
{
	if (!ImGui::GetCurrentContext()) return false;

	const int cachedFontCount = RuntimeFontManager::Instance().GetCachedFontCount();

	// Sprite2D描画中はFontAtlasのCPU展開もGPU Texture生成も行わない。
	// GetTexDataAsRGBA32()はImGui 1.92+で未Bake glyphを確定させることがあり、
	// その直後のCreateFromRGBA8()がメイン描画CommandListへ割り込むとGPUキューが停止する。
	if (!allowGpuUpload)
	{
		return g_settingListFontAtlasTexture.GetResource() != nullptr &&
			!g_settingListFontAtlasForceRebuild &&
			g_settingListFontAtlasCachedFontCount == cachedFontCount;
	}

	ImFontAtlas* atlas = ImGui::GetIO().Fonts;
	if (!atlas) return false;

	unsigned char* pixels = nullptr;
	int width = 0;
	int height = 0;
	atlas->GetTexDataAsRGBA32(&pixels, &width, &height);
	if (!pixels || width <= 0 || height <= 0) return false;

	const bool needRebuild =
		g_settingListFontAtlasForceRebuild ||
		!g_settingListFontAtlasTexture.GetResource() ||
		g_settingListFontAtlasWidth != width ||
		g_settingListFontAtlasHeight != height ||
		g_settingListFontAtlasCachedFontCount != cachedFontCount;

	if (!needRebuild) return true;

	if (!g_settingListFontAtlasTexture.CreateFromRGBA8(
		pixels,
		static_cast<uint32_t>(width),
		static_cast<uint32_t>(height),
		Texture::ColorSpace::Linear))
	{
		return false;
	}

	g_settingListFontAtlasWidth = width;
	g_settingListFontAtlasHeight = height;
	g_settingListFontAtlasCachedFontCount = cachedFontCount;
	g_settingListFontAtlasForceRebuild = false;
	return true;
}

void ECS::sys_SettingList2D::PrimeTextGlyphs(cmp_SettingList2D& list, const std::string& text)
{
	if (text.empty() || !ImGui::GetCurrentContext()) return;

	const float requestedAtlasFontSize = GetStableAtlasFontSize(list.fontPath);
	bool fallbackDefault = false;
	ImFont* font = ResolveTextFont(list, requestedAtlasFontSize, &fallbackDefault);
	if (!font) font = ImGui::GetFont();
	if (!font) return;

	const float atlasFontSize = fallbackDefault ? GetDefaultAtlasFontSize() : requestedAtlasFontSize;
	for (const std::string& ch : SplitUtf8Text(text))
	{
		if (ch == "\r" || ch == "\n") continue;
		const uint32_t codepoint = DecodeUtf8Codepoint(ch);
		NoteSettingListGlyphAtlasDependency(font, atlasFontSize, codepoint);
		(void)MeasureGlyph(font, atlasFontSize, 1.0f, ch);
#if defined(IMGUI_VERSION_NUM) && (IMGUI_VERSION_NUM >= 19200)
		if (auto* baked = font->GetFontBaked(std::max(1.0f, atlasFontSize)))
		{
			(void)baked->FindGlyph(static_cast<ImWchar>(codepoint));
		}
#else
		(void)font->FindGlyph(static_cast<ImWchar>(codepoint));
#endif
	}
}

void ECS::sys_SettingList2D::PrepareFontResources(World& world)
{
	if (world.IsInitializationPass() || !ImGui::GetCurrentContext()) return;

	Dx12Device& dev = Dx12Device::Instance();
	if (SceneManager::Instance().IsSceneResourceMutationInProgress() ||
		dev.IsUploadBatchActive() ||
		dev.GetUploadCmdListIfOpen() != nullptr ||
		dev.IsFrameCommandListOpen())
	{
		return;
	}

	bool hasVisibleText = false;
	bool requestedCustomFont = false;
	auto primeAll = [&]()
		{
			world.View<cmp_SettingList2D>([&](Entity, cmp_SettingList2D& list)
				{
					if (!list.IsRuntimeVisible()) return;
					if (!list.drawHeaderText && !list.drawItemText) return;

					hasVisibleText = true;
					requestedCustomFont = requestedCustomFont || !list.fontPath.empty();
					if (list.drawHeaderText)
					{
						PrimeTextGlyphs(list, list.DisplaySelectedText());
					}
					if (list.drawItemText)
					{
						for (const auto& item : list.items)
						{
							PrimeTextGlyphs(list, item.Text());
						}
					}
				});
		};

	primeAll();
	if (!hasVisibleText) return;

	if (requestedCustomFont && RuntimeFontManager::Instance().GetPendingFontCount() > 0)
	{
		RuntimeFontManager::Instance().ProcessPendingBeforeNewFrame();
		primeAll();
	}

	(void)EnsureFontAtlasTexture(true);
}

ImVec2 ECS::sys_SettingList2D::MeasureGlyph(ImFont* font, float atlasFontSize, float drawScale, const std::string& bytes)
{
	if (!font || bytes.empty()) return ImVec2(0.0f, 0.0f);
	const char* b = bytes.c_str();
	const char* e = b + bytes.size();
	ImVec2 s = font->CalcTextSizeA(std::max(1.0f, atlasFontSize), FLT_MAX, 0.0f, b, e);
	if (bytes == " ") s.x = std::max(s.x, atlasFontSize * 0.33f);
	if (bytes == "\t") s.x = std::max(s.x, atlasFontSize * 1.25f);
	if (s.y <= 0.0f) s.y = atlasFontSize;
	s.x *= std::max(0.0001f, drawScale);
	s.y *= std::max(0.0001f, drawScale);
	return s;
}

void ECS::sys_SettingList2D::DrawTextSpriteAtLocal(
	SpriteShader& sprite,
	cmp_SettingList2D& list,
	const DirectX::XMMATRIX& world,
	const std::string& text,
	float localLeft,
	float localCenterY,
	float maxWidth,
	const DirectX::XMFLOAT4& color)
{
	if (text.empty() || maxWidth <= 1.0f || !ImGui::GetCurrentContext()) return;

	const float requestedAtlasFontSize = GetStableAtlasFontSize(list.fontPath);
	bool fallbackDefault = false;
	ImFont* font = ResolveTextFont(list, requestedAtlasFontSize, &fallbackDefault);
	if (!font) font = ImGui::GetFont();
	if (!font) return;

	const float atlasFontSize = fallbackDefault ? GetDefaultAtlasFontSize() : requestedAtlasFontSize;
	const float drawScale = std::max(1.0f, list.textFontSize) / std::max(1.0f, atlasFontSize);

	const std::vector<std::string> chars = SplitUtf8Text(text);
	if (chars.empty()) return;

	struct Glyph
	{
		std::string bytes;
		uint32_t codepoint = 0;
		ImVec2 pos{};
		ImVec2 size{};
	};

	std::vector<Glyph> glyphs;
	glyphs.reserve(chars.size());

	float x = 0.0f;
	float totalH = std::max(1.0f, list.textFontSize);
	for (const std::string& ch : chars)
	{
		if (ch == "\r" || ch == "\n") break; // リスト項目は1行だけ表示する。
		Glyph g{};
		g.bytes = ch;
		g.codepoint = DecodeUtf8Codepoint(ch);
		NoteSettingListGlyphAtlasDependency(font, atlasFontSize, g.codepoint);
		g.pos = ImVec2(x, 0.0f);
		g.size = MeasureGlyph(font, atlasFontSize, drawScale, ch);
		if (x > maxWidth) break;
		glyphs.push_back(std::move(g));
		x += glyphs.back().size.x;
		totalH = std::max(totalH, glyphs.back().size.y);
	}
	if (glyphs.empty()) return;
	if (!EnsureFontAtlasTexture(false)) return;

	const float originLeft = localLeft;
	const float originTop = localCenterY + totalH * 0.5f;
	const float clipMinX = 0.0f;
	const float clipMaxX = maxWidth;

	for (const Glyph& glyph : glyphs)
	{
		if (glyph.codepoint == 0) continue;

		const ImFontGlyph* gg = nullptr;
#if defined(IMGUI_VERSION_NUM) && (IMGUI_VERSION_NUM >= 19200)
		if (auto* baked = font->GetFontBaked(std::max(1.0f, atlasFontSize)))
		{
			gg = baked->FindGlyph(static_cast<ImWchar>(glyph.codepoint));
			if (!gg && glyph.codepoint != static_cast<uint32_t>('?'))
			{
				gg = baked->FindGlyph(static_cast<ImWchar>('?'));
			}
		}
#else
		gg = font->FindGlyph(static_cast<ImWchar>(glyph.codepoint));
		if (!gg && glyph.codepoint != static_cast<uint32_t>('?'))
		{
			gg = font->FindGlyph(static_cast<ImWchar>('?'));
		}
#endif
		if (!gg) continue;

		const float glyphLeft = glyph.pos.x + gg->X0 * drawScale;
		const float glyphTop = glyph.pos.y + gg->Y0 * drawScale;
		const float glyphRight = glyph.pos.x + gg->X1 * drawScale;
		const float glyphBottom = glyph.pos.y + gg->Y1 * drawScale;

		const float x0 = std::max(glyphLeft, clipMinX);
		const float x1 = std::min(glyphRight, clipMaxX);
		if (x1 <= x0 || glyphBottom <= glyphTop) continue;
		if (gg->U1 <= gg->U0 || gg->V1 <= gg->V0) continue;

		const float invGlyphW = 1.0f / std::max(0.0001f, glyphRight - glyphLeft);
		const float u0 = gg->U0 + (x0 - glyphLeft) * invGlyphW * (gg->U1 - gg->U0);
		const float u1 = gg->U0 + (x1 - glyphLeft) * invGlyphW * (gg->U1 - gg->U0);

		DirectX::XMFLOAT4 rect{};
		rect.x = originLeft + (x0 + x1) * 0.5f;
		rect.y = originTop - (glyphTop + glyphBottom) * 0.5f;
		rect.z = x1 - x0;
		rect.w = glyphBottom - glyphTop;

		DirectX::XMFLOAT4 uv{ u0, gg->V0, u1, gg->V1 };
		sprite.DrawRegion(g_settingListFontAtlasTexture, &rect, &uv, &color, world);
	}
}

void ECS::sys_SettingList2D::DrawOneList(World& world, SpriteShader& sprite, Entity e, cmp_SettingList2D& list)
{
	if (!list.IsRuntimeVisible()) return;

	const Viewport2D viewport = ResolveViewport();
	UpdateDropdownRuntimeLayout(world, e, list, viewport);
	HandleScrollInput(world, e, list, viewport);
	const DirectX::XMMATRIX w = ResolveWidgetWorldMatrix(world, e);
	const float itemW = std::max(1.0f, list.size.x - list.paddingX * 2.0f);
	const float step = std::max(1.0f, list.itemHeight + list.itemSpacing);

	if (list.IsDropdownMode())
	{
		const DirectX::XMFLOAT4 headerRect{ 0.0f, 0.0f, list.size.x, list.HeaderHeight() };
		const Texture* headerTex = list.headerTexture ? list.headerTexture.get() : (list.frameTexture ? list.frameTexture.get() : (list.itemTexture ? list.itemTexture.get() : nullptr));
		if (headerTex)
		{
			sprite.Draw(*headerTex, &headerRect, &list.frameColor, w);
		}

		if (list.drawHeaderText)
		{
			const float tx = -list.size.x * 0.5f + list.paddingX + list.textOffset.x;
			const float ty = list.textOffset.y;
			const float maxTextW = std::max(1.0f, list.size.x - list.paddingX * 2.0f - list.textOffset.x - 48.0f);
			DrawTextSpriteAtLocal(sprite, list, w, list.DisplaySelectedText(), tx, ty, maxTextW, list.textColor);
		}

		if (!list.runtimeDropdownOpen) return;

		const float popupH = list.DropdownPopupHeight();
		const Texture* popupFrameTex = list.dropdownFrameTexture ? list.dropdownFrameTexture.get() : list.frameTexture.get();
		if (popupH > 0.0f && popupFrameTex)
		{
			const float popupCy = list.runtimeDropdownOpenUp
				? (list.HeaderHeight() * 0.5f + list.itemSpacing + popupH * 0.5f)
				: (-list.HeaderHeight() * 0.5f - list.itemSpacing - popupH * 0.5f);
			const DirectX::XMFLOAT4 popupRect{ 0.0f, popupCy, list.size.x, popupH };
			sprite.Draw(*popupFrameTex, &popupRect, &list.frameColor, w);
		}

		const int maxVisible = list.MaxVisibleItems();
		const float firstCenterY = list.runtimeDropdownOpenUp
			? (list.HeaderHeight() * 0.5f + list.itemSpacing + list.paddingY + list.itemHeight * 0.5f)
			: (-list.HeaderHeight() * 0.5f - list.itemSpacing - list.paddingY - list.itemHeight * 0.5f);
		for (int visible = 0; visible < maxVisible; ++visible)
		{
			const int index = list.scrollOffsetIndex + visible;
			if (index < 0 || index >= static_cast<int>(list.items.size())) continue;

			const bool selected = list.IsItemSelected(index);
			const auto& item = list.items[static_cast<size_t>(index)];
			const float cy = list.runtimeDropdownOpenUp
				? (firstCenterY + static_cast<float>(visible) * step)
				: (firstCenterY - static_cast<float>(visible) * step);
			const DirectX::XMFLOAT4 itemRect{ 0.0f, cy, itemW, list.itemHeight };

			const Texture* tex = nullptr;
			if (selected && list.selectedItemTexture) tex = list.selectedItemTexture.get();
			else if (item.texture) tex = item.texture.get();
			else if (list.itemTexture) tex = list.itemTexture.get();

			if (tex)
			{
				const DirectX::XMFLOAT4& color = selected ? list.selectedItemColor : list.itemColor;
				sprite.Draw(*tex, &itemRect, &color, w);
			}

			if (selected && list.markTexture && list.markSize.x > 0.0f && list.markSize.y > 0.0f)
			{
				const DirectX::XMFLOAT4 markRect{ list.markOffset.x, cy + list.markOffset.y, list.markSize.x, list.markSize.y };
				sprite.Draw(*list.markTexture, &markRect, &list.markColor, w);
			}

			if (list.drawItemText)
			{
				const float baseTx = -list.size.x * 0.5f + list.paddingX + list.textOffset.x;
				const float markRight = list.markTexture ? (list.markOffset.x + list.markSize.x * 0.5f + 8.0f) : baseTx;
				const float tx = std::max(baseTx, markRight);
				const float ty = cy + list.textOffset.y;
				const float maxTextW = std::max(1.0f, list.size.x * 0.5f - list.paddingX - tx - 16.0f);
				DrawTextSpriteAtLocal(sprite, list, w, item.Text(), tx, ty, maxTextW, selected ? list.selectedTextColor : list.textColor);
			}
		}
		return;
	}

	const DirectX::XMFLOAT4 fullRect{ 0.0f, 0.0f, list.size.x, list.size.y };
	if (list.frameTexture)
	{
		sprite.Draw(*list.frameTexture, &fullRect, &list.frameColor, w);
	}

	const int maxVisible = list.MaxVisibleItems();
	const float topCenterY = list.size.y * 0.5f - list.paddingY - list.itemHeight * 0.5f;

	for (int visible = 0; visible < maxVisible; ++visible)
	{
		const int index = list.scrollOffsetIndex + visible;
		if (index < 0 || index >= static_cast<int>(list.items.size())) continue;

		const bool selected = list.IsItemSelected(index);
		const auto& item = list.items[static_cast<size_t>(index)];
		const float cy = topCenterY - static_cast<float>(visible) * step;
		const DirectX::XMFLOAT4 itemRect{ 0.0f, cy, itemW, list.itemHeight };

		const Texture* tex = nullptr;
		if (selected && list.selectedItemTexture) tex = list.selectedItemTexture.get();
		else if (item.texture) tex = item.texture.get();
		else if (list.itemTexture) tex = list.itemTexture.get();

		if (tex)
		{
			const DirectX::XMFLOAT4& color = selected ? list.selectedItemColor : list.itemColor;
			sprite.Draw(*tex, &itemRect, &color, w);
		}

		if (selected && list.markTexture && list.markSize.x > 0.0f && list.markSize.y > 0.0f)
		{
			const DirectX::XMFLOAT4 markRect{ list.markOffset.x, cy + list.markOffset.y, list.markSize.x, list.markSize.y };
			sprite.Draw(*list.markTexture, &markRect, &list.markColor, w);
		}

		if (list.drawItemText)
		{
			const float baseTx = -list.size.x * 0.5f + list.paddingX + list.textOffset.x;
			const float markRight = list.markTexture ? (list.markOffset.x + list.markSize.x * 0.5f + 8.0f) : baseTx;
			const float tx = std::max(baseTx, markRight);
			const float ty = cy + list.textOffset.y;
			const float maxTextW = std::max(1.0f, list.size.x * 0.5f - list.paddingX - tx - 16.0f);
			DrawTextSpriteAtLocal(sprite, list, w, item.Text(), tx, ty, maxTextW, selected ? list.selectedTextColor : list.textColor);
		}
	}
}

void ECS::sys_SettingList2D::EditorPreview(World& world, float dt)
{
	(void)dt;
	PrepareFontResources(world);
}

void ECS::sys_SettingList2D::DrawSprite2D(World& world)
{
	std::vector<DrawItem> items;
	items.reserve(64);
	int order = 0;
	world.View<cmp_SettingList2D>([&](Entity e, cmp_SettingList2D& list)
		{
			if (list.IsRuntimeVisible())
			{
				DrawItem item{};
				item.layer = list.layer;
				item.order = order;
				item.e = e;
				item.list = &list;
				items.push_back(item);
			}
			++order;
		});

	std::stable_sort(items.begin(), items.end(), [](const DrawItem& a, const DrawItem& b)
		{
			if (a.layer != b.layer) return a.layer < b.layer;
			return a.order < b.order;
		});

	SpriteShader& sprite = ShaderManager::Instance().Sprite2D();
	for (auto& item : items)
	{
		if (item.list)
		{
			const bool clipped = sys_ScrollView2D::PushEntityClip(world, item.e);
			DrawOneList(world, sprite, item.e, *item.list);
			if (clipped) sys_ScrollView2D::PopEntityClip();
		}
	}
}

namespace HRGen_sys_SettingList2D
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_SettingList2D);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_SettingList2D>();
	}

	static void Cmd_Rebuild(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		if (host.RebuildScenePipelines) host.RebuildScenePipelines(scene);
		if (host.Log)
		{
			const std::string message = HotReload::MakeCommandLabel(kTypeKey, ": rebuild requested");
			host.Log(message.c_str());
		}
	}
}

void Register_sys_SettingList2D(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_SettingList2D, 517, &HRGen_sys_SettingList2D::InstallFeature);
	}

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_SettingList2D, &HRGen_sys_SettingList2D::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_SettingList2D::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_SettingList2D::kTypeKey);
		host.Log(message.c_str());
	}
}
