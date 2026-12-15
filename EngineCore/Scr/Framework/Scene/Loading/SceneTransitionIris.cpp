#include "Framework/Scene/Loading/SceneTransitionIris.h"
#include "Framework/Core/AppMath.h"

#include <condition_variable>
#include <cstdarg>
#include <deque>
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Debug/CpuScopeProfiler.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/Core/Logger.h"
#include "Framework/Runtime/RuntimePlainFogSettings.h"
#include "Framework/Runtime/RuntimeShadowQuery.h"
#include "Framework/Asset/AssetMeta.h"
#include "Framework/Scene/Loading/SceneAssetWarmup.h"

namespace SceneLoading
{
	bool IsIrisOutInFlowPath(const std::string& pathText)
	{
		if (pathText.empty()) return false;
		std::string normalized = Win32PathUtils::NormalizeSlashes(pathText);
		for (char& c : normalized)
		{
			const unsigned char u = static_cast<unsigned char>(c);
			if (u >= 'A' && u <= 'Z') c = static_cast<char>(u - 'A' + 'a');
		}
		const size_t slash = normalized.find_last_of('/');
		const std::string fileName = slash == std::string::npos ? normalized : normalized.substr(slash + 1);
		return fileName == "flw_irisoutin.json";
	}
	namespace
	{

	struct SceneTransitionIrisRect
	{
		ImVec2 min{};
		ImVec2 max{};
		float width = 0.0f;
		float height = 0.0f;
		ImDrawList* drawList = nullptr;
		bool valid = false;
	};

	SceneTransitionIrisRect ResolveSceneTransitionIrisRect()
	{
		SceneTransitionIrisRect out{};
		if (!ImGui::GetCurrentContext()) return out;

		// Match cmp_IrisDirection: cover only the actual GameScreen when the editor is visible.
		// F1/standalone fallback uses the main viewport.
		// 描画先の ImDrawList は、Game ウィンドウを描いた同じ ImGui フレームの間だけ使える。
		const EditorRuntimeState::GameViewport vp = EditorRuntimeState::GetGameViewport();
		if (vp.drawList && vp.width > 1.0f && vp.height > 1.0f && vp.imguiFrame == ImGui::GetFrameCount())
		{
			out.min = ImVec2(vp.x, vp.y);
			out.max = ImVec2(vp.x + vp.width, vp.y + vp.height);
			out.width = vp.width;
			out.height = vp.height;
			out.drawList = vp.drawList;
			out.valid = true;
			return out;
		}

		ImGuiViewport* viewport = ImGui::GetMainViewport();
		if (!viewport) return out;
		out.min = viewport->Pos;
		out.max = ImVec2(viewport->Pos.x + viewport->Size.x, viewport->Pos.y + viewport->Size.y);
		out.width = viewport->Size.x;
		out.height = viewport->Size.y;
		out.drawList = ImGui::GetForegroundDrawList(viewport);
		out.valid = out.drawList && out.width > 1.0f && out.height > 1.0f;
		return out;
	}
	}

	void DrawSceneTransitionIris(float openProgress)
	{
		const SceneTransitionIrisRect rect = ResolveSceneTransitionIrisRect();
		if (!rect.valid || !rect.drawList) return;

		openProgress = (std::max)(0.0f, (std::min)(1.0f, openProgress));
		// cmp_IrisDirection uses SmoothStep01. Keep the manager fallback visually identical.
		openProgress = openProgress * openProgress * (3.0f - 2.0f * openProgress);

		const float cx = rect.min.x + rect.width * 0.5f;
		const float cy = rect.min.y + rect.height * 0.5f;
		const float maxDx = (std::max)(std::abs(cx - rect.min.x), std::abs(rect.max.x - cx));
		const float maxDy = (std::max)(std::abs(cy - rect.min.y), std::abs(rect.max.y - cy));
		constexpr float kRadiusScale = 1.08f;
		const float outerRadius = std::sqrt(maxDx * maxDx + maxDy * maxDy) * kRadiusScale + 4.0f;
		const float holeRadius = outerRadius * openProgress;
		constexpr float kSoftness01 = 0.055f;
		const float softPx = kSoftness01 * (std::min)(rect.width, rect.height);
		const ImU32 black = IM_COL32(0, 0, 0, 255);

		if (holeRadius <= 0.5f)
		{
			rect.drawList->AddRectFilled(rect.min, rect.max, black);
			return;
		}
		if (holeRadius >= outerRadius - 1.0f)
		{
			return;
		}

		constexpr int kSegments = 96;
		constexpr float kPi = kAppPi;
		constexpr float kFull = kPi * 2.0f;
		const float solidInner = holeRadius + (std::max)(0.0f, softPx);

		rect.drawList->PushClipRect(rect.min, rect.max, true);
		for (int i = 0; i < kSegments; ++i)
		{
			const float a0 = kFull * static_cast<float>(i) / static_cast<float>(kSegments);
			const float a1 = kFull * static_cast<float>(i + 1) / static_cast<float>(kSegments);
			const float c0 = std::cos(a0), s0 = std::sin(a0);
			const float c1 = std::cos(a1), s1 = std::sin(a1);
			const ImVec2 outer0(cx + c0 * outerRadius, cy + s0 * outerRadius);
			const ImVec2 outer1(cx + c1 * outerRadius, cy + s1 * outerRadius);
			const ImVec2 inner1(cx + c1 * solidInner, cy + s1 * solidInner);
			const ImVec2 inner0(cx + c0 * solidInner, cy + s0 * solidInner);
			rect.drawList->AddQuadFilled(outer0, outer1, inner1, inner0, black);
		}

		if (softPx > 0.5f)
		{
			constexpr int kSoftSteps = 8;
			for (int ring = 0; ring < kSoftSteps; ++ring)
			{
				const float t0 = static_cast<float>(ring) / static_cast<float>(kSoftSteps);
				const float t1 = static_cast<float>(ring + 1) / static_cast<float>(kSoftSteps);
				const float r0 = holeRadius + softPx * t0;
				const float r1 = holeRadius + softPx * t1;
				const int alpha = static_cast<int>((std::min)(1.0f, t1 * t1) * 255.0f + 0.5f);
				const ImU32 ringColor = IM_COL32(0, 0, 0, alpha);
				for (int i = 0; i < kSegments; ++i)
				{
					const float a0 = kFull * static_cast<float>(i) / static_cast<float>(kSegments);
					const float a1 = kFull * static_cast<float>(i + 1) / static_cast<float>(kSegments);
					const float c0 = std::cos(a0), s0 = std::sin(a0);
					const float c1 = std::cos(a1), s1 = std::sin(a1);
					const ImVec2 p0(cx + c0 * r0, cy + s0 * r0);
					const ImVec2 p1(cx + c1 * r0, cy + s1 * r0);
					const ImVec2 p2(cx + c1 * r1, cy + s1 * r1);
					const ImVec2 p3(cx + c0 * r1, cy + s0 * r1);
					rect.drawList->AddQuadFilled(p0, p1, p2, p3, ringColor);
				}
			}
		}
		rect.drawList->PopClipRect();
	}
}
