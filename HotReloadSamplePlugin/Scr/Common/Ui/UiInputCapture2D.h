#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

#include <DirectXMath.h>
#include <imgui.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Scr/Common/Ui/cmp_SettingList2D.h"

namespace ECS::UiInputCapture2D
{
	inline DirectX::XMFLOAT2 TransformPoint2D(const DirectX::XMMATRIX& m, float x, float y)
	{
		const DirectX::XMVECTOR p = DirectX::XMVectorSet(x, y, 0.0f, 1.0f);
		const DirectX::XMVECTOR wp = DirectX::XMVector3TransformCoord(p, m);
		DirectX::XMFLOAT3 out{};
		DirectX::XMStoreFloat3(&out, wp);
		return { out.x, out.y };
	}

	inline float Cross2(const DirectX::XMFLOAT2& a, const DirectX::XMFLOAT2& b, const DirectX::XMFLOAT2& c)
	{
		return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
	}

	inline bool PointInTriangle(const DirectX::XMFLOAT2& p, const DirectX::XMFLOAT2& a,
		const DirectX::XMFLOAT2& b, const DirectX::XMFLOAT2& c)
	{
		const float c1 = Cross2(a, b, p);
		const float c2 = Cross2(b, c, p);
		const float c3 = Cross2(c, a, p);
		const bool hasNeg = c1 < 0.0f || c2 < 0.0f || c3 < 0.0f;
		const bool hasPos = c1 > 0.0f || c2 > 0.0f || c3 > 0.0f;
		return !(hasNeg && hasPos);
	}

	inline bool PointInQuad(const DirectX::XMFLOAT2& p, const std::array<DirectX::XMFLOAT2, 4>& q)
	{
		return PointInTriangle(p, q[0], q[1], q[2]) || PointInTriangle(p, q[0], q[2], q[3]);
	}

	inline Math::Matrix BuildFreshTransformWorldMatrix(World& world, Entity e, const TransformComponent& tr, int depth = 0)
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

	inline bool IsPointInsideSettingListCaptureArea(World& world, Entity e, const cmp_SettingList2D& srcList, const DirectX::XMFLOAT2& gamePoint, bool forceDropdownOpen)
	{
		const TransformComponent* tr = world.Get<TransformComponent>(e);
		if (!tr) return false;

		cmp_SettingList2D list = srcList;
		if (forceDropdownOpen)
		{
			list.runtimeDropdownOpen = true;
			if (list.runtimeDropdownVisibleItems <= 0)
			{
				list.runtimeDropdownVisibleItems = std::clamp(list.dropdownMaxVisibleItems, 1, std::max(1, static_cast<int>(list.items.size())));
			}
		}

		float left = 0.0f;
		float right = 0.0f;
		float top = 0.0f;
		float bottom = 0.0f;
		list.GetLocalInteractiveBounds(left, right, top, bottom);

		const DirectX::XMMATRIX w = static_cast<DirectX::XMMATRIX>(BuildFreshTransformWorldMatrix(world, e, *tr));
		std::array<DirectX::XMFLOAT2, 4> q{
			TransformPoint2D(w, left,  top),
			TransformPoint2D(w, right, top),
			TransformPoint2D(w, right, bottom),
			TransformPoint2D(w, left,  bottom),
		};
		return PointInQuad(gamePoint, q);
	}

	inline bool IsPointerBlockedBySettingList(World& world, Entity requester, int requesterLayer, const DirectX::XMFLOAT2& gamePoint)
	{
		if (!std::isfinite(gamePoint.x) || !std::isfinite(gamePoint.y)) return false;

		const bool hasImGui = ImGui::GetCurrentContext() != nullptr;
		const bool pointerActive = hasImGui &&
			(ImGui::IsMouseDown(ImGuiMouseButton_Left) ||
			 ImGui::IsMouseClicked(ImGuiMouseButton_Left) ||
			 ImGui::IsMouseReleased(ImGuiMouseButton_Left));

		bool blocked = false;
		int bestLayer = std::numeric_limits<int>::min();

		world.View<cmp_SettingList2D>([&](Entity e, cmp_SettingList2D& list)
			{
				if (blocked && list.layer < bestLayer) return;
				if (e == requester) return;
				if (!list.IsRuntimeInteractable()) return;
				if (!list.IsDropdownMode()) return;
				if (list.items.empty()) return;

				// 開いているDropdownは、候補欄が別UIと重なった時に必ず上位入力として扱う。
				// また、候補選択や外側クリックで閉じた直後も1〜2フレーム入力を保持し、
				// 同じクリックが背面のSlider/CheckBox/Collisionへ流れないようにする。
				const bool forceOpenArea = list.runtimeDropdownOpen ||
					list.runtimePointerBlockFrames > 0 ||
					list.runtimeClickedIndex >= 0 ||
					list.runtimeHoverIndex >= 0;
				const bool inside = IsPointInsideSettingListCaptureArea(world, e, list, gamePoint, forceOpenArea);

				bool captures = inside;
				if (!captures && pointerActive && (list.runtimeDropdownOpen || list.runtimePointerBlockFrames > 0))
				{
					// Dropdownが開いている時の外側クリックは「閉じる操作」として消費する。
					captures = true;
				}

				if (!captures) return;

				// レイヤーが低い古いUIでも、Dropdownを開いている間は最前面入力として扱う。
				// 閉じているヘッダーだけは同層以上のときに背面を止める。
				const bool dropdownModal = list.runtimeDropdownOpen || list.runtimePointerBlockFrames > 0 || list.runtimeClickedIndex >= 0;
				if (!dropdownModal && list.layer < requesterLayer) return;

				if (!blocked || list.layer >= bestLayer)
				{
					blocked = true;
					bestLayer = list.layer;
				}
			});

		return blocked;
	}
}
