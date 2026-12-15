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
#include "Scr/Common/Camera/cmp_Camera.h"
#include "Scr/Common/Camera/FpsCamera/cmp_FpsCamera.h"
#include "Scr/Common/Camera/CameraExtension.h"
#include "Scr/Common/Camera/TpsCamera/cmp_TpsCamera.h"
#include "Scr/Common/Node/cmp_NodeGraph.h"
#include "Scr/Common/Physics/cmp_CollisionNode2D.h"
#include "Scr/Common/Ui/cmp_SettingSlider2D.h"

namespace ECS
{
	class sys_SettingSlider2D final : public ISystem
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

		struct TrackRange
		{
			float left = -0.5f;
			float right = 0.5f;
			bool fromCollisionCue = false;

			float Width() const
			{
				return std::max(1.0f, right - left);
			}
		};

		struct DrawItem
		{
			int layer = 0;
			int order = 0;
			Entity e{};
			cmp_SettingSlider2D* slider = nullptr;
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
		static Viewport2D ResolveViewport();
		static bool ResolveMouseGamePosition(DirectX::XMFLOAT2& outGame, Viewport2D* outViewport = nullptr);
		static bool IsPointInsideSlider(World& world, Entity e, const cmp_SettingSlider2D& slider, const DirectX::XMFLOAT2& gamePoint, float* outLocalX = nullptr);
		static bool GamePointToLocalX(World& world, Entity e, const DirectX::XMFLOAT2& gamePoint, float& outLocalX);
		static TrackRange ResolveTrackRange(World& world, Entity e, const cmp_SettingSlider2D& slider);
		static float LocalXToNormalized(World& world, Entity e, const cmp_SettingSlider2D& slider, float localX);
		static void SyncCollision2D(World& world, Entity e, cmp_SettingSlider2D& slider);
		static void ApplyNodeGraphVariable(World& world, const cmp_SettingSlider2D& slider, bool force);
		static void ApplyDirectTarget(World& world, const cmp_SettingSlider2D& slider, bool force);
		static void DrawOneSlider(World& world, SpriteShader& sprite, Entity e, cmp_SettingSlider2D& slider);
	};
}

