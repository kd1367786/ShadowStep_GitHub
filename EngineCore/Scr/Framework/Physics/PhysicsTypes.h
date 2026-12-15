#pragma once

#include <cstdint>
#include <cstddef>
#include <DirectXMath.h>
#include <algorithm>

namespace Physics
{
	// ------------------------------------------------------------
	// ------------------------------------------------------------
	enum class CollisionType : uint32_t
	{
		Default = 1u << 0,
		Ground = 1u << 1,
		Bump = 1u << 2,
		Damage = 1u << 3,
		DamageLine = 1u << 4,
		Sight = 1u << 5,
		Event = 1u << 6,

		Player = 1u << 7,
		Enemy = 1u << 8,
		NPC = 1u << 9,
		Item = 1u << 10,
		Sensor = 1u << 11,
		Camera = 1u << 12,

		All = 0xFFFFFFFFu
	};

	inline uint32_t ToTypeMask(CollisionType t) { return static_cast<uint32_t>(t); }

	inline CollisionType operator|(CollisionType a, CollisionType b)
	{
		return static_cast<CollisionType>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
	}

	inline CollisionType operator&(CollisionType a, CollisionType b)
	{
		return static_cast<CollisionType>(static_cast<uint32_t>(a) & static_cast<uint32_t>(b));
	}

	inline bool HasAnyType(uint32_t value, uint32_t mask)
	{
		return (value & mask) != 0u;
	}

	enum class ShapeType : uint8_t
	{
		Sphere,
		Box,
		Capsule,

		CylinderY, // YV_[
		ConeY,     // YR[
		Plane,     // 形状種別。


		TriMesh,
		ConvexHull,

	};

	struct ShapeDesc
	{
		ShapeType type = ShapeType::Box;

		DirectX::XMFLOAT3 halfExtents{ 0.5f, 0.5f, 0.5f };

		float radius = 0.5f;
		float height = 1.0f;

		DirectX::XMFLOAT3 planeNormal{ 0.0f, 1.0f, 0.0f };
		float planeConstant = 0.0f;
		struct MeshView
		{
			const DirectX::XMFLOAT3* positions = nullptr;
			size_t positionCount = 0;

			const uint32_t* indices = nullptr;
			size_t indexCount = 0;

			bool useGImpact = false;
		} mesh;
		// Capsule 形状。

		static ShapeDesc MakeSphere(float r)
		{
			ShapeDesc d; d.type = ShapeType::Sphere; d.radius = r; return d;
		}

		static ShapeDesc MakeBox(const DirectX::XMFLOAT3& half)
		{
			ShapeDesc d; d.type = ShapeType::Box; d.halfExtents = half; return d;
		}


		static ShapeDesc MakeBox(float hx, float hy, float hz)
		{
			return MakeBox(DirectX::XMFLOAT3{ hx, hy, hz });
		}
		static ShapeDesc MakeCapsule(float r, float h)
		{
			ShapeDesc d; d.type = ShapeType::Capsule; d.radius = r; d.height = h; return d;
		}

		static ShapeDesc MakeCylinderY(float r, float h)
		{
			ShapeDesc d; d.type = ShapeType::CylinderY; d.radius = r; d.height = h; return d;
		}

		static ShapeDesc MakeCylinder(const DirectX::XMFLOAT3& halfExtents)
		{
			ShapeDesc d;
			d.type = ShapeType::CylinderY;
			d.radius = (std::max)(halfExtents.x, halfExtents.z);
			d.height = halfExtents.y * 2.0f;
			return d;
		}


		static ShapeDesc MakeCylinder(float hx, float hy, float hz)
		{
			return MakeCylinder(DirectX::XMFLOAT3{ hx, hy, hz });
		}
		static ShapeDesc MakeConeY(float r, float h)
		{
			ShapeDesc d; d.type = ShapeType::ConeY; d.radius = r; d.height = h; return d;
		}

		static ShapeDesc MakePlane(const DirectX::XMFLOAT3& normal, float constant)
		{
			ShapeDesc d; d.type = ShapeType::Plane; d.planeNormal = normal; d.planeConstant = constant; return d;
		}

		static ShapeDesc MakeTriMesh(const DirectX::XMFLOAT3* positions, size_t posCount,
			const uint32_t* indices, size_t idxCount, bool useGImpact = false)
		{
			ShapeDesc d; d.type = ShapeType::TriMesh;
			d.mesh.positions = positions; d.mesh.positionCount = posCount;
			d.mesh.indices = indices; d.mesh.indexCount = idxCount;
			d.mesh.useGImpact = useGImpact;
			return d;
		}

		static ShapeDesc MakeConvexHull(const DirectX::XMFLOAT3* positions, size_t posCount)
		{
			ShapeDesc d; d.type = ShapeType::ConvexHull;
			d.mesh.positions = positions; d.mesh.positionCount = posCount;
			d.mesh.indices = nullptr; d.mesh.indexCount = 0;
			return d;
		}
	};

	enum class CollisionGroup : uint16_t
	{
		Default = 1 << 0,
		Static = 1 << 1,
		Trigger = 1 << 2,
		Ray = 1 << 3,
		All = 0xFFFF
	};

	inline CollisionGroup operator|(CollisionGroup a, CollisionGroup b)
	{
		return static_cast<CollisionGroup>(static_cast<uint16_t>(a) | static_cast<uint16_t>(b));
	}

	inline uint16_t ToMask(CollisionGroup g) { return static_cast<uint16_t>(g); }

	struct RaycastHit
	{
		bool hit = false;
		DirectX::XMFLOAT3 point{ 0,0,0 };
		DirectX::XMFLOAT3 normal{ 0,1,0 };
		float fraction = 1.0f; // 0..1
		void* user = nullptr;
		uint32_t type = 0;
	};

	struct OverlapHit
	{
		void* user = nullptr;
		uint32_t type = 0;
	};
}
