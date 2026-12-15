#pragma once

#include <cstdint>
#include <vector>

#include <DirectXMath.h>
#include <imgui.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Scr/Common/Physics/cmp_Collider2D.h"

class Camera;

namespace ECS
{
	// cmp_Collider2D同士の重なりを毎フレーム計算する軽量2D判定システム。
	// 3D物理とは独立しており、Point / Rect / Circle のTrigger判定に使う。
	class sys_Collider2D final : public ISystem
	{
	public:
		SystemPhaseMask GetPhaseMask() const override;

		void PostUpdate(World& world, float /*dt*/) override;

		void ExportToEditor(World& world) override;

		bool HasAnyOverlappingEntity(World& world, Entity e, uint32_t typeMask = static_cast<uint32_t>(Physics::CollisionType::All)) const;

		int CountOverlappingEntitiesFast(World& world, Entity e, uint32_t typeMask = static_cast<uint32_t>(Physics::CollisionType::All)) const;

		std::vector<Entity> GetOverlappingEntities(World& world, Entity e, uint32_t typeMask = static_cast<uint32_t>(Physics::CollisionType::All)) const;

	private:
		struct Item
		{
			Entity entity{};
			cmp_Collider2D* component = nullptr;
			Collider2DPlane plane = Collider2DPlane::XY;
			Collider2DShapeType type = Collider2DShapeType::Rect;
			DirectX::XMFLOAT3 center3D{ 0.0f, 0.0f, 0.0f };
			DirectX::XMFLOAT2 center{ 0.0f, 0.0f };
			DirectX::XMFLOAT2 halfSize{ 0.5f, 0.5f };
			float radius = 0.5f;
			Physics::CollisionGroup group = Physics::CollisionGroup::Trigger;
			Physics::CollisionGroup mask = Physics::CollisionGroup::All;
			uint32_t typeMask = static_cast<uint32_t>(Physics::CollisionType::Default);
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

		inline static bool s_debugOverlayEnabled = true;
		inline static bool s_debugDrawLabels = false;
		inline static bool s_debugOnlySelected = false;
		inline static bool s_debugUseGameViewport = true;
		inline static bool s_debugClipToViewport = true;
		inline static bool s_debugDrawDisabled = false;
		inline static float s_debugLineThickness = 2.0f;
		inline static float s_debugPointSizePx = 5.0f;
		inline static int s_debugCircleSegments = 48;

		static Math::Matrix BuildFreshTransformWorldMatrix(World& world, Entity e, const TransformComponent& tr, int depth = 0);

		// Sprite2D / DrawTexture と同じ座標系に合わせるため、
		// cmp_SpriteRenderer が付いているEntityでは SpriteRenderer側の world と rect(x,y) も合成する。
		// SpriteShader は rect(x,y) → sr.world → TransformComponent.world の順で描画するため、
		// Collider2D も同じ行列を使わないと、見た目と判定位置・移動量がずれる。
		static Math::Matrix ResolveColliderWorldMatrix(World& world, Entity e, const TransformComponent& tr);

		static void CollectItems(World& world, std::vector<Item>& items, bool clearRuntime, bool includeDisabled);

		static float Clamp(float v, float lo, float hi);

		static float LengthSq(const DirectX::XMFLOAT2& v);

		static DirectX::XMFLOAT2 Sub(const DirectX::XMFLOAT2& a, const DirectX::XMFLOAT2& b);

		static DirectX::XMFLOAT2 ClampPointToAabb(const DirectX::XMFLOAT2& p, const Aabb2& a);

		static Aabb2 MakeAabb(const Item& item);

		static bool TestAabbAabb(const Aabb2& a, const Aabb2& b);

		static bool TestPointAabb(const DirectX::XMFLOAT2& p, const Aabb2& a);

		static bool TestCircleCircle(const DirectX::XMFLOAT2& ca, float ra, const DirectX::XMFLOAT2& cb, float rb);

		static bool TestCircleAabb(const DirectX::XMFLOAT2& c, float r, const Aabb2& a);

		static bool TestPointCircle(const DirectX::XMFLOAT2& p, const DirectX::XMFLOAT2& c, float r);

		static bool TestOverlap(const Item& a, const Item& b);

		static bool PassGroupMask(const Item& a, const Item& b);
		static bool TryAppendOverlapPair(Item& a, Item& b);

		static Aabb2 MakeBroadphaseAabb(const Item& item);

		static float ChooseBroadphaseCellSize(const std::vector<Item>& items);

		static int BroadphaseCellCoord(float v, float cellSize);

		static uint64_t BroadphaseCellKey(Collider2DPlane plane, int x, int y);

		static bool IsLargeBroadphaseItem(const Aabb2& aabb, float cellSize, int* outMinX = nullptr, int* outMaxX = nullptr, int* outMinY = nullptr, int* outMaxY = nullptr);

		static void AddUniqueCandidate(std::vector<size_t>& candidates, std::vector<uint32_t>& candidateMarks, uint32_t mark, size_t index);

		static void ResolveOverlapsWithSpatialHash(std::vector<Item>& items);


		static DirectX::XMFLOAT3 OffsetTo3D(Collider2DPlane plane, const DirectX::XMFLOAT2& offset);

		static DirectX::XMFLOAT3 TransformLocalOffset(const Math::Matrix& world, Collider2DPlane plane, const DirectX::XMFLOAT2& offset);

		static DirectX::XMFLOAT2 ProjectPoint(Collider2DPlane plane, const DirectX::XMFLOAT3& p);

		static DirectX::XMFLOAT3 PlanePointToWorld(Collider2DPlane plane, const Item& item, float x, float y);

		static float AxisLength(float x, float y, float z);

		static DirectX::XMFLOAT2 ExtractPlaneScale(const Math::Matrix& m, Collider2DPlane plane);

		static bool WorldToScreen(const DirectX::XMFLOAT3& worldPos, const Camera& camera, const DebugViewport& viewport, ImVec2& out);

		// XY は SpriteShader と同じ「画面中心原点・ピクセル単位」の2D空間として扱う。
		// そのため、ActiveCamera のView/Projへ投影しない。
		// XZ は従来通り3D空間上の2D判定として扱う。
		static bool IsSprite2DSpace(const Item& item);

		static DirectX::XMFLOAT2 Sprite2DViewportScale(const DebugViewport& viewport);

		static bool ColliderPointToScreen2D(const DebugViewport& viewport, const DirectX::XMFLOAT2& p, ImVec2& out);

		static bool ItemPointToScreen(const Item& item, const Camera* camera, const DebugViewport& viewport,
			const DirectX::XMFLOAT2& planePoint, ImVec2& out);

		static bool ItemCenterToScreen(const Item& item, const Camera* camera, const DebugViewport& viewport, ImVec2& out);

		static bool IsValidViewportRect(const DebugViewport& viewport);

		static bool IsValidViewportDrawTarget(const DebugViewport& viewport);

		static DebugViewport ResolveMainDebugViewport();

		static DebugViewport ResolveDebugViewport();

		static bool IsSelected(Entity e);

		static ImU32 DebugColor(const Item& item, bool selected);

		static void DrawDebugRect(ImDrawList* drawList, const Camera* camera, const DebugViewport& viewport,
			const Item& item, ImU32 color, float thickness);

		static void DrawDebugCircle(ImDrawList* drawList, const Camera* camera, const DebugViewport& viewport,
			const Item& item, ImU32 color, float thickness);

		static void DrawDebugPoint(ImDrawList* drawList, const Camera* camera, const DebugViewport& viewport,
			const Item& item, ImU32 color, float thickness);

		static void DrawDebugLabel(ImDrawList* drawList, const Camera* camera, const DebugViewport& viewport, const Item& item, ImU32 color);

		static void DrawOneDebugShape(ImDrawList* drawList, const Camera* camera, const DebugViewport& viewport, const Item& item);


		static bool PointInTriangle(const ImVec2& p, const ImVec2& a, const ImVec2& b, const ImVec2& c);

		static bool PointInQuad(const ImVec2& p, const ImVec2& a, const ImVec2& b, const ImVec2& c, const ImVec2& d);

		static bool HitTestScreenRect(const Item& item, const Camera* camera, const DebugViewport& viewport, const ImVec2& mouse);

		static bool HitTestScreenCircle(const Item& item, const Camera* camera, const DebugViewport& viewport, const ImVec2& mouse);

		static bool HitTestScreenPoint(const Item& item, const Camera* camera, const DebugViewport& viewport, const ImVec2& mouse);

		static bool HitTestScreen(const Item& item, const Camera* camera, const DebugViewport& viewport, const ImVec2& mouse);

		static bool IsMouseInsideViewport(const DebugViewport& viewport, const ImVec2& mouse);

		static void DrawDebugControlWindow(size_t totalItems, size_t drawItems);

		static void DrawDebugOverlay(World& world);

	};
}

