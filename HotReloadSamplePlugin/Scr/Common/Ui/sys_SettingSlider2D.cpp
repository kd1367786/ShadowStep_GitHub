#include "Pch.h"
#include "Scr/Common/Ui/sys_SettingSlider2D.h"

#include "Scr/Common/Ui/sys_ScrollView2D.h"
#include "Scr/Common/Physics/sys_CollisionNode2D.h"
#include "Scr/Common/Ui/UiInputCapture2D.h"
#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"
#include "Framework/Runtime/EditorRuntimeState.h"

namespace
{
	static constexpr const char* kSettingSlider2DChangedSignalKey = "UI.SettingSlider2D.Changed";
	static constexpr const char* kSettingSlider2DReleasedSignalKey = "UI.SettingSlider2D.Released";

	static void EmitSettingSlider2DSignal(ECS::World& world, ECS::Entity source, const ECS::cmp_SettingSlider2D& slider, const char* key, const char* displayName, const char* description)
	{
		auto emitTo = [&](ECS::Entity target)
			{
				if (!target.IsValid() || !world.IsAlive(target) || !world.Get<cmp_NodeGraph>(target)) return;
				Debug::NodeGraph::EmitProgramSignal(world,
					target,
					key,
					displayName,
					"Setting UI",
					description,
					__FILE__,
					__LINE__);
			};

		if (slider.applyToAllNodeGraphs)
		{
			world.ViewAll<cmp_NodeGraph>([&](ECS::Entity graphEntity, cmp_NodeGraph&)
				{
					emitTo(graphEntity);
				});
			return;
		}

		emitTo(source);
	}

	static float Clamp01(float v)
	{
		return std::clamp(v, 0.0f, 1.0f);
	}

	static float ClampFinite(float v, float fallback, float lo, float hi)
	{
		if (!std::isfinite(v)) v = fallback;
		return std::clamp(v, lo, hi);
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

Math::Matrix ECS::sys_SettingSlider2D::BuildFreshTransformWorldMatrix(World& world, Entity e, const TransformComponent& tr, int depth)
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

DirectX::XMMATRIX ECS::sys_SettingSlider2D::ResolveWidgetWorldMatrix(World& world, Entity e)
{
	if (auto* tr = world.Get<TransformComponent>(e))
	{
		tr->world = BuildFreshTransformWorldMatrix(world, e, *tr);
		tr->dirty = false;
		return static_cast<DirectX::XMMATRIX>(tr->world);
	}
	return DirectX::XMMatrixIdentity();
}

ECS::sys_SettingSlider2D::Viewport2D ECS::sys_SettingSlider2D::ResolveViewport()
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

bool ECS::sys_SettingSlider2D::ResolveMouseGamePosition(DirectX::XMFLOAT2& outGame, Viewport2D* outViewport)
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

bool ECS::sys_SettingSlider2D::GamePointToLocalX(World& world, Entity e, const DirectX::XMFLOAT2& gamePoint, float& outLocalX)
{
	const DirectX::XMMATRIX w = ResolveWidgetWorldMatrix(world, e);
	DirectX::XMVECTOR det{};
	const DirectX::XMMATRIX inv = DirectX::XMMatrixInverse(&det, w);
	const DirectX::XMVECTOR p = DirectX::XMVectorSet(gamePoint.x, gamePoint.y, 0.0f, 1.0f);
	const DirectX::XMVECTOR lp = DirectX::XMVector3TransformCoord(p, inv);
	DirectX::XMFLOAT3 local{};
	DirectX::XMStoreFloat3(&local, lp);
	if (!std::isfinite(local.x)) return false;
	outLocalX = local.x;
	return true;
}

bool ECS::sys_SettingSlider2D::IsPointInsideSlider(World& world, Entity e, const cmp_SettingSlider2D& slider, const DirectX::XMFLOAT2& gamePoint, float* outLocalX)
{
	if (slider.useCollision2DAsHitArea)
	{
		const auto* collision = world.Get<cmp_CollisionNode2D>(e);
		const auto* cue = collision ? collision->FindCue(slider.collisionCueName) : nullptr;
		if (cue)
		{
			const bool insideCue = sys_CollisionNode2D::HitTestGamePoint(world, e, slider.collisionCueName, gamePoint);
			if (insideCue && outLocalX)
			{
				float localX = 0.0f;
				if (GamePointToLocalX(world, e, gamePoint, localX)) *outLocalX = localX;
			}
			return insideCue;
		}
	}

	const float halfW = std::max(1.0f, slider.size.x) * 0.5f;
	const float halfH = std::max(1.0f, slider.size.y) * 0.5f;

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
		float localX = 0.0f;
		if (GamePointToLocalX(world, e, gamePoint, localX)) *outLocalX = localX;
	}
	return inside;
}

ECS::sys_SettingSlider2D::TrackRange ECS::sys_SettingSlider2D::ResolveTrackRange(World& world, Entity e, const cmp_SettingSlider2D& slider)
{
	const float safeSizeX = std::max(1.0f, std::isfinite(slider.size.x) ? slider.size.x : 1.0f);
	float leftPad = std::clamp(std::isfinite(slider.sliderLeftPadding) ? slider.sliderLeftPadding : 0.0f, 0.0f, safeSizeX);
	float rightPad = std::clamp(std::isfinite(slider.sliderRightPadding) ? slider.sliderRightPadding : 0.0f, 0.0f, safeSizeX);
	if (leftPad + rightPad > safeSizeX - 1.0f)
	{
		const float half = std::max(0.0f, (safeSizeX - 1.0f) * 0.5f);
		leftPad = std::min(leftPad, half);
		rightPad = std::min(rightPad, half);
	}

	TrackRange range{};
	range.left = -safeSizeX * 0.5f + leftPad;
	range.right = safeSizeX * 0.5f - rightPad;

	if (slider.useCollision2DAsHitArea)
	{
		const auto* collision = world.Get<cmp_CollisionNode2D>(e);
		const auto* cue = collision ? collision->FindCue(slider.collisionCueName) : nullptr;
		if (cue && cue->plane == CollisionNode2DPlane::XY)
		{
			const float centerX = std::isfinite(cue->shape.localOffset.x) ? cue->shape.localOffset.x : 0.0f;
			float halfX = 0.5f;

			if (cue->shape.type == CollisionNode2DShapeType::Circle)
			{
				halfX = std::max(0.5f, std::abs(std::isfinite(cue->shape.radius) ? cue->shape.radius : 0.5f));
			}
			else
			{
				halfX = std::max(0.5f, std::abs(std::isfinite(cue->shape.halfSize.x) ? cue->shape.halfSize.x : 0.5f));
			}

			range.left = centerX - halfX;
			range.right = centerX + halfX;
			range.fromCollisionCue = true;
		}
	}

	if (!std::isfinite(range.left) || !std::isfinite(range.right) || std::fabs(range.right - range.left) < 0.0001f)
	{
		range.left = -0.5f;
		range.right = 0.5f;
		range.fromCollisionCue = false;
	}

	if (range.left > range.right) std::swap(range.left, range.right);
	if ((range.right - range.left) < 1.0f)
	{
		const float center = (range.left + range.right) * 0.5f;
		range.left = center - 0.5f;
		range.right = center + 0.5f;
	}
	return range;
}

float ECS::sys_SettingSlider2D::LocalXToNormalized(World& world, Entity e, const cmp_SettingSlider2D& slider, float localX)
{
	const TrackRange range = ResolveTrackRange(world, e, slider);
	float t = Clamp01((localX - range.left) / range.Width());
	if (!slider.fillFromLeft) t = 1.0f - t;
	return t;
}

void ECS::sys_SettingSlider2D::SyncCollision2D(World& world, Entity e, cmp_SettingSlider2D& slider)
{
	if (!slider.autoCollision2D) return;

	auto* collision = world.Get<cmp_CollisionNode2D>(e);
	if (!collision)
	{
		collision = world.Emplace<cmp_CollisionNode2D>(e);
	}
	if (!collision) return;

	const bool cueAlreadyExists = collision->FindCue(slider.collisionCueName) != nullptr;
	collision->enabled = slider.IsRuntimeInteractable();
	auto& cue = collision->EnsureCue(slider.collisionCueName);
	cue.enabled = slider.IsRuntimeInteractable();
	cue.startActive = true;
	cue.emitPointerSignals = true;
	cue.emitOverlapSignals = false;
	cue.emitNamedSignals = true;
	cue.debugDraw = slider.debugCollision2D;

	if (!cueAlreadyExists)
	{
		cue.active = cue.startActive;
	}

	if (!cueAlreadyExists || slider.syncCollisionShapeFromVisual)
	{
		const float safeSizeX = std::max(1.0f, std::isfinite(slider.size.x) ? slider.size.x : 1.0f);
		const float safeSizeY = std::max(1.0f, std::isfinite(slider.size.y) ? slider.size.y : 1.0f);
		float leftPad = std::clamp(std::isfinite(slider.sliderLeftPadding) ? slider.sliderLeftPadding : 0.0f, 0.0f, safeSizeX);
		float rightPad = std::clamp(std::isfinite(slider.sliderRightPadding) ? slider.sliderRightPadding : 0.0f, 0.0f, safeSizeX);
		if (leftPad + rightPad > safeSizeX - 1.0f)
		{
			const float half = std::max(0.0f, (safeSizeX - 1.0f) * 0.5f);
			leftPad = std::min(leftPad, half);
			rightPad = std::min(rightPad, half);
		}

		const float left = -safeSizeX * 0.5f + leftPad;
		const float right = safeSizeX * 0.5f - rightPad;
		const float centerX = (left + right) * 0.5f;
		const float halfX = std::max(0.5f, (right - left) * 0.5f);

		cue.plane = CollisionNode2DPlane::XY;
		cue.shape = CollisionNode2DShapeDesc::MakeRect(halfX, std::max(0.5f, safeSizeY * 0.5f));
		cue.shape.localOffset = { centerX, 0.0f };
		cue.scaleLocalOffsetByTransform = false;
		cue.scaleShapeSizeByTransform = false;
	}
}

void ECS::sys_SettingSlider2D::ApplyNodeGraphVariable(World& world, const cmp_SettingSlider2D& slider, bool force)
{
	if (slider.variableName.empty()) return;
	if (!force && !slider.writeVariableEveryFrame && !slider.runtimeChanged && !slider.runtimeClicked) return;

	bool wrote = false;
	const float lo = std::min(slider.minValue, slider.maxValue);
	world.ViewAll<cmp_NodeGraph>([&](Entity, cmp_NodeGraph& graphComponent)
		{
			if (!slider.applyToAllNodeGraphs && wrote) return;

			auto* variable = graphComponent.graph.FindVariable(slider.variableName);
			if (!variable && slider.createVariableIfMissing)
			{
				variable = &graphComponent.graph.GetOrAddVariable(slider.variableName);
			}
			if (!variable) return;

			variable->floatValue = slider.value;
			variable->intValue = slider.intValue;
			variable->boolValue = slider.value > lo;
			variable->stringValue = std::to_string(slider.value);
			wrote = true;
		});
}

void ECS::sys_SettingSlider2D::ApplyDirectTarget(World& world, const cmp_SettingSlider2D& slider, bool force)
{
	if (!force && !slider.applyDirectEveryFrame && !slider.runtimeChanged && !slider.runtimeClicked) return;

	const auto target = cmp_SettingSlider2D::ClampDirectApplyTarget(slider.directApplyTarget);
	if (target == cmp_SettingSlider2D::DirectApplyTarget::None) return;

	if (target == cmp_SettingSlider2D::DirectApplyTarget::TpsCameraSensitivity ||
		target == cmp_SettingSlider2D::DirectApplyTarget::AllLookCameraSensitivity)
	{
		const float v = ClampFinite(slider.value, 1.0f, 0.01f, 50.0f);
		world.ViewAll<::cmp_TpsCamera>([&](Entity, ::cmp_TpsCamera& camera) { camera.m_sensitivity = v; });
		// ゲーム側が登録したカメラ型（TPS互換派生など）への反映は Provider に任せる。
		CameraExtension::ApplyProviderSetting(world, CameraExtension::CameraSetting::LookSensitivity, v);
	}

	if (target == cmp_SettingSlider2D::DirectApplyTarget::FpsCameraSensitivity ||
		target == cmp_SettingSlider2D::DirectApplyTarget::AllLookCameraSensitivity)
	{
		const float v = ClampFinite(slider.value, 1.0f, 0.01f, 50.0f);
		world.ViewAll<::cmp_FpsCamera>([&](Entity, ::cmp_FpsCamera& camera) { camera.m_sensitivity = v; });
	}

	if (target == cmp_SettingSlider2D::DirectApplyTarget::AllCameraFov)
	{
		const float v = ClampFinite(slider.value, 60.0f, 1.0f, 170.0f);
		world.ViewAll<::cmp_Camera>([&](Entity, ::cmp_Camera& camera) { camera.fovDeg = v; });
		world.ViewAll<::cmp_TpsCamera>([&](Entity, ::cmp_TpsCamera& camera) { camera.fovDeg = v; });
		world.ViewAll<::cmp_FpsCamera>([&](Entity, ::cmp_FpsCamera& camera) { camera.fovDeg = v; });
		CameraExtension::ApplyProviderSetting(world, CameraExtension::CameraSetting::FovDeg, v);
	}
}

void ECS::sys_SettingSlider2D::Update(World& world, float dt)
{
	(void)dt;

	DirectX::XMFLOAT2 mouseGame{};
	Viewport2D viewport{};
	const bool hasMouse = ResolveMouseGamePosition(mouseGame, &viewport);
	const bool mouseDown = ImGui::GetCurrentContext() && ImGui::IsMouseDown(ImGuiMouseButton_Left);
	const bool mouseClicked = ImGui::GetCurrentContext() && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
	const bool mouseReleased = ImGui::GetCurrentContext() && ImGui::IsMouseReleased(ImGuiMouseButton_Left);

	world.View<cmp_SettingSlider2D>([&](Entity e, cmp_SettingSlider2D& slider)
		{
			const bool wasDragging = slider.runtimeDragging;

			slider.runtimeClicked = false;
			slider.runtimeChanged = false;
			slider.runtimeHover = false;
			slider.runtimePressed = false;
			slider.runtimeNormalized = slider.NormalizedValue();

			SyncCollision2D(world, e, slider);

			if (!slider.IsRuntimeVisible())
			{
				slider.runtimeDragging = false;
				slider.runtimeStatus = slider.enabled ? "Slider非表示" : "Slider無効";
				return;
			}

			if (!slider.IsRuntimeInteractable())
			{
				slider.runtimeDragging = false;
				slider.runtimeStatus = "Sliderクリック不可";
				ApplyNodeGraphVariable(world, slider, false);
				ApplyDirectTarget(world, slider, false);
				return;
			}

			float localX = 0.0f;
			const bool viewportOK = !slider.requireMouseInsideGameView || viewport.hovered;
			const bool scrollViewInputOK = sys_ScrollView2D::IsPointAllowedForEntity(world, e, mouseGame);
			const bool listInputBlocked = hasMouse && UiInputCapture2D::IsPointerBlockedBySettingList(world, e, slider.layer, mouseGame);
			const bool hover = hasMouse && viewportOK && scrollViewInputOK && !listInputBlocked && IsPointInsideSlider(world, e, slider, mouseGame, &localX);
			slider.runtimeHover = hover;

			if (mouseReleased || listInputBlocked)
			{
				slider.runtimeDragging = false;
			}

			if (hover && mouseClicked)
			{
				slider.runtimeClicked = true;
				slider.runtimeDragging = true;
				if (slider.clickToJump)
				{
					const float oldValue = slider.value;
					const int oldInt = slider.intValue;
					slider.SetNormalizedValue(LocalXToNormalized(world, e, slider, localX));
					slider.runtimeChanged = (std::fabs(slider.value - oldValue) > 0.0001f) || (slider.intValue != oldInt);
				}
			}

			if (slider.runtimeDragging && mouseDown && hasMouse && !listInputBlocked && sys_ScrollView2D::IsPointAllowedForEntity(world, e, mouseGame))
			{
				float dragLocalX = localX;
				if (!hover)
				{
					GamePointToLocalX(world, e, mouseGame, dragLocalX);
				}

				const float oldValue = slider.value;
				const int oldInt = slider.intValue;
				slider.SetNormalizedValue(LocalXToNormalized(world, e, slider, dragLocalX));
				slider.runtimeChanged = slider.runtimeChanged ||
					(std::fabs(slider.value - oldValue) > 0.0001f) || (slider.intValue != oldInt);
			}

			slider.runtimePressed = hover && mouseDown;
			slider.runtimeNormalized = slider.NormalizedValue();
			slider.runtimeStatus = listInputBlocked ? "List展開中のためSlider入力を待機" : (hover ? "Mouse Hover" : "待機中");
			if (slider.runtimeDragging) slider.runtimeStatus = "Slider Dragging";
			if (slider.runtimeChanged) slider.runtimeStatus = "値を変更しました";

			ApplyNodeGraphVariable(world, slider, false);
			ApplyDirectTarget(world, slider, false);
			if (slider.runtimeChanged)
			{
				EmitSettingSlider2DSignal(world, e, slider,
					kSettingSlider2DChangedSignalKey,
					"Slider2D Changed",
					"cmp_SettingSlider2Dの値がドラッグ等で実際に変わった瞬間だけ発火します。軽い設定向けです。");
			}
			if (wasDragging && mouseReleased)
			{
				EmitSettingSlider2DSignal(world, e, slider,
					kSettingSlider2DReleasedSignalKey,
					"Slider2D Released",
					"cmp_SettingSlider2Dのドラッグを離した瞬間だけ発火します。解像度倍率や描画品質など重い反映向けです。");
			}
		});
}

void ECS::sys_SettingSlider2D::DrawOneSlider(World& world, SpriteShader& sprite, Entity e, cmp_SettingSlider2D& slider)
{
	if (!slider.IsRuntimeVisible()) return;

	const DirectX::XMMATRIX w = ResolveWidgetWorldMatrix(world, e);
	const DirectX::XMFLOAT4 fullRect{ 0.0f, 0.0f, slider.size.x, slider.size.y };
	const float t = slider.NormalizedValue();

	const TrackRange track = ResolveTrackRange(world, e, slider);
	const float areaW = track.Width();
	const float fillW = std::max(0.0f, areaW * t);
	const float left = track.left;
	const float right = track.right;

	if (slider.fillTexture && fillW > 0.001f)
	{
		const float x = slider.fillFromLeft
			? left + fillW * 0.5f
			: right - fillW * 0.5f;
		const DirectX::XMFLOAT4 fillRect{ x, 0.0f, fillW, slider.size.y };
		const DirectX::XMFLOAT4 uv = slider.fillFromLeft
			? DirectX::XMFLOAT4{ 0.0f, 0.0f, t, 1.0f }
			: DirectX::XMFLOAT4{ 1.0f - t, 0.0f, 1.0f, 1.0f };
		sprite.DrawRegion(*slider.fillTexture, &fillRect, &uv, &slider.fillColor, w);
	}

	if (slider.frameTexture)
	{
		sprite.Draw(*slider.frameTexture, &fullRect, &slider.frameColor, w);
	}

	if (slider.knobTexture)
	{
		const float knobT = slider.fillFromLeft ? t : (1.0f - t);
		float knobX = left + areaW * knobT;
		const float knobHalfW = std::max(0.0f, slider.knobSize.x * 0.5f);
		const float visualLeft = -std::max(1.0f, slider.size.x) * 0.5f + knobHalfW;
		const float visualRight = std::max(1.0f, slider.size.x) * 0.5f - knobHalfW;
		if (visualLeft <= visualRight)
		{
			knobX = std::clamp(knobX, visualLeft, visualRight);
		}
		const DirectX::XMFLOAT4 knobRect{ knobX, slider.knobOffsetY, slider.knobSize.x, slider.knobSize.y };
		sprite.Draw(*slider.knobTexture, &knobRect, &slider.knobColor, w);
	}
}

void ECS::sys_SettingSlider2D::DrawSprite2D(World& world)
{
	std::vector<DrawItem> items;
	items.reserve(64);
	int order = 0;
	world.View<cmp_SettingSlider2D>([&](Entity e, cmp_SettingSlider2D& slider)
		{
			if (slider.IsRuntimeVisible())
			{
				DrawItem item{};
				item.layer = slider.layer;
				item.order = order;
				item.e = e;
				item.slider = &slider;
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
		if (item.slider)
		{
			const bool clipped = sys_ScrollView2D::PushEntityClip(world, item.e);
			DrawOneSlider(world, sprite, item.e, *item.slider);
			if (clipped) sys_ScrollView2D::PopEntityClip();
		}
	}
}

namespace HRGen_sys_SettingSlider2D
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_SettingSlider2D);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_SettingSlider2D>();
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

void Register_sys_SettingSlider2D(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_SettingSlider2D, 516, &HRGen_sys_SettingSlider2D::InstallFeature);
	}

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_SettingSlider2D, &HRGen_sys_SettingSlider2D::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_SettingSlider2D::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_SettingSlider2D::kTypeKey);
		host.Log(message.c_str());
	}
}
