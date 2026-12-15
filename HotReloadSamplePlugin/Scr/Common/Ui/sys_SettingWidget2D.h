#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

#include <DirectXMath.h>
#include <imgui.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Graphics/Device/Dx12Device.h"
#include "Framework/Shader/ShaderManager.h"
#include "Scr/Common/Node/cmp_NodeGraph.h"
#include "Scr/Common/Physics/cmp_CollisionNode2D.h"
#include "Scr/Common/Ui/cmp_SettingWidget2D.h"

namespace ECS
{
	class sys_SettingWidget2D final : public ISystem
	{
		struct Viewport2D
		{
			float x = 0.0f;
			float y = 0.0f;
			float width = 0.0f;
			float height = 0.0f;
			bool valid = false;
			bool hovered = false;
		};

		struct DrawItem
		{
			int layer = 0;
			int order = 0;
			Entity e{};
			cmp_SettingWidget2D* widget = nullptr;
		};

	public:
		SystemPhaseMask GetPhaseMask() const override
		{
			return PhaseBit(SystemPhase::Update) | PhaseBit(SystemPhase::Sprite2D);
		}

		void Update(World& world, float dt) override;
		void DrawSprite2D(World& world) override;

	private:
		static Math::Matrix BuildFreshTransformWorldMatrix(World& world, Entity e, const TransformComponent& tr, int depth = 0);
		static DirectX::XMMATRIX ResolveWidgetWorldMatrix(World& world, Entity e);
		static bool ResolveMouseGamePosition(DirectX::XMFLOAT2& outGame, Viewport2D* outViewport = nullptr);
		static Viewport2D ResolveViewport();
		static bool IsPointInsideWidget(World& world, Entity e, const cmp_SettingWidget2D& widget, const DirectX::XMFLOAT2& gamePoint, float* outLocalX = nullptr);
		static void SyncCollision2D(World& world, Entity e, cmp_SettingWidget2D& widget);
		static void ApplyNodeGraphVariable(World& world, const cmp_SettingWidget2D& widget, bool force);
		static void DrawOneWidget(World& world, SpriteShader& sprite, Entity e, cmp_SettingWidget2D& widget);
		static void DrawTexture(SpriteShader& sprite, const Texture& tex, const DirectX::XMFLOAT4& rect, const DirectX::XMFLOAT4& color, const DirectX::XMMATRIX& world);
		static void DrawTextureRegion(SpriteShader& sprite, const Texture& tex, const DirectX::XMFLOAT4& rect, const DirectX::XMFLOAT4& uv, const DirectX::XMFLOAT4& color, const DirectX::XMMATRIX& world);
	};
}

