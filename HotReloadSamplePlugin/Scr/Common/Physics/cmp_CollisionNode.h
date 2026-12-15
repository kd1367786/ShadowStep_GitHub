#pragma once

#include <algorithm>
#include <cstdint>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <DirectXMath.h>
#include <imgui.h>
#include <imgui_stdlib.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/Physics/PhysicsTypes.h"
#include "Framework/Physics/PhysicsConfig.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"

namespace ECS
{
	// NodeGraph専用の一時当たり判定コンポーネント。
	// cmp_Colliderは床・壁・本体などの常時判定用として残し、
	// 攻撃判定・スキル範囲・イベント判定のような「モーション中だけ出す判定」はこちらのCollision Cueで管理する。
	struct cmp_CollisionNode : public IComponent
	{
		struct CollisionCue
		{
			std::string name = "NewCollisionCue";
			bool enabled = true;
			// 2D CollisionNodeと同じように、常時存在するイベント判定として使う場合はON。
			// 攻撃判定のようにノードから一時的に出したい場合はOFFのまま、Collision.StartCueで開始する。
			bool startActive = false;

			Physics::ShapeDesc shape = Physics::ShapeDesc::MakeBox(0.35f, 0.35f, 0.35f);
			DirectX::XMFLOAT3 localOffset{ 0.0f, 0.8f, 0.6f };
			DirectX::XMFLOAT3 localEuler{ 0.0f, 0.0f, 0.0f };
			DirectX::XMFLOAT3 localScale{ 1.0f, 1.0f, 1.0f };

			// ModelRendererのノード名を指定すると、そのノードに追従する。
			// 手・武器・足など、モーションで動く部位へ攻撃判定を付けるための設定。
			bool followModelNode = false;
			std::string modelNodeName;

			Physics::CollisionGroup group = Physics::CollisionGroup::Trigger;
			Physics::CollisionGroup mask = Physics::CollisionGroup::All;
			uint32_t typeMask = static_cast<uint32_t>(Physics::CollisionType::Damage);
			uint32_t targetTypeMask = static_cast<uint32_t>(Physics::CollisionType::All);

			// true : Playerなど、プログラム側のcmp_Collider / RigidBody / Triggerも対象にする。
			// true : 他Entityのcmp_CollisionNode::CollisionCueも対象にする。
			// これで「プログラム判定にノードが当たる」「ノード判定同士が当たる」を同じCueで扱える。
			bool hitProgramColliders = true;
			bool hitCollisionCues = true;

			// 0以下ならStart後、Stopされるまで有効。
			float durationSeconds = 0.20f;
			float cooldownSeconds = 0.0f;
			bool repeatHit = false;
			bool emitSignals = true;
			bool debugDraw = true;

			uint32_t version = 1;

			// Runtime only. 保存しない。
			bool requestStart = false;
			bool requestStop = false;
			bool requestClearHitHistory = false;
			bool active = false;
			float runtimeRemaining = 0.0f;
			float runtimeCooldown = 0.0f;
			float runtimeStartDurationOverride = -1.0f;
			int runtimeHitCount = 0;
			int runtimeOverlapCount = 0;
			bool runtimeOverlapping = false;
			std::vector<Entity> runtimeOverlaps;
			std::vector<std::string> runtimeOverlapLabels;
		};

		bool enabled = true;
		std::vector<CollisionCue> cues;

		// Runtime only. 保存しない。
		std::string runtimeStatus = "CollisionNode未生成";

		CollisionCue* FindCue(std::string_view name)
		{
			for (auto& cue : cues)
			{
				if (cue.name == name) return &cue;
			}
			return nullptr;
		}

		const CollisionCue* FindCue(std::string_view name) const
		{
			for (const auto& cue : cues)
			{
				if (cue.name == name) return &cue;
			}
			return nullptr;
		}

		bool IsCueOverlapping(std::string_view name) const
		{
			const CollisionCue* cue = FindCue(name);
			return cue && cue->enabled && cue->active && cue->runtimeOverlapping;
		}

		int CountCueOverlaps(std::string_view name) const
		{
			const CollisionCue* cue = FindCue(name);
			return cue ? cue->runtimeOverlapCount : 0;
		}

		std::string MakeUniqueCueName(std::string_view baseName = "NewCollisionCue") const
		{
			const std::string base = baseName.empty() ? std::string("NewCollisionCue") : std::string(baseName);
			if (!FindCue(base)) return base;

			for (int i = 2; i < 1000; ++i)
			{
				char buffer[128]{};
				std::snprintf(buffer, sizeof(buffer), "%s_%d", base.c_str(), i);
				if (!FindCue(buffer)) return buffer;
			}
			return base + "_Copy";
		}

		CollisionCue& AddCue(std::string_view baseName = "NewCollisionCue")
		{
			CollisionCue cue;
			cue.name = MakeUniqueCueName(baseName);
			cue.active = cue.startActive;
			cues.push_back(std::move(cue));
			return cues.back();
		}

		CollisionCue& EnsureCue(std::string_view name)
		{
			const std::string resolved = name.empty() ? MakeUniqueCueName("NewCollisionCue") : std::string(name);
			if (CollisionCue* cue = FindCue(resolved)) return *cue;
			CollisionCue cue;
			cue.name = resolved;
			cue.active = cue.startActive;
			cues.push_back(std::move(cue));
			return cues.back();
		}

		void RequestStart(std::string_view name, float durationOverride = -1.0f)
		{
			if (CollisionCue* cue = FindCue(name))
			{
				cue->runtimeStartDurationOverride = durationOverride;
				cue->requestStart = true;
			}
		}

		void RequestStop(std::string_view name)
		{
			if (CollisionCue* cue = FindCue(name)) cue->requestStop = true;
		}

		void RequestClearHitHistory(std::string_view name)
		{
			if (CollisionCue* cue = FindCue(name)) cue->requestClearHitHistory = true;
		}

		void StopAll()
		{
			for (auto& cue : cues) cue.requestStop = true;
		}

		void ClearRuntime()
		{
			runtimeStatus = "Runtime cleared";
			for (auto& cue : cues)
			{
				cue.requestStart = false;
				cue.requestStop = false;
				cue.requestClearHitHistory = false;
				cue.active = cue.startActive;
				cue.runtimeRemaining = 0.0f;
				cue.runtimeCooldown = 0.0f;
				cue.runtimeStartDurationOverride = -1.0f;
				cue.runtimeHitCount = 0;
				cue.runtimeOverlapCount = 0;
				cue.runtimeOverlapping = false;
				cue.runtimeOverlaps.clear();
				cue.runtimeOverlapLabels.clear();
			}
		}

		void SaveData(Json& json) const override;

		void LoadData(const Json& json) override;

		void ExposeToEditor() override;

		void ExposeToEditorWithContext(World& world, Entity entity);

	private:
				void DrawEditor(World* world, Entity entity);

		static void LoadVec3(const Json& json, const char* key, DirectX::XMFLOAT3& out)
		{
			if (json.contains(key) && json[key].is_array() && json[key].size() >= 3)
			{
				out.x = json[key][0].get<float>();
				out.y = json[key][1].get<float>();
				out.z = json[key][2].get<float>();
			}
		}


				static int FindModelNodeIndex(const ModelData& data, const std::string& nodeName);

		static DirectX::XMFLOAT3 ExtractNodeTranslation(const ModelData& data, const std::shared_ptr<ModelWork>& work, int nodeIndex)
		{
			DirectX::XMFLOAT4X4 nodeWorld{};
			if (work)
			{
				nodeWorld = work->GetNodeWorld(nodeIndex);
			}
			else
			{
				const auto& nodes = data.GetNodes();
				if (nodeIndex >= 0 && nodeIndex < static_cast<int>(nodes.size()))
				{
					nodeWorld = nodes[static_cast<size_t>(nodeIndex)].world;
				}
				else
				{
					DirectX::XMStoreFloat4x4(&nodeWorld, DirectX::XMMatrixIdentity());
				}
			}
			return { nodeWorld._41, nodeWorld._42, nodeWorld._43 };
		}

				static void DrawModelNodeTools(World* world, Entity entity, CollisionCue& cue, bool& changed);

		static void SanitizeShape(Physics::ShapeDesc& s)
		{
			const int typeIndex = static_cast<int>(s.type);
			if (typeIndex < static_cast<int>(Physics::ShapeType::Sphere) ||
				typeIndex > static_cast<int>(Physics::ShapeType::ConeY))
			{
				// CollisionNodeは一時判定なので、重いTriMesh/ConvexHullは使わない。
				s.type = Physics::ShapeType::Box;
			}
			auto clean = [](float v, float fallback, float minv) -> float
			{
				if (!std::isfinite(v)) return fallback;
				return v < minv ? minv : v;
			};
			s.radius = clean(s.radius, 0.35f, 0.001f);
			s.height = clean(s.height, 1.0f, 0.001f);
			s.halfExtents.x = clean(s.halfExtents.x, 0.35f, 0.001f);
			s.halfExtents.y = clean(s.halfExtents.y, 0.35f, 0.001f);
			s.halfExtents.z = clean(s.halfExtents.z, 0.35f, 0.001f);
		}

		static void SanitizeCue(CollisionCue& cue)
		{
			if (cue.name.empty()) cue.name = "CollisionCue";
			SanitizeShape(cue.shape);
			if (!std::isfinite(cue.durationSeconds)) cue.durationSeconds = 0.0f;
			if (!std::isfinite(cue.cooldownSeconds)) cue.cooldownSeconds = 0.0f;
			cue.durationSeconds = std::clamp(cue.durationSeconds, 0.0f, 60.0f);
			cue.cooldownSeconds = std::clamp(cue.cooldownSeconds, 0.0f, 60.0f);
			auto clean3 = [](DirectX::XMFLOAT3& v, const DirectX::XMFLOAT3& fallback, float minScale)
			{
				if (!std::isfinite(v.x)) v.x = fallback.x;
				if (!std::isfinite(v.y)) v.y = fallback.y;
				if (!std::isfinite(v.z)) v.z = fallback.z;
				if (minScale > 0.0f)
				{
					v.x = std::max(v.x, minScale);
					v.y = std::max(v.y, minScale);
					v.z = std::max(v.z, minScale);
				}
			};
			clean3(cue.localOffset, { 0.0f, 0.0f, 0.0f }, 0.0f);
			clean3(cue.localEuler, { 0.0f, 0.0f, 0.0f }, 0.0f);
			clean3(cue.localScale, { 1.0f, 1.0f, 1.0f }, 0.001f);
			if (cue.typeMask == 0u) cue.typeMask = static_cast<uint32_t>(Physics::CollisionType::Damage);
			if (cue.targetTypeMask == 0u) cue.targetTypeMask = static_cast<uint32_t>(Physics::CollisionType::All);
		}

				static void DrawShapeEditor(CollisionCue& cue, bool& changed);

				static void DrawFilterEditor(CollisionCue& cue, bool& changed);
	};
}

