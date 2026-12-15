#include "Pch.h"
#include "Scr/Common/Ui/sys_SettingCheckBox2D.h"

#include "Scr/Common/Ui/sys_ScrollView2D.h"
#include "Scr/Common/Physics/sys_CollisionNode2D.h"
#include "Scr/Common/Ui/UiInputCapture2D.h"
#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"
#include "Framework/Runtime/EditorRuntimeState.h"

namespace
{
	static constexpr const char* kSettingCheckBox2DChangedSignalKey = "UI.SettingCheckBox2D.Changed";

	static void EmitSettingCheckBox2DChangedSignal(ECS::World& world, ECS::Entity source, const ECS::cmp_SettingCheckBox2D& checkbox)
	{
		auto emitTo = [&](ECS::Entity target)
			{
				if (!target.IsValid() || !world.IsAlive(target) || !world.Get<cmp_NodeGraph>(target)) return;
				Debug::NodeGraph::EmitProgramSignal(world,
					target,
					kSettingCheckBox2DChangedSignalKey,
					"CheckBox2D Changed",
					"Setting UI",
					"cmp_SettingCheckBox2Dの値がクリック等で実際に変わった瞬間だけ発火します。",
					__FILE__,
					__LINE__);
			};

		if (checkbox.applyToAllNodeGraphs)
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
}

Math::Matrix ECS::sys_SettingCheckBox2D::BuildFreshTransformWorldMatrix(World& world, Entity e, const TransformComponent& tr, int depth)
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

DirectX::XMMATRIX ECS::sys_SettingCheckBox2D::ResolveWidgetWorldMatrix(World& world, Entity e)
{
	if (auto* tr = world.Get<TransformComponent>(e))
	{
		tr->world = BuildFreshTransformWorldMatrix(world, e, *tr);
		tr->dirty = false;
		return static_cast<DirectX::XMMATRIX>(tr->world);
	}
	return DirectX::XMMatrixIdentity();
}

ECS::sys_SettingCheckBox2D::Viewport2D ECS::sys_SettingCheckBox2D::ResolveViewport()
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

bool ECS::sys_SettingCheckBox2D::ResolveMouseGamePosition(DirectX::XMFLOAT2& outGame, Viewport2D* outViewport)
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

bool ECS::sys_SettingCheckBox2D::IsPointInsideWidget(World& world, Entity e, const cmp_SettingCheckBox2D& checkbox, const DirectX::XMFLOAT2& gamePoint)
{
	if (checkbox.useCollision2DAsHitArea)
	{
		const auto* collision = world.Get<cmp_CollisionNode2D>(e);
		const auto* cue = collision ? collision->FindCue(checkbox.collisionCueName) : nullptr;
		if (cue)
		{
			return sys_CollisionNode2D::HitTestGamePoint(world, e, checkbox.collisionCueName, gamePoint);
		}
	}

	const float halfW = std::max(1.0f, checkbox.size.x) * 0.5f;
	const float halfH = std::max(1.0f, checkbox.size.y) * 0.5f;

	const DirectX::XMMATRIX w = ResolveWidgetWorldMatrix(world, e);
	std::array<DirectX::XMFLOAT2, 4> q{
		TransformPoint2D(w, -halfW,  halfH),
		TransformPoint2D(w,  halfW,  halfH),
		TransformPoint2D(w,  halfW, -halfH),
		TransformPoint2D(w, -halfW, -halfH),
	};

	return PointInQuad(gamePoint, q);
}

void ECS::sys_SettingCheckBox2D::SyncCollision2D(World& world, Entity e, cmp_SettingCheckBox2D& checkbox)
{
	if (!checkbox.autoCollision2D) return;

	auto* collision = world.Get<cmp_CollisionNode2D>(e);
	if (!collision)
	{
		collision = world.Emplace<cmp_CollisionNode2D>(e);
	}
	if (!collision) return;

	const bool cueAlreadyExists = collision->FindCue(checkbox.collisionCueName) != nullptr;
	collision->enabled = checkbox.IsRuntimeInteractable();
	auto& cue = collision->EnsureCue(checkbox.collisionCueName);
	cue.enabled = checkbox.IsRuntimeInteractable();
	cue.startActive = true;
	cue.emitPointerSignals = true;
	cue.emitOverlapSignals = false;
	cue.emitNamedSignals = true;
	cue.debugDraw = checkbox.debugCollision2D;

	if (!cueAlreadyExists)
	{
		cue.active = cue.startActive;
	}

	if (!cueAlreadyExists || checkbox.syncCollisionShapeFromVisual)
	{
		cue.plane = CollisionNode2DPlane::XY;
		cue.shape = CollisionNode2DShapeDesc::MakeRect(std::max(0.5f, checkbox.size.x * 0.5f), std::max(0.5f, checkbox.size.y * 0.5f));
		cue.shape.localOffset = { 0.0f, 0.0f };
		cue.scaleLocalOffsetByTransform = false;
		cue.scaleShapeSizeByTransform = false;
	}
}

void ECS::sys_SettingCheckBox2D::ApplyNodeGraphVariable(World& world, const cmp_SettingCheckBox2D& checkbox, bool force)
{
	if (checkbox.variableName.empty()) return;
	if (!force && !checkbox.writeVariableEveryFrame && !checkbox.runtimeChanged && !checkbox.runtimeClicked) return;

	bool wrote = false;
	world.View<::cmp_NodeGraph>([&](Entity, ::cmp_NodeGraph& graphComponent)
		{
			if (!checkbox.applyToAllNodeGraphs && wrote) return;

			auto* variable = graphComponent.graph.FindVariable(checkbox.variableName);
			if (!variable && checkbox.createVariableIfMissing)
			{
				variable = &graphComponent.graph.GetOrAddVariable(checkbox.variableName);
			}
			if (!variable) return;

			variable->boolValue = checkbox.value;
			variable->intValue = checkbox.value ? 1 : 0;
			variable->floatValue = checkbox.value ? 1.0f : 0.0f;
			variable->stringValue = checkbox.value ? "true" : "false";
			wrote = true;
		});
}

void ECS::sys_SettingCheckBox2D::Update(World& world, float dt)
{
	(void)dt;

	DirectX::XMFLOAT2 mouseGame{};
	Viewport2D viewport{};
	const bool hasMouse = ResolveMouseGamePosition(mouseGame, &viewport);
	const bool mouseDown = ImGui::GetCurrentContext() && ImGui::IsMouseDown(ImGuiMouseButton_Left);
	const bool mouseClicked = ImGui::GetCurrentContext() && ImGui::IsMouseClicked(ImGuiMouseButton_Left);

	world.View<cmp_SettingCheckBox2D>([&](Entity e, cmp_SettingCheckBox2D& checkbox)
		{
			checkbox.runtimeClicked = false;
			checkbox.runtimeChanged = false;
			checkbox.runtimeHover = false;
			checkbox.runtimePressed = false;

			SyncCollision2D(world, e, checkbox);

			if (!checkbox.IsRuntimeVisible())
			{
				checkbox.runtimeStatus = checkbox.enabled ? "CheckBox非表示" : "CheckBox無効";
				return;
			}

			if (!checkbox.IsRuntimeInteractable())
			{
				checkbox.runtimeStatus = "CheckBoxクリック不可";
				ApplyNodeGraphVariable(world, checkbox, false);
				return;
			}

			const bool gameViewOk = !checkbox.requireMouseInsideGameView || viewport.hovered;
			const bool scrollViewInputOK = sys_ScrollView2D::IsPointAllowedForEntity(world, e, mouseGame);
			const bool listInputBlocked = hasMouse && UiInputCapture2D::IsPointerBlockedBySettingList(world, e, checkbox.layer, mouseGame);
			const bool hover = hasMouse && gameViewOk && scrollViewInputOK && !listInputBlocked && IsPointInsideWidget(world, e, checkbox, mouseGame);
			checkbox.runtimeHover = hover;
			checkbox.runtimePressed = hover && mouseDown;

			if (hover && mouseClicked)
			{
				const bool oldValue = checkbox.value;
				if (checkbox.toggleOnClick)
				{
					checkbox.value = !checkbox.value;
				}
				else
				{
					checkbox.value = true;
				}
				checkbox.runtimeClicked = true;
				checkbox.runtimeChanged = (checkbox.value != oldValue);
			}

			checkbox.runtimeStatus = listInputBlocked ? "List展開中のためCheckBox入力を待機" : (hover ? "Mouse Hover" : "待機中");
			if (checkbox.runtimeClicked) checkbox.runtimeStatus = checkbox.value ? "ON" : "OFF";
			ApplyNodeGraphVariable(world, checkbox, false);
			if (checkbox.runtimeChanged)
			{
				EmitSettingCheckBox2DChangedSignal(world, e, checkbox);
			}
		});
}

void ECS::sys_SettingCheckBox2D::DrawOneCheckBox(World& world, SpriteShader& sprite, Entity e, cmp_SettingCheckBox2D& checkbox)
{
	if (!checkbox.IsRuntimeVisible()) return;

	const DirectX::XMMATRIX w = ResolveWidgetWorldMatrix(world, e);
	const DirectX::XMFLOAT4 fullRect{ 0.0f, 0.0f, checkbox.size.x, checkbox.size.y };

	if (checkbox.frameTexture)
	{
		sprite.Draw(*checkbox.frameTexture, &fullRect, &checkbox.frameColor, w);
	}

	if (checkbox.value && checkbox.markTexture)
	{
		const float mw = checkbox.markSize.x > 0.001f ? checkbox.markSize.x : checkbox.size.x;
		const float mh = checkbox.markSize.y > 0.001f ? checkbox.markSize.y : checkbox.size.y;
		const DirectX::XMFLOAT4 markRect{ checkbox.markOffset.x, checkbox.markOffset.y, mw, mh };
		sprite.Draw(*checkbox.markTexture, &markRect, &checkbox.markColor, w);
	}
}

void ECS::sys_SettingCheckBox2D::DrawSprite2D(World& world)
{
	std::vector<DrawItem> items;
	items.reserve(64);
	int order = 0;
	world.View<cmp_SettingCheckBox2D>([&](Entity e, cmp_SettingCheckBox2D& checkbox)
		{
			if (checkbox.IsRuntimeVisible())
			{
				DrawItem item{};
				item.layer = checkbox.layer;
				item.order = order;
				item.e = e;
				item.checkbox = &checkbox;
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
		if (item.checkbox)
		{
			const bool clipped = sys_ScrollView2D::PushEntityClip(world, item.e);
			DrawOneCheckBox(world, sprite, item.e, *item.checkbox);
			if (clipped) sys_ScrollView2D::PopEntityClip();
		}
	}
}

namespace HRGen_sys_SettingCheckBox2D
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_SettingCheckBox2D);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_SettingCheckBox2D>();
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

void Register_sys_SettingCheckBox2D(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_SettingCheckBox2D, 514, &HRGen_sys_SettingCheckBox2D::InstallFeature);
	}

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_SettingCheckBox2D, &HRGen_sys_SettingCheckBox2D::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_SettingCheckBox2D::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_SettingCheckBox2D::kTypeKey);
		host.Log(message.c_str());
	}
}
