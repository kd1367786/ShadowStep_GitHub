#include "Pch.h"
#include "Scr/Game/TimeControl/Detail/TimeControlDial.h"
#include <imgui_internal.h>
#include <imgui_stdlib.h>
#include "Framework/Runtime/GamePauseState.h"
#include "Scr/Game/Shared/GameSharedState.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Scr/Game/Gimmick/cmp_Checkpoint.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Scr/Common/Render/cmp_SpriteRenderer.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Physics/cmp_Collider.h"
#include "Scr/Game/Gimmick/cmp_MovingWall.h"
#include "Scr/Common/Physics/sys_PhysicsCollider.h"
#include "Scr/Game/Shader/TimeWarpOverlayShader/TimeWarpOverlayShader.h"
#include "Scr/Game/Ui/GameHudTimeUi.h"
#include "Scr/Game/Stage/StageProgressContext.h"
#include "Framework/Runtime/UserSettings.h"
#include "Scr/Game/Presentation/GameSe.h"
#include "Scr/Game/TimeControl/Detail/TimeControlCommon.h"
#include "Scr/Game/TimeControl/Detail/TimeControlNodeFunctions.h"
#include "Scr/Game/TimeControl/Detail/TimeControlNightDanger.h"

namespace TimeControlRuntime
{
	TimeDialViewport ResolveTimeDialViewport()
	{
		TimeDialViewport out{};
		if (!ImGui::GetCurrentContext()) return out;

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
				const bool mouseInsideViewport = mouse.x >= vp.x && mouse.x <= vp.x + vp.width
					&& mouse.y >= vp.y && mouse.y <= vp.y + vp.height;
				out.hovered = vp.hovered || mouseInsideViewport;
				// GameScreen::DrawUI() がこのImGuiフレームで確定したdrawListだけを使う。
				// 前フレームのImDrawList*を触るとcurr_cmdが壊れるため、frameCount検査を必須にする。
				out.drawList = EditorRuntimeState::HasCurrentFrameDrawTarget(gameViewport) ? vp.drawList : nullptr;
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
		out.hovered = out.valid && mouse.x >= out.x && mouse.x <= out.x + out.width
			&& mouse.y >= out.y && mouse.y <= out.y + out.height;

		// ImGui 1.92系ではCurrentWindowがnullptrの状態でGetForegroundDrawList()を呼ぶと
		// viewport指定版でも内部でCurrentWindowを参照して読み取りアクセス違反になる。
		// ExportToEditorはImGuiフレーム内だが、F1非表示時などはWindowが1つもBeginされないため必ずガードする。
		if (mainVp && GImGui && GImGui->CurrentWindow)
		{
			out.drawList = ImGui::GetForegroundDrawList(mainVp);
		}
		return out;
	}
	ImVec2 ResolveTimeDialCenter(const ECS::cmp_TimeController& controller, const TimeDialViewport& viewport)
	{
		return ImVec2(
			viewport.x + viewport.width * controller.dialUiCenterX,
			viewport.y + viewport.height * controller.dialUiCenterY);
	}
	float ResolveTimeDialUiScale(const TimeDialViewport& viewport)
	{
		const float sx = viewport.width / 1280.0f;
		const float sy = viewport.height / 720.0f;
		return std::clamp(std::min(sx, sy), 0.55f, 2.0f);
	}
	namespace
	{

	ImU32 ScaleAlpha(ImU32 color, float alphaScale)
	{
		alphaScale = std::clamp(alphaScale, 0.0f, 1.0f);
		ImVec4 c = ImGui::ColorConvertU32ToFloat4(color);
		c.w *= alphaScale;
		return ImGui::ColorConvertFloat4ToU32(c);
	}
	}

	float WrapSignedDegrees(float degrees)
	{
		if (!std::isfinite(degrees)) return 0.0f;
		while (degrees > 180.0f) degrees -= 360.0f;
		while (degrees < -180.0f) degrees += 360.0f;
		return degrees;
	}
	float MouseAngleFromDialUpClockwise(const ImVec2& center, const ImVec2& mouse)
	{
		constexpr float kRadToDeg = 57.295779513082320876f;
		return std::atan2(mouse.x - center.x, center.y - mouse.y) * kRadToDeg;
	}
	float DialNormalized(const ECS::cmp_TimeController& controller)
	{
		const float absAngle = std::fabs(controller.runtimeDialAngleDegrees);
		if (absAngle <= controller.dialDeadZoneDegrees) return 0.0f;
		const float range = std::max(1.0f, controller.dialMaxAngleDegrees - controller.dialDeadZoneDegrees);
		const float amount = std::clamp((absAngle - controller.dialDeadZoneDegrees) / range, 0.0f, 1.0f);
		return std::copysign(amount, controller.runtimeDialAngleDegrees);
	}
	ImVec2 DialPoint(const ImVec2& center, float radius, float degrees)
	{
		constexpr float kDegToRad = 0.01745329251994329577f;
		const float rad = degrees * kDegToRad;
		return ImVec2(center.x + std::sin(rad) * radius, center.y - std::cos(rad) * radius);
	}
	namespace
	{


	ImVec2 AddVec2(const ImVec2& a, const ImVec2& b)
	{
		return ImVec2(a.x + b.x, a.y + b.y);
	}

	ImVec2 MulVec2(const ImVec2& v, float s)
	{
		return ImVec2(v.x * s, v.y * s);
	}

	float LengthVec2(const ImVec2& v)
	{
		return std::sqrt(v.x * v.x + v.y * v.y);
	}

	ImVec2 NormalizeVec2(const ImVec2& v)
	{
		const float len = LengthVec2(v);
		if (len <= 0.000001f) return ImVec2(0.0f, 0.0f);
		return ImVec2(v.x / len, v.y / len);
	}

	ImVec2 DirectionFromDegrees(float degrees)
	{
		constexpr float kDegToRad = 0.01745329251994329577f;
		const float rad = degrees * kDegToRad;
		return ImVec2(std::sin(rad), -std::cos(rad));
	}

	ImVec2 TangentFromDegrees(float degrees, bool clockwise)
	{
		constexpr float kDegToRad = 0.01745329251994329577f;
		const float rad = degrees * kDegToRad;
		const ImVec2 cw(std::cos(rad), std::sin(rad));
		return clockwise ? cw : ImVec2(-cw.x, -cw.y);
	}

	void AppendArcPoints(std::vector<ImVec2>& points, const ImVec2& center, float radius, float startDegrees, float endDegrees, int segments)
	{
		if (segments < 1) segments = 1;
		points.reserve(points.size() + static_cast<size_t>(segments + 1));
		for (int i = 0; i <= segments; ++i)
		{
			const float t = static_cast<float>(i) / static_cast<float>(segments);
			const float degrees = startDegrees + (endDegrees - startDegrees) * t;
			points.push_back(DialPoint(center, radius, degrees));
		}
	}
	}

	void DrawCircularArrow(ImDrawList* draw, const ImVec2& center, float radius, float thickness, float headDegrees, bool clockwise, ImU32 color)
	{
		if (!draw || radius <= 1.0f || thickness <= 1.0f) return;

		const float clampedThickness = std::min(thickness, radius * 0.60f);
		const float innerRadius = std::max(1.0f, radius - clampedThickness * 0.5f);
		const float outerRadius = radius + clampedThickness * 0.5f;
		const float sweepDegrees = 268.0f;
		const float tailDegrees = clockwise ? (headDegrees - sweepDegrees) : (headDegrees + sweepDegrees);
		const int segments = 56;

		std::vector<ImVec2> polygon;
		polygon.reserve(static_cast<size_t>((segments + 1) * 2 + 3));
		AppendArcPoints(polygon, center, outerRadius, tailDegrees, headDegrees, segments);
		AppendArcPoints(polygon, center, innerRadius, headDegrees, tailDegrees, segments);
		draw->AddConvexPolyFilled(polygon.data(), static_cast<int>(polygon.size()), color);

		const ImVec2 headDir = DirectionFromDegrees(headDegrees);
		const ImVec2 headPos = AddVec2(center, MulVec2(headDir, radius));
		const ImVec2 tangent = NormalizeVec2(TangentFromDegrees(headDegrees, clockwise));
		const ImVec2 normal = NormalizeVec2(headDir);
		const float headLength = clampedThickness * 1.55f;
		const float headWidth = clampedThickness * 1.15f;
		const ImVec2 tip = AddVec2(headPos, MulVec2(tangent, headLength * 0.92f));
		const ImVec2 baseCenter = AddVec2(headPos, MulVec2(tangent, -clampedThickness * 0.14f));
		const ImVec2 left = AddVec2(baseCenter, MulVec2(normal, headWidth * 0.52f));
		const ImVec2 right = AddVec2(baseCenter, MulVec2(normal, -headWidth * 0.52f));
		const ImVec2 headTriangle[3] = { tip, left, right };
		draw->AddConvexPolyFilled(headTriangle, 3, color);
	}
	void BuildRotatedQuad(const ImVec2& center, float halfWidth, float halfHeight, float degrees, ImVec2 outCorners[4])
	{
		constexpr float kDegToRad = 0.01745329251994329577f;
		const float rad = degrees * kDegToRad;
		const float c = std::cos(rad);
		const float s = std::sin(rad);
		const ImVec2 local[4] =
		{
			ImVec2(-halfWidth, -halfHeight),
			ImVec2( halfWidth, -halfHeight),
			ImVec2( halfWidth,  halfHeight),
			ImVec2(-halfWidth,  halfHeight),
		};

		for (int i = 0; i < 4; ++i)
		{
			const float x = local[i].x;
			const float y = local[i].y;
			outCorners[i] = ImVec2(
				center.x + x * c - y * s,
				center.y + x * s + y * c);
		}
	}
}
