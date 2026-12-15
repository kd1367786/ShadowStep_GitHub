#pragma once

#include <algorithm>
#include <cmath>
#include <imgui.h>

#include <DirectXMath.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
	// このEntityだけを時間巻き戻し対象にする専用コンポーネント。
	// cmp_TimeController側にPlayer/全Transformの暗黙自動登録は持たせず、対象選択はこのComponentだけで完結する。
	struct cmp_TimeRewindable final : public IComponent
	{
		enum class RewindSource : int
		{
			RecordedHistory = 0,
			PresetMotion = 1,
		};

		enum class PresetEase : int
		{
			Linear = 0,
			SmoothStep = 1,
			Sine = 2,
		};

		bool enabled = true;
		int rewindSource = static_cast<int>(RewindSource::RecordedHistory);

		// Recorded History
		bool recordTransform = true;
		bool recordPlayerRuntime = false;
		bool recordRigidBodyVelocity = true;
		// 巻き戻し中は敵Systemが停止するため、書き戻した値がそのまま次の通常時間の続きになる。
		// 動く壁などギミックのRuntime状態。
		// 倒れた小道具が、倒れる前の立っていた状態まで巻き戻る。
		bool recordGimmickRuntime = true;
		// ModelWorkのアニメーション再生位置。死亡モーションや破壊モーションが逆再生される。
		bool recordAnimation = true;

		// Preset Motion
		// true: 巻き戻し開始時のLocal Transformを基準に、下記値をOffset/Multiplierとして使う。
		// false: 下記値を絶対Local Transformの戻り先として使う。
		bool presetRelativeToRewindStart = true;
		bool presetAffectPosition = true;
		bool presetAffectRotation = false;
		bool presetAffectScale = false;
		DirectX::XMFLOAT3 presetPosition{ 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT3 presetRotationDegrees{ 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT3 presetScale{ 1.0f, 1.0f, 1.0f };
		float presetDurationSeconds = 1.0f;
		int presetEase = static_cast<int>(PresetEase::SmoothStep);
		bool presetZeroRigidBodyVelocity = true;

		void Sanitize()
		{
			rewindSource = std::clamp(rewindSource, 0, 1);
			presetEase = std::clamp(presetEase, 0, 2);
			if (!std::isfinite(presetDurationSeconds)) presetDurationSeconds = 1.0f;
			presetDurationSeconds = std::clamp(presetDurationSeconds, 0.01f, 60.0f);

			auto finite = [](float& value, float fallback, float minValue, float maxValue)
			{
				if (!std::isfinite(value)) value = fallback;
				value = std::clamp(value, minValue, maxValue);
			};
			finite(presetPosition.x, 0.0f, -1000000.0f, 1000000.0f);
			finite(presetPosition.y, 0.0f, -1000000.0f, 1000000.0f);
			finite(presetPosition.z, 0.0f, -1000000.0f, 1000000.0f);
			finite(presetRotationDegrees.x, 0.0f, -360000.0f, 360000.0f);
			finite(presetRotationDegrees.y, 0.0f, -360000.0f, 360000.0f);
			finite(presetRotationDegrees.z, 0.0f, -360000.0f, 360000.0f);
			finite(presetScale.x, 1.0f, -1000.0f, 1000.0f);
			finite(presetScale.y, 1.0f, -1000.0f, 1000.0f);
			finite(presetScale.z, 1.0f, -1000.0f, 1000.0f);
		}

		void SaveData(Json& json) const override;

		void LoadData(const Json& json) override;

		void ExposeToEditor() override;

	private:
		static void LoadVec3(const Json& json, const char* key, DirectX::XMFLOAT3& out)
		{
			if (!json.contains(key) || !json[key].is_array() || json[key].size() < 3) return;
			if (json[key][0].is_number()) out.x = json[key][0].get<float>();
			if (json[key][1].is_number()) out.y = json[key][1].get<float>();
			if (json[key][2].is_number()) out.z = json[key][2].get<float>();
		}
	};
}

void Register_cmp_TimeRewindable(HotReload::HostContext& host, HotReload::SceneContext& scene);
