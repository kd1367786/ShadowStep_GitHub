#pragma once

#include <algorithm>
#include <cstdint>
#include <cmath>
#include <string>

#include <imgui.h>
#include <imgui_stdlib.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/Physics/PhysicsTypes.h"
#include "Framework/Physics/PhysicsConfig.h"

namespace ECS
{
	// ECS用の当たり判定 / 物理コンポーネント。
	//
	// 使い分け:
	// - Trigger  : 当たったかだけを見る。押し返し・落下はしない。
	// - Static   : 床や壁。動かず、Dynamic を受け止める。
	// - Dynamic  : 重力で落ちる物体。Bullet の結果が Transform へ戻る。
	// - Kinematic: プログラムやエディタで動かす物体。重力では落ちないが、Dynamic と衝突できる。
	enum class ColliderBodyMode : int
	{
		Trigger = 0,
		Static = 1,
		Dynamic = 2,
		Kinematic = 3,
	};

	struct cmp_Collider : public IComponent
	{
		bool enabled = true;

		// 旧データ互換用。新しい処理では bodyMode を使う。
		bool isTrigger = true;
		ColliderBodyMode bodyMode = ColliderBodyMode::Trigger;

		Physics::CollisionGroup group = Physics::CollisionGroup::Trigger;
		Physics::CollisionGroup mask = Physics::CollisionGroup::All;
		uint32_t typeMask = static_cast<uint32_t>(Physics::CollisionType::Default);

		// NodeGraphイベント用。
		// Trigger Colliderを「ステージポイント」「範囲イベント」として使いたい時にONにすると、
		// CollisionCue.Hit / CollisionCue.HitEnd をこのEntityのNodeGraphへ送る。
		// 通常の床・壁ColliderはOFFのまま使う。
		bool emitNodeCollisionEvents = false;
		uint32_t nodeEventTargetTypeMask = static_cast<uint32_t>(Physics::CollisionType::Player);
		bool nodeEventRepeatHit = false;
		std::string nodeEventName = "Collider";

		Physics::ShapeDesc shape = Physics::ShapeDesc::MakeBox(0.5f, 0.5f, 0.5f);

		// Dynamic/Kinematic の本体に三角形メッシュ(GImpact)を使うか。
		// 既定はOFF。動く物体はConvexHullを優先するが、生成失敗時はすり抜け防止でGImpactへ戻す。
		// Triggerは押し返しを持たないため、形状の正確さを優先してGImpactを使う。
		bool allowDynamicMeshCollider = false;

		// モデルのアニメーションに当たり判定を追従させるか。
		//
		// 通常のメッシュ/凸包コライダーは頂点を1度だけ焼き込んで形を作るので、
		// モデルをアニメーションさせても判定は素の（バインドポーズの）形のまま動かない。
		// ONにすると、ノード / ボーンごとの凸包を並べた1つの形状を作り、
		// 毎フレーム各パーツの姿勢だけをモデルの現在のポーズへ合わせる。
		//
		// ボーン単位の凸包なので三角形どおりの厳密な表面ではないが、
		// 腕を振れば腕の判定が動く。形の作り直しが無いので毎フレームでも軽い。
		bool meshFollowAnimation = false;
		// 作るパーツ数の上限。人型なら60〜80程度。超えた分は頂点の多い側から残す。
		int meshAnimationMaxParts = 96;
		// この重み以上で縛られているボーンすべてへ頂点を入れる。
		// 関節で凸包同士が重なり、肘や膝に判定の隙間ができない。
		float meshAnimationMinBoneWeight = 0.25f;

		// RigidBodyとは別に、接触イベント用Triggerを追加生成するか。
		// Staticな床・壁メッシュではOFF推奨。ONにすると同じメッシュ形状をもう1つ作るため重くなりやすい。
		bool createContactSensor = false;

		// Dynamic 用の物理設定。
		float mass = 1.0f;
		float friction = 0.65f;
		float restitution = 0.0f;
		float linearDamping = 0.02f;
		float angularDamping = 0.35f;

		bool lockMoveX = false;
		bool lockMoveY = false;
		bool lockMoveZ = false;
		bool lockRotX = false;
		bool lockRotY = false;
		bool lockRotZ = false;

		// 設定変更時に増やし、実行時コライダーを再構築できるようにする。
		uint32_t version = 1;

		// Scene bulk-load最適化用。初回LoadDataでは比較用JSONを2回生成せず、
		// 2回目以降だけserialized値の同一性を確認する。保存対象外。
		bool serializedStateLoaded = false;

		// ImGui編集用の一時値。ドラッグ中のライブプレビューにも使う。
		Physics::ShapeDesc uiShapeDraft = shape;
		bool uiShapeDraftValid = true;

		// 実行時状態（保存しない）。
		// sys_PhysicsCollider が更新し、メッシュ/凸包が箱に化けた時などをエディタ上で確認するために使う。
		bool runtimeCreated = false;
		bool runtimeUsingModelShape = false;
		bool runtimeWaitingForModelShape = false;
		// アニメーション追従コライダーのRuntime。Inspector確認用。
		bool runtimeFollowingAnimation = false;
		int runtimeAnimationPartCount = 0;
		int runtimeAnimationDroppedParts = 0;
		// Transform の Scale が非等方だと、回転した子形状に shear が要る。
		// Bullet の CompoundShape では表せないので、判定が見た目からずれる。
		bool runtimeAnimationNonUniformScale = false;
		std::string runtimeStatus = "未生成";

		static const char* BodyModeName(ColliderBodyMode mode)
		{
			switch (mode)
			{
			case ColliderBodyMode::Trigger:   return "当たり判定だけ";
			case ColliderBodyMode::Static:    return "固定物理（床・壁）";
			case ColliderBodyMode::Dynamic:   return "動的物理（重力で落ちる）";
			case ColliderBodyMode::Kinematic: return "手動移動物理";
			default: return "不明";
			}
		}

		void SaveData(Json& json) const override;

		void LoadData(const Json& json) override;

		void ExposeToEditor() override;

	private:
		void SanitizeValues()
		{
			if (!std::isfinite(mass) || mass < 0.01f) mass = 0.01f;
			if (!std::isfinite(friction)) friction = 0.65f;
			if (!std::isfinite(restitution)) restitution = 0.0f;
			if (!std::isfinite(linearDamping)) linearDamping = 0.0f;
			if (!std::isfinite(angularDamping)) angularDamping = 0.0f;
			friction = std::clamp(friction, 0.0f, 2.0f);
			restitution = std::clamp(restitution, 0.0f, 1.0f);
			linearDamping = std::clamp(linearDamping, 0.0f, 1.0f);
			angularDamping = std::clamp(angularDamping, 0.0f, 1.0f);

			if (!std::isfinite(meshAnimationMinBoneWeight)) meshAnimationMinBoneWeight = 0.25f;
			meshAnimationMinBoneWeight = std::clamp(meshAnimationMinBoneWeight, 0.0f, 0.95f);
			meshAnimationMaxParts = std::clamp(meshAnimationMaxParts, 1, 256);

			if (typeMask == 0u)
				typeMask = static_cast<uint32_t>(Physics::CollisionType::Default);
			if (nodeEventTargetTypeMask == 0u)
				nodeEventTargetTypeMask = static_cast<uint32_t>(Physics::CollisionType::Player);
			if (nodeEventName.empty())
				nodeEventName = "Collider";

			SanitizeShape(shape);
			SanitizeShape(uiShapeDraft);
		}

		static void SanitizeShape(Physics::ShapeDesc& s)
		{
			const int typeIndex = static_cast<int>(s.type);
			if (typeIndex < static_cast<int>(Physics::ShapeType::Sphere) ||
				typeIndex > static_cast<int>(Physics::ShapeType::ConvexHull))
			{
				s.type = Physics::ShapeType::Box;
			}

			auto clean = [](float v, float fallback, float minv) -> float
			{
				if (!std::isfinite(v)) return fallback;
				return (v < minv) ? minv : v;
			};
			s.radius = clean(s.radius, 0.5f, 0.001f);
			s.height = clean(s.height, 1.0f, 0.001f);
			s.halfExtents.x = clean(s.halfExtents.x, 0.5f, 0.001f);
			s.halfExtents.y = clean(s.halfExtents.y, 0.5f, 0.001f);
			s.halfExtents.z = clean(s.halfExtents.z, 0.5f, 0.001f);
			if (!std::isfinite(s.planeNormal.x)) s.planeNormal.x = 0.0f;
			if (!std::isfinite(s.planeNormal.y)) s.planeNormal.y = 1.0f;
			if (!std::isfinite(s.planeNormal.z)) s.planeNormal.z = 0.0f;
			if (!std::isfinite(s.planeConstant)) s.planeConstant = 0.0f;
		}

		void ApplyDefaultGroupForMode()
		{
			switch (bodyMode)
			{
			case ColliderBodyMode::Trigger:
				group = Physics::CollisionGroup::Trigger;
				break;
			case ColliderBodyMode::Static:
				group = Physics::CollisionGroup::Static;
				break;
			case ColliderBodyMode::Dynamic:
			case ColliderBodyMode::Kinematic:
				group = Physics::CollisionGroup::Default;
				break;
			default:
				break;
			}
			mask = Physics::CollisionGroup::All;
		}

		static Physics::ShapeDesc MakeModelMeshShape(bool useGImpact = false)
		{
			Physics::ShapeDesc s{};
			s.type = Physics::ShapeType::TriMesh;
			s.mesh.positions = nullptr;
			s.mesh.positionCount = 0;
			s.mesh.indices = nullptr;
			s.mesh.indexCount = 0;
			s.mesh.useGImpact = useGImpact;
			return s;
		}

		void ApplyStaticModelMeshPreset(Physics::CollisionType type)
		{
			ApplyStaticPreset(type, MakeModelMeshShape(false));
			createContactSensor = false;
		}

		void ApplyTriggerPreset(Physics::CollisionType type, const Physics::ShapeDesc& s)
		{
			enabled = true;
			bodyMode = ColliderBodyMode::Trigger;
			isTrigger = true;
			group = Physics::CollisionGroup::Trigger;
			mask = Physics::CollisionGroup::All;
			typeMask = static_cast<uint32_t>(type);
			shape = s;
			allowDynamicMeshCollider = false;
			createContactSensor = false;
			uiShapeDraft = shape;
			uiShapeDraftValid = true;
		}

		void ApplyStaticPreset(Physics::CollisionType type, const Physics::ShapeDesc& s)
		{
			enabled = true;
			bodyMode = ColliderBodyMode::Static;
			isTrigger = false;
			group = Physics::CollisionGroup::Static;
			mask = Physics::CollisionGroup::All;
			typeMask = static_cast<uint32_t>(type);
			shape = s;
			allowDynamicMeshCollider = false;
			createContactSensor = false;
			mass = 1.0f;
			friction = 0.9f;
			restitution = 0.0f;
			uiShapeDraft = shape;
			uiShapeDraftValid = true;
		}

		void ApplyDynamicPreset(Physics::CollisionType type, const Physics::ShapeDesc& s)
		{
			enabled = true;
			bodyMode = ColliderBodyMode::Dynamic;
			isTrigger = false;
			group = Physics::CollisionGroup::Default;
			mask = Physics::CollisionGroup::All;
			typeMask = static_cast<uint32_t>(type);
			shape = s;
			allowDynamicMeshCollider = false;
			createContactSensor = true;
			mass = 1.0f;
			friction = 0.65f;
			restitution = 0.0f;
			linearDamping = 0.02f;
			angularDamping = 0.35f;
			lockMoveX = lockMoveY = lockMoveZ = false;
			lockRotX = lockRotY = lockRotZ = false;
			uiShapeDraft = shape;
			uiShapeDraftValid = true;
		}

		void ApplyKinematicPreset(Physics::CollisionType type, const Physics::ShapeDesc& s)
		{
			enabled = true;
			bodyMode = ColliderBodyMode::Kinematic;
			isTrigger = false;
			group = Physics::CollisionGroup::Default;
			mask = Physics::CollisionGroup::All;
			typeMask = static_cast<uint32_t>(type);
			shape = s;
			allowDynamicMeshCollider = false;
			createContactSensor = true;
			mass = 1.0f;
			friction = 0.85f;
			restitution = 0.0f;
			linearDamping = 0.0f;
			angularDamping = 1.0f;
			lockMoveX = lockMoveY = lockMoveZ = false;
			lockRotX = lockRotY = lockRotZ = true;
			uiShapeDraft = shape;
			uiShapeDraftValid = true;
		}

		// ExposeToEditor / DrawShapeEditor の区画。
		void EditorCollider_Presets(bool& rebuild);
		void EditorCollider_BodyMode(bool& rebuild);
		void EditorCollider_Physics(bool& rebuild);
		void DrawShapeEditor(bool& rebuild);
		void DrawPrimitiveSizeButtons(bool& rebuild);
		void DrawTriMeshShapeOptions(bool& rebuild);
		void DrawMeshAnimationFollowOptions(bool& rebuild);

				static void DrawTypeMaskButtons(const char* suffix, uint32_t& value, bool& changed);

				void DrawNodeCollisionEventEditor(bool& rebuild);

				void DrawCollisionFilterEditor(bool& rebuild);
	};
}

// 後方互換用の型エイリアス。新しいコードでは cmp_Collider を使う。
namespace ECS { using ColliderComponent = cmp_Collider; }
