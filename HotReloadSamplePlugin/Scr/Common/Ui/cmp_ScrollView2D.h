#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

#include <DirectXMath.h>
#include <imgui.h>

#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/ECSWorld.h"

namespace ECS
{
	// 設定画面などで使う2Dスクロール領域。
	// このComponentを付けたEntityが「表示枠」、contentEntity が「中身の親」になる。
	// contentEntity の子Entityにボタン/文字/画像/Collision2Dを置くと、スクロール移動と一緒に当たり判定も動く。
	struct cmp_ScrollView2D : public IComponent
	{
		bool enabled = true;

		// Runtime only. UI Groupからの実効表示/入力状態。保存しない。
		bool runtimeGroupVisible = true;
		bool runtimeGroupInteractable = true;

		bool IsRuntimeVisible() const
		{
			return enabled && runtimeGroupVisible;
		}

		bool IsRuntimeInteractable() const
		{
			return enabled && runtimeGroupVisible && runtimeGroupInteractable;
		}

		// 表示枠サイズ。Transform位置を中心に、この範囲だけを描画/入力対象にする。
		DirectX::XMFLOAT2 viewSize{ 900.0f, 540.0f };

		// 実際に動かす中身用Entity。
		// contentEntityのTransformは scrollX/scrollY から毎フレーム設定される。
		bool hasContentEntity = false;
		Entity contentEntity{};
		DirectX::XMFLOAT2 contentOriginOffset{ 0.0f, 0.0f };
		DirectX::XMFLOAT2 contentSize{ 900.0f, 1080.0f };

		bool vertical = true;
		bool horizontal = false;
		float scrollX = 0.0f;
		float scrollY = 0.0f;
		float wheelSpeed = 64.0f;
		float touchpadSpeed = 1.0f;
		bool invertWheel = false;
		bool clampScroll = true;
		bool requireMouseInsideGameView = true;

		bool moveContentTransform = true;
		bool clipChildrenDraw = true;
		bool blockChildrenInputOutsideView = true;

		bool drawDebugFrame = true;
		DirectX::XMFLOAT4 debugFrameColor{ 0.2f, 0.85f, 1.0f, 0.85f };

		// Runtime only. 保存しない。
		bool runtimeHover = false;
		bool runtimeScrolled = false;
		float runtimeMaxScrollX = 0.0f;
		float runtimeMaxScrollY = 0.0f;
		float runtimeAppliedScrollX = 0.0f;
		float runtimeAppliedScrollY = 0.0f;
		std::string runtimeStatus = "ScrollView待機中";

		float MaxScrollX() const
		{
			return std::max(0.0f, contentSize.x - viewSize.x);
		}

		float MaxScrollY() const
		{
			return std::max(0.0f, contentSize.y - viewSize.y);
		}

		void Sanitize()
		{
			auto finiteOr = [](float v, float fallback) -> float
			{
				return std::isfinite(v) ? v : fallback;
			};

			viewSize.x = std::max(1.0f, finiteOr(viewSize.x, 1.0f));
			viewSize.y = std::max(1.0f, finiteOr(viewSize.y, 1.0f));
			contentSize.x = std::max(viewSize.x, finiteOr(contentSize.x, viewSize.x));
			contentSize.y = std::max(viewSize.y, finiteOr(contentSize.y, viewSize.y));
			contentOriginOffset.x = finiteOr(contentOriginOffset.x, 0.0f);
			contentOriginOffset.y = finiteOr(contentOriginOffset.y, 0.0f);
			wheelSpeed = std::max(0.0f, finiteOr(wheelSpeed, 64.0f));
			touchpadSpeed = std::max(0.0f, finiteOr(touchpadSpeed, 1.0f));

			runtimeMaxScrollX = MaxScrollX();
			runtimeMaxScrollY = MaxScrollY();
			if (clampScroll)
			{
				scrollX = std::clamp(finiteOr(scrollX, 0.0f), 0.0f, runtimeMaxScrollX);
				scrollY = std::clamp(finiteOr(scrollY, 0.0f), 0.0f, runtimeMaxScrollY);
			}
			else
			{
				scrollX = finiteOr(scrollX, 0.0f);
				scrollY = finiteOr(scrollY, 0.0f);
			}
		}

		void SaveData(Json& json) const override;

		void LoadData(const Json& json) override;

		void ClearRuntime()
		{
			runtimeGroupVisible = true;
			runtimeGroupInteractable = true;
			runtimeHover = false;
			runtimeScrolled = false;
			runtimeMaxScrollX = MaxScrollX();
			runtimeMaxScrollY = MaxScrollY();
			runtimeAppliedScrollX = 0.0f;
			runtimeAppliedScrollY = 0.0f;
			runtimeStatus = enabled ? "ScrollView待機中" : "ScrollView無効";
		}

		void ExposeToEditor() override;

	private:
		static void LoadVec2(const Json& json, const char* key, DirectX::XMFLOAT2& out)
		{
			if (json.contains(key) && json[key].is_array() && json[key].size() >= 2)
			{
				out.x = json[key][0].get<float>();
				out.y = json[key][1].get<float>();
			}
		}

		static void LoadVec4(const Json& json, const char* key, DirectX::XMFLOAT4& out)
		{
			if (json.contains(key) && json[key].is_array() && json[key].size() >= 4)
			{
				out.x = json[key][0].get<float>();
				out.y = json[key][1].get<float>();
				out.z = json[key][2].get<float>();
				out.w = json[key][3].get<float>();
			}
		}
	};
}

