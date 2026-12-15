#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <DirectXMath.h>
#include <imgui.h>

#include "Framework/Camera/Camera.h"
#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Graphics/Device/Dx12Device.h"
#include "Scr/Common/Physics/cmp_Collider2D.h"
#include "Scr/Common/Physics/cmp_CollisionNode2D.h"
#include "Scr/Common/Render/cmp_SpriteRenderer.h"
#include "Framework/NodeGraph/NodeGraphSignalRegistry.h"

namespace ECS
{
	struct cmp_SettingList2D;

	// cmp_CollisionNode2Dを処理するNodeGraph専用2D判定システム。
	// 通常2D判定(cmp_Collider2D同士)はsys_Collider2D、ノードイベント用はこのシステムで分ける。
	class sys_CollisionNode2D final : public ISystem
	{
	public:
		SystemPhaseMask GetPhaseMask() const override
		{
			return PhaseBit(SystemPhase::Update) | PhaseBit(SystemPhase::PostUpdate) | PhaseBit(SystemPhase::ExportToEditor);
		}

		void Update(World& world, float dt) override;
		void PostUpdate(World& world, float dt) override;
		void ExportToEditor(World& world) override;

		// Sprite2D/Game座標で、指定EntityのCollision2D Cueに点が入っているかを調べる。
		// SettingSlider2D / SettingCheckBox2D など、専用UIの入力範囲をCollisionNode2D側で編集したい場合に使う。
		static bool HitTestGamePoint(World& world, Entity e, std::string_view cueName, const DirectX::XMFLOAT2& gamePoint);

	public:
		struct Item
		{
			Entity entity{};
			cmp_CollisionNode2D* node = nullptr;
			cmp_CollisionNode2D::CollisionCue2D* cue = nullptr;
			std::string cueName;
			cmp_Collider2D* collider = nullptr;
			CollisionNode2DPlane plane = CollisionNode2DPlane::XY;
			CollisionNode2DShapeType type = CollisionNode2DShapeType::Rect;
			DirectX::XMFLOAT3 center3D{ 0.0f, 0.0f, 0.0f };
			DirectX::XMFLOAT2 center{ 0.0f, 0.0f };
			DirectX::XMFLOAT2 halfSize{ 0.5f, 0.5f };
			float radius = 0.5f;
			Physics::CollisionGroup group = Physics::CollisionGroup::Trigger;
			Physics::CollisionGroup mask = Physics::CollisionGroup::All;
			uint32_t typeMask = static_cast<uint32_t>(Physics::CollisionType::Default);
			uint32_t targetTypeMask = static_cast<uint32_t>(Physics::CollisionType::All);
		};

		struct Aabb2
		{
			DirectX::XMFLOAT2 min{ 0.0f, 0.0f };
			DirectX::XMFLOAT2 max{ 0.0f, 0.0f };
		};

		struct DebugViewport
		{
			ImDrawList* drawList = nullptr;
			float x = 0.0f;
			float y = 0.0f;
			float width = 0.0f;
			float height = 0.0f;
			bool clip = false;
			bool valid = false;
			bool hovered = false;
		};

	private:
		static Math::Matrix BuildFreshTransformWorldMatrix(World& world, Entity e, const TransformComponent& tr, int depth = 0);
		static Math::Matrix ResolveColliderWorldMatrix(World& world, Entity e, const TransformComponent& tr);
		static void CollectNodeItems(World& world, std::vector<Item>& items, bool clearRuntime, bool includeInactive);
		static void CollectColliderItems(World& world, std::vector<Item>& items);

		static uint64_t EntityKey(Entity e);
		static uint64_t CueKey(Entity e, std::string_view cueName);
		static DirectX::XMFLOAT3 OffsetTo3D(CollisionNode2DPlane plane, const DirectX::XMFLOAT2& offset);
		static DirectX::XMFLOAT3 TransformLocalOffset(const Math::Matrix& world, CollisionNode2DPlane plane, const DirectX::XMFLOAT2& offset);
		static DirectX::XMFLOAT2 ProjectPoint(CollisionNode2DPlane plane, const DirectX::XMFLOAT3& p);
		static DirectX::XMFLOAT2 ExtractPlaneScale(const Math::Matrix& m, CollisionNode2DPlane plane);

		static bool PassGroupMask(const Item& node, const Item& target);
		static bool TestOverlap(const Item& a, const Item& b);
		static bool HitTestScreen(const Item& item, const Camera* camera, const DebugViewport& viewport, const ImVec2& mouse);
		static bool HitTestSettingListScreen(World& world, Entity e, const cmp_SettingList2D& list, const DebugViewport& viewport, const ImVec2& mouse, bool forceDropdownOpen = false);
		static Entity ResolveSettingListPointerCaptureEntity(World& world, const Camera* camera, const DebugViewport& viewport, const ImVec2& mouse, bool insideViewport);
		static bool IsAllowedBySettingListPointerCapture(World& world, const Item& item, Entity captureEntity);
		static bool IsMouseInsideViewport(const DebugViewport& viewport, const ImVec2& mouse);
		static DebugViewport ResolveDebugViewport();

		static void EmitNodeSignal(World& world, Entity entity, const cmp_CollisionNode2D& node, const cmp_CollisionNode2D::CollisionCue2D& cue, const char* suffix, const char* displaySuffix, const char* description);
		void EmitPointerSignals(World& world, const Item& item, bool hoverNow, bool insideViewport);
		void EmitOverlapSignals(World& world, const Item& item);
		static void DrawDebugOverlay(World& world);

		std::unordered_map<uint64_t, std::unordered_set<uint64_t>> m_previousOverlaps;
	};
}

