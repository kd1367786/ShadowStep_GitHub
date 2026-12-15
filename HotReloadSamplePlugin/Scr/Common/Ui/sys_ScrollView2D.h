#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include <DirectXMath.h>
#include <d3d12.h>
#include <imgui.h>
#include <imgui_internal.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Graphics/Device/Dx12Device.h"
#include "Scr/Common/Ui/cmp_ScrollView2D.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
	class sys_ScrollView2D final : public ISystem
	{
	public:
		struct Viewport2D
		{
			ImDrawList* drawList = nullptr;
			float x = 0.0f;
			float y = 0.0f;
			float width = 0.0f;
			float height = 0.0f;
			bool valid = false;
			bool hovered = false;
		};

		struct ClipRectPx
		{
			bool valid = false;
			D3D12_RECT rect{};
		};

		SystemPhaseMask GetPhaseMask() const override
		{
			return PhaseBit(SystemPhase::PreUpdate) |
				PhaseBit(SystemPhase::Update) |
				PhaseBit(SystemPhase::Sprite2D) |
				PhaseBit(SystemPhase::EditorPreview);
		}

		void PreUpdate(World& world, float dt) override;
		void Update(World& world, float dt) override;
		void DrawSprite2D(World& world) override;
		void EditorPreview(World& world, float dt) override;

		static Math::Matrix BuildFreshTransformWorldMatrix(World& world, Entity e, const TransformComponent& tr, int depth = 0);
		static DirectX::XMMATRIX ResolveScrollWorldMatrix(World& world, Entity e);
		static bool IsDescendantOf(World& world, Entity e, Entity ancestor, int maxDepth = 64);
		static bool IsPointInsideScrollView(World& world, Entity scrollEntity, const cmp_ScrollView2D& scroll, const DirectX::XMFLOAT2& gamePoint);
		static bool ResolveMouseGamePosition(DirectX::XMFLOAT2& outGame, Viewport2D* outViewport = nullptr);
		static Viewport2D ResolveViewport();

		// 子EntityがScrollViewの表示範囲内でだけ入力を受け取れるようにする。
		// ScrollView配下でなければtrue。
		static bool IsPointAllowedForEntity(World& world, Entity e, const DirectX::XMFLOAT2& gamePoint);
		static bool IsScreenPointAllowedForEntity(World& world, Entity e, const ImVec2& screenPoint, float viewportX, float viewportY, float viewportW, float viewportH);

		// Editor direct-picking should match the same D3D12 scissor used by Sprite2D drawing.
		// If the entity is not draw-clipped by a ScrollView this returns true.
		static bool IsDrawPointAllowedForEntity(World& world, Entity e, const DirectX::XMFLOAT2& gamePoint);

		// 描画時に子EntityへD3D12 Scissorを適用する。
		// 戻り値trueなら、描画後にPopEntityClip()を必ず呼ぶ。
		static bool PushEntityClip(World& world, Entity e);
		static void PopEntityClip();

	private:
		static bool GetClipRectForEntity(World& world, Entity e, ClipRectPx& out);
		static bool BuildClipRectPx(World& world, Entity scrollEntity, const cmp_ScrollView2D& scroll, ClipRectPx& out);
		static bool IsEntityControlledByScrollView(World& world, Entity e, Entity scrollEntity, const cmp_ScrollView2D& scroll);
		static Entity FindFirstChildContentEntity(World& world, Entity scrollEntity);
		static int CountDirectChildren(World& world, Entity scrollEntity);
		static void MoveDirectChildrenByScrollDelta(World& world, Entity scrollEntity, cmp_ScrollView2D& scroll);
		static DirectX::XMFLOAT2 TransformPoint2D(const DirectX::XMMATRIX& m, float x, float y);
		static bool PointInQuad(const DirectX::XMFLOAT2& p, const std::array<DirectX::XMFLOAT2, 4>& q);
		static bool GameToScreenPoint(const DirectX::XMFLOAT2& gamePoint, ImVec2& out, float viewportX, float viewportY, float viewportW, float viewportH);
		static bool ScreenToGamePoint(const ImVec2& screenPoint, DirectX::XMFLOAT2& outGame, float viewportX, float viewportY, float viewportW, float viewportH);
		static void SetFullScissor();
	};
}


void Register_sys_ScrollView2D(HotReload::HostContext& host, HotReload::SceneContext& scene);
