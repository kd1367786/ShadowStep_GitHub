#pragma once

// 時間操作ダイヤル（ImGui）の配置・角度計算・矢印描画。

#include "Scr/Game/TimeControl/Detail/TimeControlCommon.h"

namespace TimeControlRuntime
{
	struct TimeDialViewport
	{
		float x = 0.0f;
		float y = 0.0f;
		float width = 0.0f;
		float height = 0.0f;
		bool valid = false;
		bool hovered = false;
		ImDrawList* drawList = nullptr;
	};


	TimeDialViewport ResolveTimeDialViewport();


	ImVec2 ResolveTimeDialCenter(const ECS::cmp_TimeController& controller, const TimeDialViewport& viewport);


	float ResolveTimeDialUiScale(const TimeDialViewport& viewport);




	float WrapSignedDegrees(float degrees);


	float MouseAngleFromDialUpClockwise(const ImVec2& center, const ImVec2& mouse);


	float DialNormalized(const ECS::cmp_TimeController& controller);


	ImVec2 DialPoint(const ImVec2& center, float radius, float degrees);


	void DrawCircularArrow(ImDrawList* draw, const ImVec2& center, float radius, float thickness, float headDegrees, bool clockwise, ImU32 color);


	void BuildRotatedQuad(const ImVec2& center, float halfWidth, float halfHeight, float degrees, ImVec2 outCorners[4]);

}
