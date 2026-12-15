#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

#include <DirectXMath.h>
#include <imgui.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"
#include "Framework/Physics/PhysicsTypes.h"
#include "Scr/Common/Render/Light/cmp_Light.h"
#include "Scr/Game/LightZone/LightingZoneAccessMode.h"

namespace ECS
{
	// ゲーム固有の「光が届く場所=Danger、遮蔽物の裏=Shadow」を作るライト。
	// 描画用ポイントライトも同時に提出するため、見た目とゲーム判定を同じEntityで設定できる。
	struct cmp_GameLightEmitter final : public IComponent, public LightConeSettings
	{
		bool enabled = true;
		bool renderLight = true;
		bool gameplayDangerEnabled = true;
		int emissionShape = static_cast<int>(LocalLightShape::Point);

		bool followTransform = true;
		DirectX::XMFLOAT3 manualPosition{ 0.0f, 2.0f, 0.0f };
		DirectX::XMFLOAT3 localOffset{ 0.0f, 0.0f, 0.0f };

		DirectX::XMFLOAT3 color{ 1.0f, 0.62f, 0.24f };
		float intensity = 12.0f;
		float range = 8.0f;
		int renderPriority = 50;

		// 通常のポイントライトに加え、法線方向に依存しない柔らかな発光を周囲へ加える。
		// Bloomが有効なら、光源周辺の明るい面から自然なにじみも得られる。
		bool surroundingGlowEnabled = true;
		bool useLightRangeForGlow = true;
		float glowRadius = 8.0f;
		float glowStrength = 0.35f;
		int visualPriority = 50;

		// 周囲Glowの内側へ、別色の柔らかなCore Auraを重ねる。
		// Point Light枠を消費せず、花の芯と花弁を包む二層のグラデーションを作る。
		bool layeredGlowEnabled = false;
		DirectX::XMFLOAT3 innerGlowColor{ 0.88f, 0.72f, 1.0f };
		float innerGlowRadiusScale = 0.38f;
		float innerGlowStrength = 0.58f;
		float innerGlowEdgeSoftness = 0.30f;

		// 花の周囲へ、表面色を白飛びさせない薄い幻想オーラを重ねる。
		// Glow Radiusに対する割合で範囲を決めるため、花Transformの拡縮とは独立する。
		bool fantasyAuraEnabled = false;
		DirectX::XMFLOAT3 fantasyAuraColor{ 0.48f, 0.32f, 1.0f };
		float fantasyAuraRadiusScale = 0.76f;
		float fantasyAuraStrength = 0.16f;
		float fantasyAuraShimmerStrength = 0.28f;
		float fantasyAuraShimmerScale = 1.15f;
		float fantasyAuraShimmerSpeed = 0.22f;

		bool useLightRangeForDanger = true;
		float dangerRadius = 8.0f;
		float innerRadius = 0.0f;
		int gameplayPriority = 50;

		// StageSelect2での侵入制御。FollowGameplayなら、照射部分は侵入不可、遮蔽物の裏は侵入可。
		int stageSelectAccessMode = static_cast<int>(LightingZoneAccessMode::FollowGameplay);

		// ONなら、光源とPlayerの間にColliderがある時は光が遮られ、Dangerにならない。
		bool occlusionCreatesShadow = true;
		// ONなら6方向の深度キューブシャドウを生成し、モデルが実際に影を落とす。
		bool visualShadowEnabled = true;
		float visualShadowStrength = 0.86f;
		// Biasはワールド単位。距離に応じて影が浮く旧depth biasを廃止。
		float visualShadowBias = 0.015f;
		float visualShadowNormalBias = 0.020f;
		float visualShadowSoftness = 1.35f;
		float visualShadowNear = 0.10f;

		// 実際に光が届く面をDanger色、遮蔽された面をSafe色で穏やかに補助表示する。
		bool gameplayReadabilityEnabled = true;
		float dangerReadabilityStrength = 0.48f;
		DirectX::XMFLOAT3 shadowReadabilityColor{ 0.18f, 0.30f, 0.58f };
		float shadowReadabilityStrength = 0.38f;

		// Danger判定と同じ範囲に、Hazeとは独立した明確な輪郭線を描く。
		// Point/SpotどちらもGameplay判定半径と同じLocalEnvironmentZoneを使う。
		bool boundaryOutlineEnabled = true;
		float boundaryOutlineStrength = 1.0f;

		// 判定境界の周囲へ、ワールド空間ノイズを使った立体的なもやを加える。
		bool boundaryHazeEnabled = true;
		float boundaryHazeStrength = 0.58f;
		float boundaryHazeScale = 0.70f;
		float boundaryHazeSpeed = 0.32f;
		float boundaryWidth = 0.04f;
		float visualEdgeSoftness = 0.0f;

		float damagePerSecond = 0.42f;
		bool damageDistanceFalloff = true;
		float damageFalloffExponent = 1.35f;
		float playerSampleHeight = 0.9f;
		float rayStartOffset = 0.10f;
		float rayEndOffset = 0.20f;
		uint16_t shadowCollisionMask =
			static_cast<uint16_t>(Physics::CollisionGroup::Default) |
			static_cast<uint16_t>(Physics::CollisionGroup::Static) |
			static_cast<uint16_t>(Physics::CollisionGroup::Trigger);
		uint32_t shadowTypeMask = static_cast<uint32_t>(Physics::CollisionType::All);

		// Runtime only.
		DirectX::XMFLOAT3 runtimePosition{ 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT3 runtimeDirection{ 0.0f, -1.0f, 0.0f };
		int runtimeLightSlot = -1;
		int runtimeVisualZoneSlot = -1;
		int runtimePlayersInside = 0;
		int runtimePlayersDanger = 0;
		int runtimePlayersBlocked = 0;
		std::string runtimeStatus = "Game Light待機中";

		void SaveData(Json& json) const override;

		void LoadData(const Json& json) override;

		void ExposeToEditor() override;
		// ExposeToEditor の区画。
		void EditorGameLight_Render();
		void EditorGameLight_Glow();
		void EditorGameLight_Gameplay();
		void EditorGameLight_Boundary();
		void EditorGameLight_Presets();
		void EditorGameLight_Runtime();

		float EffectiveGlowRadius() const
		{
			return useLightRangeForGlow ? range : glowRadius;
		}

		float EffectiveDangerRadius() const
		{
			return useLightRangeForDanger ? range : dangerRadius;
		}

		void ResetRuntime()
		{
			runtimeLightSlot = -1;
			runtimeVisualZoneSlot = -1;
			runtimePlayersInside = 0;
			runtimePlayersDanger = 0;
			runtimePlayersBlocked = 0;
			runtimeStatus = enabled ? "Game Light待機中" : "Game Light無効";
		}

		void Sanitize()
		{
			emissionShape = std::clamp(emissionShape, 0, 1);
			SanitizeCone();
			SanitizeVec3(manualPosition, { 0.0f, 2.0f, 0.0f }, -100000.0f, 100000.0f);
			SanitizeVec3(localOffset, { 0.0f, 0.0f, 0.0f }, -100000.0f, 100000.0f);
			SanitizeVec3(color, { 1.0f, 0.62f, 0.24f }, 0.0f, 16.0f);
			intensity = ClampFinite(intensity, 12.0f, 0.0f, 100000.0f);
			range = ClampFinite(range, 8.0f, 0.01f, 100000.0f);
			glowRadius = ClampFinite(glowRadius, 8.0f, 0.01f, 100000.0f);
			glowStrength = ClampFinite(glowStrength, 0.35f, 0.0f, 16.0f);
			visualPriority = std::clamp(visualPriority, -10000, 10000);
			SanitizeVec3(innerGlowColor, { 0.88f, 0.72f, 1.0f }, 0.0f, 16.0f);
			innerGlowRadiusScale = ClampFinite(innerGlowRadiusScale, 0.38f, 0.05f, 1.0f);
			innerGlowStrength = ClampFinite(innerGlowStrength, 0.58f, 0.0f, 16.0f);
			innerGlowEdgeSoftness = ClampFinite(innerGlowEdgeSoftness, 0.30f, 0.0f, 0.45f);
			SanitizeVec3(fantasyAuraColor, { 0.48f, 0.32f, 1.0f }, 0.0f, 16.0f);
			fantasyAuraRadiusScale = ClampFinite(fantasyAuraRadiusScale, 0.76f, 0.10f, 1.5f);
			fantasyAuraStrength = ClampFinite(fantasyAuraStrength, 0.16f, 0.0f, 2.0f);
			fantasyAuraShimmerStrength = ClampFinite(fantasyAuraShimmerStrength, 0.28f, 0.0f, 1.0f);
			fantasyAuraShimmerScale = ClampFinite(fantasyAuraShimmerScale, 1.15f, 0.02f, 8.0f);
			fantasyAuraShimmerSpeed = ClampFinite(fantasyAuraShimmerSpeed, 0.22f, 0.0f, 4.0f);
			dangerRadius = ClampFinite(dangerRadius, 8.0f, 0.01f, 100000.0f);
			const float maxInner = (std::max)(0.0f, EffectiveDangerRadius() - 0.001f);
			innerRadius = ClampFinite(innerRadius, 0.0f, 0.0f, maxInner);
			renderPriority = std::clamp(renderPriority, -10000, 10000);
			gameplayPriority = std::clamp(gameplayPriority, -10000, 10000);
			stageSelectAccessMode = std::clamp(stageSelectAccessMode, 0, 2);
			playerSampleHeight = ClampFinite(playerSampleHeight, 0.9f, -10.0f, 10.0f);
			visualShadowStrength = ClampFinite(visualShadowStrength, 0.86f, 0.0f, 1.0f);
			visualShadowBias = ClampFinite(visualShadowBias, 0.015f, 0.0005f, 0.25f);
			visualShadowNormalBias = ClampFinite(visualShadowNormalBias, 0.020f, 0.0f, 0.25f);
			visualShadowSoftness = ClampFinite(visualShadowSoftness, 1.35f, 0.35f, 4.0f);
			visualShadowNear = ClampFinite(visualShadowNear, 0.10f, 0.01f, (std::max)(0.01f, range * 0.25f));
			dangerReadabilityStrength = ClampFinite(dangerReadabilityStrength, 0.48f, 0.0f, 2.0f);
			SanitizeVec3(shadowReadabilityColor, { 0.18f, 0.30f, 0.58f }, 0.0f, 1.0f);
			shadowReadabilityStrength = ClampFinite(shadowReadabilityStrength, 0.38f, 0.0f, 2.0f);
			boundaryOutlineStrength = ClampFinite(boundaryOutlineStrength, 1.0f, 0.0f, 2.0f);
			boundaryHazeStrength = ClampFinite(boundaryHazeStrength, 0.58f, 0.0f, 2.0f);
			boundaryHazeScale = ClampFinite(boundaryHazeScale, 0.70f, 0.02f, 8.0f);
			boundaryHazeSpeed = ClampFinite(boundaryHazeSpeed, 0.32f, 0.0f, 4.0f);
			boundaryWidth = ClampFinite(boundaryWidth, 0.04f, 0.01f, 0.45f);
			visualEdgeSoftness = ClampFinite(visualEdgeSoftness, 0.0f, 0.0f, 0.45f);
			damagePerSecond = ClampFinite(damagePerSecond, 0.42f, 0.0f, 10.0f);
			damageFalloffExponent = ClampFinite(damageFalloffExponent, 1.35f, 0.1f, 8.0f);
			rayStartOffset = ClampFinite(rayStartOffset, 0.10f, 0.0f, 10.0f);
			rayEndOffset = ClampFinite(rayEndOffset, 0.20f, 0.0f, 10.0f);
			if (shadowCollisionMask == 0)
			{
				shadowCollisionMask =
					static_cast<uint16_t>(Physics::CollisionGroup::Default) |
					static_cast<uint16_t>(Physics::CollisionGroup::Static) |
					static_cast<uint16_t>(Physics::CollisionGroup::Trigger);
			}
			if (shadowTypeMask == 0) shadowTypeMask = static_cast<uint32_t>(Physics::CollisionType::All);
		}

	private:
		static float ClampFinite(float value, float fallback, float lo, float hi)
		{
			if (!std::isfinite(value)) value = fallback;
			return std::clamp(value, lo, hi);
		}

		static void SanitizeVec3(DirectX::XMFLOAT3& v, const DirectX::XMFLOAT3& fallback, float lo, float hi)
		{
			v.x = ClampFinite(v.x, fallback.x, lo, hi);
			v.y = ClampFinite(v.y, fallback.y, lo, hi);
			v.z = ClampFinite(v.z, fallback.z, lo, hi);
		}

		static void LoadVec3(const Json& json, const char* key, DirectX::XMFLOAT3& out)
		{
			if (!json.contains(key) || !json[key].is_array() || json[key].size() < 3) return;
			out.x = json[key][0].get<float>();
			out.y = json[key][1].get<float>();
			out.z = json[key][2].get<float>();
		}
	};
}

void Register_cmp_GameLightEmitter(HotReload::HostContext& host, HotReload::SceneContext& scene);
