#pragma once

#include <algorithm>
#include <cstdint>
#include <string>

#include <imgui.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/Physics/PhysicsTypes.h"
#include "Scr/Common/Physics/cmp_Collider.h"

namespace ECS
{
	// cmp_ModelBatchRenderer / cmp_DeformableModelBatchRenderer の配置配列を使って、
	// 1つの設定から大量の当たり判定を作るためのコンポーネント。
	// 描画ECSとは分離しているため、判定が不要な大量描画にはこのコンポーネントを付けない。
	struct cmp_ModelBatchCollider : public IComponent
	{
		bool enabled = true;

		// 大量描画の配置に追従させるため、Dynamic は扱わない。
		// 物理で1個ずつ落下させたい場合は通常の cmp_Collider をEntityごとに使う。
		ColliderBodyMode bodyMode = ColliderBodyMode::Static;

		Physics::CollisionGroup group = Physics::CollisionGroup::Static;
		Physics::CollisionGroup mask = Physics::CollisionGroup::All;
		uint32_t typeMask = static_cast<uint32_t>(Physics::CollisionType::Ground);

		Physics::ShapeDesc shape = Physics::ShapeDesc::MakeBox(0.5f, 0.5f, 0.5f);

		// 通常の箱/球は数千以上でも使えるが、メッシュ/凸包は重いので別上限にする。
		int maxRuntimeColliders = 2048;
		int maxModelShapeColliders = 128;
		bool allowModelShapeColliders = true;
		bool includeDeformableBatchRenderer = false;

		// Static はBullet側へ毎フレーム移動同期されないので、配置や親Transformが変わったら作り直す。
		// 固定地形として使うならONのままでよい。
		bool rebuildStaticWhenMoved = true;

		// Static専用。多数のPrimitive/Model Shapeを1 bodyずつBulletへ登録せず、
		// 空間順の小さなbtCompoundShapeへまとめて broadphase object数を大幅に減らす。
		bool mergeStaticPrimitiveColliders = true;
		int staticCompoundThreshold = 64;
		int staticCompoundChunkSize = 128;

		uint32_t version = 1;

		// Runtime only.
		bool runtimeCreated = false;
		bool runtimeWaitingForRenderer = false;
		bool runtimeWaitingForModelShape = false;
		uint32_t runtimeDesiredCount = 0;
		uint32_t runtimeCreatedCount = 0;
		std::string runtimeStatus = "未生成";

		static bool IsModelShape(const Physics::ShapeDesc& s)
		{
			return s.type == Physics::ShapeType::TriMesh || s.type == Physics::ShapeType::ConvexHull;
		}

		static const char* ShapeName(Physics::ShapeType type)
		{
			switch (type)
			{
			case Physics::ShapeType::Box:        return "Box";
			case Physics::ShapeType::Sphere:     return "Sphere";
			case Physics::ShapeType::Capsule:    return "Capsule Y";
			case Physics::ShapeType::CylinderY:  return "Cylinder Y";
			case Physics::ShapeType::ConeY:      return "Cone Y";
			case Physics::ShapeType::TriMesh:    return "Model TriMesh";
			case Physics::ShapeType::ConvexHull: return "Model ConvexHull";
			default: return "Unsupported";
			}
		}

		static const char* BatchBodyModeName(ColliderBodyMode mode)
		{
			switch (mode)
			{
			case ColliderBodyMode::Trigger:   return "Trigger / 当たり判定だけ";
			case ColliderBodyMode::Static:    return "Static / 固定物理";
			case ColliderBodyMode::Kinematic: return "Kinematic / 配置に追従する物理";
			default: return "Static / 固定物理";
			}
		}

		void SanitizeValues()
		{
			if (bodyMode == ColliderBodyMode::Dynamic)
			{
				bodyMode = ColliderBodyMode::Static;
			}

			// 大量描画オブジェクトにそのまま大量Colliderを作ると、Bullet側の更新と接触判定が急に重くなる。
			// 上限は必要時だけInspectorで上げる。
			maxRuntimeColliders = std::clamp(maxRuntimeColliders, 0, 20000);
			maxModelShapeColliders = std::clamp(maxModelShapeColliders, 0, 1024);
			staticCompoundThreshold = std::clamp(staticCompoundThreshold, 2, 20000);
			staticCompoundChunkSize = std::clamp(staticCompoundChunkSize, 8, 512);

			shape.halfExtents.x = std::clamp(shape.halfExtents.x, 0.0001f, 100000.0f);
			shape.halfExtents.y = std::clamp(shape.halfExtents.y, 0.0001f, 100000.0f);
			shape.halfExtents.z = std::clamp(shape.halfExtents.z, 0.0001f, 100000.0f);
			shape.radius = std::clamp(shape.radius, 0.0001f, 100000.0f);
			shape.height = std::clamp(shape.height, 0.0001f, 100000.0f);
		}

		void MarkRuntimeDirty()
		{
			SanitizeValues();
			++version;
		}

		void ApplyPresetMask(ColliderBodyMode mode, uint32_t newTypeMask, const Physics::ShapeDesc& s)
		{
			bodyMode = (mode == ColliderBodyMode::Dynamic) ? ColliderBodyMode::Static : mode;
			shape = s;
			if (bodyMode == ColliderBodyMode::Trigger)
			{
				group = Physics::CollisionGroup::Trigger;
			}
			else
			{
				group = Physics::CollisionGroup::Static;
			}
			mask = Physics::CollisionGroup::All;
			typeMask = (newTypeMask == 0u) ? static_cast<uint32_t>(Physics::CollisionType::Default) : newTypeMask;
			MarkRuntimeDirty();
		}

		void ApplyPreset(ColliderBodyMode mode, Physics::CollisionType type, const Physics::ShapeDesc& s)
		{
			ApplyPresetMask(mode, static_cast<uint32_t>(type), s);
		}

		void SaveData(Json& json) const override;

		void LoadData(const Json& json) override;

		void ExposeToEditor() override;
		// ExposeToEditor の区画。変更して作り直しが要るなら true。
		bool EditorBatchCollider_Presets();
		bool EditorBatchCollider_BodyAndShape();
		bool EditorBatchCollider_CountAndSync();
		bool EditorBatchCollider_CollisionFilter();
		bool EditorBatchCollider_Runtime();
	};
}
