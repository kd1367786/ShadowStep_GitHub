#include "Pch.h"
#include "Scr/Common/Ui/sys_ScrollView2D.h"

#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"
#include "Framework/Runtime/EditorRuntimeState.h"

namespace
{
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

	static ImU32 ToImU32(const DirectX::XMFLOAT4& c)
	{
		const int r = static_cast<int>(std::clamp(c.x, 0.0f, 1.0f) * 255.0f);
		const int g = static_cast<int>(std::clamp(c.y, 0.0f, 1.0f) * 255.0f);
		const int b = static_cast<int>(std::clamp(c.z, 0.0f, 1.0f) * 255.0f);
		const int a = static_cast<int>(std::clamp(c.w, 0.0f, 1.0f) * 255.0f);
		return IM_COL32(r, g, b, a);
	}
}

Math::Matrix ECS::sys_ScrollView2D::BuildFreshTransformWorldMatrix(World& world, Entity e, const TransformComponent& tr, int depth)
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

DirectX::XMMATRIX ECS::sys_ScrollView2D::ResolveScrollWorldMatrix(World& world, Entity e)
{
	if (auto* tr = world.Get<TransformComponent>(e))
	{
		tr->world = BuildFreshTransformWorldMatrix(world, e, *tr);
		tr->dirty = false;
		return static_cast<DirectX::XMMATRIX>(tr->world);
	}
	return DirectX::XMMatrixIdentity();
}

DirectX::XMFLOAT2 ECS::sys_ScrollView2D::TransformPoint2D(const DirectX::XMMATRIX& m, float x, float y)
{
	const DirectX::XMVECTOR p = DirectX::XMVectorSet(x, y, 0.0f, 1.0f);
	const DirectX::XMVECTOR wp = DirectX::XMVector3TransformCoord(p, m);
	DirectX::XMFLOAT3 out{};
	DirectX::XMStoreFloat3(&out, wp);
	return { out.x, out.y };
}

bool ECS::sys_ScrollView2D::PointInQuad(const DirectX::XMFLOAT2& p, const std::array<DirectX::XMFLOAT2, 4>& q)
{
	return PointInTriangle(p, q[0], q[1], q[2]) || PointInTriangle(p, q[0], q[2], q[3]);
}

bool ECS::sys_ScrollView2D::IsDescendantOf(World& world, Entity e, Entity ancestor, int maxDepth)
{
	if (!e.IsValid() || !ancestor.IsValid() || !world.IsAlive(e) || !world.IsAlive(ancestor)) return false;
	Entity cur = e;
	for (int depth = 0; depth <= maxDepth; ++depth)
	{
		if (cur == ancestor) return true;
		const auto* tr = world.Get<TransformComponent>(cur);
		if (!tr || !tr->hasParent || !tr->parent.IsValid()) return false;
		if (!world.IsAlive(tr->parent)) return false;
		cur = tr->parent;
	}
	return false;
}


bool ECS::sys_ScrollView2D::IsEntityControlledByScrollView(World& world, Entity e, Entity scrollEntity, const cmp_ScrollView2D& scroll)
{
	if (!e.IsValid() || !scrollEntity.IsValid() || e == scrollEntity) return false;
	if (!world.IsAlive(e) || !world.IsAlive(scrollEntity)) return false;

	if (scroll.hasContentEntity && scroll.contentEntity.IsValid() && world.IsAlive(scroll.contentEntity))
	{
		return IsDescendantOf(world, e, scroll.contentEntity);
	}

	// Content Entityを作っていない場合でも、ScrollView直下/配下の2D子Entityを
	// 入力制限・描画クリップの対象にする。
	return IsDescendantOf(world, e, scrollEntity);
}

bool ECS::sys_ScrollView2D::IsPointInsideScrollView(World& world, Entity scrollEntity, const cmp_ScrollView2D& scroll, const DirectX::XMFLOAT2& gamePoint)
{
	if (!scroll.IsRuntimeVisible()) return false;
	const float halfW = std::max(1.0f, scroll.viewSize.x) * 0.5f;
	const float halfH = std::max(1.0f, scroll.viewSize.y) * 0.5f;
	const DirectX::XMMATRIX w = ResolveScrollWorldMatrix(world, scrollEntity);
	std::array<DirectX::XMFLOAT2, 4> q{
		TransformPoint2D(w, -halfW,  halfH),
		TransformPoint2D(w,  halfW,  halfH),
		TransformPoint2D(w,  halfW, -halfH),
		TransformPoint2D(w, -halfW, -halfH),
	};
	return PointInQuad(gamePoint, q);
}

ECS::sys_ScrollView2D::Viewport2D ECS::sys_ScrollView2D::ResolveViewport()
{
	Viewport2D out{};
	if (!ImGui::GetCurrentContext()) return out;

	if (EditorRuntimeState::IsEditorUiVisible())
	{
		const EditorRuntimeState::GameViewport gameViewport = EditorRuntimeState::GetGameViewport();
		if (gameViewport.IsValid())
		{
			const auto& vp = gameViewport;
			out.drawList = EditorRuntimeState::HasCurrentFrameDrawTarget(gameViewport) ? vp.drawList : nullptr;
			out.x = vp.x;
			out.y = vp.y;
			out.width = vp.width;
			out.height = vp.height;
			out.valid = vp.width > 1.0f && vp.height > 1.0f;
			const ImVec2 mouse = ImGui::GetIO().MousePos;
			const bool inside = mouse.x >= out.x && mouse.x <= out.x + out.width &&
				mouse.y >= out.y && mouse.y <= out.y + out.height;
			out.hovered = vp.hovered || inside;
			return out;
		}
	}

	ImGuiViewport* mainVp = ImGui::GetMainViewport();
	out.drawList = (mainVp && GImGui && GImGui->CurrentWindow) ? ImGui::GetForegroundDrawList(mainVp) : nullptr;
	out.x = mainVp ? mainVp->Pos.x : 0.0f;
	out.y = mainVp ? mainVp->Pos.y : 0.0f;
	out.width = mainVp ? mainVp->Size.x : ImGui::GetIO().DisplaySize.x;
	out.height = mainVp ? mainVp->Size.y : ImGui::GetIO().DisplaySize.y;
	out.valid = out.width > 1.0f && out.height > 1.0f;
	const ImVec2 mouse = ImGui::GetIO().MousePos;
	out.hovered = mouse.x >= out.x && mouse.x <= out.x + out.width &&
		mouse.y >= out.y && mouse.y <= out.y + out.height;
	return out;
}

bool ECS::sys_ScrollView2D::ScreenToGamePoint(const ImVec2& screenPoint, DirectX::XMFLOAT2& outGame, float viewportX, float viewportY, float viewportW, float viewportH)
{
	const float renderW = Sprite2DCanvas::Width();
	const float renderH = Sprite2DCanvas::Height();
	if (renderW <= 1.0f || renderH <= 1.0f || viewportW <= 1.0f || viewportH <= 1.0f) return false;
	outGame.x = ((screenPoint.x - viewportX) / viewportW) * renderW - renderW * 0.5f;
	outGame.y = renderH * 0.5f - ((screenPoint.y - viewportY) / viewportH) * renderH;
	return std::isfinite(outGame.x) && std::isfinite(outGame.y);
}

bool ECS::sys_ScrollView2D::GameToScreenPoint(const DirectX::XMFLOAT2& gamePoint, ImVec2& out, float viewportX, float viewportY, float viewportW, float viewportH)
{
	const float renderW = Sprite2DCanvas::Width();
	const float renderH = Sprite2DCanvas::Height();
	if (renderW <= 1.0f || renderH <= 1.0f || viewportW <= 1.0f || viewportH <= 1.0f) return false;
	out.x = viewportX + (gamePoint.x + renderW * 0.5f) * (viewportW / renderW);
	out.y = viewportY + (renderH * 0.5f - gamePoint.y) * (viewportH / renderH);
	return std::isfinite(out.x) && std::isfinite(out.y);
}

bool ECS::sys_ScrollView2D::ResolveMouseGamePosition(DirectX::XMFLOAT2& outGame, Viewport2D* outViewport)
{
	if (!ImGui::GetCurrentContext()) return false;
	const Viewport2D viewport = ResolveViewport();
	if (outViewport) *outViewport = viewport;
	if (!viewport.valid) return false;
	return ScreenToGamePoint(ImGui::GetIO().MousePos, outGame, viewport.x, viewport.y, viewport.width, viewport.height);
}

bool ECS::sys_ScrollView2D::IsPointAllowedForEntity(World& world, Entity e, const DirectX::XMFLOAT2& gamePoint)
{
	bool allowed = true;
	world.ViewAll<cmp_ScrollView2D>([&](Entity scrollEntity, cmp_ScrollView2D& scroll)
		{
			if (!allowed) return;
			if (!scroll.IsRuntimeInteractable() || !scroll.blockChildrenInputOutsideView) return;
			if (!IsEntityControlledByScrollView(world, e, scrollEntity, scroll)) return;
			allowed = IsPointInsideScrollView(world, scrollEntity, scroll, gamePoint);
		});
	return allowed;
}

bool ECS::sys_ScrollView2D::IsScreenPointAllowedForEntity(World& world, Entity e, const ImVec2& screenPoint, float viewportX, float viewportY, float viewportW, float viewportH)
{
	DirectX::XMFLOAT2 gamePoint{};
	if (!ScreenToGamePoint(screenPoint, gamePoint, viewportX, viewportY, viewportW, viewportH)) return true;
	return IsPointAllowedForEntity(world, e, gamePoint);
}

bool ECS::sys_ScrollView2D::IsDrawPointAllowedForEntity(World& world, Entity e, const DirectX::XMFLOAT2& gamePoint)
{
	ClipRectPx clip{};
	if (!GetClipRectForEntity(world, e, clip)) return true;

	// 2D 座標はキャンバス単位、クリップ矩形は実ピクセル。倍率を掛けて比べる。
	const float renderW = static_cast<float>(Dx12Device::Instance().GetWidth());
	const float renderH = static_cast<float>(Dx12Device::Instance().GetHeight());
	const float canvasScale = Sprite2DCanvas::Scale();
	if (renderW <= 1.0f || renderH <= 1.0f) return true;
	if (!std::isfinite(gamePoint.x) || !std::isfinite(gamePoint.y)) return false;

	const float pixelX = gamePoint.x * canvasScale + renderW * 0.5f;
	const float pixelY = renderH * 0.5f - gamePoint.y * canvasScale;
	return pixelX >= static_cast<float>(clip.rect.left) &&
		pixelX < static_cast<float>(clip.rect.right) &&
		pixelY >= static_cast<float>(clip.rect.top) &&
		pixelY < static_cast<float>(clip.rect.bottom);
}

bool ECS::sys_ScrollView2D::BuildClipRectPx(World& world, Entity scrollEntity, const cmp_ScrollView2D& scroll, ClipRectPx& out)
{
	out = {};
	if (!scroll.IsRuntimeVisible() || !scroll.clipChildrenDraw) return false;

	const float halfW = std::max(1.0f, scroll.viewSize.x) * 0.5f;
	const float halfH = std::max(1.0f, scroll.viewSize.y) * 0.5f;
	const DirectX::XMMATRIX w = ResolveScrollWorldMatrix(world, scrollEntity);

	const std::array<DirectX::XMFLOAT2, 4> corners{
		TransformPoint2D(w, -halfW,  halfH),
		TransformPoint2D(w,  halfW,  halfH),
		TransformPoint2D(w,  halfW, -halfH),
		TransformPoint2D(w, -halfW, -halfH),
	};

	// 角はキャンバス単位なので、実ピクセルへ直してからシザー矩形にする。
	const float renderW = static_cast<float>(Dx12Device::Instance().GetWidth());
	const float renderH = static_cast<float>(Dx12Device::Instance().GetHeight());
	const float canvasScale = Sprite2DCanvas::Scale();
	if (renderW <= 1.0f || renderH <= 1.0f) return false;

	float minX = renderW;
	float minY = renderH;
	float maxX = 0.0f;
	float maxY = 0.0f;
	for (const auto& p : corners)
	{
		const float x = p.x * canvasScale + renderW * 0.5f;
		const float y = renderH * 0.5f - p.y * canvasScale;
		minX = std::min(minX, x);
		minY = std::min(minY, y);
		maxX = std::max(maxX, x);
		maxY = std::max(maxY, y);
	}

	minX = std::clamp(minX, 0.0f, renderW);
	maxX = std::clamp(maxX, 0.0f, renderW);
	minY = std::clamp(minY, 0.0f, renderH);
	maxY = std::clamp(maxY, 0.0f, renderH);
	if (maxX <= minX || maxY <= minY) return false;

	out.valid = true;
	out.rect.left = static_cast<LONG>(std::floor(minX));
	out.rect.top = static_cast<LONG>(std::floor(minY));
	out.rect.right = static_cast<LONG>(std::ceil(maxX));
	out.rect.bottom = static_cast<LONG>(std::ceil(maxY));
	return true;
}

bool ECS::sys_ScrollView2D::GetClipRectForEntity(World& world, Entity e, ClipRectPx& out)
{
	out = {};
	bool found = false;
	int bestDepth = 100000;

	world.ViewAll<cmp_ScrollView2D>([&](Entity scrollEntity, cmp_ScrollView2D& scroll)
		{
			if (!scroll.IsRuntimeVisible() || !scroll.clipChildrenDraw) return;
			if (!IsEntityControlledByScrollView(world, e, scrollEntity, scroll)) return;

			int depth = 0;
			Entity cur = e;
			const Entity depthRoot = (scroll.hasContentEntity && scroll.contentEntity.IsValid() && world.IsAlive(scroll.contentEntity))
				? scroll.contentEntity
				: scrollEntity;
			while (cur.IsValid() && cur != depthRoot && depth < 64)
			{
				const auto* tr = world.Get<TransformComponent>(cur);
				if (!tr || !tr->hasParent) break;
				cur = tr->parent;
				++depth;
			}
			if (found && depth >= bestDepth) return;

			ClipRectPx candidate{};
			if (BuildClipRectPx(world, scrollEntity, scroll, candidate))
			{
				out = candidate;
				found = true;
				bestDepth = depth;
			}
		});

	return found && out.valid;
}

bool ECS::sys_ScrollView2D::PushEntityClip(World& world, Entity e)
{
	ClipRectPx clip{};
	if (!GetClipRectForEntity(world, e, clip)) return false;
	auto* cmd = Dx12Device::Instance().GetCmdList();
	if (!cmd) return false;
	cmd->RSSetScissorRects(1, &clip.rect);
	return true;
}

void ECS::sys_ScrollView2D::SetFullScissor()
{
	auto* cmd = Dx12Device::Instance().GetCmdList();
	if (!cmd) return;
	D3D12_RECT scissor{};
	scissor.left = 0;
	scissor.top = 0;
	scissor.right = static_cast<LONG>(Dx12Device::Instance().GetWidth());
	scissor.bottom = static_cast<LONG>(Dx12Device::Instance().GetHeight());
	cmd->RSSetScissorRects(1, &scissor);
}

void ECS::sys_ScrollView2D::PopEntityClip()
{
	SetFullScissor();
}

ECS::Entity ECS::sys_ScrollView2D::FindFirstChildContentEntity(World& world, Entity scrollEntity)
{
	Entity result{};
	world.View<TransformComponent>([&](Entity child, TransformComponent& tr)
		{
			if (result.IsValid()) return;
			if (child == scrollEntity) return;
			if (!tr.hasParent) return;
			if (tr.parent == scrollEntity)
			{
				result = child;
			}
		});
	return result;
}


int ECS::sys_ScrollView2D::CountDirectChildren(World& world, Entity scrollEntity)
{
	int count = 0;
	world.View<TransformComponent>([&](Entity child, TransformComponent& tr)
		{
			if (child == scrollEntity) return;
			if (!tr.hasParent) return;
			if (tr.parent == scrollEntity) ++count;
		});
	return count;
}

void ECS::sys_ScrollView2D::MoveDirectChildrenByScrollDelta(World& world, Entity scrollEntity, cmp_ScrollView2D& scroll)
{
	const float targetX = scroll.horizontal ? scroll.scrollX : 0.0f;
	const float targetY = scroll.vertical ? scroll.scrollY : 0.0f;
	const float dx = -(targetX - scroll.runtimeAppliedScrollX);
	const float dy =  (targetY - scroll.runtimeAppliedScrollY);

	if (std::fabs(dx) <= 0.0001f && std::fabs(dy) <= 0.0001f)
	{
		scroll.runtimeAppliedScrollX = targetX;
		scroll.runtimeAppliedScrollY = targetY;
		return;
	}

	world.View<TransformComponent>([&](Entity child, TransformComponent& tr)
		{
			if (child == scrollEntity) return;
			if (!tr.hasParent || tr.parent != scrollEntity) return;
			tr.transform.position.x += dx;
			tr.transform.position.y += dy;
			tr.transform.matrixMode = false;
			tr.transform.MarkDirty();
			tr.dirty = true;
		});

	scroll.runtimeAppliedScrollX = targetX;
	scroll.runtimeAppliedScrollY = targetY;
}

void ECS::sys_ScrollView2D::PreUpdate(World& world, float /*dt*/)
{
	world.View<cmp_ScrollView2D>([&](Entity, cmp_ScrollView2D& scroll)
		{
			scroll.Sanitize();
			scroll.runtimeScrolled = false;
			scroll.runtimeHover = false;
		});
}

void ECS::sys_ScrollView2D::Update(World& world, float /*dt*/)
{
	DirectX::XMFLOAT2 mouseGame{};
	Viewport2D viewport{};
	const bool hasMouse = ResolveMouseGamePosition(mouseGame, &viewport);
	const bool hasImGui = ImGui::GetCurrentContext() != nullptr;
	float wheel = hasImGui ? ImGui::GetIO().MouseWheel : 0.0f;
	float wheelH = hasImGui ? ImGui::GetIO().MouseWheelH : 0.0f;
	if (!std::isfinite(wheel)) wheel = 0.0f;
	if (!std::isfinite(wheelH)) wheelH = 0.0f;

	world.View<cmp_ScrollView2D>([&](Entity e, cmp_ScrollView2D& scroll)
		{
			scroll.Sanitize();
			if (!scroll.IsRuntimeVisible())
			{
				scroll.runtimeStatus = scroll.enabled ? "ScrollView非表示" : "ScrollView無効";
				return;
			}

			// Content Entityが未設定でも、ScrollView直下の最初の子Entityを中身として自動採用する。
			// 設定し忘れで「枠はあるのにスクロールしない」状態にならないようにするため。
			if (!scroll.hasContentEntity || !scroll.contentEntity.IsValid() || !world.IsAlive(scroll.contentEntity))
			{
				scroll.hasContentEntity = false;
				scroll.contentEntity = {};

				// 直下の子が1つだけなら、その子をContentとして自動採用する。
				// 複数の2D UIを直接ぶら下げている場合は、後段で直下の子すべてを差分移動する。
				if (CountDirectChildren(world, e) == 1)
				{
					const Entity autoContent = FindFirstChildContentEntity(world, e);
					if (autoContent.IsValid())
					{
						scroll.contentEntity = autoContent;
						scroll.hasContentEntity = true;
					}
				}
			}

			const bool viewOk = !scroll.requireMouseInsideGameView || viewport.hovered;
			const bool hover = hasMouse && viewOk && IsPointInsideScrollView(world, e, scroll, mouseGame);
			scroll.runtimeHover = hover;

			if (hover && hasImGui)
			{
				const float sign = scroll.invertWheel ? -1.0f : 1.0f;

				// 通常ホイールは MouseWheel、ノートPCの2本指スクロールは
				// 環境によって MouseWheelH 側へ入る場合がある。
				// 横スクロールを使っていない縦ScrollViewでは、H入力も縦として拾う。
				float verticalWheel = wheel;
				if (scroll.vertical && !scroll.horizontal && std::fabs(verticalWheel) <= 0.0001f && std::fabs(wheelH) > 0.0001f)
				{
					verticalWheel = wheelH;
				}

				const float dy = -verticalWheel * scroll.wheelSpeed * sign * scroll.touchpadSpeed;
				const float dx = -wheelH * scroll.wheelSpeed * sign * scroll.touchpadSpeed;
				if (scroll.vertical && std::fabs(dy) > 0.0001f)
				{
					scroll.scrollY += dy;
					scroll.runtimeScrolled = true;
				}
				if (scroll.horizontal && std::fabs(dx) > 0.0001f)
				{
					scroll.scrollX += dx;
					scroll.runtimeScrolled = true;
				}
				scroll.Sanitize();
			}

			if (scroll.moveContentTransform)
			{
				if (scroll.hasContentEntity && scroll.contentEntity.IsValid() && world.IsAlive(scroll.contentEntity))
				{
					auto* contentTr = world.Get<TransformComponent>(scroll.contentEntity);
					if (!contentTr) contentTr = world.Emplace<TransformComponent>(scroll.contentEntity);
					if (contentTr)
					{
						contentTr->transform.position.x = scroll.contentOriginOffset.x - (scroll.horizontal ? scroll.scrollX : 0.0f);
						contentTr->transform.position.y = scroll.contentOriginOffset.y + (scroll.vertical ? scroll.scrollY : 0.0f);
						contentTr->transform.matrixMode = false;
						contentTr->transform.MarkDirty();
						contentTr->dirty = true;
					}
					scroll.runtimeAppliedScrollX = scroll.horizontal ? scroll.scrollX : 0.0f;
					scroll.runtimeAppliedScrollY = scroll.vertical ? scroll.scrollY : 0.0f;
				}
				else
				{
					MoveDirectChildrenByScrollDelta(world, e, scroll);
				}
			}

			if (!scroll.hasContentEntity || !scroll.contentEntity.IsValid())
			{
				scroll.runtimeStatus = hover ? "Hover: 直下の子Entityをスクロール" : "直下の子Entityをスクロール";
			}
			else if (!world.IsAlive(scroll.contentEntity))
			{
				scroll.runtimeStatus = "Content Entityが存在しません";
			}
			else if (scroll.runtimeScrolled)
			{
				scroll.runtimeStatus = "Scroll中";
			}
			else
			{
				scroll.runtimeStatus = hover ? "Hover" : "ScrollView待機中";
			}
		});
}

void ECS::sys_ScrollView2D::EditorPreview(World& world, float dt)
{
	// 設定シーンを作成中のエディターモードでもスクロールを動かす。
	// 通常のUpdateは実行モード中にしか呼ばれないため、EditorPreviewにも同じ処理を通す。
	PreUpdate(world, dt);
	Update(world, dt);
}

void ECS::sys_ScrollView2D::DrawSprite2D(World& world)
{
	if (!ImGui::GetCurrentContext()) return;
	Viewport2D viewport = ResolveViewport();
	if (!viewport.valid || !viewport.drawList) return;

	world.View<cmp_ScrollView2D>([&](Entity e, cmp_ScrollView2D& scroll)
		{
			if (!scroll.IsRuntimeVisible() || !scroll.drawDebugFrame) return;
			const float halfW = std::max(1.0f, scroll.viewSize.x) * 0.5f;
			const float halfH = std::max(1.0f, scroll.viewSize.y) * 0.5f;
			const DirectX::XMMATRIX w = ResolveScrollWorldMatrix(world, e);

			std::array<ImVec2, 4> screen{};
			const std::array<DirectX::XMFLOAT2, 4> game{
				TransformPoint2D(w, -halfW,  halfH),
				TransformPoint2D(w,  halfW,  halfH),
				TransformPoint2D(w,  halfW, -halfH),
				TransformPoint2D(w, -halfW, -halfH),
			};
			for (int i = 0; i < 4; ++i)
			{
				if (!GameToScreenPoint(game[i], screen[i], viewport.x, viewport.y, viewport.width, viewport.height)) return;
			}

			viewport.drawList->PushClipRect(ImVec2(viewport.x, viewport.y), ImVec2(viewport.x + viewport.width, viewport.y + viewport.height), true);
			viewport.drawList->AddPolyline(screen.data(), 4, ToImU32(scroll.debugFrameColor), ImDrawFlags_Closed, scroll.runtimeHover ? 3.0f : 2.0f);
			viewport.drawList->PopClipRect();
		});
}

namespace HRGen_sys_ScrollView2D
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_ScrollView2D);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_ScrollView2D>();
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

void Register_sys_ScrollView2D(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_ScrollView2D, 101, &HRGen_sys_ScrollView2D::InstallFeature);
	}

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_ScrollView2D, &HRGen_sys_ScrollView2D::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_ScrollView2D::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_ScrollView2D::kTypeKey);
		host.Log(message.c_str());
	}
}
