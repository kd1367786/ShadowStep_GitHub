#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include <DirectXMath.h>
#include <imgui.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Scr/Common/Render/cmp_SpriteRenderer.h"

class Texture;
class SpriteShader;

namespace ECS
{
	class sys_RenderSprite2D : public ISystem
	{
		struct DrawItem
		{
			int layer = 0;
			Entity e{};
			cmp_SpriteRenderer* sr = nullptr;
		};

		struct SpriteEditViewport
		{
			float x = 0.0f;
			float y = 0.0f;
			float width = 0.0f;
			float height = 0.0f;
			bool valid = false;
			bool hovered = false;
			bool clip = true;
			ImDrawList* drawList = nullptr;
		};

		struct SpritePickItem
		{
			int layer = 0;
			int order = 0;
			Entity e{};
			cmp_SpriteRenderer* sr = nullptr;
			DirectX::XMFLOAT4 rect{};
			DirectX::XMFLOAT4X4 world{};
			std::array<DirectX::XMFLOAT2, 4> worldCorners{};
			std::array<ImVec2, 4> screenCorners{};
			bool hasScreenCorners = false;
		};

		inline static bool s_pickEnabled = true;
		// 右クリックは3Dエディタカメラで使うため、2D選択は明示的な設定時だけ有効にする。
		inline static bool s_rightClickPickEnabled = false;
		inline static bool s_drawSpriteRects = true;
		inline static bool s_drawOnlySelectedRect = false;
		inline static bool s_drawSpriteLabels = true;
		inline static bool s_clearSelectionOnEmptyClick = false;
		inline static bool s_clipToViewport = true;
		inline static int  s_selectIndex = -1;
		inline static int  s_selectGeneration = 0;

		static Math::Matrix BuildFreshTransformWorldMatrix(World& world, Entity e, const TransformComponent& tr, int depth = 0);

		static DirectX::XMMATRIX ApplySpriteTransformScaleMode(const DirectX::XMMATRIX& matrix, int transformScaleMode);

		static DirectX::XMMATRIX ResolveSpriteWorldMatrix(World& world, Entity e, cmp_SpriteRenderer& sr);

		struct NineSliceWorldScale
		{
			DirectX::XMMATRIX worldNoXYScale = DirectX::XMMatrixIdentity();
			float scaleX = 1.0f;
			float scaleY = 1.0f;
		};

		static NineSliceWorldScale SplitNineSliceWorldScale(const DirectX::XMMATRIX& world);

		static bool IsValidViewport(const SpriteEditViewport& viewport);

		static SpriteEditViewport ResolveSpriteEditViewport();

		static bool GamePointToViewportScreen(const SpriteEditViewport& viewport, const DirectX::XMFLOAT2& gamePoint, ImVec2& out);

		static bool ViewportScreenToGamePoint(const SpriteEditViewport& viewport, const ImVec2& screenPoint, DirectX::XMFLOAT2& out);

		static bool PointInTriangle(const ImVec2& p, const ImVec2& a, const ImVec2& b, const ImVec2& c);

		static bool PointInQuad(const ImVec2& p, const std::array<ImVec2, 4>& q);

		static bool PointInWorldTriangle(const DirectX::XMFLOAT2& p, const DirectX::XMFLOAT2& a,
			const DirectX::XMFLOAT2& b, const DirectX::XMFLOAT2& c);

		static bool PointInWorldQuad(const DirectX::XMFLOAT2& p, const std::array<DirectX::XMFLOAT2, 4>& q);

		static bool BuildSpritePickItem(World& world, Entity e, cmp_SpriteRenderer& sr,
			const SpriteEditViewport* viewport, int order, SpritePickItem& out);

		static std::vector<SpritePickItem> BuildPickItems(World& world, const SpriteEditViewport* viewport);

		static bool IsSelected(Entity e);

		static bool IsSpritePickPixelVisible(World& world, const SpritePickItem& item, const DirectX::XMFLOAT2& gamePoint);

		static const SpritePickItem* FindTopmostAtScreenPoint(World& world, const std::vector<SpritePickItem>& items,
			const SpriteEditViewport& viewport, const ImVec2& screenPoint);

		static const SpritePickItem* FindTopmostAtGamePoint(World& world, const std::vector<SpritePickItem>& items,
			const DirectX::XMFLOAT2& gamePoint);

		static void DrawSpriteRectOverlay(const SpriteEditViewport& viewport, const std::vector<SpritePickItem>& items, Entity hovered);

		static void DrawSpritePickerDebugWindow(World& world, size_t spriteCount, Entity hovered);

		static void UpdateClickSelection(World& world, const SpriteEditViewport& viewport,
			const std::vector<SpritePickItem>& items, const SpritePickItem* hoveredItem);

		static void ExportSpriteRectEditor(World& world);


		static void ClampNineSliceSourceBorders(const Texture& tex, const cmp_SpriteRenderer& sr,
			float& left, float& right, float& top, float& bottom);

		static void ClampNineSliceDestinationBorders(const DirectX::XMFLOAT4& outer, const cmp_SpriteRenderer& sr,
			float sourceLeft, float sourceRight, float sourceTop, float sourceBottom,
			float& dstLeft, float& dstRight, float& dstTop, float& dstBottom);

		static void DrawNineSlice(SpriteShader& sprite, const Texture& tex, const cmp_SpriteRenderer& sr,
			const DirectX::XMFLOAT4& outerRect, const DirectX::XMMATRIX& world);

	public:
		SystemPhaseMask GetPhaseMask() const override;

		void DrawSprite2D(World& world) override;

		void ExportToEditor(World& world) override;

		// プログラムから明示的にSprite2D Entityを選択するためのAPI。
		// 数値入力とクリック選択も最終的にはこの関数へ集約する。
		static bool SelectSpriteEntity(World& world, Entity e);

		static bool SelectSpriteEntity(World& world, uint32_t index, uint32_t generation);

		// 画面中心原点・ピクセル単位の2Dゲーム座標でSprite Rectを選択する。
		// NodeGraphやゲーム側コードから「この座標にある2D画像」を選ぶ時に使える。
		static Entity PickSpriteAtGamePoint(World& world, float x, float y);

		static bool SelectSpriteAtGamePoint(World& world, float x, float y);

		// 現在のGameウィンドウ/メインビューポート上のスクリーン座標でSprite Rectを選択する。
		static Entity PickSpriteAtScreenPoint(World& world, float screenX, float screenY);

		static bool SelectSpriteAtScreenPoint(World& world, float screenX, float screenY);
	};
}
// 後方互換用の型エイリアス。新しいコードでは sys_RenderSprite2D を使う。
namespace ECS { using Render_Sprite2D = sys_RenderSprite2D; }
