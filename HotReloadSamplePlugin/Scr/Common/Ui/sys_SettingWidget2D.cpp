#include "Pch.h"
#include "Scr/Common/Ui/sys_SettingWidget2D.h"

#include "Scr/Common/Ui/sys_ScrollView2D.h"
#include "Scr/Common/Ui/UiInputCapture2D.h"
#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"
#include "Framework/Runtime/EditorRuntimeState.h"

namespace
{
	static float Clamp01(float v)
	{
		return std::clamp(v, 0.0f, 1.0f);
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
}

Math::Matrix ECS::sys_SettingWidget2D::BuildFreshTransformWorldMatrix(World& world, Entity e, const TransformComponent& tr, int depth)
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

DirectX::XMMATRIX ECS::sys_SettingWidget2D::ResolveWidgetWorldMatrix(World& world, Entity e)
{
	if (auto* tr = world.Get<TransformComponent>(e))
	{
		tr->world = BuildFreshTransformWorldMatrix(world, e, *tr);
		tr->dirty = false;
		return static_cast<DirectX::XMMATRIX>(tr->world);
	}
	return DirectX::XMMatrixIdentity();
}

ECS::sys_SettingWidget2D::Viewport2D ECS::sys_SettingWidget2D::ResolveViewport()
{
	Viewport2D out{};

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
			out.hovered = vp.hovered;
			return out;
		}
	}

	ImGuiViewport* mainVp = ImGui::GetMainViewport();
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

bool ECS::sys_SettingWidget2D::ResolveMouseGamePosition(DirectX::XMFLOAT2& outGame, Viewport2D* outViewport)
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

bool ECS::sys_SettingWidget2D::IsPointInsideWidget(World& world, Entity e, const cmp_SettingWidget2D& widget, const DirectX::XMFLOAT2& gamePoint, float* outLocalX)
{
	const float halfW = std::max(1.0f, widget.size.x) * 0.5f;
	const float halfH = std::max(1.0f, widget.size.y) * 0.5f;

	const DirectX::XMMATRIX w = ResolveWidgetWorldMatrix(world, e);
	std::array<DirectX::XMFLOAT2, 4> q{
		TransformPoint2D(w, -halfW,  halfH),
		TransformPoint2D(w,  halfW,  halfH),
		TransformPoint2D(w,  halfW, -halfH),
		TransformPoint2D(w, -halfW, -halfH),
	};

	const bool inside = PointInQuad(gamePoint, q);
	if (inside && outLocalX)
	{
		DirectX::XMMATRIX inv{};
		DirectX::XMVECTOR det{};
		inv = DirectX::XMMatrixInverse(&det, w);
		const DirectX::XMVECTOR p = DirectX::XMVectorSet(gamePoint.x, gamePoint.y, 0.0f, 1.0f);
		const DirectX::XMVECTOR lp = DirectX::XMVector3TransformCoord(p, inv);
		DirectX::XMFLOAT3 local{};
		DirectX::XMStoreFloat3(&local, lp);
		*outLocalX = local.x;
	}
	return inside;
}

void ECS::sys_SettingWidget2D::SyncCollision2D(World& world, Entity e, cmp_SettingWidget2D& widget)
{
	if (!widget.autoCollision2D) return;

	auto* collision = world.Get<cmp_CollisionNode2D>(e);
	if (!collision)
	{
		collision = world.Emplace<cmp_CollisionNode2D>(e);
	}
	if (!collision) return;

	collision->enabled = widget.IsRuntimeInteractable();
	auto& cue = collision->EnsureCue(widget.collisionCueName);
	cue.enabled = widget.IsRuntimeInteractable();
	cue.startActive = true;
	cue.active = true;
	cue.emitPointerSignals = true;
	cue.emitOverlapSignals = false;
	cue.emitNamedSignals = true;
	cue.debugDraw = widget.debugCollision2D;
	cue.plane = CollisionNode2DPlane::XY;
	cue.shape = CollisionNode2DShapeDesc::MakeRect(std::max(0.5f, widget.size.x * 0.5f), std::max(0.5f, widget.size.y * 0.5f));
	cue.shape.localOffset = { 0.0f, 0.0f };
	cue.scaleLocalOffsetByTransform = false;
	cue.scaleShapeSizeByTransform = false;
}

void ECS::sys_SettingWidget2D::ApplyNodeGraphVariable(World& world, const cmp_SettingWidget2D& widget, bool force)
{
	if (widget.variableName.empty()) return;
	if (!force && !widget.writeVariableEveryFrame && !widget.runtimeChanged && !widget.runtimeClicked) return;

	const auto type = cmp_SettingWidget2D::ClampWidgetType(widget.widgetType);
	bool wrote = false;

	world.View<cmp_NodeGraph>([&](Entity, cmp_NodeGraph& graphComponent)
		{
			if (!widget.applyToAllNodeGraphs && wrote) return;

			auto* variable = graphComponent.graph.FindVariable(widget.variableName);
			if (!variable && widget.createVariableIfMissing)
			{
				variable = &graphComponent.graph.GetOrAddVariable(widget.variableName);
			}
			if (!variable) return;

			if (type == cmp_SettingWidget2D::WidgetType::Slider)
			{
				variable->floatValue = widget.floatValue;
				variable->intValue = widget.intValue;
				variable->boolValue = widget.floatValue > std::min(widget.minValue, widget.maxValue);
				variable->stringValue = std::to_string(widget.floatValue);
			}
			else
			{
				variable->boolValue = widget.boolValue;
				variable->intValue = widget.boolValue ? 1 : 0;
				variable->floatValue = widget.boolValue ? 1.0f : 0.0f;
				variable->stringValue = widget.boolValue ? "true" : "false";
			}
			wrote = true;
		});
}

void ECS::sys_SettingWidget2D::Update(World& world, float dt)
{
	(void)dt;

	DirectX::XMFLOAT2 mouseGame{};
	Viewport2D viewport{};
	const bool hasMouse = ResolveMouseGamePosition(mouseGame, &viewport);
	const bool mouseDown = ImGui::GetCurrentContext() && ImGui::IsMouseDown(ImGuiMouseButton_Left);
	const bool mouseClicked = ImGui::GetCurrentContext() && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
	const bool mouseReleased = ImGui::GetCurrentContext() && ImGui::IsMouseReleased(ImGuiMouseButton_Left);

	world.View<cmp_SettingWidget2D>([&](Entity e, cmp_SettingWidget2D& widget)
		{
			widget.runtimeClicked = false;
			widget.runtimeChanged = false;
			widget.runtimeHover = false;
			widget.runtimePressed = false;

			SyncCollision2D(world, e, widget);

			if (!widget.IsRuntimeVisible())
			{
				widget.runtimeDragging = false;
				widget.runtimeStatus = widget.enabled ? "SettingWidget非表示" : "SettingWidget無効";
				return;
			}

			if (!widget.IsRuntimeInteractable())
			{
				widget.runtimeDragging = false;
				widget.runtimeStatus = "SettingWidgetクリック不可";
				ApplyNodeGraphVariable(world, widget, false);
				return;
			}

			float localX = 0.0f;
			const bool scrollViewInputOK = sys_ScrollView2D::IsPointAllowedForEntity(world, e, mouseGame);
			const bool listInputBlocked = hasMouse && UiInputCapture2D::IsPointerBlockedBySettingList(world, e, widget.layer, mouseGame);
			const bool hover = hasMouse && viewport.hovered && scrollViewInputOK && !listInputBlocked && IsPointInsideWidget(world, e, widget, mouseGame, &localX);
			widget.runtimeHover = hover;
			if (listInputBlocked)
			{
				widget.runtimeDragging = false;
			}

			const auto type = cmp_SettingWidget2D::ClampWidgetType(widget.widgetType);

			if (type == cmp_SettingWidget2D::WidgetType::Slider)
			{
				if (hover && mouseClicked)
				{
					widget.runtimeDragging = true;
				}
				if (mouseReleased)
				{
					widget.runtimeDragging = false;
				}

				if (widget.runtimeDragging && mouseDown && hasMouse && !listInputBlocked && sys_ScrollView2D::IsPointAllowedForEntity(world, e, mouseGame))
				{
					const float left = -widget.size.x * 0.5f + widget.sliderLeftPadding;
					const float right = widget.size.x * 0.5f - widget.sliderRightPadding;
					const float width = std::max(1.0f, right - left);
					float t = Clamp01((localX - left) / width);
					if (!widget.sliderFillFromLeft) t = 1.0f - t;

					const float oldFloat = widget.floatValue;
					const int oldInt = widget.intValue;
					widget.SetNormalizedValue(t);
					widget.runtimeChanged = (std::fabs(widget.floatValue - oldFloat) > 0.0001f) || (widget.intValue != oldInt);
				}
			}
			else if (type == cmp_SettingWidget2D::WidgetType::CheckBox)
			{
				if (hover && mouseClicked)
				{
					widget.boolValue = !widget.boolValue;
					widget.runtimeClicked = true;
					widget.runtimeChanged = true;
				}
			}
			else
			{
				if (hover && mouseClicked)
				{
					widget.runtimeClicked = true;
					widget.runtimeChanged = true;
					if (widget.buttonMomentary)
					{
						widget.boolValue = true;
					}
					else
					{
						widget.boolValue = !widget.boolValue;
					}
				}
				else if (widget.buttonMomentary)
				{
					widget.boolValue = false;
				}
			}

			widget.runtimePressed = hover && mouseDown;
			widget.runtimeStatus = listInputBlocked ? "List展開中のためSettingWidget入力を待機" : (hover ? "Mouse Hover" : "待機中");
			if (widget.runtimeDragging) widget.runtimeStatus = "Slider Dragging";
			if (widget.runtimeChanged) widget.runtimeStatus = "値を変更しました";

			ApplyNodeGraphVariable(world, widget, false);
		});
}

void ECS::sys_SettingWidget2D::DrawTexture(SpriteShader& sprite, const Texture& tex, const DirectX::XMFLOAT4& rect, const DirectX::XMFLOAT4& color, const DirectX::XMMATRIX& world)
{
	sprite.Draw(tex, &rect, &color, world);
}

void ECS::sys_SettingWidget2D::DrawTextureRegion(SpriteShader& sprite, const Texture& tex, const DirectX::XMFLOAT4& rect, const DirectX::XMFLOAT4& uv, const DirectX::XMFLOAT4& color, const DirectX::XMMATRIX& world)
{
	sprite.DrawRegion(tex, &rect, &uv, &color, world);
}

void ECS::sys_SettingWidget2D::DrawOneWidget(World& world, SpriteShader& sprite, Entity e, cmp_SettingWidget2D& widget)
{
	if (!widget.IsRuntimeVisible()) return;

	const DirectX::XMMATRIX w = ResolveWidgetWorldMatrix(world, e);
	const DirectX::XMFLOAT4 fullRect{ 0.0f, 0.0f, widget.size.x, widget.size.y };
	const auto type = cmp_SettingWidget2D::ClampWidgetType(widget.widgetType);

	if (type == cmp_SettingWidget2D::WidgetType::Slider)
	{
		const float t = widget.NormalizedValue();
		const float leftPad = std::clamp(widget.sliderLeftPadding, 0.0f, widget.size.x);
		const float rightPad = std::clamp(widget.sliderRightPadding, 0.0f, widget.size.x);
		const float areaW = std::max(1.0f, widget.size.x - leftPad - rightPad);
		const float fillW = std::max(0.0f, areaW * t);
		if (widget.fillTexture && fillW > 0.001f)
		{
			const float left = -widget.size.x * 0.5f + leftPad;
			const float right = widget.size.x * 0.5f - rightPad;
			const float x = widget.sliderFillFromLeft
				? left + fillW * 0.5f
				: right - fillW * 0.5f;
			const DirectX::XMFLOAT4 fillRect{ x, 0.0f, fillW, widget.size.y };
			const DirectX::XMFLOAT4 uv = widget.sliderFillFromLeft
				? DirectX::XMFLOAT4{ 0.0f, 0.0f, t, 1.0f }
				: DirectX::XMFLOAT4{ 1.0f - t, 0.0f, 1.0f, 1.0f };
			DrawTextureRegion(sprite, *widget.fillTexture, fillRect, uv, widget.fillColor, w);
		}
		if (widget.frameTexture)
		{
			DrawTexture(sprite, *widget.frameTexture, fullRect, widget.color, w);
		}
	}
	else
	{
		if (widget.frameTexture)
		{
			DrawTexture(sprite, *widget.frameTexture, fullRect, widget.color, w);
		}

		if ((type == cmp_SettingWidget2D::WidgetType::CheckBox && widget.boolValue) ||
			(type == cmp_SettingWidget2D::WidgetType::Button && widget.boolValue))
		{
			if (widget.markTexture)
			{
				const float mw = widget.markSize.x > 0.001f ? widget.markSize.x : widget.size.x;
				const float mh = widget.markSize.y > 0.001f ? widget.markSize.y : widget.size.y;
				const DirectX::XMFLOAT4 markRect{ widget.markOffset.x, widget.markOffset.y, mw, mh };
				DrawTexture(sprite, *widget.markTexture, markRect, widget.markColor, w);
			}
		}
	}
}

void ECS::sys_SettingWidget2D::DrawSprite2D(World& world)
{
	std::vector<DrawItem> items;
	items.reserve(64);
	int order = 0;
	world.View<cmp_SettingWidget2D>([&](Entity e, cmp_SettingWidget2D& widget)
		{
			if (widget.IsRuntimeVisible())
			{
				DrawItem item{};
				item.layer = widget.layer;
				item.order = order;
				item.e = e;
				item.widget = &widget;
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
		if (item.widget)
		{
			const bool clipped = sys_ScrollView2D::PushEntityClip(world, item.e);
			DrawOneWidget(world, sprite, item.e, *item.widget);
			if (clipped) sys_ScrollView2D::PopEntityClip();
		}
	}
}

namespace HRGen_sys_SettingWidget2D
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_SettingWidget2D);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_SettingWidget2D>();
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

void Register_sys_SettingWidget2D(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_SettingWidget2D, 512, &HRGen_sys_SettingWidget2D::InstallFeature);
	}

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_SettingWidget2D, &HRGen_sys_SettingWidget2D::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_SettingWidget2D::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_SettingWidget2D::kTypeKey);
		host.Log(message.c_str());
	}
}
