#include "Pch.h"
#include "Scr/Common/Render/sys_RenderSprite2D.h"

#include "Framework/Graphics/Resources/TextureHitTest.h"
#include "Framework/Runtime/EditorBridge.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"
#include "Scr/Common/Ui/sys_ScrollView2D.h"

// System実装。ヘッダー側は宣言と型定義のみを保持する。
namespace ECS
{

// -----------------------------------------------------------------------------
// Transform / 2D描画用ワールド行列
// -----------------------------------------------------------------------------
Math::Matrix sys_RenderSprite2D::BuildFreshTransformWorldMatrix(World& world, Entity e, const TransformComponent& tr, int depth)
{
	(void)e;
	if (depth > 64)
	{
		return tr.world;
	}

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

DirectX::XMMATRIX sys_RenderSprite2D::ApplySpriteTransformScaleMode(const DirectX::XMMATRIX& matrix, int transformScaleMode)
{
	const auto mode = static_cast<cmp_SpriteRenderer::TransformScaleMode>(std::clamp(transformScaleMode, 0, 4));
	if (mode == cmp_SpriteRenderer::TransformScaleMode::Free)
	{
		return matrix;
	}

	Math::Matrix m(matrix);
	Math::Vector3 scale{};
	Math::Quaternion rotation{};
	Math::Vector3 translation{};
	if (!m.Decompose(scale, rotation, translation))
	{
		return matrix;
	}

	const float absX = std::abs(scale.x);
	const float absY = std::abs(scale.y);
	const float maxAbs = std::max(absX, absY);
	float uniform = maxAbs;

	switch (mode)
	{
	case cmp_SpriteRenderer::TransformScaleMode::UniformMin:
		uniform = std::min(absX, absY);
		if (uniform <= 0.000001f) uniform = maxAbs;
		break;
	case cmp_SpriteRenderer::TransformScaleMode::FollowX:
		uniform = (absX > 0.000001f) ? absX : absY;
		break;
	case cmp_SpriteRenderer::TransformScaleMode::FollowY:
		uniform = (absY > 0.000001f) ? absY : absX;
		break;
	case cmp_SpriteRenderer::TransformScaleMode::UniformMax:
	default:
		uniform = maxAbs;
		break;
	}

	if (uniform <= 0.000001f || !std::isfinite(uniform))
	{
		return matrix;
	}

	const float sx = std::copysign(uniform, scale.x == 0.0f ? 1.0f : scale.x);
	const float sy = std::copysign(uniform, scale.y == 0.0f ? 1.0f : scale.y);
	const Math::Matrix fixed =
		Math::Matrix::CreateScale(sx, sy, scale.z) *
		Math::Matrix::CreateFromQuaternion(rotation) *
		Math::Matrix::CreateTranslation(translation);
	return static_cast<DirectX::XMMATRIX>(fixed);
}

DirectX::XMMATRIX sys_RenderSprite2D::ResolveSpriteWorldMatrix(World& world, Entity e, cmp_SpriteRenderer& sr)
{
	DirectX::XMMATRIX w = sr.world;

	if (auto* tr = world.Get<TransformComponent>(e))
	{
		// Sprite2D は描画直前に Transform を再計算する。
		// ImGui/Gizmo/NodeGraph が直接 Transform を編集した直後でも現在値で描画する。
		tr->world = BuildFreshTransformWorldMatrix(world, e, *tr);
		tr->dirty = false;
		w = sr.world * static_cast<DirectX::XMMATRIX>(tr->world);
	}

	w = ApplySpriteTransformScaleMode(w, sr.transformScaleMode);

	return w;
}

sys_RenderSprite2D::NineSliceWorldScale sys_RenderSprite2D::SplitNineSliceWorldScale(const DirectX::XMMATRIX& world)
{
	NineSliceWorldScale out{};
	out.worldNoXYScale = world;

	Math::Matrix m(world);
	Math::Vector3 scale{};
	Math::Quaternion rotation{};
	Math::Vector3 translation{};
	if (!m.Decompose(scale, rotation, translation))
	{
		return out;
	}

	if (!std::isfinite(scale.x) || !std::isfinite(scale.y))
	{
		return out;
	}

	out.scaleX = std::abs(scale.x);
	out.scaleY = std::abs(scale.y);

	const float signX = (scale.x < 0.0f) ? -1.0f : 1.0f;
	const float signY = (scale.y < 0.0f) ? -1.0f : 1.0f;
	const float zScale = std::isfinite(scale.z) ? scale.z : 1.0f;

	// 9-slice は Transform Scale を「全体サイズ」にだけ反映し、
	// 角/縁の太さは sprite rect 側のピクセル値で固定する。
	// そのため world から X/Y の拡縮だけを抜き、符号反転・回転・移動は残す。
	const Math::Matrix noXYScale =
		Math::Matrix::CreateScale(signX, signY, zScale) *
		Math::Matrix::CreateFromQuaternion(rotation) *
		Math::Matrix::CreateTranslation(translation);
	out.worldNoXYScale = static_cast<DirectX::XMMATRIX>(noXYScale);

	return out;
}

bool sys_RenderSprite2D::IsValidViewport(const SpriteEditViewport& viewport)
{
	return viewport.valid && viewport.width > 1.0f && viewport.height > 1.0f &&
		std::isfinite(viewport.x) && std::isfinite(viewport.y) &&
		std::isfinite(viewport.width) && std::isfinite(viewport.height);
}

// -----------------------------------------------------------------------------
// エディタViewと座標の変換
// -----------------------------------------------------------------------------
sys_RenderSprite2D::SpriteEditViewport sys_RenderSprite2D::ResolveSpriteEditViewport()
{
	SpriteEditViewport out{};

	if (EditorRuntimeState::IsEditorUiVisible())
	{
		const EditorRuntimeState::GameViewport gameViewport = EditorRuntimeState::GetGameViewport();
		if (gameViewport.IsValid() && EditorRuntimeState::HasCurrentFrameDrawTarget(gameViewport))
		{
			const auto& vp = gameViewport;
			out.x = vp.x;
			out.y = vp.y;
			out.width = vp.width;
			out.height = vp.height;
			out.valid = true;
			out.hovered = vp.hovered;
			out.clip = s_clipToViewport;
			out.drawList = vp.drawList;
			return out;
		}
	}

	ImGuiViewport* mainVp = ImGui::GetMainViewport();
	out.drawList = ImGui::GetForegroundDrawList(mainVp);
	out.x = mainVp ? mainVp->Pos.x : 0.0f;
	out.y = mainVp ? mainVp->Pos.y : 0.0f;
	out.width = mainVp ? mainVp->Size.x : ImGui::GetIO().DisplaySize.x;
	out.height = mainVp ? mainVp->Size.y : ImGui::GetIO().DisplaySize.y;
	out.valid = out.width > 1.0f && out.height > 1.0f;
	out.clip = false;

	const ImVec2 mouse = ImGui::GetIO().MousePos;
	out.hovered = mouse.x >= out.x && mouse.x <= out.x + out.width &&
		mouse.y >= out.y && mouse.y <= out.y + out.height;
	return out;
}

bool sys_RenderSprite2D::GamePointToViewportScreen(const SpriteEditViewport& viewport, const DirectX::XMFLOAT2& gamePoint, ImVec2& out)
{
	if (!IsValidViewport(viewport)) return false;

	const float renderW = Sprite2DCanvas::Width();
	const float renderH = Sprite2DCanvas::Height();
	if (renderW <= 1.0f || renderH <= 1.0f) return false;

	out.x = viewport.x + (gamePoint.x + renderW * 0.5f) * (viewport.width / renderW);
	out.y = viewport.y + (renderH * 0.5f - gamePoint.y) * (viewport.height / renderH);
	return std::isfinite(out.x) && std::isfinite(out.y);
}

bool sys_RenderSprite2D::ViewportScreenToGamePoint(const SpriteEditViewport& viewport, const ImVec2& screenPoint, DirectX::XMFLOAT2& out)
{
	if (!IsValidViewport(viewport)) return false;
	const float renderW = Sprite2DCanvas::Width();
	const float renderH = Sprite2DCanvas::Height();
	if (renderW <= 1.0f || renderH <= 1.0f) return false;

	const float nx = (screenPoint.x - viewport.x) / viewport.width;
	const float ny = (screenPoint.y - viewport.y) / viewport.height;
	if (!std::isfinite(nx) || !std::isfinite(ny)) return false;
	out.x = nx * renderW - renderW * 0.5f;
	out.y = renderH * 0.5f - ny * renderH;
	return std::isfinite(out.x) && std::isfinite(out.y);
}

bool sys_RenderSprite2D::PointInTriangle(const ImVec2& p, const ImVec2& a, const ImVec2& b, const ImVec2& c)
{
	const float d1 = (p.x - b.x) * (a.y - b.y) - (a.x - b.x) * (p.y - b.y);
	const float d2 = (p.x - c.x) * (b.y - c.y) - (b.x - c.x) * (p.y - c.y);
	const float d3 = (p.x - a.x) * (c.y - a.y) - (c.x - a.x) * (p.y - a.y);
	const bool hasNeg = (d1 < 0.0f) || (d2 < 0.0f) || (d3 < 0.0f);
	const bool hasPos = (d1 > 0.0f) || (d2 > 0.0f) || (d3 > 0.0f);
	return !(hasNeg && hasPos);
}

bool sys_RenderSprite2D::PointInQuad(const ImVec2& p, const std::array<ImVec2, 4>& q)
{
	return PointInTriangle(p, q[0], q[1], q[2]) || PointInTriangle(p, q[0], q[2], q[3]);
}

bool sys_RenderSprite2D::PointInWorldTriangle(const DirectX::XMFLOAT2& p, const DirectX::XMFLOAT2& a,
			const DirectX::XMFLOAT2& b, const DirectX::XMFLOAT2& c)
{
	const float d1 = (p.x - b.x) * (a.y - b.y) - (a.x - b.x) * (p.y - b.y);
	const float d2 = (p.x - c.x) * (b.y - c.y) - (b.x - c.x) * (p.y - c.y);
	const float d3 = (p.x - a.x) * (c.y - a.y) - (c.x - a.x) * (p.y - a.y);
	const bool hasNeg = (d1 < 0.0f) || (d2 < 0.0f) || (d3 < 0.0f);
	const bool hasPos = (d1 > 0.0f) || (d2 > 0.0f) || (d3 > 0.0f);
	return !(hasNeg && hasPos);
}

bool sys_RenderSprite2D::PointInWorldQuad(const DirectX::XMFLOAT2& p, const std::array<DirectX::XMFLOAT2, 4>& q)
{
	return PointInWorldTriangle(p, q[0], q[1], q[2]) || PointInWorldTriangle(p, q[0], q[2], q[3]);
}

bool sys_RenderSprite2D::BuildSpritePickItem(World& world, Entity e, cmp_SpriteRenderer& sr,
			const SpriteEditViewport* viewport, int order, SpritePickItem& out)
{
	if (!sr.enabled) return false;
	const bool isGauge = sr.drawMode == static_cast<int>(cmp_SpriteRenderer::DrawMode::GaugeBar);
	if (!sr.texture && !isGauge) return false;

	DirectX::XMFLOAT4 r{};
	if (!sr.GetEffectiveRect(r)) return false;

	const float left = r.x - r.z * 0.5f;
	const float right = r.x + r.z * 0.5f;
	const float top = r.y + r.w * 0.5f;
	const float bottom = r.y - r.w * 0.5f;

	const DirectX::XMFLOAT2 localCorners[4]
	{
		{ left,  top },
		{ right, top },
		{ right, bottom },
		{ left,  bottom },
	};

	const DirectX::XMMATRIX w = ResolveSpriteWorldMatrix(world, e, sr);

	out = {};
	out.layer = sr.layer;
	out.order = order;
	out.e = e;
	out.sr = &sr;
	out.rect = r;
	DirectX::XMStoreFloat4x4(&out.world, w);

	for (int i = 0; i < 4; ++i)
	{
		const DirectX::XMVECTOR local = DirectX::XMVectorSet(localCorners[i].x, localCorners[i].y, 0.0f, 1.0f);
		const DirectX::XMVECTOR worldPos = DirectX::XMVector3TransformCoord(local, w);
		DirectX::XMFLOAT3 p3{};
		DirectX::XMStoreFloat3(&p3, worldPos);
		out.worldCorners[i] = { p3.x, p3.y };
	}

	if (viewport && IsValidViewport(*viewport))
	{
		out.hasScreenCorners = true;
		for (int i = 0; i < 4; ++i)
		{
			if (!GamePointToViewportScreen(*viewport, out.worldCorners[i], out.screenCorners[i]))
			{
				out.hasScreenCorners = false;
				break;
			}
		}
	}

	return true;
}

// -----------------------------------------------------------------------------
// Sprite選択とヒットテスト
// -----------------------------------------------------------------------------
std::vector<sys_RenderSprite2D::SpritePickItem> sys_RenderSprite2D::BuildPickItems(World& world, const SpriteEditViewport* viewport)
{
	std::vector<SpritePickItem> items;
	items.reserve(128);

	int order = 0;
	world.View<cmp_SpriteRenderer>([&](Entity e, cmp_SpriteRenderer& sr)
		{
			SpritePickItem item{};
			if (BuildSpritePickItem(world, e, sr, viewport, order, item))
			{
				items.push_back(item);
			}
			++order;
		});

	std::stable_sort(items.begin(), items.end(),
		[](const SpritePickItem& a, const SpritePickItem& b)
		{
			if (a.layer != b.layer) return a.layer < b.layer;
			return a.order < b.order;
		});

	return items;
}

bool sys_RenderSprite2D::IsSelected(Entity e)
{
	return EditorBridge::Selection::IsEcsSelected(e);
}

bool sys_RenderSprite2D::IsSpritePickPixelVisible(World& world, const SpritePickItem& item, const DirectX::XMFLOAT2& gamePoint)
{
	if (!item.sr) return false;
	const bool isGauge = item.sr->drawMode == static_cast<int>(cmp_SpriteRenderer::DrawMode::GaugeBar);
	if (!item.sr->texture && !isGauge) return false;
	if (!sys_ScrollView2D::IsDrawPointAllowedForEntity(world, item.e, gamePoint)) return false;

	const auto mode = static_cast<cmp_SpriteRenderer::DrawMode>(
		std::clamp(item.sr->drawMode, 0, 2));
	switch (mode)
	{
	case cmp_SpriteRenderer::DrawMode::Normal:
		if (item.sr->color.w <= 0.001f) return false;
		return TextureHitTest::HitTest(*item.sr->texture,
			DirectX::XMLoadFloat4x4(&item.world), &item.rect, gamePoint, 8);

	case cmp_SpriteRenderer::DrawMode::NineSlice:
		// 9-slice has compound source mapping. Keep the visible composite quad selectable.
		return item.sr->color.w > 0.001f;

	case cmp_SpriteRenderer::DrawMode::GaugeBar:
		// GaugeBarはTexture未指定でもsolid fallbackで描画できる。
		if (item.sr->color.w > 0.001f) return true;
		return item.sr->gaugeFillColor.w > 0.001f &&
			item.sr->GetNormalizedGaugeValue() > 0.000001f;
	}

	return false;
}

const sys_RenderSprite2D::SpritePickItem* sys_RenderSprite2D::FindTopmostAtScreenPoint(World& world, const std::vector<SpritePickItem>& items,
			const SpriteEditViewport& viewport, const ImVec2& screenPoint)
{
	DirectX::XMFLOAT2 gamePoint{};
	if (!ViewportScreenToGamePoint(viewport, screenPoint, gamePoint)) return nullptr;

	for (auto it = items.rbegin(); it != items.rend(); ++it)
	{
		if (!it->hasScreenCorners) continue;
		if (!PointInQuad(screenPoint, it->screenCorners)) continue;
		if (IsSpritePickPixelVisible(world, *it, gamePoint)) return &*it;
	}
	return nullptr;
}

const sys_RenderSprite2D::SpritePickItem* sys_RenderSprite2D::FindTopmostAtGamePoint(World& world, const std::vector<SpritePickItem>& items,
			const DirectX::XMFLOAT2& gamePoint)
{
	for (auto it = items.rbegin(); it != items.rend(); ++it)
	{
		if (!PointInWorldQuad(gamePoint, it->worldCorners)) continue;
		if (IsSpritePickPixelVisible(world, *it, gamePoint)) return &*it;
	}
	return nullptr;
}

void sys_RenderSprite2D::DrawSpriteRectOverlay(const SpriteEditViewport& viewport, const std::vector<SpritePickItem>& items, Entity hovered)
{
	if (!viewport.drawList || !IsValidViewport(viewport)) return;
	bool hasSelectedSprite = false;
	for (const auto& item : items)
	{
		if (IsSelected(item.e)) { hasSelectedSprite = true; break; }
	}
	if (!s_drawSpriteRects && !hasSelectedSprite) return;

	const bool useClip = viewport.clip && std::isfinite(viewport.x + viewport.width) && std::isfinite(viewport.y + viewport.height);
	if (useClip)
	{
		viewport.drawList->PushClipRect(ImVec2(viewport.x, viewport.y),
			ImVec2(viewport.x + viewport.width, viewport.y + viewport.height), true);
	}

	for (const SpritePickItem& item : items)
	{
		if (!item.hasScreenCorners) continue;

		const bool selected = IsSelected(item.e);
		const bool isHover = hovered.IsValid() && item.e == hovered;
		if (!s_drawSpriteRects && !selected) continue;
		if (s_drawOnlySelectedRect && !selected && !isHover) continue;

		const bool primary = selected && EditorBridge::Selection::HasEcs() && EditorBridge::Selection::GetEcs() == item.e;
		const ImU32 color = selected
			? (primary ? IM_COL32(255, 148, 20, 255) : IM_COL32(30, 200, 255, 255))
			: (isHover ? IM_COL32(255, 220, 80, 255) : IM_COL32(80, 190, 255, 190));
		const float thickness = selected ? 3.0f : (isHover ? 2.5f : 1.5f);

		viewport.drawList->AddPolyline(item.screenCorners.data(), 4, color, ImDrawFlags_Closed, thickness);

		if (selected && s_drawSpriteRects)
		{
			for (const ImVec2& p : item.screenCorners)
			{
				viewport.drawList->AddCircleFilled(p, 4.0f, color, 12);
			}
		}

		if (s_drawSpriteLabels && (selected || isHover))
		{
			char label[64]{};
			std::snprintf(label, sizeof(label), "Sprite2D (%u,%u)", item.e.index, item.e.generation);
			viewport.drawList->AddText(ImVec2(item.screenCorners[0].x + 4.0f, item.screenCorners[0].y + 4.0f), color, label);
		}
	}

	if (useClip)
	{
		viewport.drawList->PopClipRect();
	}
}

void sys_RenderSprite2D::DrawSpritePickerDebugWindow(World& world, size_t spriteCount, Entity hovered)
{
	if (!EditorRuntimeState::IsEditorUiFrameVisible()) return;
	if (!EditorRuntimeState::IsEditorUiVisible()) return;

	ImGui::Begin("デバッグ###Debug");
	ImGui::Separator();
	if (ImGui::CollapsingHeader("スプライト2D 矩形選択###Sprite2D Rect Select", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::Checkbox("クリック選択スプライト矩形###Click Select Sprite Rect", &s_pickEnabled);
		ImGui::Checkbox("右クリックスプライト選ぶ###Right Click Sprite Pick", &s_rightClickPickEnabled);
		ImGui::SameLine();
		ImGui::Checkbox("描画 Rects###Draw Rects", &s_drawSpriteRects);
		ImGui::Checkbox("のみ選択中/Hovered 矩形###Only Selected/Hovered Rect", &s_drawOnlySelectedRect);
		ImGui::SameLine();
		ImGui::Checkbox("ラベル###Labels", &s_drawSpriteLabels);
		ImGui::Checkbox("on Empty クリックをクリア###Clear on Empty Click", &s_clearSelectionOnEmptyClick);
		ImGui::SameLine();
		ImGui::Checkbox("クリップ###Clip", &s_clipToViewport);

		ImGui::Text("Sprite2D矩形数: %d", static_cast<int>(spriteCount));
		if (hovered.IsValid())
		{
			ImGui::Text("ホバー: (%u,%u)", hovered.index, hovered.generation);
		}
		else
		{
			ImGui::TextDisabled("ホバー: none");
		}

		if (EditorBridge::Selection::HasEcs())
		{
			const Entity selected = EditorBridge::Selection::GetEcs();
			ImGui::Text("選択中: (%u,%u)", selected.index, selected.generation);
			if (world.IsAlive(selected) && world.Has<cmp_SpriteRenderer>(selected))
			{
				s_selectIndex = static_cast<int>(selected.index);
				s_selectGeneration = static_cast<int>(selected.generation);
			}
		}
		else
		{
			ImGui::TextDisabled("選択なし");
		}

		ImGui::SetNextItemWidth(120.0f);
		ImGui::InputInt("Entity インデックス###Entity Index", &s_selectIndex);
		ImGui::SameLine();
		ImGui::SetNextItemWidth(120.0f);
		ImGui::InputInt("生成###Generation", &s_selectGeneration);
		ImGui::SameLine();
		if (ImGui::Button("Sprite2Dを選択###Select Sprite2D"))
		{
			if (s_selectIndex >= 0 && s_selectGeneration >= 0)
			{
				Entity e{};
				e.index = static_cast<uint32_t>(s_selectIndex);
				e.generation = static_cast<uint32_t>(s_selectGeneration);
				SelectSpriteEntity(world, e);
			}
		}

		ImGui::TextDisabled("プログラムAPI: sys_RenderSprite2D::SelectSpriteEntity(world, entity) / SelectSpriteAtGamePoint(world, x, y)");
	}
	ImGui::End();
}

void sys_RenderSprite2D::UpdateClickSelection(World& world, const SpriteEditViewport& viewport,
			const std::vector<SpritePickItem>& items, const SpritePickItem* hoveredItem)
{
	(void)world;
	(void)items;
	if (!s_pickEnabled) return;
	// Terrain brush owns viewport clicks; skip 2D/GameObject hit tests entirely.
	if (EditorBridge::Selection::IsTransformGizmoSuppressed()) return;
	if (EditorRuntimeState::IsPlayMode()) return;
	if (!viewport.hovered) return;
	const bool leftClick = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
	const bool rightClick = s_rightClickPickEnabled &&
		ImGui::IsMouseClicked(ImGuiMouseButton_Right);
	if (!leftClick && !rightClick) return;

	DirectX::XMFLOAT2 gamePoint{};
	if (!ViewportScreenToGamePoint(viewport, ImGui::GetIO().MousePos, gamePoint)) return;

	GameObject* topGameObject = nullptr;
	int topGameObjectOrder = -1;
	if (BaseScene* scene = SceneManager::Instance().GetCurrentScene())
	{
		int order = 0;
		for (const auto& object : scene->GetGameObjects())
		{
			GameObject* go = object.get();
			if (go && !go->IsDestroyed() && go->EditorHitTest2D(gamePoint))
			{
				topGameObject = go;
				topGameObjectOrder = order;
			}
			++order;
		}
	}

	// Gameウィンドウの画像上だけは、ImGuiがマウスを使っていても選択を通す。
	// ただし別UIをドラッグ中で、実際の描画物にも当たっていない場合は無視する。
	if (ImGui::IsAnyItemActive() && !hoveredItem && !topGameObject) return;

	EditorBridge::Selection::NotifyViewportPickClick(leftClick && s_clearSelectionOnEmptyClick, rightClick);
	if (hoveredItem)
	{
		EditorBridge::Selection::SubmitEcsOverlayPick(hoveredItem->e, hoveredItem->layer, hoveredItem->order);
	}
	if (topGameObject)
	{
		EditorBridge::Selection::SubmitGameObjectOverlayPick(topGameObject, topGameObjectOrder);
	}
}

void sys_RenderSprite2D::ExportSpriteRectEditor(World& world)
{
	if (!ImGui::GetCurrentContext()) return;
	if (EditorRuntimeState::IsPlayMode()) return;
	if (!EditorRuntimeState::IsEditorUiFrameVisible()) return;
	if (!EditorRuntimeState::IsEditorUiVisible()) return;

	SpriteEditViewport viewport = ResolveSpriteEditViewport();
	std::vector<SpritePickItem> items = BuildPickItems(world, &viewport);

	const SpritePickItem* hoveredItem = nullptr;
	if (IsValidViewport(viewport) && viewport.hovered)
	{
		hoveredItem = FindTopmostAtScreenPoint(world, items, viewport, ImGui::GetIO().MousePos);
	}
	const Entity hovered = hoveredItem ? hoveredItem->e : Entity{};

	UpdateClickSelection(world, viewport, items, hoveredItem);
	DrawSpriteRectOverlay(viewport, items, hovered);
	DrawSpritePickerDebugWindow(world, items.size(), hovered);
}

void sys_RenderSprite2D::ClampNineSliceSourceBorders(const Texture& tex, const cmp_SpriteRenderer& sr,
			float& left, float& right, float& top, float& bottom)
{
	uint32_t texW = 0;
	uint32_t texH = 0;
	tex.GetSize(texW, texH);

	left = std::max(0.0f, sr.nineSliceBorder.x);
	right = std::max(0.0f, sr.nineSliceBorder.y);
	top = std::max(0.0f, sr.nineSliceBorder.z);
	bottom = std::max(0.0f, sr.nineSliceBorder.w);

	const float tw = static_cast<float>(texW);
	const float th = static_cast<float>(texH);
	if (tw <= 0.0f || th <= 0.0f)
	{
		left = right = top = bottom = 0.0f;
		return;
	}

	// 9-slice は中央領域が 0 になると、中央や辺の一部UV幅が 0 になって描画が抜ける。
	// そのため Border 合計がテクスチャサイズ以上になる場合でも、中央に最低1px残すように自動で縮める。
	const float minCenterW = (tw > 1.0f) ? 1.0f : 0.0f;
	const float minCenterH = (th > 1.0f) ? 1.0f : 0.0f;
	const float maxBorderSumW = std::max(0.0f, tw - minCenterW);
	const float maxBorderSumH = std::max(0.0f, th - minCenterH);

	if (left + right > maxBorderSumW)
	{
		const float denom = std::max(0.0001f, left + right);
		const float scale = maxBorderSumW / denom;
		left *= scale;
		right *= scale;
	}

	if (top + bottom > maxBorderSumH)
	{
		const float denom = std::max(0.0001f, top + bottom);
		const float scale = maxBorderSumH / denom;
		top *= scale;
		bottom *= scale;
	}
}

void sys_RenderSprite2D::ClampNineSliceDestinationBorders(const DirectX::XMFLOAT4& outer, const cmp_SpriteRenderer& sr,
			float sourceLeft, float sourceRight, float sourceTop, float sourceBottom,
			float& dstLeft, float& dstRight, float& dstTop, float& dstBottom)
{
	if (sr.useCustomNineSliceDrawBorder)
	{
		dstLeft = std::max(0.0f, sr.nineSliceDrawBorder.x);
		dstRight = std::max(0.0f, sr.nineSliceDrawBorder.y);
		dstTop = std::max(0.0f, sr.nineSliceDrawBorder.z);
		dstBottom = std::max(0.0f, sr.nineSliceDrawBorder.w);
	}
	else
	{
		const float scale = std::max(0.0f, sr.nineSliceBorderScale);
		dstLeft = sourceLeft * scale;
		dstRight = sourceRight * scale;
		dstTop = sourceTop * scale;
		dstBottom = sourceBottom * scale;
	}

	// 外形はTransformの拡縮結果を厳守する。収まらない場合はBorderだけを同比率で縮め、
	// Hover中に中央だけサイズが止まって線に見える状態を作らない。
	const float minCenterW = outer.z >= 1.0f ? 1.0f : 0.0f;
	const float minCenterH = outer.w >= 1.0f ? 1.0f : 0.0f;
	const float maxBorderW = std::max(0.0f, outer.z - minCenterW);
	const float maxBorderH = std::max(0.0f, outer.w - minCenterH);
	const float sumW = dstLeft + dstRight;
	const float sumH = dstTop + dstBottom;
	if (sumW > maxBorderW && sumW > 0.0001f)
	{
		const float fit = maxBorderW / sumW;
		dstLeft *= fit;
		dstRight *= fit;
	}
	if (sumH > maxBorderH && sumH > 0.0001f)
	{
		const float fit = maxBorderH / sumH;
		dstTop *= fit;
		dstBottom *= fit;
	}
}

// -----------------------------------------------------------------------------
// NineSlice描画
// -----------------------------------------------------------------------------
void sys_RenderSprite2D::DrawNineSlice(SpriteShader& sprite, const Texture& tex, const cmp_SpriteRenderer& sr,
			const DirectX::XMFLOAT4& outerRect, const DirectX::XMMATRIX& world)
{
	NineSliceWorldScale worldScale = SplitNineSliceWorldScale(world);

	DirectX::XMFLOAT4 scaledOuterRect = outerRect;
	scaledOuterRect.x *= worldScale.scaleX;
	scaledOuterRect.y *= worldScale.scaleY;
	scaledOuterRect.z *= worldScale.scaleX;
	scaledOuterRect.w *= worldScale.scaleY;

	if (scaledOuterRect.z <= 0.0001f || scaledOuterRect.w <= 0.0001f ||
		!std::isfinite(scaledOuterRect.z) || !std::isfinite(scaledOuterRect.w))
	{
		return;
	}

	const DirectX::XMMATRIX drawWorld = worldScale.worldNoXYScale;

	uint32_t texW = 0;
	uint32_t texH = 0;
	tex.GetSize(texW, texH);
	if (texW == 0 || texH == 0)
	{
		sprite.Draw(tex, &scaledOuterRect, &sr.color, drawWorld);
		return;
	}

	float srcLeft = 0.0f;
	float srcRight = 0.0f;
	float srcTop = 0.0f;
	float srcBottom = 0.0f;
	ClampNineSliceSourceBorders(tex, sr, srcLeft, srcRight, srcTop, srcBottom);

	if (srcLeft <= 0.0f && srcRight <= 0.0f && srcTop <= 0.0f && srcBottom <= 0.0f)
	{
		sprite.Draw(tex, &scaledOuterRect, &sr.color, drawWorld);
		return;
	}

	float dstLeft = 0.0f;
	float dstRight = 0.0f;
	float dstTop = 0.0f;
	float dstBottom = 0.0f;
	ClampNineSliceDestinationBorders(scaledOuterRect, sr, srcLeft, srcRight, srcTop, srcBottom,
		dstLeft, dstRight, dstTop, dstBottom);

	const float left = scaledOuterRect.x - scaledOuterRect.z * 0.5f;
	const float right = scaledOuterRect.x + scaledOuterRect.z * 0.5f;
	const float top = scaledOuterRect.y + scaledOuterRect.w * 0.5f;
	const float bottom = scaledOuterRect.y - scaledOuterRect.w * 0.5f;

	std::array<float, 4> x{ left, left + dstLeft, right - dstRight, right };
	std::array<float, 4> y{ top, top - dstTop, bottom + dstBottom, bottom };

	const float texWidth = static_cast<float>(texW);
	const float texHeight = static_cast<float>(texH);
	std::array<float, 4> srcX{ 0.0f, srcLeft, texWidth - srcRight, texWidth };
	std::array<float, 4> srcY{ 0.0f, srcTop, texHeight - srcBottom, texHeight };

	// 各セルのUVを半テクセル内側へ入れ、線形補間が隣セルを読むのを防ぐ。
	sprite.SetNineSliceSampling(true);
	for (int row = 0; row < 3; ++row)
	{
		for (int col = 0; col < 3; ++col)
		{
			const float w = x[col + 1] - x[col];
			const float h = y[row] - y[row + 1];
			const float sourceW = srcX[col + 1] - srcX[col];
			const float sourceH = srcY[row + 1] - srcY[row];
			if (w <= 0.0001f || h <= 0.0001f || sourceW <= 0.0001f || sourceH <= 0.0001f) continue;

			float u0 = (srcX[col] + 0.5f) / texWidth;
			float u1 = (srcX[col + 1] - 0.5f) / texWidth;
			float v0 = (srcY[row] + 0.5f) / texHeight;
			float v1 = (srcY[row + 1] - 0.5f) / texHeight;
			if (u0 > u1) u0 = u1 = (srcX[col] + srcX[col + 1]) * 0.5f / texWidth;
			if (v0 > v1) v0 = v1 = (srcY[row] + srcY[row + 1]) * 0.5f / texHeight;

			DirectX::XMFLOAT4 dst{
				(x[col] + x[col + 1]) * 0.5f,
				(y[row] + y[row + 1]) * 0.5f,
				w, h };
			DirectX::XMFLOAT4 uv{ u0, v0, u1, v1 };
			sprite.DrawRegion(tex, &dst, &uv, &sr.color, drawWorld);
		}
	}
	sprite.SetNineSliceSampling(false);
}

// -----------------------------------------------------------------------------
// Systemフェーズ / Editor公開API
// -----------------------------------------------------------------------------
SystemPhaseMask sys_RenderSprite2D::GetPhaseMask() const
{
	return PhaseBit(SystemPhase::Sprite2D) | PhaseBit(SystemPhase::ExportToEditor);
}

void sys_RenderSprite2D::DrawSprite2D(World& world)
{
	(void)world;
	// cmp_SpriteRenderer は sys_RenderString2D の共通2Dレイヤーで描画する。
	// そこで cmp_StringRender と同じ layer を使って並べ替えるため、
	// ここで従来のSprite2Dパスにも描くと二重描画になり、
	// 半透明画像や文字の前後関係が崩れる。
}

void sys_RenderSprite2D::ExportToEditor(World& world)
{
	ExportSpriteRectEditor(world);
}

bool sys_RenderSprite2D::SelectSpriteEntity(World& world, Entity e)
{
	if (!e.IsValid() || !world.IsAlive(e)) return false;
	if (!world.Has<cmp_SpriteRenderer>(e)) return false;
	EditorBridge::Selection::SelectEcs(e);
	return true;
}

bool sys_RenderSprite2D::SelectSpriteEntity(World& world, uint32_t index, uint32_t generation)
{
	Entity e{};
	e.index = index;
	e.generation = generation;
	return SelectSpriteEntity(world, e);
}

Entity sys_RenderSprite2D::PickSpriteAtGamePoint(World& world, float x, float y)
{
	std::vector<SpritePickItem> items = BuildPickItems(world, nullptr);
	const SpritePickItem* hit = FindTopmostAtGamePoint(world, items, DirectX::XMFLOAT2{ x, y });
	return hit ? hit->e : Entity{};
}

bool sys_RenderSprite2D::SelectSpriteAtGamePoint(World& world, float x, float y)
{
	const Entity e = PickSpriteAtGamePoint(world, x, y);
	if (!e.IsValid()) return false;
	return SelectSpriteEntity(world, e);
}

Entity sys_RenderSprite2D::PickSpriteAtScreenPoint(World& world, float screenX, float screenY)
{
	if (!ImGui::GetCurrentContext()) return {};
	SpriteEditViewport viewport = ResolveSpriteEditViewport();
	std::vector<SpritePickItem> items = BuildPickItems(world, &viewport);
	const SpritePickItem* hit = FindTopmostAtScreenPoint(world, items, viewport, ImVec2(screenX, screenY));
	return hit ? hit->e : Entity{};
}

bool sys_RenderSprite2D::SelectSpriteAtScreenPoint(World& world, float screenX, float screenY)
{
	const Entity e = PickSpriteAtScreenPoint(world, screenX, screenY);
	if (!e.IsValid()) return false;
	return SelectSpriteEntity(world, e);
}

} // namespace ECS

namespace HRGen_sys_RenderSprite2D
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_RenderSprite2D);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_RenderSprite2D>();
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

void Register_sys_RenderSprite2D(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_RenderSprite2D, 510, &HRGen_sys_RenderSprite2D::InstallFeature);
	}


	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_RenderSprite2D, &HRGen_sys_RenderSprite2D::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_RenderSprite2D::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_RenderSprite2D::kTypeKey);
		host.Log(message.c_str());
	}
}
