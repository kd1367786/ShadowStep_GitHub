#pragma once

#include "PhysicsConfig.h"
#include "PhysicsWorld.h"
#include "ModelColliderBuilder.h"

#include "Framework/Graphics/Geometry/Model.h"

#include <cstdint>
#include <memory>

namespace Physics
{
#if USE_BULLET_PHYSICS

	namespace Easy
	{
		enum class ColliderKind : uint8_t
		{
			ConvexHull,
			StaticTriangleMesh,         // static recommended (accurate, fast for static)  うごかないもの
			DynamicTriangleMeshGImpact,
		};

		struct BodyDesc
		{
			ColliderKind collider = ColliderKind::ConvexHull;

			float mass = 1.0f;
			CollisionGroup group = CollisionGroup::Default;
			CollisionGroup mask = CollisionGroup::All;

			bool kinematic = false;
			bool includeSkinned = true;

			// Dynamic/KinematicでGImpact三角形メッシュを使う場合だけtrue。
			// 既定ではConvexHullを優先する。ConvexHull生成に失敗した場合は、すり抜け防止でGImpactへ戻す。
			bool allowDynamicMeshCollider = false;

			bool useLinearFactor = false;
			DirectX::XMFLOAT3 linearFactor{ 1.0f, 1.0f, 1.0f };

			bool useAngularFactor = false;
			DirectX::XMFLOAT3 angularFactor{ 1.0f, 1.0f, 1.0f };
		};

		struct TriggerDesc
		{
			ColliderKind collider = ColliderKind::ConvexHull;

			CollisionGroup group = CollisionGroup::Default;
			CollisionGroup mask = CollisionGroup::All;

			bool includeSkinned = true;

			// Triggerは押し返しを持たないため、形状の正確さを優先して既定でGImpactを使う。
			// 将来、Triggerも軽量化したい場合の互換フィールドとして残す。
			bool allowDynamicMeshCollider = false;
		};

		inline BodyId CreateRigidBodyFromModelWork(
			Transform* owner,
			const ModelWork& model,
			const BodyDesc& d,
			void* user = nullptr)
		{
			if (!owner) return 0;

			auto ApplyAxis = [&](BodyId id)
				{
					if (id == 0) return;
					if (d.useLinearFactor)  PhysicsWorld::Instance().SetLinearFactor(id, d.linearFactor);
					if (d.useAngularFactor) PhysicsWorld::Instance().SetAngularFactor(id, d.angularFactor);
				};

			switch (d.collider)
			{
			case ColliderKind::StaticTriangleMesh:
			{
				auto built = BuildStaticTriangleMeshShapeFromModel(model, *owner, d.includeSkinned);
				const BodyId id = PhysicsWorld::Instance().CreateRigidBodyWithBulletShape(
					owner, built.shape, built.triangleMesh, 0.0f,
					d.group, d.mask, false, user);
				ApplyAxis(id);
				return id;
			}
			case ColliderKind::DynamicTriangleMeshGImpact:
			{
				if (!d.allowDynamicMeshCollider && (d.kinematic || d.mass > 0.0f))
				{
					auto* hull = BuildConvexHullShapeFromModel(model, *owner, d.includeSkinned);
					if (hull)
					{
						const BodyId id = PhysicsWorld::Instance().CreateRigidBodyWithBulletShape(
							owner, hull, nullptr, d.mass,
							d.group, d.mask, d.kinematic, user);
						ApplyAxis(id);
						return id;
					}
					// ConvexHullを作れないモデルで未生成のままにするとすり抜けるため、GImpactへ戻す。
				}

				auto built = BuildDynamicTriangleMeshShapeFromModelGImpact(model, *owner, d.includeSkinned);
				const BodyId id = PhysicsWorld::Instance().CreateRigidBodyWithBulletShape(
					owner, built.shape, built.triangleMesh, d.mass,
					d.group, d.mask, d.kinematic, user);
				ApplyAxis(id);
				return id;
			}
			case ColliderKind::ConvexHull:
			default:
			{
				auto* hull = BuildConvexHullShapeFromModel(model, *owner, d.includeSkinned);
				const BodyId id = PhysicsWorld::Instance().CreateRigidBodyWithBulletShape(
					owner, hull, nullptr, d.mass,
					d.group, d.mask, d.kinematic, user);
				ApplyAxis(id);
				return id;
			}
			}
		}

		inline BodyId CreateRigidBodyFromModelData(
			Transform* owner,
			const std::shared_ptr<ModelData>& modelData,
			const BodyDesc& d,
			void* user = nullptr)
		{
			if (!owner || !modelData) return 0;
			ModelWork tmp(modelData);
			tmp.Update(0.0f);
			return CreateRigidBodyFromModelWork(owner, tmp, d, user);
		}

		inline TriggerId CreateTriggerFromModelWork(
			Transform* owner,
			const ModelWork& model,
			const TriggerDesc& d,
			void* user = nullptr)
		{
			if (!owner) return 0;

			switch (d.collider)
			{
			case ColliderKind::StaticTriangleMesh:
			{
				auto built = BuildStaticTriangleMeshShapeFromModel(model, *owner, d.includeSkinned);
				return PhysicsWorld::Instance().CreateTriggerWithBulletShape(
					owner, built.shape, built.triangleMesh,
					d.group, d.mask, user);
			}
			case ColliderKind::DynamicTriangleMeshGImpact:
			{
				// Triggerは接触検出専用で押し返しを持たないため、形状が変わるConvexHull化はしない。
				// 正確な当たり判定を優先してGImpactを使う。
				auto built = BuildDynamicTriangleMeshShapeFromModelGImpact(model, *owner, d.includeSkinned);
				return PhysicsWorld::Instance().CreateTriggerWithBulletShape(
					owner, built.shape, built.triangleMesh,
					d.group, d.mask, user);
			}
			case ColliderKind::ConvexHull:
			default:
			{
				auto* hull = BuildConvexHullShapeFromModel(model, *owner, d.includeSkinned);
				return PhysicsWorld::Instance().CreateTriggerWithBulletShape(
					owner, hull, nullptr,
					d.group, d.mask, user);
			}
			}
		}

		inline TriggerId CreateTriggerFromModelData(
			Transform* owner,
			const std::shared_ptr<ModelData>& modelData,
			const TriggerDesc& d,
			void* user = nullptr)
		{
			if (!owner || !modelData) return 0;
			ModelWork tmp(modelData);
			tmp.Update(0.0f);
			return CreateTriggerFromModelWork(owner, tmp, d, user);
		}


		// ------------------------------------------------------------
		// プリミティブ形状ビルダー。
		// ------------------------------------------------------------

		struct BodyBuilder
		{
			Transform* owner = nullptr;
			DirectX::SimpleMath::Matrix* ownerWorld = nullptr;
			ShapeDesc shape = ShapeDesc::MakeBox({ 0.5f, 0.5f, 0.5f });
			float mass = 1.0f;
			CollisionGroup group = CollisionGroup::Default;
			CollisionGroup mask = CollisionGroup::All;
			bool kinematic = false;
			void* user = nullptr;
			uint32_t type = static_cast<uint32_t>(CollisionType::Default);

			bool useLinearFactor = false;
			DirectX::XMFLOAT3 linearFactor{ 1.0f, 1.0f, 1.0f };
			bool useAngularFactor = false;
			DirectX::XMFLOAT3 angularFactor{ 1.0f, 1.0f, 1.0f };

			explicit BodyBuilder(Transform* o) : owner(o) {}
			explicit BodyBuilder(DirectX::SimpleMath::Matrix* w) : owner(nullptr), ownerWorld(w) {}

			BodyBuilder& Shape(const ShapeDesc& s) { shape = s; return *this; }
			BodyBuilder& Sphere(float r) { shape = ShapeDesc::MakeSphere(r); return *this; }
			BodyBuilder& Box(const DirectX::XMFLOAT3& half) { shape = ShapeDesc::MakeBox(half); return *this; }
			BodyBuilder& Box(float hx, float hy, float hz) { shape = ShapeDesc::MakeBox(hx, hy, hz); return *this; }
			BodyBuilder& Capsule(float r, float h) { shape = ShapeDesc::MakeCapsule(r, h); return *this; }
			BodyBuilder& Cylinder(const DirectX::XMFLOAT3& half) { shape = ShapeDesc::MakeCylinder(half); return *this; }
			BodyBuilder& Cylinder(float hx, float hy, float hz) { shape = ShapeDesc::MakeCylinder(hx, hy, hz); return *this; }

			BodyBuilder& Dynamic(float m) { mass = m; kinematic = false; return *this; }
			BodyBuilder& Static() { mass = 0.0f; kinematic = false; group = CollisionGroup::Static; return *this; }
			BodyBuilder& Kinematic() { mass = 0.0f; kinematic = true; return *this; }

			BodyBuilder& Group(CollisionGroup g) { group = g; return *this; }
			BodyBuilder& Mask(CollisionGroup m) { mask = m; return *this; }
			BodyBuilder& Type(CollisionType t) { type = static_cast<uint32_t>(t); return *this; }

			BodyBuilder& User(void* u) { user = u; return *this; }

			BodyBuilder& LinearFactor(float x, float y, float z)
			{
				useLinearFactor = true;
				linearFactor = DirectX::XMFLOAT3(x, y, z);
				return *this;
			}
			BodyBuilder& AngularFactor(float x, float y, float z)
			{
				useAngularFactor = true;
				angularFactor = DirectX::XMFLOAT3(x, y, z);
				return *this;
			}
			BodyBuilder& LockTranslation(bool lockX, bool lockY, bool lockZ)
			{
				return LinearFactor(lockX ? 0.0f : 1.0f, lockY ? 0.0f : 1.0f, lockZ ? 0.0f : 1.0f);
			}
			BodyBuilder& LockRotation(bool lockX, bool lockY, bool lockZ)
			{
				return AngularFactor(lockX ? 0.0f : 1.0f, lockY ? 0.0f : 1.0f, lockZ ? 0.0f : 1.0f);
			}

			BodyId Create() const
			{
				BodyId id = 0;
				if (owner) id = PhysicsWorld::Instance().CreateRigidBody(owner, shape, mass, group, mask, kinematic, user, type);
				else if (ownerWorld) id = PhysicsWorld::Instance().CreateRigidBody(ownerWorld, shape, mass, group, mask, kinematic, user, type);
				if (id != 0)
				{
					if (useLinearFactor)  PhysicsWorld::Instance().SetLinearFactor(id, linearFactor);
					if (useAngularFactor) PhysicsWorld::Instance().SetAngularFactor(id, angularFactor);
				}
				return id;
			}
		};

		struct TriggerBuilder
		{
			Transform* owner = nullptr;
			DirectX::SimpleMath::Matrix* ownerWorld = nullptr;
			ShapeDesc shape = ShapeDesc::MakeSphere(0.5f);
			CollisionGroup group = CollisionGroup::Trigger;
			CollisionGroup mask = CollisionGroup::All;
			void* user = nullptr;
			uint32_t type = static_cast<uint32_t>(CollisionType::Default);

			explicit TriggerBuilder(Transform* o) : owner(o) {}
			explicit TriggerBuilder(DirectX::SimpleMath::Matrix* w) : owner(nullptr), ownerWorld(w) {}

			TriggerBuilder& Shape(const ShapeDesc& s) { shape = s; return *this; }
			TriggerBuilder& Sphere(float r) { shape = ShapeDesc::MakeSphere(r); return *this; }
			TriggerBuilder& Box(const DirectX::XMFLOAT3& half) { shape = ShapeDesc::MakeBox(half); return *this; }
			TriggerBuilder& Box(float hx, float hy, float hz) { shape = ShapeDesc::MakeBox(hx, hy, hz); return *this; }
			TriggerBuilder& Capsule(float r, float h) { shape = ShapeDesc::MakeCapsule(r, h); return *this; }
			TriggerBuilder& Cylinder(const DirectX::XMFLOAT3& half) { shape = ShapeDesc::MakeCylinder(half); return *this; }
			TriggerBuilder& Cylinder(float hx, float hy, float hz) { shape = ShapeDesc::MakeCylinder(hx, hy, hz); return *this; }

			TriggerBuilder& Group(CollisionGroup g) { group = g; return *this; }
			TriggerBuilder& Mask(CollisionGroup m) { mask = m; return *this; }
			TriggerBuilder& Type(CollisionType t) { type = static_cast<uint32_t>(t); return *this; }
			TriggerBuilder& User(void* u) { user = u; return *this; }

			TriggerId Create() const
			{
				if (owner) return PhysicsWorld::Instance().CreateTrigger(owner, shape, group, mask, user, type);
				if (ownerWorld) return PhysicsWorld::Instance().CreateTrigger(ownerWorld, shape, group, mask, user, type);
				return 0;
			}
		};

		inline BodyBuilder Body(Transform* owner) { return BodyBuilder(owner); }
		inline BodyBuilder Body(DirectX::SimpleMath::Matrix* ownerWorld) { return BodyBuilder(ownerWorld); }
		inline TriggerBuilder Trigger(Transform* owner) { return TriggerBuilder(owner); }
		inline TriggerBuilder Trigger(DirectX::SimpleMath::Matrix* ownerWorld) { return TriggerBuilder(ownerWorld); }

		// ------------------------------------------------------------
		//
		// ------------------------------------------------------------

		inline TriggerId Trigger(Transform* owner,
			float radius,
			CollisionGroup mask,
			CollisionType type = CollisionType::Default,
			void* user = nullptr,
			CollisionGroup group = CollisionGroup::Trigger)
		{
			if (!owner) return 0;
			return PhysicsWorld::Instance().CreateTrigger(
				owner,
				ShapeDesc::MakeSphere(radius),
				group,
				mask,
				user,
				static_cast<uint32_t>(type));
		}

		inline TriggerId Trigger(DirectX::SimpleMath::Matrix* ownerWorld,
			float radius,
			CollisionGroup mask,
			CollisionType type = CollisionType::Default,
			void* user = nullptr,
			CollisionGroup group = CollisionGroup::Trigger)
		{
			if (!ownerWorld) return 0;
			return PhysicsWorld::Instance().CreateTrigger(
				ownerWorld,
				ShapeDesc::MakeSphere(radius),
				group,
				mask,
				user,
				static_cast<uint32_t>(type));
		}

		inline TriggerId Trigger(Transform* owner,
			float hx, float hy, float hz,
			CollisionGroup mask,
			CollisionType type = CollisionType::Default,
			void* user = nullptr,
			CollisionGroup group = CollisionGroup::Trigger)
		{
			if (!owner) return 0;
			return PhysicsWorld::Instance().CreateTrigger(
				owner,
				ShapeDesc::MakeBox(hx, hy, hz),
				group,
				mask,
				user,
				static_cast<uint32_t>(type));
		}

		inline TriggerId Trigger(DirectX::SimpleMath::Matrix* ownerWorld,
			float hx, float hy, float hz,
			CollisionGroup mask,
			CollisionType type = CollisionType::Default,
			void* user = nullptr,
			CollisionGroup group = CollisionGroup::Trigger)
		{
			if (!ownerWorld) return 0;
			return PhysicsWorld::Instance().CreateTrigger(
				ownerWorld,
				ShapeDesc::MakeBox(hx, hy, hz),
				group,
				mask,
				user,
				static_cast<uint32_t>(type));
		}

		inline TriggerId Trigger(Transform* owner,
			const ShapeDesc& shape,
			CollisionGroup mask,
			CollisionType type = CollisionType::Default,
			void* user = nullptr,
			CollisionGroup group = CollisionGroup::Trigger)
		{
			if (!owner) return 0;
			return PhysicsWorld::Instance().CreateTrigger(
				owner,
				shape,
				group,
				mask,
				user,
				static_cast<uint32_t>(type));
		}

		inline TriggerId Trigger(DirectX::SimpleMath::Matrix* ownerWorld,
			const ShapeDesc& shape,
			CollisionGroup mask,
			CollisionType type = CollisionType::Default,
			void* user = nullptr,
			CollisionGroup group = CollisionGroup::Trigger)
		{
			if (!ownerWorld) return 0;
			return PhysicsWorld::Instance().CreateTrigger(
				ownerWorld,
				shape,
				group,
				mask,
				user,
				static_cast<uint32_t>(type));
		}
	}

#endif
}
