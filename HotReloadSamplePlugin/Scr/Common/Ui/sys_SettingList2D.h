#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include <DirectXMath.h>
#include <imgui.h>
#include <imgui_internal.h>

#include "Framework/Runtime/RuntimeFontManager.h"
#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Graphics/Device/Dx12Device.h"
#include "Framework/Graphics/Resources/Texture.h"
#include "Framework/Shader/ShaderManager.h"
#include "Scr/Common/Node/cmp_NodeGraph.h"
#include "Scr/Common/Physics/cmp_CollisionNode2D.h"
#include "Scr/Common/Ui/cmp_SettingList2D.h"

namespace ECS
{
	class sys_SettingList2D final : public ISystem
	{
		struct Viewport2D
		{
			float x = 0.0f;
			float y = 0.0f;
			float width = 0.0f;
			float height = 0.0f;
			bool valid = false;
			bool hovered = false;
			ImDrawList* drawList = nullptr;
		};

		struct DrawItem
		{
			int layer = 0;
			int order = 0;
			Entity e{};
			cmp_SettingList2D* list = nullptr;
		};

	public:
		SystemPhaseMask GetPhaseMask() const override
		{
			return PhaseBit(SystemPhase::Update) |
				PhaseBit(SystemPhase::EditorPreview) |
				PhaseBit(SystemPhase::Sprite2D);
		}

		void Update(World& world, float dt) override;
		void EditorPreview(World& world, float dt) override;
		void DrawSprite2D(World& world) override;

	private:
		static Math::Matrix BuildFreshTransformWorldMatrix(World& world, Entity e, const TransformComponent& tr, int depth = 0);
		static DirectX::XMMATRIX ResolveWidgetWorldMatrix(World& world, Entity e);
		// 1フレーム分のマウス入力。
		struct ListPointerInput
		{
			Viewport2D viewport{};
			DirectX::XMFLOAT2 mouseGame{};
			bool hasMouse = false;
			bool mouseDown = false;
			bool mouseClicked = false;
		};
		void HandleDropdownInput(World& world, Entity e, cmp_SettingList2D& list, const ListPointerInput& input, bool hover, const DirectX::XMFLOAT2& local);
		void HandleListBoxInput(World& world, Entity e, cmp_SettingList2D& list, const ListPointerInput& input, bool hover, const DirectX::XMFLOAT2& local);

		static Viewport2D ResolveViewport();
		static bool ResolveMouseGamePosition(DirectX::XMFLOAT2& outGame, Viewport2D* outViewport = nullptr);
		static bool GameToScreen(const Viewport2D& viewport, const DirectX::XMFLOAT2& gamePoint, ImVec2& outScreen);
		static bool IsPointInsideList(World& world, Entity e, const cmp_SettingList2D& list, const DirectX::XMFLOAT2& gamePoint, DirectX::XMFLOAT2* outLocal = nullptr);
		static void UpdateDropdownRuntimeLayout(World& world, Entity e, cmp_SettingList2D& list, const Viewport2D& viewport);
		static bool IsLocalPointInsideHeader(const cmp_SettingList2D& list, const DirectX::XMFLOAT2& localPoint);
		static int LocalPointToItemIndex(const cmp_SettingList2D& list, const DirectX::XMFLOAT2& localPoint);
		static void SyncCollision2D(World& world, Entity e, cmp_SettingList2D& list);
		static void ApplyNodeGraphVariable(World& world, const cmp_SettingList2D& list, bool force);
		static float ReadScrollInputDelta(const cmp_SettingList2D& list);
		static bool ApplyScrollDelta(cmp_SettingList2D& list, float scrollDelta);
		static std::string MakeVariableSafeName(std::string s);
		static bool HandleScrollInput(World& world, Entity e, cmp_SettingList2D& list, const Viewport2D& viewport);
		static uint32_t DecodeUtf8Codepoint(const std::string& bytes);
		static std::vector<std::string> SplitUtf8Text(const std::string& text);
		static float GetDefaultAtlasFontSize();
		static float GetStableAtlasFontSize(const std::string& fontPath);
		static ImFont* ResolveTextFont(cmp_SettingList2D& list, float atlasFontSize, bool* outFallbackDefault = nullptr);
		static bool EnsureFontAtlasTexture(bool allowGpuUpload);
		static void PrimeTextGlyphs(cmp_SettingList2D& list, const std::string& text);
		static void PrepareFontResources(World& world);
		static ImVec2 MeasureGlyph(ImFont* font, float atlasFontSize, float drawScale, const std::string& bytes);
		static void DrawTextSpriteAtLocal(SpriteShader& sprite, cmp_SettingList2D& list, const DirectX::XMMATRIX& world, const std::string& text, float localLeft, float localCenterY, float maxWidth, const DirectX::XMFLOAT4& color);
		static void DrawOneList(World& world, SpriteShader& sprite, Entity e, cmp_SettingList2D& list);
	};
}

