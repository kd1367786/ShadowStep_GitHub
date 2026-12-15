#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <DirectXMath.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Physics/PhysicsTypes.h"

namespace ECS
{

	enum class CollisionNode2DShapeType : int
	{
		Point = 0,
		Rect = 1,
		Circle = 2,
	};

	enum class CollisionNode2DPlane : int
	{
		XY = 0,
		XZ = 1,
	};

	struct CollisionNode2DShapeDesc
	{
		CollisionNode2DShapeType type = CollisionNode2DShapeType::Rect;
		DirectX::XMFLOAT2 localOffset{ 0.0f, 0.0f };
		DirectX::XMFLOAT2 halfSize{ 0.5f, 0.5f };
		float radius = 0.5f;

		static CollisionNode2DShapeDesc MakePoint(float x = 0.0f, float y = 0.0f)
		{
			CollisionNode2DShapeDesc d;
			d.type = CollisionNode2DShapeType::Point;
			d.localOffset = { x, y };
			d.halfSize = { 0.001f, 0.001f };
			d.radius = 0.001f;
			return d;
		}

		static CollisionNode2DShapeDesc MakeRect(float hx, float hy)
		{
			CollisionNode2DShapeDesc d;
			d.type = CollisionNode2DShapeType::Rect;
			d.halfSize = { hx, hy };
			return d;
		}

		static CollisionNode2DShapeDesc MakeCircle(float r)
		{
			CollisionNode2DShapeDesc d;
			d.type = CollisionNode2DShapeType::Circle;
			d.radius = r;
			return d;
		}
	};

	// NodeGraph専用の2D当たり判定。
	// 通常の2D接触用cmp_Collider2Dとは別に、NodeGraphで使う2D範囲だけをCollision2D Cueで管理する。
	// 右クリックなどの入力そのものはsys_MouseCursorのMouse.*イベントで扱い、このコンポーネントには混ぜない。
	struct cmp_CollisionNode2D : public IComponent
	{
		struct CollisionCue2D
		{
			std::string name = "SceneButton";
			bool enabled = true;
			bool startActive = true;
			bool emitPointerSignals = true;
			bool emitOverlapSignals = true;
			bool emitNamedSignals = true;
			bool debugDraw = true;

			CollisionNode2DPlane plane = CollisionNode2DPlane::XY;
			CollisionNode2DShapeDesc shape = CollisionNode2DShapeDesc::MakeRect(0.5f, 0.5f);

			// Transformの位置/回転には追従しつつ、Scaleでローカル位置やサイズの編集量が変わる問題を避けるための設定。
			// falseなら、Transform Scaleが変わっても localOffset / halfSize / radius はそのままの量で扱う。
			bool scaleLocalOffsetByTransform = false;
			bool scaleShapeSizeByTransform = false;

			Physics::CollisionGroup group = Physics::CollisionGroup::Trigger;
			Physics::CollisionGroup mask = Physics::CollisionGroup::All;
			uint32_t typeMask = static_cast<uint32_t>(Physics::CollisionType::Event);
			uint32_t targetTypeMask = static_cast<uint32_t>(Physics::CollisionType::All);

			uint32_t version = 1;

			// Runtime only. 保存しない。
			bool requestStart = false;
			bool requestStop = false;
			bool active = true;
			bool runtimePointerHover = false;
			bool runtimePointerHoverPrev = false;
			bool runtimeOverlapping = false;
			int runtimeOverlapCount = 0;
			std::vector<Entity> runtimeOverlaps;
			std::string runtimeStatus = "Collision2D Cue待機中";

			void ClearRuntime(bool resetActive = true)
			{
				requestStart = false;
				requestStop = false;
				if (resetActive) active = startActive;
				runtimePointerHover = false;
				runtimePointerHoverPrev = false;
				runtimeOverlapping = false;
				runtimeOverlapCount = 0;
				runtimeOverlaps.clear();
				runtimeStatus = enabled ? "Collision2D Cue待機中" : "Collision2D Cue無効";
			}
		};

		bool enabled = true;
		std::vector<CollisionCue2D> cues;

		// Runtime only. 保存しない。
		std::string runtimeStatus = "CollisionNode2D未生成";

		CollisionCue2D* FindCue(std::string_view name)
		{
			for (auto& cue : cues)
			{
				if (cue.name == name) return &cue;
			}
			return nullptr;
		}

		const CollisionCue2D* FindCue(std::string_view name) const
		{
			for (const auto& cue : cues)
			{
				if (cue.name == name) return &cue;
			}
			return nullptr;
		}

		CollisionCue2D* FirstCue()
		{
			return cues.empty() ? nullptr : &cues.front();
		}

		const CollisionCue2D* FirstCue() const
		{
			return cues.empty() ? nullptr : &cues.front();
		}

		std::string MakeUniqueCueName(std::string_view baseName = "Collision2D_Cue") const
		{
			const std::string base = baseName.empty() ? std::string("Collision2D_Cue") : std::string(baseName);
			if (!FindCue(base)) return base;

			for (int i = 2; i < 1000; ++i)
			{
				char buffer[128]{};
				std::snprintf(buffer, sizeof(buffer), "%s_%d", base.c_str(), i);
				if (!FindCue(buffer)) return buffer;
			}
			return base + "_Copy";
		}

		CollisionCue2D& AddCue(std::string_view baseName = "Collision2D_Cue")
		{
			CollisionCue2D cue;
			cue.name = MakeUniqueCueName(baseName);
			cue.active = cue.startActive;
			cues.push_back(std::move(cue));
			return cues.back();
		}

		CollisionCue2D& EnsureCue(std::string_view name)
		{
			const std::string resolved = name.empty() ? MakeUniqueCueName("Collision2D_Cue") : std::string(name);
			if (CollisionCue2D* cue = FindCue(resolved)) return *cue;
			CollisionCue2D cue;
			cue.name = resolved;
			cue.active = cue.startActive;
			cues.push_back(std::move(cue));
			return cues.back();
		}

		void RequestStart(std::string_view name)
		{
			if (CollisionCue2D* cue = FindCue(name)) cue->requestStart = true;
		}

		void RequestStop(std::string_view name)
		{
			if (CollisionCue2D* cue = FindCue(name)) cue->requestStop = true;
		}

		void StopAll()
		{
			for (auto& cue : cues) cue.requestStop = true;
		}

		void ClearRuntime()
		{
			runtimeStatus = enabled ? "CollisionNode2D待機中" : "CollisionNode2D無効";
			for (auto& cue : cues)
			{
				cue.ClearRuntime(true);
			}
		}

		void SaveData(Json& json) const override;

		void LoadData(const Json& json) override;

		void ExposeToEditor() override;

	private:
		static void LoadVec2(const Json& json, const char* key, DirectX::XMFLOAT2& out)
		{
			if (json.contains(key) && json[key].is_array() && json[key].size() >= 2)
			{
				out.x = json[key][0].get<float>();
				out.y = json[key][1].get<float>();
			}
		}

		static void LoadCue(const Json& json, CollisionCue2D& cue)
		{
			cue.name = json.value("name", json.value("cueName", cue.name));
			cue.enabled = json.value("enabled", cue.enabled);
			cue.startActive = json.value("startActive", cue.startActive);
			cue.emitPointerSignals = json.value("emitPointerSignals", json.value("emitMouseSignals", cue.emitPointerSignals));
			cue.emitOverlapSignals = json.value("emitOverlapSignals", cue.emitOverlapSignals);
			cue.emitNamedSignals = json.value("emitNamedSignals", cue.emitNamedSignals);
			cue.debugDraw = json.value("debugDraw", cue.debugDraw);
			cue.plane = static_cast<CollisionNode2DPlane>(std::clamp(json.value("plane", static_cast<int>(cue.plane)), 0, 1));

			if (json.contains("shape") && json["shape"].is_object())
			{
				const auto& s = json["shape"];
				cue.shape.type = static_cast<CollisionNode2DShapeType>(std::clamp(s.value("type", static_cast<int>(cue.shape.type)), 0, 2));
				LoadVec2(s, "localOffset", cue.shape.localOffset);
				LoadVec2(s, "halfSize", cue.shape.halfSize);
				cue.shape.radius = s.value("radius", cue.shape.radius);
			}

			// 旧Sceneにはこのキーが無いため、既定値(false)で読み込む。
			// これによりTransform Scaleが大きい時でも、Inspectorの位置/サイズ変更量が勝手に増減しない。
			cue.scaleLocalOffsetByTransform = json.value("scaleLocalOffsetByTransform", cue.scaleLocalOffsetByTransform);
			cue.scaleShapeSizeByTransform = json.value("scaleShapeSizeByTransform", cue.scaleShapeSizeByTransform);

			cue.group = static_cast<Physics::CollisionGroup>(json.value("group", static_cast<uint16_t>(cue.group)));
			cue.mask = static_cast<Physics::CollisionGroup>(json.value("mask", static_cast<uint16_t>(cue.mask)));
			cue.typeMask = json.value("typeMask", cue.typeMask);
			cue.targetTypeMask = json.value("targetTypeMask", cue.targetTypeMask);
			cue.version = json.value("version", cue.version);
			SanitizeCue(cue);
		}

		static void SanitizeCue(CollisionCue2D& cue)
		{
			if (cue.name.empty()) cue.name = "Collision2D_Cue";
			const int st = static_cast<int>(cue.shape.type);
			if (st < 0 || st > 2) cue.shape.type = CollisionNode2DShapeType::Rect;
			const int pl = static_cast<int>(cue.plane);
			if (pl < 0 || pl > 1) cue.plane = CollisionNode2DPlane::XY;
			auto finiteOr = [](float v, float fallback) { return std::isfinite(v) ? v : fallback; };
			cue.shape.localOffset.x = finiteOr(cue.shape.localOffset.x, 0.0f);
			cue.shape.localOffset.y = finiteOr(cue.shape.localOffset.y, 0.0f);
			cue.shape.halfSize.x = std::max(0.001f, finiteOr(cue.shape.halfSize.x, 0.5f));
			cue.shape.halfSize.y = std::max(0.001f, finiteOr(cue.shape.halfSize.y, 0.5f));
			cue.shape.radius = std::max(0.001f, finiteOr(cue.shape.radius, 0.5f));
			cue.scaleLocalOffsetByTransform = cue.scaleLocalOffsetByTransform ? true : false;
			cue.scaleShapeSizeByTransform = cue.scaleShapeSizeByTransform ? true : false;
			if (cue.typeMask == 0u) cue.typeMask = static_cast<uint32_t>(Physics::CollisionType::Event);
			if (cue.targetTypeMask == 0u) cue.targetTypeMask = static_cast<uint32_t>(Physics::CollisionType::All);
		}

		static void DrawShapeEditor(CollisionCue2D& cue, bool& changed);


		static void DrawFilterEditor(CollisionCue2D& cue, bool& changed);

	};
}

