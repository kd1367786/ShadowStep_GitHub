#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include <DirectXMath.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Physics/PhysicsTypes.h"

namespace ECS
{
	enum class Collider2DShapeType : int
	{
		Point = 0,
		Rect = 1,
		Circle = 2,
	};

	// 2D判定に使う平面。
	// Sprite2Dは通常XY、床上のトップダウン判定などはXZを選ぶ。
	enum class Collider2DPlane : int
	{
		XY = 0,
		XZ = 1,
	};

	struct Collider2DShapeDesc
	{
		Collider2DShapeType type = Collider2DShapeType::Rect;
		DirectX::XMFLOAT2 localOffset{ 0.0f, 0.0f };
		DirectX::XMFLOAT2 halfSize{ 0.5f, 0.5f };
		float radius = 0.5f;

		static Collider2DShapeDesc MakePoint(float x = 0.0f, float y = 0.0f)
		{
			Collider2DShapeDesc d;
			d.type = Collider2DShapeType::Point;
			d.localOffset = { x, y };
			d.halfSize = { 0.001f, 0.001f };
			d.radius = 0.001f;
			return d;
		}

		static Collider2DShapeDesc MakeRect(float hx, float hy)
		{
			Collider2DShapeDesc d;
			d.type = Collider2DShapeType::Rect;
			d.halfSize = { hx, hy };
			return d;
		}

		static Collider2DShapeDesc MakeCircle(float r)
		{
			Collider2DShapeDesc d;
			d.type = Collider2DShapeType::Circle;
			d.radius = r;
			return d;
		}
	};

	// 2D用の軽量当たり判定コンポーネント。
	// Bulletを使わず、ECS内でPoint / Rect / Circleの重なりだけを判定する。
	// 種類分けは3Dのcmp_Colliderと同じ group / mask / typeMask で行う。
	struct cmp_Collider2D : public IComponent
	{
		bool enabled = true;
		Collider2DPlane plane = Collider2DPlane::XY;
		Collider2DShapeDesc shape = Collider2DShapeDesc::MakeRect(0.5f, 0.5f);

		Physics::CollisionGroup group = Physics::CollisionGroup::Trigger;
		Physics::CollisionGroup mask = Physics::CollisionGroup::All;
		uint32_t typeMask = static_cast<uint32_t>(Physics::CollisionType::Default);

		bool debugDraw = true;
		uint32_t version = 1;

		// Runtime only. 保存しない。
		bool isTouchingNow = false;
		int overlapCount = 0;
		std::vector<Entity> runtimeOverlaps;
		std::string runtimeStatus = "Collider2D未更新";

		static const char* ShapeName(Collider2DShapeType t)
		{
			switch (t)
			{
			case Collider2DShapeType::Point:  return "ポイント";
			case Collider2DShapeType::Rect:   return "四角";
			case Collider2DShapeType::Circle: return "円";
			default: return "不明";
			}
		}

		static const char* PlaneName(Collider2DPlane p)
		{
			switch (p)
			{
			case Collider2DPlane::XY: return "XY";
			case Collider2DPlane::XZ: return "XZ";
			default: return "不明";
			}
		}

		bool HasAnyOverlap(uint32_t targetTypeMask = static_cast<uint32_t>(Physics::CollisionType::All), const World* world = nullptr) const
		{
			if (!world)
				return !runtimeOverlaps.empty();
			for (Entity other : runtimeOverlaps)
			{
				if (const auto* c = world->Get<cmp_Collider2D>(other))
				{
					if ((c->typeMask & targetTypeMask) != 0u) return true;
				}
			}
			return false;
		}

		void SaveData(Json& json) const override;

		void LoadData(const Json& json) override;

		void ExposeToEditor() override;

		void ClearRuntime()
		{
			isTouchingNow = false;
			overlapCount = 0;
			runtimeOverlaps.clear();
			runtimeStatus = enabled ? "Collider2D待機中" : "Collider2D無効";
		}

	private:
		static void LoadVec2(const Json& json, const char* key, DirectX::XMFLOAT2& out)
		{
			if (json.contains(key) && json[key].is_array() && json[key].size() >= 2)
			{
				out.x = json[key][0].get<float>();
				out.y = json[key][1].get<float>();
			}
		}

		void Sanitize()
		{
			const int st = static_cast<int>(shape.type);
			if (st < 0 || st > 2) shape.type = Collider2DShapeType::Rect;
			const int pl = static_cast<int>(plane);
			if (pl < 0 || pl > 1) plane = Collider2DPlane::XY;

			auto finiteOr = [](float v, float fallback) { return std::isfinite(v) ? v : fallback; };
			shape.localOffset.x = finiteOr(shape.localOffset.x, 0.0f);
			shape.localOffset.y = finiteOr(shape.localOffset.y, 0.0f);
			shape.halfSize.x = std::max(0.001f, finiteOr(shape.halfSize.x, 0.5f));
			shape.halfSize.y = std::max(0.001f, finiteOr(shape.halfSize.y, 0.5f));
			shape.radius = std::max(0.001f, finiteOr(shape.radius, 0.5f));
			if (typeMask == 0u) typeMask = static_cast<uint32_t>(Physics::CollisionType::Default);
		}

		void DrawFilterEditor(bool& changed);

	};
}

namespace ECS { using Collider2DComponent = cmp_Collider2D; }
