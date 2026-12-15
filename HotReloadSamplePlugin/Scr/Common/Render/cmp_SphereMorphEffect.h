#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

#include <DirectXMath.h>
#include <imgui.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
	// 任意の cmp_ModelRenderer に追加できる、描画専用の球体モーフ演出。
	// モデル差し替えやPlayerには依存せず、頂点をワールド空間の球へ寄せる割合だけを出力する。
	struct cmp_SphereMorphEffect final : public IComponent
	{
		enum class State : int
		{
			Idle = 0,
			MorphToSphere,
			AtSphere,
			MorphFromSphere,
		};

		enum class EaseMode : int
		{
			Linear = 0,
			SmoothStep,
			Sine,
		};

		bool enabled = true;
		bool playOnStart = false;
		bool autoReturnFromSphere = true;
		bool useUnscaledTime = true;

		float morphToSphereSeconds = 0.22f;
		float sphereHoldSeconds = 0.035f;
		float morphFromSphereSeconds = 0.28f;
		int easeMode = static_cast<int>(EaseMode::Sine);

		// ModelDataのboundsから球中心と半径を自動算出する。
		bool autoFitFromModelBounds = true;
		float sphereRadiusMultiplier = 0.42f;
		float sphereRadiusOverride = 0.65f;
		DirectX::XMFLOAT3 worldCenterOffset{ 0.0f, 0.0f, 0.0f };

		// 演出中の重い経路を止める安全設定。
		bool writeVelocity = false;
		bool castShadow = true;
		bool registerDxr = false;

		// Runtime only.
		State state = State::Idle;
		float morphAmount = 0.0f;
		float transitionStartAmount = 0.0f;
		float stateTime = 0.0f;
		float resolvedSphereRadius = 0.65f;
		DirectX::XMFLOAT3 resolvedWorldCenter{ 0.0f, 0.0f, 0.0f };
		bool runtimeInitialized = false;
		bool startedThisFrame = false;
		bool peakReachedThisFrame = false;
		bool finishedThisFrame = false;
		bool cancelledThisFrame = false;
		bool waitingForExternalContinue = false;
		bool sphereFitLocked = false;
		std::string runtimeStatus = "Idle";

		bool IsActive() const noexcept { return state != State::Idle || morphAmount > 0.0001f; }
		bool IsAtSphere() const noexcept { return state == State::AtSphere && morphAmount >= 0.999f; }

		void PlayFull()
		{
			const bool preserveLockedFit = IsActive() && sphereFitLocked;
			enabled = true;
			transitionStartAmount = std::clamp(morphAmount, 0.0f, 1.0f);
			state = State::MorphToSphere;
			stateTime = 0.0f;
			waitingForExternalContinue = false;
			sphereFitLocked = preserveLockedFit;
			startedThisFrame = true;
			runtimeStatus = "Morphing to sphere";
		}

		void PlayToSphere(bool waitForContinue = true)
		{
			const bool preserveLockedFit = IsActive() && sphereFitLocked;
			enabled = true;
			transitionStartAmount = std::clamp(morphAmount, 0.0f, 1.0f);
			state = State::MorphToSphere;
			stateTime = 0.0f;
			waitingForExternalContinue = waitForContinue;
			sphereFitLocked = preserveLockedFit;
			startedThisFrame = true;
			runtimeStatus = "Morphing to sphere";
		}

		void PlayFromSphere()
		{
			const bool preserveLockedFit = IsAtSphere() || sphereFitLocked;
			enabled = true;
			state = State::MorphFromSphere;
			stateTime = 0.0f;
			morphAmount = 1.0f;
			transitionStartAmount = 1.0f;
			waitingForExternalContinue = false;
			// AtSphereから戻す場合は、元モデルで確定した球中心・半径を最後まで維持する。
			// Idleから単独再生した場合だけ次Updateで現在モデルから再解決する。
			sphereFitLocked = preserveLockedFit;
			runtimeStatus = "Morphing from sphere";
		}

		void ContinueFromSphere()
		{
			if (state != State::AtSphere) return;
			state = State::MorphFromSphere;
			stateTime = 0.0f;
			transitionStartAmount = 1.0f;
			waitingForExternalContinue = false;
			runtimeStatus = "Morphing from sphere";
		}

		void Cancel(bool snapToOriginal = true)
		{
			state = State::Idle;
			stateTime = 0.0f;
			if (snapToOriginal) morphAmount = 0.0f;
			transitionStartAmount = morphAmount;
			waitingForExternalContinue = false;
			sphereFitLocked = false;
			cancelledThisFrame = true;
			runtimeStatus = "Cancelled";
		}

		void SnapOriginal()
		{
			state = State::Idle;
			stateTime = 0.0f;
			morphAmount = 0.0f;
			transitionStartAmount = 0.0f;
			waitingForExternalContinue = false;
			sphereFitLocked = false;
			runtimeStatus = "Original shape";
		}

		void SnapSphere()
		{
			state = State::AtSphere;
			stateTime = 0.0f;
			morphAmount = 1.0f;
			transitionStartAmount = 1.0f;
			waitingForExternalContinue = true;
			sphereFitLocked = false;
			runtimeStatus = "Sphere hold";
		}

		void Sanitize()
		{
			auto finiteClamp = [](float value, float fallback, float lo, float hi)
			{
				if (!std::isfinite(value)) value = fallback;
				return std::clamp(value, lo, hi);
			};
			morphToSphereSeconds = finiteClamp(morphToSphereSeconds, 0.22f, 0.001f, 30.0f);
			sphereHoldSeconds = finiteClamp(sphereHoldSeconds, 0.035f, 0.0f, 30.0f);
			morphFromSphereSeconds = finiteClamp(morphFromSphereSeconds, 0.28f, 0.001f, 30.0f);
			sphereRadiusMultiplier = finiteClamp(sphereRadiusMultiplier, 0.42f, 0.01f, 8.0f);
			sphereRadiusOverride = finiteClamp(sphereRadiusOverride, 0.65f, 0.01f, 1000.0f);
			easeMode = std::clamp(easeMode, 0, 2);
			morphAmount = finiteClamp(morphAmount, 0.0f, 0.0f, 1.0f);
			transitionStartAmount = finiteClamp(transitionStartAmount, morphAmount, 0.0f, 1.0f);
			if (!std::isfinite(worldCenterOffset.x)) worldCenterOffset.x = 0.0f;
			if (!std::isfinite(worldCenterOffset.y)) worldCenterOffset.y = 0.0f;
			if (!std::isfinite(worldCenterOffset.z)) worldCenterOffset.z = 0.0f;
		}

		void SaveData(Json& json) const override;

		void LoadData(const Json& json) override;

		void ExposeToEditor() override;
	};
}

void Register_cmp_SphereMorphEffect(HotReload::HostContext& host, HotReload::SceneContext& scene);
